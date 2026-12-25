// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/mod_manifest.h"
#include "native/core/config/mod_widgets.h"  // HasUnsafeWidgetCharacter

#include <algorithm>
#include <array>
#include <cstdint>
#include <initializer_list>
#include <set>

#include "native/core/config/base64.h"
#include "native/core/config/canonical_json.h"
#include "native/core/config/commands_map.h"  // ShownText
#include "native/core/config/internal.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/migrations.h"     // Sha256Hex
#include "native/core/config/provider_rows.h"  // HasForbiddenRowCharacter, IsPlainWebAddress
#include "native/core/config/unicode_normalize.h"

namespace crescent::config {

namespace {

constexpr std::array<std::string_view, 4> kKindNames = {"panel", "sidebar_widget", "start_page", "page"};
constexpr std::array<ModKind, 4> kKinds = {ModKind::kPanel, ModKind::kSidebarWidget, ModKind::kStartPage, ModKind::kPage};

// The manifest keys a mod may not have in version 1 (B1), and why.
struct RefusedKey {
  std::string_view name;
  std::string_view why;
};
constexpr std::array<RefusedKey, 14> kRefusedKeys = {{
    {"chrome_url_overrides", "the start page slot and its schedule decide what a new tab shows, not the manifest"},
    {"externally_connectable", "a mod may not be reached by web pages or other extensions"},
    {"update_url", "a mod is updated from its folder, never from an address"},
    {"key", "Crescent gives a mod's copy its own key"},
    {"oauth2", "a mod may not sign in to accounts through the browser"},
    {"sandbox", "a sandboxed page may run eval"},
    {"devtools_page", "a devtools page reaches the pages a person inspects, which no permission line says"},
    {"chrome_settings_overrides", "it changes the search engine, the home page and, through Chromium's handler, the permissions, outside what the person approves"},
    {"web_accessible_resources", "it lets any web page read the mod's files, which no permission line says"},
    {"commands", "it adds keyboard shortcuts, which keybindings.toml decides"},
    {"omnibox", "it takes over a keyword of the address bar"},
    {"declarative_net_request", "its rules block and redirect requests, and no permission line says so"},
    {"storage", "managed storage is for the people who manage a browser"},
    {"file_browser_handlers", "it handles files for ChromeOS"},
}};
// The keys at the top of manifest.json that a mod may use, and no others: a key that is not here is refused, whether Chromium knows it or not, because what it
// does is not in the permission set the person approves. Each is read below; those that only hold text are checked as text and kept nowhere.
constexpr std::array<std::string_view, 22> kAllowedKeys = {
    "manifest_version",
    "name",
    "version",
    "version_name",
    "description",
    "short_name",
    "homepage_url",
    "minimum_chrome_version",
    "icons",
    "permissions",
    "optional_permissions",
    "host_permissions",
    "optional_host_permissions",
    "content_scripts",
    "content_security_policy",
    "background",
    "side_panel",
    "action",
    "options_ui",
    "options_page",
    "incognito",
    "crescent",
};
// Permissions of Chromium's that a mod may not hold, required or optional, and are named as such in the error (anything else that is not in the table of
// mod_permissions.h is an error that names it too).
constexpr std::array<std::string_view, 2> kRefusedPermissions = {"nativeMessaging", "debugger"};

// The sources a script, worker or object directive of a mod's pages may have.
constexpr std::array<std::string_view, 3> kSafeCspSources = {"'self'", "'none'", "'wasm-unsafe-eval'"};
constexpr std::array<std::string_view, 6> kScriptCspDirectives = {"default-src", "script-src", "script-src-elem", "script-src-attr", "worker-src", "object-src"};

std::string Lower(std::string_view text) {
  std::string out(text);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

std::string Quoted(std::string_view text) { return "“" + PrintableCodeText(text) + "”"; }

bool IsDigit(char c) { return c >= '0' && c <= '9'; }
bool IsSmallAlnum(char c) { return IsDigit(c) || (c >= 'a' && c <= 'z'); }

// Plain text that is shown: not empty, not only spaces, no control character and none that changes how text runs.
std::string PlainTextProblem(std::string_view text) {
  if (text.find_first_not_of(" \t") == std::string_view::npos) return "is empty";
  if (HasForbiddenRowCharacter(text)) return "holds a control character or one that does not show";
  return std::string();
}

// "https://..." or "<all_urls>" or "*://..." where a name of a permission should be.
bool LooksLikeHostPattern(std::string_view text) {
  return text == "<all_urls>" || text.find("://") != std::string_view::npos || text.find('/') != std::string_view::npos || text.find('*') != std::string_view::npos ||
         text.find(':') != std::string_view::npos;
}

// Chromium's names of permissions: a letter, then letters and digits.
bool IsPermissionName(std::string_view name) {
  if (name.empty() || name.size() > 64) return false;
  if (!((name[0] >= 'a' && name[0] <= 'z') || (name[0] >= 'A' && name[0] <= 'Z'))) return false;
  return std::all_of(name.begin(), name.end(), [](char c) { return IsDigit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); });
}

// The names a mod may hold in permissions and optional_permissions, for the message that refuses another.
std::string AllowedPermissionNames() {
  std::string out;
  for (const ChromiumPermission& permission : kChromiumPermissions) {
    if (!out.empty()) out += ", ";
    out += permission.name;
  }
  return out;
}

// Chromium's version: one to four numbers, each 0 or without a leading zero, at most 65535, separated by dots.
bool IsChromiumVersion(std::string_view version) {
  size_t parts = 0;
  for (size_t begin = 0;;) {
    const size_t dot = version.find('.', begin);
    const std::string_view part = version.substr(begin, dot == std::string_view::npos ? std::string_view::npos : dot - begin);
    if (part.empty() || part.size() > 5 || !std::all_of(part.begin(), part.end(), IsDigit)) return false;
    if (part.size() > 1 && part[0] == '0') return false;
    int number = 0;
    for (const char digit : part) number = number * 10 + (digit - '0');
    if (number > 65535) return false;
    ++parts;
    if (dot == std::string_view::npos) break;
    begin = dot + 1;
  }
  return parts <= 4;
}

// 1 to 32 of a-z, 0-9 and "-", starting with a letter or a digit: the id of a widget or of a page.
bool IsEntryName(std::string_view id) {
  if (id.empty() || id.size() > 32 || !IsSmallAlnum(id[0])) return false;
  return std::all_of(id.begin(), id.end(), [](char c) { return IsSmallAlnum(c) || c == '-'; });
}

bool IsHttpsAddress(std::string_view address) {
  constexpr std::string_view kScheme = "https://";
  if (address.size() < kScheme.size()) return false;
  for (size_t i = 0; i < kScheme.size(); ++i) {
    const char c = address[i];
    if ((c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c) != kScheme[i]) return false;
  }
  return true;
}

// A pattern of sites that names a port ("https://example.test:8443/*", "https://example.test:*/*"): its host, up to the first "/", holds a colon.
bool PatternNamesPort(std::string_view pattern) {
  const size_t scheme_end = pattern.find("://");
  if (scheme_end == std::string_view::npos) return false;
  const std::string_view rest = pattern.substr(scheme_end + 3);
  return rest.substr(0, rest.find('/')).find(':') != std::string_view::npos;
}

std::string Index(std::string_view key, size_t i) { return std::string(key) + "[" + std::to_string(i) + "]"; }
std::string Dotted(std::string_view key, std::string_view name) { return std::string(key) + "." + std::string(name); }

const char* TypeName(const Value& value) {
  if (value.IsNull()) return "null";
  switch (value.type()) {
    case Type::kString: return "text";
    case Type::kInteger:
    case Type::kFloat: return "a number";
    case Type::kBool: return "true or false";
    case Type::kArray: return "a list";
    case Type::kTable: return "an object";
    case Type::kDateTime: return "a date";
  }
  return "something else";
}

// ---- The problems of one reading ----

// The list keeps the first kMaxCodeProblems; the counts are of every one, so what is valid never depends on what the list could hold.
class Problems {
 public:
  Problems(std::vector<ModProblem>* out, size_t* more, size_t* errors, size_t* warnings) : out_(out), more_(more), errors_(errors), warnings_(warnings) {}
  void Add(ModProblemCode code, std::string key, std::string message, bool warning = false) {
    ++*(warning ? warnings_ : errors_);
    if (out_->size() < kMaxCodeProblems) {
      out_->push_back({code, warning, std::move(key), std::move(message)});
    } else {
      ++*more_;
    }
  }
  void Warn(ModProblemCode code, std::string key, std::string message) { Add(code, std::move(key), std::move(message), true); }
  // Problems that were found elsewhere and could not be kept there: they count, and are not listed.
  void CountOnly(size_t errors, size_t warnings, size_t not_listed) {
    *errors_ += errors;
    *warnings_ += warnings;
    *more_ += not_listed;
  }
  bool errors() const { return *errors_ > 0; }

 private:
  std::vector<ModProblem>* out_;
  size_t* more_;
  size_t* errors_;
  size_t* warnings_;
};

// ---- Reading the keys ----

class Reader {
 public:
  Reader(const Value& root, std::string_view folder_name, ModManifest* manifest, Problems* problems) : root_(root), folder_(folder_name), m_(*manifest), p_(*problems) {}

  // Returns false when a later crescent.v stops the reading.
  bool Read();

 private:
  using Code = ModProblemCode;

  // A member that must be an object, or none. `present` tells whether it was there.
  const Value* Object(const Value& table, std::string_view name, std::string_view key, Code code, bool* present = nullptr) {
    const Value* found = table.Find(name);
    if (present != nullptr) *present = found != nullptr;
    if (found == nullptr) return nullptr;
    if (!found->IsTable()) {
      p_.Add(code, std::string(key), std::string(key) + " must be an object, not " + TypeName(*found));
      return nullptr;
    }
    return found;
  }

  // Every key of an object that is not one of `known` is a problem of `code`.
  template <size_t N>
  void OnlyKeys(const Value& table, std::string_view key, const std::array<std::string_view, N>& known, Code code) {
    for (size_t i = 0; i < table.size(); ++i) {
      if (std::find(known.begin(), known.end(), std::string_view(table.key(i))) != known.end()) continue;
      std::string list;
      for (const std::string_view name : known) list += (list.empty() ? "" : ", ") + std::string(name);
      p_.Add(code, Dotted(key, table.key(i)), Dotted(key, PrintableCodeText(table.key(i))) + " is not a key of version 1; the keys here are " + list);
    }
  }

  // A text member. Returns whether it is there and fine. A missing one is a problem only when `required`.
  bool Text(const Value& table, std::string_view name, std::string_view key, size_t max_bytes, bool required, Code code, std::string* out) {
    const Value* found = table.Find(name);
    if (found == nullptr) {
      if (required) p_.Add(code, std::string(key), std::string(key) + " is missing");
      return false;
    }
    if (!found->IsString()) {
      p_.Add(code, std::string(key), std::string(key) + " must be text, not " + TypeName(*found));
      return false;
    }
    const std::string& text = found->string_value();
    if (text.size() > max_bytes) {
      p_.Add(code, std::string(key), std::string(key) + " is longer than " + std::to_string(max_bytes) + " bytes");
      return false;
    }
    if (const std::string why = PlainTextProblem(text); !why.empty()) {
      p_.Add(code, std::string(key), std::string(key) + " " + why);
      return false;
    }
    *out = text;
    return true;
  }

  // A list of texts. A bad item is a problem and is left out; a list that is not one, or is too long, is a problem and gives nothing.
  bool Strings(const Value& table, std::string_view name, std::string_view key, size_t max_items, Code code, std::vector<std::string>* out) {
    const Value* found = table.Find(name);
    if (found == nullptr) return true;
    if (!found->IsArray()) {
      p_.Add(code, std::string(key), std::string(key) + " must be a list, not " + TypeName(*found));
      return false;
    }
    if (found->size() > max_items) {
      p_.Add(code, std::string(key), std::string(key) + " has " + std::to_string(found->size()) + " items; the limit is " + std::to_string(max_items));
      return false;
    }
    for (size_t i = 0; i < found->size(); ++i) {
      const Value& item = found->item(i);
      if (!item.IsString()) {
        p_.Add(code, Index(key, i), Index(key, i) + " must be text, not " + TypeName(item));
      } else if (item.string_value().empty() || item.string_value().size() > kMaxCodeListItemBytes) {
        p_.Add(code, Index(key, i), Index(key, i) + " must be 1 to " + std::to_string(kMaxCodeListItemBytes) + " bytes");
      } else if (std::find(out->begin(), out->end(), item.string_value()) == out->end()) {
        out->push_back(item.string_value());
      }
    }
    return true;
  }

  // A boolean member; true when it is there and a boolean.
  bool Flag(const Value& table, std::string_view name, std::string_view key, Code code, bool* out) {
    const Value* found = table.Find(name);
    if (found == nullptr) return false;
    if (!found->IsBool()) {
      p_.Add(code, std::string(key), std::string(key) + " must be true or false, not " + TypeName(*found));
      return false;
    }
    *out = found->bool_value();
    return true;
  }

  // A file of the mod that the manifest names. `suffixes` (when not empty) lists the endings it may have.
  void FileRef(std::string_view key, std::string_view written, std::initializer_list<std::string_view> suffixes, std::string* out = nullptr) {
    std::string_view path = written;
    if (path.starts_with('/')) path.remove_prefix(1);
    if (path.empty()) {
      p_.Add(Code::kEntry, std::string(key), std::string(key) + " is empty");
      return;
    }
    if (const std::string why = CheckCodePath(path); !why.empty()) {
      p_.Add(Code::kEntry, std::string(key), std::string(key) + " " + Quoted(written) + " " + why);
      return;
    }
    if (suffixes.size() > 0 && std::none_of(suffixes.begin(), suffixes.end(), [&](std::string_view suffix) { return path.ends_with(suffix); })) {
      std::string list;
      for (const std::string_view suffix : suffixes) list += (list.empty() ? "" : " or ") + std::string(suffix);
      p_.Add(Code::kEntry, std::string(key), std::string(key) + " " + Quoted(written) + " must be a " + list + " file");
      return;
    }
    m_.file_refs.push_back({std::string(key), std::string(path)});
    if (out != nullptr) *out = std::string(path);
  }

  // Why a file cannot be opened by its address, which is made of its name as it is: a # or a ? ends the path there, and %41 is read as A.
  static std::string AddressProblem(std::string_view path) {
    const auto hex = [&](size_t i) { return i < path.size() && ((path[i] >= '0' && path[i] <= '9') || (path[i] >= 'a' && path[i] <= 'f') || (path[i] >= 'A' && path[i] <= 'F')); };
    for (size_t i = 0; i < path.size(); ++i) {
      if (path[i] == '#' || path[i] == '?') return std::string("has a ") + path[i] + " in it, so its address would name another file";
      if (path[i] == '%' && hex(i + 1) && hex(i + 2)) return "has a % and two digits in it, so its address would name another file";
    }
    return std::string();
  }
  // FileMember for a file that is opened by its address: a page, a popup or the service worker.
  void AddressMember(const Value& table, std::string_view name, std::string_view key, std::initializer_list<std::string_view> suffixes, bool required, std::string* out) {
    const Value* found = table.Find(name);
    if (const std::string why = found != nullptr && found->IsString() ? AddressProblem(found->string_value()) : std::string(); !why.empty()) {
      p_.Add(Code::kEntry, std::string(key), std::string(key) + " " + Quoted(found->string_value()) + " " + why);
      return;
    }
    FileMember(table, name, key, suffixes, required, out);
  }

  // A member that names a file. Returns whether it was there as text.
  bool FileMember(const Value& table, std::string_view name, std::string_view key, std::initializer_list<std::string_view> suffixes, bool required, std::string* out) {
    const Value* found = table.Find(name);
    if (found == nullptr) {
      if (required) p_.Add(Code::kEntry, std::string(key), std::string(key) + " is missing");
      return false;
    }
    if (!found->IsString()) {
      p_.Add(Code::kEntry, std::string(key), std::string(key) + " must be text, not " + TypeName(*found));
      return false;
    }
    FileRef(key, found->string_value(), suffixes, out);
    return true;
  }

  void ReadIdentity();
  void ReadCrescent(const Value& crescent);
  void ReadChromium();
  void ReadIcons(const Value& icons, std::string_view key);
  void ReadContentScripts();
  void ReadPermissionLists();
  void RefusePorts(const std::vector<std::string>& patterns, std::string_view key, Code code);
  void ReadCsp();
  void ReadKindsAndEntries(const Value& crescent);
  void ReadPanel(const Value& entries);
  void ReadWidgets(const Value& entries);
  void ReadStartPage(const Value& entries);
  void ReadPages(const Value& entries);
  void ReadCrescentPermissions(const Value& crescent);
  void CheckHistory();

  const Value& root_;
  std::string_view folder_;
  ModManifest& m_;
  Problems& p_;
  bool wants_panel_click_ = false;  // a widget says on_click "panel"
};

void Reader::ReadIdentity() {
  const Value* version = root_.Find("manifest_version");
  if (version == nullptr) {
    p_.Add(Code::kManifest, "manifest_version", "manifest_version is missing; a mod is an extension of manifest version 3");
  } else if (!version->IsInteger() || version->integer_value() != 3) {
    p_.Add(Code::kManifest, "manifest_version", "manifest_version must be 3");
  }
  Text(root_, "name", "name", kMaxModNameBytes, true, Code::kManifest, &m_.name);
  std::string version_text;
  if (Text(root_, "version", "version", 64, true, Code::kManifest, &version_text)) {
    if (IsChromiumVersion(version_text)) {
      m_.version = version_text;
    } else {
      p_.Add(Code::kManifest, "version", "version " + Quoted(version_text) + " is not one to four numbers separated by dots, such as 0.1.0");
    }
  }
  Text(root_, "description", "description", kMaxModDescriptionBytes, false, Code::kManifest, &m_.description);
}

bool Reader::Read() {
  // The crescent key first: a later version decides before anything else is read.
  const Value* crescent = root_.Find("crescent");
  if (crescent == nullptr) {
    p_.Add(Code::kManifest, "crescent", "manifest.json has no \"crescent\" key, so it is not a mod");
    return true;
  }
  if (!crescent->IsTable()) {
    p_.Add(Code::kManifest, "crescent", std::string("crescent must be an object, not ") + TypeName(*crescent));
    return true;
  }
  const Value* v = crescent->Find("v");
  if (v == nullptr) {
    p_.Add(Code::kId, "crescent.v", "crescent.v is missing; it is the version of this key, " + std::to_string(kModFormatVersion));
    return true;
  }
  if (!v->IsInteger() || v->integer_value() < 1) {
    p_.Add(Code::kId, "crescent.v", "crescent.v must be a whole number, 1 or more");
    return true;
  }
  if (v->integer_value() > kModFormatVersion) {
    p_.Add(Code::kId, "crescent.v",
           "needs a newer Crescent: crescent.v is " + std::to_string(v->integer_value()) + " and this Crescent reads " + std::to_string(kModFormatVersion));
    return false;
  }
  m_.v = kModFormatVersion;
  ReadIdentity();
  ReadChromium();
  ReadPermissionLists();
  ReadContentScripts();
  ReadCsp();
  ReadCrescent(*crescent);
  CheckHistory();
  // Keys that may not be there: those with a reason, and every other that is not a key a mod may use.
  for (size_t i = 0; i < root_.size(); ++i) {
    const std::string& name = root_.key(i);
    if (std::find(kAllowedKeys.begin(), kAllowedKeys.end(), std::string_view(name)) != kAllowedKeys.end()) continue;
    if (std::any_of(kRefusedKeys.begin(), kRefusedKeys.end(), [&](const RefusedKey& refused) { return refused.name == name; })) continue;
    p_.Add(Code::kRefusedKey, name, PrintableCodeText(name) + " is not a key a mod may use: only the keys of a mod's manifest are read, and what another does is not in the permissions the person approves");
  }
  for (const RefusedKey& refused : kRefusedKeys) {
    if (root_.Find(refused.name) != nullptr) {
      p_.Add(Code::kRefusedKey, std::string(refused.name), std::string(refused.name) + " is not allowed in a mod: " + std::string(refused.why));
    }
  }
  return true;
}

void Reader::ReadChromium() {
  // The members that only hold text a person may see are checked as text and kept nowhere.
  for (const std::string_view name : {"version_name", "short_name", "homepage_url", "minimum_chrome_version"}) {
    std::string ignored;
    Text(root_, name, name, 200, false, Code::kManifest, &ignored);
  }
  if (const Value* icons = root_.Find("icons")) ReadIcons(*icons, "icons");
  if (const Value* incognito = root_.Find("incognito"); incognito != nullptr && !(incognito->IsString() && incognito->string_value() == "not_allowed")) {
    p_.Add(Code::kRefusedKey, "incognito", "incognito must be \"not_allowed\": a mod does not run in private windows");
  }
  if (const Value* side_panel = Object(root_, "side_panel", "side_panel", Code::kManifest)) {
    constexpr std::array<std::string_view, 1> known = {"default_path"};
    OnlyKeys(*side_panel, "side_panel", known, Code::kManifest);
    AddressMember(*side_panel, "default_path", "side_panel.default_path", {}, false, &m_.side_panel_path);
  }
  if (const Value* background = Object(root_, "background", "background", Code::kManifest)) {
    constexpr std::array<std::string_view, 2> known = {"service_worker", "type"};
    OnlyKeys(*background, "background", known, Code::kManifest);
    AddressMember(*background, "service_worker", "background.service_worker", {}, false, nullptr);
    if (const Value* type = background->Find("type"); type != nullptr && !(type->IsString() && (type->string_value() == "classic" || type->string_value() == "module"))) {
      p_.Add(Code::kManifest, "background.type", "background.type must be \"classic\" or \"module\"");
    }
  }
  if (const Value* action = Object(root_, "action", "action", Code::kManifest)) {
    constexpr std::array<std::string_view, 3> known = {"default_popup", "default_title", "default_icon"};
    OnlyKeys(*action, "action", known, Code::kManifest);
    AddressMember(*action, "default_popup", "action.default_popup", {}, false, nullptr);
    std::string ignored;
    Text(*action, "default_title", "action.default_title", kMaxModTitleBytes, false, Code::kManifest, &ignored);
    if (const Value* icon = action->Find("default_icon")) ReadIcons(*icon, "action.default_icon");
  }
  if (const Value* options = Object(root_, "options_ui", "options_ui", Code::kManifest)) {
    constexpr std::array<std::string_view, 2> known = {"page", "open_in_tab"};
    OnlyKeys(*options, "options_ui", known, Code::kManifest);
    AddressMember(*options, "page", "options_ui.page", {}, false, nullptr);
    bool ignored = false;
    Flag(*options, "open_in_tab", "options_ui.open_in_tab", Code::kManifest, &ignored);
  }
  AddressMember(root_, "options_page", "options_page", {}, false, nullptr);
}

// An icon, or an object of icons by size: files of the mod that are pictures Chromium takes.
void Reader::ReadIcons(const Value& icons, std::string_view key) {
  const std::initializer_list<std::string_view> kPictures = {".png", ".jpg", ".jpeg", ".gif", ".bmp", ".webp"};
  if (icons.IsString()) {
    FileRef(key, icons.string_value(), kPictures);
  } else if (icons.IsTable()) {
    for (size_t i = 0; i < icons.size(); ++i) {
      const std::string member = Dotted(key, icons.key(i));
      if (!icons.item(i).IsString()) {
        p_.Add(Code::kManifest, member, Dotted(key, PrintableCodeText(icons.key(i))) + " must be text, not " + TypeName(icons.item(i)));
      } else {
        FileRef(member, icons.item(i).string_value(), kPictures);
      }
    }
  } else {
    p_.Add(Code::kManifest, std::string(key), std::string(key) + " must be a file or an object of files, not " + TypeName(icons));
  }
}

void Reader::ReadPermissionLists() {
  // "permissions" and the others are Chromium's: a list of names, and host patterns in the host lists.
  const std::array<std::pair<std::string_view, std::vector<std::string>*>, 2> names = {
      {{"permissions", &m_.permissions}, {"optional_permissions", &m_.optional_permissions}}};
  for (const auto& [name, list] : names) {
    std::vector<std::string> read;
    if (!Strings(root_, name, name, kMaxCodeListItems, Code::kPermission, &read)) continue;
    for (size_t i = 0; i < read.size(); ++i) {
      const std::string key = Index(name, i);
      if (std::find(kRefusedPermissions.begin(), kRefusedPermissions.end(), read[i]) != kRefusedPermissions.end()) {
        p_.Add(Code::kRefusedKey, key, key + " is " + Quoted(read[i]) + ", which a mod may not have");
      } else if (LooksLikeHostPattern(read[i])) {
        p_.Add(Code::kPermission, key, key + " is " + Quoted(read[i]) + ", a host pattern; write it in " + (name == "permissions" ? "host_permissions" : "optional_host_permissions"));
      } else if (!IsPermissionName(read[i])) {
        p_.Add(Code::kPermission, key, key + " is " + Quoted(read[i]) + ", which is not the name of a permission");
      } else if (const ChromiumPermission* known = FindChromiumPermission(read[i]); known == nullptr) {
        // One message for every name that is not in the table. "windows" is Chromium's name for "tabs", which it would be given as: say that too.
        p_.Add(Code::kPermission, key,
               key + " is " + Quoted(read[i]) + ", which is not available to mods yet" + (read[i] == "windows" ? " (Chromium treats \"windows\" as \"tabs\")" : std::string()) +
                   "; a mod may ask for " + AllowedPermissionNames());
      } else if (name == std::string_view("optional_permissions") && !known->may_be_optional && read[i] != "crescent") {
        p_.Add(Code::kPermission, key, key + " is " + Quoted(read[i]) + ", which may not be in optional_permissions; put it in permissions");
      }
      list->push_back(read[i]);
    }
  }
  Strings(root_, "host_permissions", "host_permissions", kMaxCodeListItems, Code::kPermission, &m_.host_permissions);
  Strings(root_, "optional_host_permissions", "optional_host_permissions", kMaxCodeListItems, Code::kPermission, &m_.optional_host_permissions);
  RefusePorts(m_.host_permissions, "host_permissions", Code::kPermission);
  RefusePorts(m_.optional_host_permissions, "optional_host_permissions", Code::kPermission);
  if (std::find(m_.permissions.begin(), m_.permissions.end(), "crescent") == m_.permissions.end()) {
    p_.Add(Code::kPermission, "permissions", "permissions must hold \"crescent\", which gives a mod the chrome.crescent API");
  }
  if (std::find(m_.optional_permissions.begin(), m_.optional_permissions.end(), "crescent") != m_.optional_permissions.end()) {
    p_.Add(Code::kPermission, "optional_permissions", "optional_permissions may not hold \"crescent\": it has to be in permissions");
  }
}

// A port is not part of what a mod may name: a grant for one port, for every port and for none are three grants that Chromium reads as one family, and what a person
// approves for one must not turn into another. A site is named without a port.
void Reader::RefusePorts(const std::vector<std::string>& patterns, std::string_view key, Code code) {
  for (size_t i = 0; i < patterns.size(); ++i) {
    if (PatternNamesPort(patterns[i])) {
      const std::string at = Index(key, i);
      p_.Add(code, at, at + " is " + Quoted(patterns[i]) + ", which names a port; a mod names a site without one");
    }
  }
}

void Reader::ReadContentScripts() {
  const Value* found = root_.Find("content_scripts");
  if (found == nullptr) return;
  if (!found->IsArray()) {
    p_.Add(Code::kManifest, "content_scripts", std::string("content_scripts must be a list, not ") + TypeName(*found));
    return;
  }
  if (found->size() > kMaxContentScripts) {
    p_.Add(Code::kManifest, "content_scripts", "content_scripts has " + std::to_string(found->size()) + " declarations; the limit is " + std::to_string(kMaxContentScripts));
    return;
  }
  constexpr std::array<std::string_view, 11> known = {"matches", "exclude_matches", "include_globs",         "exclude_globs", "js",   "css",
                                                      "run_at",  "all_frames",      "match_about_blank", "match_origin_as_fallback", "world"};
  for (size_t i = 0; i < found->size(); ++i) {
    const std::string key = Index("content_scripts", i);
    const Value& entry = found->item(i);
    if (!entry.IsTable()) {
      p_.Add(Code::kManifest, key, key + " must be an object, not " + TypeName(entry));
      continue;
    }
    for (size_t k = 0; k < entry.size(); ++k) {
      if (std::find(known.begin(), known.end(), std::string_view(entry.key(k))) == known.end()) {
        p_.Warn(Code::kManifest, Dotted(key, entry.key(k)), Dotted(key, PrintableCodeText(entry.key(k))) + " is not a key of a content script, and Chromium ignores it");
      }
    }
    ContentScript script;
    if (const Value* matches = entry.Find("matches"); matches == nullptr) {
      p_.Add(Code::kManifest, Dotted(key, "matches"), Dotted(key, "matches") + " is missing");
    } else if (matches->IsArray() && matches->size() == 0) {
      p_.Add(Code::kManifest, Dotted(key, "matches"), Dotted(key, "matches") + " is empty, so the script would run nowhere");
    }
    Strings(entry, "matches", Dotted(key, "matches"), kMaxCodeListItems, Code::kManifest, &script.matches);
    Strings(entry, "exclude_matches", Dotted(key, "exclude_matches"), kMaxCodeListItems, Code::kManifest, &script.exclude_matches);
    RefusePorts(script.matches, Dotted(key, "matches"), Code::kManifest);
    RefusePorts(script.exclude_matches, Dotted(key, "exclude_matches"), Code::kManifest);
    Strings(entry, "include_globs", Dotted(key, "include_globs"), kMaxCodeListItems, Code::kManifest, &script.include_globs);
    Strings(entry, "exclude_globs", Dotted(key, "exclude_globs"), kMaxCodeListItems, Code::kManifest, &script.exclude_globs);
    Flag(entry, "all_frames", Dotted(key, "all_frames"), Code::kManifest, &script.all_frames);
    // Chromium runs a script in frames that have no address of their own (about:blank, data: and srcdoc frames, sandboxed frames) as the page that made them, and
    // match_origin_as_fallback reaches the ones whose origin is opaque: what a person approves cannot say which pages those are, so a mod may not ask for either.
    for (const std::string_view refused : {"match_about_blank", "match_origin_as_fallback"}) {
      if (entry.Find(refused) != nullptr) {
        p_.Add(Code::kRefusedKey, Dotted(key, refused), Dotted(key, refused) + " is not allowed in a mod: its scripts run only in frames that have the address of a page that matches");
      }
    }
    if (const Value* world = entry.Find("world")) {
      if (world->IsString() && world->string_value() == "ISOLATED") {
        script.world = "isolated";
      } else if (world->IsString() && world->string_value() == "MAIN") {
        script.world = "main";
      } else {
        p_.Add(Code::kManifest, Dotted(key, "world"), Dotted(key, "world") + " must be \"ISOLATED\" or \"MAIN\"");
      }
    }
    if (const Value* run_at = entry.Find("run_at")) {
      if (run_at->IsString() && run_at->string_value() == "document_start") {
        script.run_at = "start";
      } else if (run_at->IsString() && run_at->string_value() == "document_end") {
        script.run_at = "end";
      } else if (run_at->IsString() && run_at->string_value() == "document_idle") {
        script.run_at = "idle";
      } else {
        p_.Add(Code::kManifest, Dotted(key, "run_at"), Dotted(key, "run_at") + " must be \"document_start\", \"document_end\" or \"document_idle\"");
      }
    }
    for (const std::string_view name : {"js", "css"}) {
      std::vector<std::string> files;
      if (!Strings(entry, name, Dotted(key, name), kMaxCodeListItems, Code::kEntry, &files)) continue;
      for (size_t f = 0; f < files.size(); ++f) FileRef(Index(Dotted(key, name), f), files[f], {});
    }
    m_.content_scripts.push_back(std::move(script));
  }
}

void Reader::ReadCsp() {
  const Value* found = root_.Find("content_security_policy");
  if (found == nullptr) return;
  if (!found->IsTable()) {
    p_.Add(Code::kManifest, "content_security_policy", std::string("content_security_policy must be an object with extension_pages, not ") + TypeName(*found));
    return;
  }
  for (size_t i = 0; i < found->size(); ++i) {
    const std::string& name = found->key(i);
    const std::string key = Dotted("content_security_policy", PrintableCodeText(name));
    const Value& value = found->item(i);
    if (name == "sandbox") {
      p_.Add(Code::kRefusedKey, "content_security_policy.sandbox", "content_security_policy.sandbox is not allowed in a mod: a sandboxed page may run eval");
    } else if (name != "extension_pages") {
      p_.Add(Code::kManifest, key, key + " is not a content security policy a mod may have: the only one is extension_pages");
    } else if (!value.IsString()) {
      p_.Add(Code::kManifest, key, key + " must be text, not " + TypeName(value));
    } else if (const std::string why = CheckModCsp(value.string_value()); !why.empty()) {
      p_.Add(Code::kRefusedKey, key, key + " " + why);
    }
  }
}

void Reader::ReadCrescent(const Value& crescent) {
  constexpr std::array<std::string_view, 7> known = {"v", "id", "kinds", "entries", "permissions", "optional_permissions", "history_hosts"};
  OnlyKeys(crescent, "crescent", known, Code::kManifest);
  // The id.
  std::string id;
  if (const Value* found = crescent.Find("id"); found == nullptr) {
    p_.Add(Code::kId, "crescent.id", "crescent.id is missing");
  } else if (!found->IsString()) {
    p_.Add(Code::kId, "crescent.id", std::string("crescent.id must be text, not ") + TypeName(*found));
  } else {
    id = found->string_value();
    if (const std::string why = CheckCodeItemId(CodeKind::kMod, id); !why.empty()) {
      p_.Add(Code::kId, "crescent.id", "crescent.id: " + why);
    } else if (IsReservedModId(id)) {
      p_.Add(Code::kId, "crescent.id", "crescent.id " + Quoted(id) + " starts with \"crescent.\", which is for the mods that ship with Crescent");
    } else if (id != folder_) {
      p_.Add(Code::kId, "crescent.id", "crescent.id " + Quoted(id) + " must be the name of the mod's folder, " + Quoted(folder_));
    } else {
      m_.id = id;
    }
  }
  ReadKindsAndEntries(crescent);
  ReadCrescentPermissions(crescent);
}

void Reader::ReadKindsAndEntries(const Value& crescent) {
  // The kinds named.
  std::set<ModKind> named;
  if (const Value* kinds = crescent.Find("kinds")) {
    if (!kinds->IsArray()) {
      p_.Add(Code::kEntry, "crescent.kinds", std::string("crescent.kinds must be a list, not ") + TypeName(*kinds));
    } else {
      for (size_t i = 0; i < kinds->size(); ++i) {
        const std::string key = Index("crescent.kinds", i);
        const Value& item = kinds->item(i);
        const std::optional<ModKind> kind = item.IsString() ? ModKindFromName(item.string_value()) : std::nullopt;
        if (!kind) {
          p_.Add(Code::kEntry, key, key + " must be one of panel, sidebar_widget, start_page and page");
        } else if (!named.insert(*kind).second) {
          p_.Add(Code::kEntry, key, key + " names " + std::string(ModKindName(*kind)) + " a second time");
        }
      }
    }
  }
  // The entries.
  bool has_entries = false;
  const Value* entries = Object(crescent, "entries", "crescent.entries", Code::kEntry, &has_entries);
  std::set<ModKind> written;
  if (entries != nullptr) {
    for (size_t i = 0; i < entries->size(); ++i) {
      const std::optional<ModKind> kind = ModKindFromName(entries->key(i));
      if (kind) {
        written.insert(*kind);
      } else {
        p_.Add(Code::kEntry, Dotted("crescent.entries", entries->key(i)),
               Dotted("crescent.entries", PrintableCodeText(entries->key(i))) + " is not a kind; the kinds are panel, sidebar_widget, start_page and page");
      }
    }
    for (const ModKind kind : kKinds) {
      if (!written.contains(kind)) continue;
      if (kind == ModKind::kPanel) ReadPanel(*entries);
      if (kind == ModKind::kSidebarWidget) ReadWidgets(*entries);
      if (kind == ModKind::kStartPage) ReadStartPage(*entries);
      if (kind == ModKind::kPage) ReadPages(*entries);
    }
  }
  // Each kind has its entry, and each entry its kind.
  for (const ModKind kind : kKinds) {
    const std::string name(ModKindName(kind));
    if (named.contains(kind) && !written.contains(kind)) {
      p_.Add(Code::kEntry, Dotted("crescent.entries", name), "crescent.kinds names " + name + ", so crescent.entries." + name + " has to be there");
    }
    if (written.contains(kind) && !named.contains(kind)) {
      p_.Add(Code::kEntry, "crescent.kinds", "crescent.entries." + name + " is written, so crescent.kinds has to name " + name);
    }
  }
  for (const ModKind kind : kKinds) {
    if (named.contains(kind)) m_.kinds.push_back(kind);
  }
  // A panel is Chromium's side panel.
  if (named.contains(ModKind::kPanel)) {
    if (m_.side_panel_path.empty()) {
      p_.Add(Code::kEntry, "side_panel.default_path", "crescent.kinds names panel, so side_panel.default_path has to name the panel's page");
    }
    if (std::find(m_.permissions.begin(), m_.permissions.end(), "sidePanel") == m_.permissions.end()) {
      p_.Add(Code::kEntry, "permissions", "crescent.kinds names panel, so permissions has to hold \"sidePanel\"");
    }
  }
  if (wants_panel_click_ && !named.contains(ModKind::kPanel)) {
    p_.Add(Code::kEntry, "crescent.entries.sidebar_widget", "a widget's on_click is \"panel\", but crescent.kinds does not name panel");
  }
}

void Reader::ReadPanel(const Value& entries) {
  constexpr std::array<std::string_view, 2> known = {"title", "icon"};
  const Value* panel = Object(entries, "panel", "crescent.entries.panel", Code::kEntry);
  if (panel == nullptr) return;
  OnlyKeys(*panel, "crescent.entries.panel", known, Code::kEntry);
  ModPanelEntry entry;
  Text(*panel, "title", "crescent.entries.panel.title", kMaxModTitleBytes, true, Code::kEntry, &entry.title);
  FileMember(*panel, "icon", "crescent.entries.panel.icon", {".svg", ".png"}, false, &entry.icon);
  m_.panel = std::move(entry);
}

void Reader::ReadWidgets(const Value& entries) {
  constexpr std::array<std::string_view, 3> known = {"id", "title", "on_click"};
  const Value* list = entries.Find("sidebar_widget");
  if (list == nullptr || !list->IsArray()) {
    p_.Add(Code::kEntry, "crescent.entries.sidebar_widget", "crescent.entries.sidebar_widget must be a list of widgets");
    return;
  }
  if (list->size() == 0 || list->size() > kMaxModWidgets) {
    p_.Add(Code::kEntry, "crescent.entries.sidebar_widget", "crescent.entries.sidebar_widget must have 1 to " + std::to_string(kMaxModWidgets) + " widgets");
    return;
  }
  std::set<std::string> seen;
  for (size_t i = 0; i < list->size(); ++i) {
    const std::string key = Index("crescent.entries.sidebar_widget", i);
    const Value& item = list->item(i);
    if (!item.IsTable()) {
      p_.Add(Code::kEntry, key, key + " must be an object, not " + TypeName(item));
      continue;
    }
    OnlyKeys(item, key, known, Code::kEntry);
    ModWidgetEntry widget;
    std::string id;
    if (Text(item, "id", Dotted(key, "id"), 32, true, Code::kEntry, &id)) {
      if (!IsEntryName(id)) {
        p_.Add(Code::kEntry, Dotted(key, "id"), Dotted(key, "id") + " " + Quoted(id) + " must be 1 to 32 of a-z, 0-9 and -, starting with a letter or digit");
      } else if (!seen.insert(id).second) {
        p_.Add(Code::kEntry, Dotted(key, "id"), Dotted(key, "id") + " " + Quoted(id) + " is used by another widget");
      } else {
        widget.id = id;
      }
    }
    // The title is drawn beside what the mod sends, so it holds what that may hold.
    if (Text(item, "title", Dotted(key, "title"), kMaxModTitleBytes, true, Code::kEntry, &widget.title) && HasUnsafeWidgetCharacter(widget.title)) {
      p_.Add(Code::kEntry, Dotted(key, "title"), Dotted(key, "title") + " has a text-direction or invisible character");
    }
    if (const Value* click = item.Find("on_click")) {
      const std::string click_key = Dotted(key, "on_click");
      if (click->IsString() && click->string_value() == "event") {
        widget.click = ModWidgetClick::kEvent;
      } else if (click->IsString() && click->string_value() == "panel") {
        widget.click = ModWidgetClick::kPanel;
        wants_panel_click_ = true;
      } else if (click->IsTable()) {
        const Value* open = click->Find("open");
        if (click->size() != 1 || open == nullptr || !open->IsString()) {
          p_.Add(Code::kEntry, click_key, click_key + " as an object must be {\"open\": an address}");
        } else if (!IsPlainWebAddress(open->string_value(), kMaxModOpenAddressBytes) || !IsHttpsAddress(open->string_value())) {
          p_.Add(Code::kEntry, Dotted(click_key, "open"), Dotted(click_key, "open") + " must be an https address of at most " + std::to_string(kMaxModOpenAddressBytes) + " bytes");
        } else {
          widget.click = ModWidgetClick::kOpen;
          widget.open = open->string_value();
        }
      } else {
        p_.Add(Code::kEntry, click_key, click_key + " must be \"event\", \"panel\" or {\"open\": an address}");
      }
    }
    m_.widgets.push_back(std::move(widget));
  }
}

void Reader::ReadStartPage(const Value& entries) {
  constexpr std::array<std::string_view, 2> known = {"path", "title"};
  const Value* page = Object(entries, "start_page", "crescent.entries.start_page", Code::kEntry);
  if (page == nullptr) return;
  OnlyKeys(*page, "crescent.entries.start_page", known, Code::kEntry);
  ModStartPageEntry entry;
  AddressMember(*page, "path", "crescent.entries.start_page.path", {".html"}, true, &entry.path);
  if (page->Find("title") != nullptr) Text(*page, "title", "crescent.entries.start_page.title", kMaxModTitleBytes, false, Code::kEntry, &entry.title);
  m_.start_page = std::move(entry);
}

void Reader::ReadPages(const Value& entries) {
  constexpr std::array<std::string_view, 3> known = {"id", "path", "title"};
  const Value* list = entries.Find("page");
  if (list == nullptr || !list->IsArray()) {
    p_.Add(Code::kEntry, "crescent.entries.page", "crescent.entries.page must be a list of pages");
    return;
  }
  if (list->size() == 0 || list->size() > kMaxModPages) {
    p_.Add(Code::kEntry, "crescent.entries.page", "crescent.entries.page must have 1 to " + std::to_string(kMaxModPages) + " pages");
    return;
  }
  std::set<std::string> seen;
  for (size_t i = 0; i < list->size(); ++i) {
    const std::string key = Index("crescent.entries.page", i);
    const Value& item = list->item(i);
    if (!item.IsTable()) {
      p_.Add(Code::kEntry, key, key + " must be an object, not " + TypeName(item));
      continue;
    }
    OnlyKeys(item, key, known, Code::kEntry);
    ModPageEntry page;
    std::string id;
    if (Text(item, "id", Dotted(key, "id"), 32, true, Code::kEntry, &id)) {
      if (!IsEntryName(id)) {
        p_.Add(Code::kEntry, Dotted(key, "id"), Dotted(key, "id") + " " + Quoted(id) + " must be 1 to 32 of a-z, 0-9 and -, starting with a letter or digit");
      } else if (!seen.insert(id).second) {
        p_.Add(Code::kEntry, Dotted(key, "id"), Dotted(key, "id") + " " + Quoted(id) + " is used by another page");
      } else {
        page.id = id;
      }
    }
    AddressMember(item, "path", Dotted(key, "path"), {".html"}, true, &page.path);
    Text(item, "title", Dotted(key, "title"), kMaxModTitleBytes, true, Code::kEntry, &page.title);
    m_.pages.push_back(std::move(page));
  }
}

void Reader::ReadCrescentPermissions(const Value& crescent) {
  constexpr std::array<std::string_view, 2> lists = {"permissions", "optional_permissions"};
  for (const std::string_view name : lists) {
    const bool optional = name == "optional_permissions";
    std::vector<std::string>& into = optional ? m_.crescent_optional_permissions : m_.crescent_permissions;
    const std::string list_key = Dotted("crescent", name);
    std::vector<std::string> read;
    if (!Strings(crescent, name, list_key, kMaxCodeListItems, Code::kPermission, &read)) continue;
    for (size_t i = 0; i < read.size(); ++i) {
      const std::string key = Index(list_key, i);
      const CrescentPermission* permission = FindCrescentPermission(read[i]);
      if (permission == nullptr) {
        std::string known;
        for (const CrescentPermission& each : kCrescentPermissions) known += (known.empty() ? "" : ", ") + std::string(each.name);
        p_.Add(Code::kPermission, key, key + " is " + Quoted(read[i]) + ", which this Crescent does not know; version 1 has " + known);
      } else if (permission->optional_only && !optional) {
        p_.Add(Code::kPermission, key, key + " " + Quoted(read[i]) + " can only be asked for later: put it in crescent.optional_permissions");
      } else if (!optional && std::find(m_.crescent_optional_permissions.begin(), m_.crescent_optional_permissions.end(), read[i]) != m_.crescent_optional_permissions.end()) {
        p_.Add(Code::kPermission, key, key + " " + Quoted(read[i]) + " is in crescent.permissions and in crescent.optional_permissions");
      }
      into.push_back(read[i]);
    }
  }
  // A permission in both lists: said once, for the optional one (the lists are read in this order).
  for (const std::string& name : m_.crescent_optional_permissions) {
    if (std::find(m_.crescent_permissions.begin(), m_.crescent_permissions.end(), name) != m_.crescent_permissions.end()) {
      p_.Add(Code::kPermission, "crescent.optional_permissions", "crescent.optional_permissions " + Quoted(name) + " is also in crescent.permissions");
    }
  }
  // The sites.
  std::vector<std::string> hosts;
  if (Strings(crescent, "history_hosts", "crescent.history_hosts", kMaxModHistoryHosts, Code::kHistory, &hosts)) {
    for (size_t i = 0; i < hosts.size(); ++i) {
      const std::string key = Index("crescent.history_hosts", i);
      if (const std::string why = CheckModHistoryHost(hosts[i]); !why.empty()) {
        p_.Add(Code::kHistory, key, key + " " + Quoted(hosts[i]) + " " + why);
      } else {
        m_.history_hosts.push_back(hosts[i]);
      }
    }
  }
  // A widget needs the permission that fills it.
  const bool fills = std::find(m_.crescent_permissions.begin(), m_.crescent_permissions.end(), "widgets") != m_.crescent_permissions.end() ||
                     std::find(m_.crescent_optional_permissions.begin(), m_.crescent_optional_permissions.end(), "widgets") != m_.crescent_optional_permissions.end();
  if (!m_.widgets.empty() && !fills) {
    p_.Warn(Code::kPermission, "crescent.permissions", "crescent.entries.sidebar_widget has widgets, but without the \"widgets\" permission nothing can fill them");
  }
}

void Reader::CheckHistory() {
  const bool holds = [&] {
    for (const std::vector<std::string>* list : {&m_.crescent_permissions, &m_.crescent_optional_permissions}) {
      for (const std::string& name : *list) {
        const CrescentPermission* permission = FindCrescentPermission(name);
        if (permission != nullptr && permission->needs_sites) return true;
      }
    }
    return false;
  }();
  if (!holds && m_.history_hosts.empty()) return;
  if (holds && m_.history_hosts.empty()) {
    p_.Warn(Code::kHistory, "crescent.history_hosts", "crescent.history_hosts is empty, so a call about history is refused until it names the sites it may ask about");
  }
  if (!holds) {
    p_.Warn(Code::kHistory, "crescent.history_hosts", "crescent.history_hosts names sites, but no history permission is asked for");
  }
  const std::string reason = holds ? "a mod that asks about history" : "a mod that names history_hosts";
  if (!m_.host_permissions.empty()) p_.Add(Code::kHistory, "host_permissions", "host_permissions: " + reason + " may not have host permissions");
  if (!m_.optional_host_permissions.empty()) {
    p_.Add(Code::kHistory, "optional_host_permissions", "optional_host_permissions: " + reason + " may not have host permissions, optional ones too");
  }
  if (!m_.content_scripts.empty()) p_.Add(Code::kHistory, "content_scripts", "content_scripts: " + reason + " may not have content scripts");
  for (const std::string_view name : {"tabs.open", "pins.write"}) {
    for (const bool optional : {false, true}) {
      const std::vector<std::string>& list = optional ? m_.crescent_optional_permissions : m_.crescent_permissions;
      if (std::find(list.begin(), list.end(), name) != list.end()) {
        const std::string key = optional ? "crescent.optional_permissions" : "crescent.permissions";
        p_.Add(Code::kHistory, key, key + ": " + reason + " may not have " + std::string(name));
      }
    }
  }
  // Permissions of Chromium's that reach pages or the network (activeTab, webRequest, declarativeNetRequest) are not in the table of what a mod may hold, so no check
  // of them is needed here; a later version that allows one has to limit it for a mod that asks about history.
  if (const Value* csp = root_.Find("content_security_policy"); csp != nullptr && csp->IsTable() && csp->Find("extension_pages") != nullptr) {
    p_.Warn(Code::kHistory, "content_security_policy.extension_pages",
            "content_security_policy.extension_pages is replaced by Crescent's own for " + reason + ", so its pages cannot reach the network");
  }
}

std::string HexToBytes(std::string_view hex) {
  const auto digit = [](char c) { return c >= 'a' ? c - 'a' + 10 : c - '0'; };
  std::string out;
  for (size_t i = 0; i + 1 < hex.size(); i += 2) out.push_back(static_cast<char>(digit(hex[i]) * 16 + digit(hex[i + 1])));
  return out;
}

ModProblemCode CodeOfArea(CodeProblemArea area) {
  switch (area) {
    case CodeProblemArea::kId: return ModProblemCode::kId;
    case CodeProblemArea::kFiles: return ModProblemCode::kFiles;
    case CodeProblemArea::kPermissions: return ModProblemCode::kPermission;
    case CodeProblemArea::kMatch:
    case CodeProblemArea::kManifest: return ModProblemCode::kManifest;
  }
  return ModProblemCode::kManifest;
}

}  // namespace

// ---- The table ----

const CrescentPermission* FindCrescentPermission(std::string_view name) {
  for (const CrescentPermission& permission : kCrescentPermissions) {
    if (permission.name == name) return &permission;
  }
  return nullptr;
}

namespace {
bool ListHas(std::string_view list, std::string_view name) {
  for (size_t begin = 0; begin <= list.size();) {
    const size_t comma = list.find(", ", begin);
    const std::string_view item = list.substr(begin, comma == std::string_view::npos ? std::string_view::npos : comma - begin);
    if (item == name) return true;
    if (comma == std::string_view::npos) break;
    begin = comma + 2;
  }
  return false;
}
}  // namespace

std::optional<std::string_view> ModApiPermissionFor(std::string_view method) {
  if (ListHas(kCrescentFreeMethods, method)) return std::string_view();
  for (const CrescentPermission& permission : kCrescentPermissions) {
    if (ListHas(permission.unlocks, method)) return permission.name;
  }
  return std::nullopt;
}

// ---- Names ----

bool IsModId(std::string_view id) { return CheckCodeItemId(CodeKind::kMod, id).empty(); }
bool IsReservedModId(std::string_view id) { return id.starts_with("crescent."); }

ModFolders SelectModFolders(std::vector<std::string> names, bool cut_short) {
  ModFolders out;
  std::sort(names.begin(), names.end());
  size_t not_listed = 0;
  size_t over = 0;
  for (const std::string& name : names) {
    if (name.empty() || name.front() == '.') continue;
    std::string skip;
    if (!IsModId(name)) {
      skip = "its name is not a mod's: <user>.<name>, each 1 to 32 of a-z, 0-9 and -, starting with a letter or a digit";
    } else if (IsReservedModId(name)) {
      skip = "names that start with crescent. are for the mods that ship with Crescent";
    }
    if (!skip.empty()) {
      if (out.skipped.size() < kMaxSkippedModFolders) {
        out.skipped.push_back({ShownText(name), std::move(skip)});
      } else {
        ++not_listed;
      }
    } else if (out.read.size() < kMaxMods) {
      out.read.push_back(name);
    } else {
      ++over;
    }
  }
  if (not_listed > 0) out.skipped.push_back({std::string(), std::to_string(not_listed) + " more folders are skipped for their names"});
  if (over > 0) out.skipped.push_back({std::string(), "only the first " + std::to_string(kMaxMods) + " mods by name are read; " + std::to_string(over) + " are not"});
  if (cut_short) {
    out.skipped.push_back({std::string(), std::string(kModsFolderName) + "/ has more than " + std::to_string(kMaxModFolderEntries) + " entries; not all were looked at"});
  }
  return out;
}

std::string_view ModKindName(ModKind kind) { return kKindNames[static_cast<size_t>(kind)]; }

std::optional<ModKind> ModKindFromName(std::string_view name) {
  for (const ModKind kind : kKinds) {
    if (name == ModKindName(kind)) return kind;
  }
  return std::nullopt;
}

std::string_view ModProblemCodeName(ModProblemCode code) {
  switch (code) {
    case ModProblemCode::kManifest: return "MANIFEST";
    case ModProblemCode::kId: return "ID";
    case ModProblemCode::kEntry: return "ENTRY";
    case ModProblemCode::kPermission: return "PERMISSION";
    case ModProblemCode::kRefusedKey: return "REFUSED_KEY";
    case ModProblemCode::kFiles: return "FILES";
    case ModProblemCode::kHistory: return "HISTORY";
  }
  return "MANIFEST";
}

// ---- Rules shared with the loader ----

std::string CheckModHistoryHost(std::string_view host) {
  if (host.empty()) return "is empty";
  if (host.find('*') != std::string_view::npos) return "has a wildcard; history_hosts names each site, and \"*\" is not allowed";
  if (host.size() > 253) return "is longer than 253 bytes";
  size_t labels = 0;
  std::string_view last;
  for (size_t begin = 0;;) {
    const size_t dot = host.find('.', begin);
    const std::string_view label = host.substr(begin, dot == std::string_view::npos ? std::string_view::npos : dot - begin);
    if (label.empty()) return "has an empty part between dots";
    if (label.size() > 63) return "has a part longer than 63 bytes";
    for (const char c : label) {
      if (c >= 'A' && c <= 'Z') return "must be in small letters";
      if (!IsSmallAlnum(c) && c != '-') return "is not a host name: only a-z, 0-9, - and . are allowed, with no scheme, port or path";
    }
    if (label.front() == '-' || label.back() == '-') return "has a part that starts or ends with -";
    ++labels;
    last = label;
    if (dot == std::string_view::npos) break;
    begin = dot + 1;
  }
  if (labels < 2) return "needs at least two parts, such as youtube.com";
  if (std::all_of(last.begin(), last.end(), IsDigit)) return "is an address of the internet; a host name is needed";
  return std::string();
}

std::string CheckModCsp(std::string_view csp) {
  if (csp.size() > kMaxModCspBytes) return "is longer than " + std::to_string(kMaxModCspBytes) + " bytes";
  constexpr std::string_view kSpace = " \t\n\r\f";
  for (size_t begin = 0; begin <= csp.size();) {
    const size_t semicolon = csp.find(';', begin);
    const std::string_view directive = csp.substr(begin, semicolon == std::string_view::npos ? std::string_view::npos : semicolon - begin);
    std::vector<std::string_view> tokens;
    for (size_t at = directive.find_first_not_of(kSpace); at != std::string_view::npos;) {
      const size_t end = directive.find_first_of(kSpace, at);
      tokens.push_back(directive.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at));
      at = end == std::string_view::npos ? end : directive.find_first_not_of(kSpace, end);
    }
    if (!tokens.empty()) {
      const std::string name = Lower(tokens[0]);
      if (std::find(kScriptCspDirectives.begin(), kScriptCspDirectives.end(), name) != kScriptCspDirectives.end()) {
        for (size_t i = 1; i < tokens.size(); ++i) {
          const std::string source = Lower(tokens[i]);
          if (std::find(kSafeCspSources.begin(), kSafeCspSources.end(), source) == kSafeCspSources.end()) {
            return "lets " + name + " take " + Quoted(tokens[i]) + " (a mod's pages may run only their own script: 'self', 'none' and 'wasm-unsafe-eval' are the only sources)";
          }
        }
      }
    }
    if (semicolon == std::string_view::npos) break;
    begin = semicolon + 1;
  }
  return std::string();
}

bool ModAsksAboutHistory(const ModManifest& manifest) {
  if (!manifest.history_hosts.empty()) return true;
  for (const std::vector<std::string>* list : {&manifest.crescent_permissions, &manifest.crescent_optional_permissions}) {
    for (const std::string& name : *list) {
      const CrescentPermission* permission = FindCrescentPermission(name);
      if (permission != nullptr && permission->needs_sites) return true;
    }
  }
  return false;
}

ModStageAdditions StageAdditionsFor(const ModManifest& manifest) {
  ModStageAdditions additions;
  additions.key = ModExtensionKey(manifest.id);
  if (ModAsksAboutHistory(manifest)) additions.extension_pages_csp = kModHistoryCsp;
  additions.incognito = "not_allowed";
  return additions;
}

std::optional<std::string> StagedManifestText(std::string_view manifest_text, const ModManifest& manifest) {
  ParseOptions options;
  options.json_strict = true;
  options.max_bytes = kMaxModManifestBytes;
  options.max_depth = 32;
  options.max_values = 20000;
  ParseResult parsed = ParseJsonc(std::string(manifest_text), options);
  if (!parsed.ok || !parsed.value.IsTable()) return std::nullopt;
  Value root = std::move(parsed.value);
  const ModStageAdditions additions = StageAdditionsFor(manifest);
  root.Set("key", Value::MakeString(additions.key));
  root.Set("incognito", Value::MakeString(additions.incognito));
  Value nobody = Value::MakeTable();
  nobody.Set("ids", Value::MakeArray());
  nobody.Set("matches", Value::MakeArray());
  root.Set("externally_connectable", std::move(nobody));
  if (!additions.extension_pages_csp.empty()) {
    Value policy = Value::MakeTable();
    if (const Value* own = root.Find("content_security_policy"); own != nullptr && own->IsTable()) policy = *own;
    policy.Set("extension_pages", Value::MakeString(additions.extension_pages_csp));
    root.Set("content_security_policy", std::move(policy));
  }
  return CanonicalJson(root);
}

std::string ModExtensionKey(std::string_view id) {
  std::string seed = "crescent/mod-key/1";
  seed.push_back('\0');
  seed.append(id);
  return EncodeBase64(HexToBytes(Sha256Hex(seed)));
}


// ---- A new mod ----

namespace {

constexpr std::string_view kThemeScript = R"(// Gives this page Crescent's theme variables (--crescent-*) and keeps them current when the look changes.
(function () {
  'use strict';
  let latest = 0;
  function apply(theme) {
    const root = document.documentElement;
    root.style.colorScheme = theme.scheme;
    for (const [name, value] of Object.entries(theme.variables)) root.style.setProperty(name, value);
  }
  // onChanged says only that the look may have changed: ask for it. The answer of the last ask wins, so two quick changes cannot leave an older look on the page.
  function refresh() {
    const ask = ++latest;
    chrome.crescent.theme.get().then((theme) => {
      if (ask === latest) apply(theme);
    });
  }
  refresh();
  chrome.crescent.theme.onChanged.addListener(refresh);
})();
)";

constexpr std::string_view kPageHtml = R"(<!doctype html>
<html>
  <head>
    <meta charset="utf-8">
    <title>@NAME@</title>
    <style>
      body { margin: 16px; font: 13px system-ui, sans-serif; background: var(--crescent-@BACKGROUND@); color: var(--crescent-@TEXT@); }
    </style>
    <script src="crescent-theme.js"></script>
  </head>
  <body>
    <h1>@NAME@</h1>
    <p>This is a Crescent mod. Edit its files in the mods folder.</p>
  </body>
</html>
)";

constexpr std::string_view kWorker = R"(// The widget's worker. It may sleep; the last text stays on screen.
// Put [widget.main] with slot = "sidebar.top" and source = "mod:<your mod's id>/main" in layout.toml to see it.
const fill = () => chrome.crescent.widgets.set('main', { text: '@NAME@' });
fill();
// Starts the worker when Crescent starts, so that the line is there again.
chrome.runtime.onStartup.addListener(fill);
chrome.crescent.widgets.onClicked.addListener((click) => {
  chrome.crescent.widgets.set(click.id, { text: 'Clicked' });
});
)";

std::string Replaced(std::string_view text, std::string_view from, std::string_view to) {
  std::string out;
  for (size_t begin = 0;;) {
    const size_t at = text.find(from, begin);
    if (at == std::string_view::npos) {
      out.append(text.substr(begin));
      return out;
    }
    out.append(text.substr(begin, at - begin));
    out.append(to);
    begin = at + from.size();
  }
}

std::string ManifestFor(std::string_view id, std::string_view name, ModKind kind) {
  std::string out = "{\n  \"manifest_version\": 3,\n  \"name\": \"" + std::string(name) + "\",\n  \"version\": \"0.1.0\",\n  \"description\": \"A Crescent mod.\",\n";
  switch (kind) {
    case ModKind::kPanel:
      out += "  \"permissions\": [\"crescent\", \"sidePanel\"],\n  \"side_panel\": { \"default_path\": \"panel.html\" },\n";
      break;
    case ModKind::kSidebarWidget:
      out += "  \"permissions\": [\"crescent\"],\n  \"background\": { \"service_worker\": \"worker.js\" },\n";
      break;
    case ModKind::kStartPage:
    case ModKind::kPage: out += "  \"permissions\": [\"crescent\"],\n"; break;
  }
  out += "  \"crescent\": {\n    \"v\": " + std::to_string(kModFormatVersion) + ",\n    \"id\": \"" + std::string(id) + "\",\n    \"kinds\": [\"" + std::string(ModKindName(kind)) +
         "\"],\n    \"entries\": {\n";
  switch (kind) {
    case ModKind::kPanel: out += "      \"panel\": { \"title\": \"" + std::string(name) + "\" }\n"; break;
    case ModKind::kSidebarWidget:
      out += "      \"sidebar_widget\": [{ \"id\": \"main\", \"title\": \"" + std::string(name) + "\", \"on_click\": \"event\" }]\n";
      break;
    case ModKind::kStartPage: out += "      \"start_page\": { \"path\": \"start.html\", \"title\": \"" + std::string(name) + "\" }\n"; break;
    case ModKind::kPage: out += "      \"page\": [{ \"id\": \"main\", \"path\": \"page.html\", \"title\": \"" + std::string(name) + "\" }]\n"; break;
  }
  out += "    },\n    \"permissions\": [" + std::string(kind == ModKind::kSidebarWidget ? "\"widgets\"" : "") + "]\n  }\n}\n";
  return out;
}

}  // namespace

std::string ModNameFromId(std::string_view id) {
  const size_t dot = id.find('.');
  std::string name(dot == std::string_view::npos ? id : id.substr(dot + 1));
  for (char& c : name) {
    if (c == '-') c = ' ';
  }
  if (!name.empty() && name[0] >= 'a' && name[0] <= 'z') name[0] = static_cast<char>(name[0] - 'a' + 'A');
  return name;
}

std::vector<ModSkeletonFile> ModSkeleton(std::string_view id, ModKind kind) {
  if (!IsModId(id) || IsReservedModId(id)) return {};
  const std::string name = ModNameFromId(id);
  std::vector<ModSkeletonFile> files;
  files.push_back({std::string(kModManifestFileName), ManifestFor(id, name, kind)});
  const auto page = [&](const char* path, const char* background, const char* text) {
    files.push_back({path, Replaced(Replaced(Replaced(kPageHtml, "@NAME@", name), "@BACKGROUND@", background), "@TEXT@", text)});
    files.push_back({"crescent-theme.js", std::string(kThemeScript)});
  };
  switch (kind) {
    case ModKind::kPanel: page("panel.html", "panel", "panel-text"); break;
    case ModKind::kSidebarWidget: files.push_back({"worker.js", Replaced(kWorker, "@NAME@", name)}); break;
    case ModKind::kStartPage: page("start.html", "page-top", "page-text"); break;
    case ModKind::kPage: page("page.html", "page-top", "page-text"); break;
  }
  return files;
}

// ---- Reading ----

namespace {

ParseOptions ManifestOptions() {
  ParseOptions options;
  options.json_strict = true;
  options.max_bytes = kMaxModManifestBytes;
  options.max_depth = 32;
  options.max_values = 20000;
  return options;
}

// The text as a value, or a problem in `problems` (and false).
bool ParseManifestText(std::string_view text, Problems* problems, Value* root) {
  if (text.size() > kMaxModManifestBytes) {
    problems->Add(ModProblemCode::kManifest, "manifest.json", "manifest.json is larger than " + std::to_string(kMaxModManifestBytes / 1024) + " KiB");
    return false;
  }
  ParseResult parsed = ParseJsonc(text, ManifestOptions());
  if (!parsed.ok) {
    problems->Add(ModProblemCode::kManifest, "manifest.json",
                  "manifest.json is not JSON this Crescent reads: " + PrintableCodeText(parsed.error.message) + " (line " + std::to_string(parsed.error.line) +
                      ", column " + std::to_string(parsed.error.column) + ")");
    return false;
  }
  *root = std::move(parsed.value);
  return true;
}

// The keys of a mod's manifest, read from a value.
void ReadRoot(const Value& root, std::string_view folder_name, Problems* problems, ModParse* result) {
  ModManifest manifest;
  Reader reader(root, folder_name, &manifest, problems);
  if (!reader.Read()) {
    result->needs_newer = true;
    return;
  }
  result->ok = !problems->errors();
  result->manifest = std::move(manifest);
}

}  // namespace

ModParse ParseModManifest(std::string_view text, std::string_view folder_name) {
  ModParse result;
  Problems problems(&result.problems, &result.more_problems, &result.error_count, &result.warning_count);
  Value root;
  if (!ParseManifestText(text, &problems, &root)) return result;
  ReadRoot(root, folder_name, &problems, &result);
  return result;
}

ModParse ParseStagedModManifest(std::string_view text, std::string_view folder_name) {
  ModParse result;
  Problems problems(&result.problems, &result.more_problems, &result.error_count, &result.warning_count);
  Value root;
  if (!ParseManifestText(text, &problems, &root)) return result;
  if (!root.IsTable()) {
    problems.Add(ModProblemCode::kManifest, "manifest.json", "manifest.json must be an object");
    return result;
  }
  // The two keys staging writes, exactly as staging writes them; then the manifest is read without them.
  const Value* key = root.Find("key");
  if (key == nullptr || !key->IsString() || key->string_value() != ModExtensionKey(folder_name)) {
    problems.Add(ModProblemCode::kManifest, "key", "the copy's key is not the one Crescent gives this mod");
  }
  const Value* connectable = root.Find("externally_connectable");
  const auto is_empty_list = [](const Value* list) { return list != nullptr && list->IsArray() && list->size() == 0; };
  if (connectable == nullptr || !connectable->IsTable() || connectable->size() != 2 || !is_empty_list(connectable->Find("ids")) || !is_empty_list(connectable->Find("matches"))) {
    problems.Add(ModProblemCode::kManifest, "externally_connectable", "the copy's externally_connectable is not the empty one Crescent writes");
  }
  Value rest = root;
  rest.Erase("key");
  rest.Erase("externally_connectable");
  ReadRoot(rest, folder_name, &problems, &result);
  return result;
}

CodePermissions ModCodePermissions(const ModManifest& manifest) {
  CodePermissions permissions;
  permissions.chrome = manifest.permissions;
  permissions.hosts = manifest.host_permissions;
  permissions.optional_chrome = manifest.optional_permissions;
  permissions.optional_hosts = manifest.optional_host_permissions;
  permissions.crescent = manifest.crescent_permissions;
  permissions.optional = manifest.crescent_optional_permissions;
  permissions.history_hosts = manifest.history_hosts;
  permissions.content_scripts = manifest.content_scripts;
  return permissions;
}

CodeItemResult BuildModCodeItem(const ModManifest& manifest, std::vector<CodeFileInput> files) {
  CodeItemInput input;
  input.kind = CodeKind::kMod;
  input.id = manifest.id;
  for (CodeFileInput& file : files) file.exec = false;
  input.files = std::move(files);
  input.permissions = ModCodePermissions(manifest);
  return BuildCodeItem(input);
}

ModReading ReadModFolder(const ModFolderInput& input) {
  ModReading reading;
  Problems problems(&reading.problems, &reading.more_problems, &reading.error_count, &reading.warning_count);
  std::vector<CodeFileInput> files;
  for (const CodeFileInput& file : input.files) {
    if (IsHiddenCodePath(file.path)) {
      ++reading.hidden_files;
    } else {
      files.push_back(file);
    }
  }
  const auto manifest_file = std::find_if(files.begin(), files.end(), [](const CodeFileInput& file) { return file.path == kModManifestFileName; });
  if (manifest_file == files.end()) {
    problems.Add(ModProblemCode::kManifest, "manifest.json", "the folder has no manifest.json");
    return reading;
  }
  // A file with another name may be one that someone outside the mod can change or that holds what the mod must not show; nothing in it is read, not even the name.
  if (manifest_file->hard_linked) {
    problems.Add(ModProblemCode::kManifest, "manifest.json", "manifest.json has more than one name (it is a hard link), so it is not read");
    return reading;
  }
  if (manifest_file->type != CodeFileType::kRegular || !manifest_file->bytes) {
    problems.Add(ModProblemCode::kManifest, "manifest.json",
                 manifest_file->type != CodeFileType::kRegular ? "manifest.json is not an ordinary file" : "manifest.json was not read");
    return reading;
  }
  ModParse parse = ParseModManifest(*manifest_file->bytes, input.folder_name);
  size_t kept_errors = 0, kept_warnings = 0;
  for (ModProblem& problem : parse.problems) {
    ++(problem.warning ? kept_warnings : kept_errors);
    problems.Add(problem.code, std::move(problem.key), std::move(problem.message), problem.warning);
  }
  // What the parse found and could not list still counts: it may be the error.
  problems.CountOnly(parse.error_count - kept_errors, parse.warning_count - kept_warnings, parse.more_problems);
  if (parse.needs_newer) {
    reading.needs_newer = true;
    return reading;
  }
  if (!parse.manifest) return reading;
  // Every file the manifest names is one of the mod's files.
  std::set<std::string> regular;
  for (const CodeFileInput& file : files) {
    if (file.type == CodeFileType::kRegular) regular.insert(file.path);
  }
  for (const ModFileRef& ref : parse.manifest->file_refs) {
    if (!regular.contains(ref.path)) problems.Add(ModProblemCode::kEntry, ref.key, ref.key + " names " + Quoted(ref.path) + ", which is not one of the mod's files");
  }
  CodeItemResult built = BuildModCodeItem(*parse.manifest, std::move(files));
  // A manifest without an id has been told so already; the item's own refusal of the empty id would say it twice.
  const bool id_said = parse.manifest->id.empty() || std::any_of(reading.problems.begin(), reading.problems.end(), [](const ModProblem& problem) { return problem.code == ModProblemCode::kId; });
  for (CodeProblem& problem : built.problems) {
    if (problem.area == CodeProblemArea::kId && id_said) continue;
    problems.Add(CodeOfArea(problem.area), problem.path, std::move(problem.message));
  }
  problems.CountOnly(built.more_problems, 0, built.more_problems);  // the item's problems are all errors
  reading.manifest = std::move(parse.manifest);
  if (!problems.errors() && built.item) {
    reading.hash = CodeItemHash(*built.item);
    reading.item = std::move(built.item);
    reading.ok = true;
  }
  return reading;
}

}  // namespace crescent::config
