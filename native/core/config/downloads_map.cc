// Copyright 2026 Crescent Authors. MIT License.
// downloads.toml: see downloads_map.h.
#include "native/core/config/downloads_map.h"

#include <algorithm>
#include <array>
#include <bit>
#include <set>
#include <span>
#include <utility>

#include "native/core/config/commands_map.h"  // ShownText, TrimTitleText, HasControlCharacter
#include "native/core/config/internal.h"
#include "native/core/config/program_rules.h"
#include "native/core/config/templates.h"

namespace crescent::config {

namespace {

using internal::Decoded;
using internal::DecodeAt;

// ---- Small text helpers ----

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }

std::string Lowered(std::string_view text) {
  std::string out(text);
  for (char& c : out) c = Lower(c);
  return out;
}

std::string Quoted(std::string_view text) { return "\"" + ShownText(text) + "\""; }

// Cuts `text` (valid UTF-8) to at most `max` bytes, never in the middle of a character.
void CutUtf8(std::string* text, size_t max) {
  if (text->size() <= max) return;
  size_t keep = max;
  while (keep > 0 && (static_cast<unsigned char>((*text)[keep]) & 0xC0) == 0x80) --keep;
  text->resize(keep);
}

// ---- Kinds ----

constexpr std::string_view kImage[] = {"jpg", "jpeg", "jpe", "png", "gif", "webp", "avif", "heic", "heif", "bmp", "tif", "tiff", "svg", "ico", "jxl"};
constexpr std::string_view kVideo[] = {"mp4", "m4v", "mov", "mkv", "webm", "avi", "wmv", "flv", "mpg", "mpeg", "3gp", "ogv"};
constexpr std::string_view kAudio[] = {"mp3", "m4a", "aac", "flac", "wav", "ogg", "oga", "opus", "aif", "aiff", "wma"};
constexpr std::string_view kArchive[] = {"zip", "rar", "7z", "tar", "gz", "tgz", "bz2", "tbz", "tbz2", "xz", "txz", "zst", "tzst"};
constexpr std::string_view kDocument[] = {"pdf", "doc", "docx", "xls", "xlsx", "ppt", "pptx", "odt", "ods", "odp", "rtf", "txt", "md", "csv", "tsv", "pages", "numbers", "key", "epub"};
constexpr std::string_view kInstaller[] = {"dmg", "pkg", "mpkg", "exe", "msi", "msix", "msixbundle", "appx", "appxbundle", "deb", "rpm", "appimage", "flatpak", "flatpakref", "snap", "apk", "iso"};

std::span<const std::string_view> KindExtensions(std::string_view kind) {
  if (kind == "image") return kImage;
  if (kind == "video") return kVideo;
  if (kind == "audio") return kAudio;
  if (kind == "archive") return kArchive;
  if (kind == "document") return kDocument;
  if (kind == "installer") return kInstaller;
  return {};
}

// The extensions `open_with` opens, and no other. Allow-lists: a type nobody has thought of yet is not opened. The system's app gets only files that are looked at
// and cannot act: images and plain text.
constexpr std::string_view kOpensByDefault[] = {"png", "jpg", "jpeg", "gif", "webp", "heic", "heif", "bmp", "tif", "tiff", "avif", "txt", "log"};
// An app the rule names opens these too. Never, in either list: archives (macOS unpacks a zip as it opens it), disk images, installers, programs, scripts, shortcut
// and link files, html, svg, epub, Office and RTF.
constexpr std::string_view kOpensInNamedApp[] = {"pdf", "mp3", "m4a", "wav", "flac", "mp4", "m4v", "webm", "ogg"};

// Whether `name` ends in "." and `extension`, with something before the dot (".pdf" alone is a name with no extension).
bool EndsWithExtension(std::string_view name, std::string_view extension) {
  if (name.size() < extension.size() + 2) return false;
  const size_t at = name.size() - extension.size();
  if (name[at - 1] != '.') return false;
  return Lowered(name.substr(at)) == extension;
}

// A type as a rule writes it, already lower case: letters, digits, _ + ~ -, in parts joined by dots.
bool IsTypeWord(std::string_view type) {
  if (type.empty() || type.size() > kMaxDownloadTypeBytes) return false;
  bool part = false;
  for (const char c : type) {
    if (c == '.') {
      if (!part) return false;
      part = false;
      continue;
    }
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '+' || c == '~' || c == '-')) return false;
    part = true;
  }
  return part;
}

// ---- Names ----

// What a file name never holds: controls, and the characters that reorder or hide text (a right-to-left override makes "gpj.exe" read as "exe.jpg"). The zero width
// joiners stay: emoji and some scripts need them.
bool IsHiddenCodePoint(uint32_t c) {
  return c < 0x20 || (c >= 0x7F && c <= 0x9F) || c == 0x061C || c == 0x200B || c == 0x200E || c == 0x200F || (c >= 0x2028 && c <= 0x202E) ||
         (c >= 0x2060 && c <= 0x2064) || (c >= 0x2066 && c <= 0x2069) || c == 0xFEFF || (c >= 0xFFF9 && c <= 0xFFFB);
}

bool IsSeparator(uint32_t c) { return c == '/' || c == '\\'; }
bool IsReservedCharacter(uint32_t c) { return c == '<' || c == '>' || c == ':' || c == '"' || c == '|' || c == '?' || c == '*'; }

void TrimDotsAndSpaces(std::string* text) {
  while (!text->empty() && (text->back() == '.' || text->back() == ' ')) text->pop_back();
}

// A name Windows keeps for a device, whatever its extension.
bool IsReservedDeviceName(std::string_view name) {
  std::string base = Lowered(name.substr(0, name.find('.')));
  while (!base.empty() && base.back() == ' ') base.pop_back();
  if (base == "con" || base == "prn" || base == "aux" || base == "nul" || base == "conin$" || base == "conout$" || base == "clock$") return true;
  if (!base.starts_with("com") && !base.starts_with("lpt")) return false;
  const std::string_view number = std::string_view(base).substr(3);
  // 0 to 9, and the superscript digits Windows reads as 1, 2 and 3.
  return (number.size() == 1 && number[0] >= '0' && number[0] <= '9') || number == "\xC2\xB9" || number == "\xC2\xB2" || number == "\xC2\xB3";
}

// Cuts a clean name to `max` bytes and leaves no dot or space at its end and no device name: a cut can make either one.
void FitName(std::string* name, size_t max) {
  CutUtf8(name, max);
  TrimDotsAndSpaces(name);
  if (IsReservedDeviceName(*name)) {
    name->insert(0, "_");
    CutUtf8(name, max);
    TrimDotsAndSpaces(name);
  }
}

// Whether the extension Chromium chose can be kept as it is in a name Crescent writes.
bool IsKeepableExtension(std::string_view extension) {
  if (extension.empty()) return true;
  constexpr size_t kMaxExtensionBytes = 32;
  if (extension.size() > kMaxExtensionBytes || extension.back() == ' ' || extension.back() == '.') return false;
  size_t pos = 0;
  while (pos < extension.size()) {
    const Decoded d = DecodeAt(extension, pos);
    if (!d.valid || IsHiddenCodePoint(d.code) || IsSeparator(d.code) || IsReservedCharacter(d.code)) return false;
    pos += d.length;
  }
  return true;
}

std::string FileName(const DownloadSubject& subject) { return subject.file_stem + subject.file_extension; }

// The whole new name, or empty to keep Chromium's.
std::string RenamedFile(std::string_view name_template, const DownloadSubject& subject) {
  const std::string name = FileName(subject);
  const std::string_view extension = subject.file_extension;
  // Without the name's two parts, or with a separator in them, they are not what Chromium chose: nothing is made of them.
  if (name.empty() || name.find('/') != std::string::npos || name.find('\\') != std::string::npos) return std::string();
  if ((!extension.empty() && extension.front() != '.') || !IsKeepableExtension(extension)) return std::string();
  NameValues values;
  values.name = subject.file_stem;
  values.date = subject.date;
  values.time = subject.time;
  values.host = subject.file_host.empty() ? subject.page_host : subject.file_host;
  values.site = subject.site;
  if (values.site.empty()) {
    values.site = subject.page_host.empty() ? subject.file_host : subject.page_host;
    if (values.site.starts_with("www.")) values.site.erase(0, 4);
  }
  std::string stem = FillDownloadName(name_template, values);
  // The extension is always the one Chromium chose: a name it gave none does not get one from the template.
  if (extension.empty()) std::replace(stem.begin(), stem.end(), '.', '_');
  FitName(&stem, kMaxDownloadNameBytes - extension.size());
  if (stem.empty()) return std::string();
  stem.append(extension);
  return stem;
}

// ---- Folders ----

// A Windows path that means what it reads as: no \\?\ or \\.\ prefix, no stream, no device name in any part of it, and, for a \\server\share path, a server and a share
// in their places: neither is empty, "." or "..". Whether it is a full path is another question (IsAbsolutePath).
bool IsPlainWindowsPath(std::string_view path) {
  const auto separator = [](char c) { return c == '/' || c == '\\'; };
  const bool unc = path.size() >= 2 && separator(path[0]) && separator(path[1]);
  if (unc) {
    if (path.size() == 2 || separator(path[2])) return false;  // no server
    if ((path[2] == '?' || path[2] == '.') && (path.size() == 3 || separator(path[3]))) return false;
  }
  size_t begin = unc || (path.size() >= 2 && path[1] == ':') ? 2 : 0;
  size_t position = 0;  // of the part: in a \\server\share path, 0 is the server and 1 the share
  while (begin < path.size()) {
    const size_t end = std::min(path.find_first_of("/\\", begin), path.size());
    std::string_view part = path.substr(begin, end - begin);
    begin = end + 1;
    if (part.find(':') != std::string_view::npos) return false;
    // "NUL." and "NUL .txt" are the device too.
    while (!part.empty() && (part.back() == '.' || part.back() == ' ')) part.remove_suffix(1);
    const bool server_or_share = unc && position < 2;
    ++position;
    if (part.empty()) {
      // Nothing is left of ".", ".." and an empty part. None of them is a server or a share, and the part after it does not take its place.
      if (server_or_share) return false;
      continue;
    }
    if (IsReservedDeviceName(part)) return false;
  }
  return !unc || position >= 2;
}

struct SplitFolder {
  bool ok = false;
  bool unc = false;  // a Windows \\server\share path
  std::vector<std::string_view> parts;
};

SplitFolder SplitFolderPath(Os os, std::string_view path) {
  SplitFolder out;
  const auto separator = [os](char c) { return c == '/' || (os == Os::kWindows && c == '\\'); };
  if (!IsAbsolutePath(os, path) || path.find('\0') != std::string_view::npos) return out;
  out.unc = os == Os::kWindows && path.size() >= 2 && separator(path[0]) && separator(path[1]);
  size_t begin = 0;
  while (begin < path.size()) {
    size_t end = begin;
    while (end < path.size() && !separator(path[end])) ++end;
    std::string_view part = path.substr(begin, end - begin);
    begin = end + 1;
    if (part.empty() || part == ".") continue;
    if (part == "..") return out;
    if (os == Os::kWindows) {
      // Windows drops a name's trailing dots and spaces: "Windows." is Windows.
      while (!part.empty() && (part.back() == '.' || part.back() == ' ')) part.remove_suffix(1);
      if (part.empty()) return out;
    }
    out.parts.push_back(part);
  }
  out.ok = true;
  return out;
}

// Names as the system compares them: without case on macOS and Windows.
bool SamePart(Os os, std::string_view a, std::string_view b) { return os == Os::kLinux ? a == b : FoldName(a) == FoldName(b); }

// Whether `parts` is `base` or inside it.
bool Within(Os os, std::span<const std::string_view> parts, std::span<const std::string_view> base) {
  if (base.empty() || parts.size() < base.size()) return false;
  for (size_t i = 0; i < base.size(); ++i) {
    if (!SamePart(os, parts[i], base[i])) return false;
  }
  return true;
}

bool WithinPath(Os os, std::span<const std::string_view> parts, std::string_view base) {
  if (base.empty()) return false;
  const SplitFolder split = SplitFolderPath(os, base);
  return split.ok && Within(os, parts, split.parts);
}

bool IsSystemFolder(const DownloadFolderInputs& inputs, std::span<const std::string_view> parts) {
  if (inputs.os == Os::kWindows) {
    constexpr std::string_view kWindowsFolders[] = {"Windows", "Program Files", "Program Files (x86)", "ProgramData"};
    for (const std::string_view folder : kWindowsFolders) {
      if (parts.size() > 1 && SamePart(inputs.os, parts[1], folder)) return true;
    }
    for (const std::string& folder : inputs.system_folders) {
      if (WithinPath(inputs.os, parts, folder)) return true;
    }
    return false;
  }
  constexpr std::string_view kPosixFolders[] = {"/System", "/Library", "/usr", "/bin", "/sbin", "/etc", "/private/etc"};
  for (const std::string_view folder : kPosixFolders) {
    if (WithinPath(inputs.os, parts, folder)) return true;
  }
  return false;
}

// ---- The file ----

class Warnings {
 public:
  void Add(std::string line) {
    if (lines_.size() < kMaxDownloadsWarnings) {
      lines_.push_back(std::move(line));
    } else {
      ++more_;
    }
  }
  std::vector<std::string> lines_;
  size_t more_ = 0;
};

constexpr char kFolderForms[] = "folder must start with ~/, {path:name}, {home}, {downloads}, {documents} or {desktop}, or be a full path";
constexpr char kBadFolderPlaceholder[] = "folder takes a placeholder only at its start";

bool HasBrace(std::string_view text) { return text.find('{') != std::string_view::npos || text.find('}') != std::string_view::npos; }

bool HasDotDotPart(std::string_view path) {
  size_t begin = 0;
  while (begin <= path.size()) {
    size_t end = path.find_first_of("/\\", begin);
    if (end == std::string_view::npos) end = path.size();
    if (path.substr(begin, end - begin) == "..") return true;
    begin = end + 1;
  }
  return false;
}

// A full path as any system writes one. Which system the file is read on decides later whether it is one here.
bool IsFullPath(std::string_view path) { return IsAbsolutePath(Os::kLinux, path) || IsAbsolutePath(Os::kWindows, path); }

// A text key, trimmed: false (with `problem` set) when it is there and is not a text a path or a name can be; `*present` false when it is not there.
bool ReadText(const Value& table, const char* key, std::string* out, bool* present, std::string* problem) {
  *present = false;
  const Value* value = table.Find(key);
  if (value == nullptr) return true;
  if (!value->IsString()) {
    *problem = std::string(key) + " must be text in quotes";
    return false;
  }
  const std::string_view trimmed = TrimTitleText(value->string_value());
  if (trimmed.empty()) {
    *problem = std::string(key) + " is empty";
    return false;
  }
  if (HasControlCharacter(trimmed)) {
    *problem = std::string(key) + " has a line break or another control character";
    return false;
  }
  *present = true;
  *out = std::string(trimmed);
  return true;
}

// `site` and `type`: one text or a list of them. False (with `problem`) for anything else, an empty list and a list that is too long.
bool ReadWords(const Value& value, const char* key, const char* things, size_t max, std::vector<std::string>* out, std::string* problem) {
  std::vector<const Value*> items;
  if (value.IsArray()) {
    for (size_t i = 0; i < value.size(); ++i) items.push_back(&value.item(i));
  } else {
    items.push_back(&value);
  }
  if (items.empty()) {
    *problem = std::string(key) + " is empty";
    return false;
  }
  if (items.size() > max) {
    *problem = std::string(key) + " lists more than " + std::to_string(max) + " " + things;
    return false;
  }
  for (const Value* item : items) {
    if (!item->IsString()) {
      *problem = std::string(key) + " must be text in quotes, or a list of them";
      return false;
    }
    const std::string_view trimmed = TrimTitleText(item->string_value());
    if (trimmed.empty()) {
      *problem = std::string(key) + " is empty";
      return false;
    }
    out->emplace_back(trimmed);
  }
  return true;
}

// The written form of a folder. Which folder it is, and whether it may be used, depends on the computer.
std::string FolderFormProblem(std::string_view folder) {
  if (HasDotDotPart(folder)) return "folder cannot contain ..";
  std::string_view rest = folder;
  if (folder.front() == '{') {
    const size_t close = folder.find('}');
    if (close == std::string_view::npos) return kFolderForms;
    TemplateAllow allow;
    allow.path = true;
    allow.folders = true;
    const TemplateScan scan = ScanTemplate(folder.substr(0, close + 1), allow);
    if (scan.placeholders.size() != 1) return kFolderForms;
    rest = folder.substr(close + 1);
    if (!rest.empty() && rest.front() != '/') return kFolderForms;
  } else if (!folder.starts_with("~/") && !IsFullPath(folder)) {
    return kFolderForms;
  }
  if (HasBrace(rest)) return kBadFolderPlaceholder;
  return std::string();
}

std::string NameTemplateProblem(std::string_view name) {
  if (name.size() > kMaxDownloadNameTemplateBytes) return "name is longer than " + std::to_string(kMaxDownloadNameTemplateBytes) + " bytes";
  if (name.find('/') != std::string_view::npos || name.find('\\') != std::string_view::npos) {
    return "name is a file name and cannot hold / or \\; set the folder with folder";
  }
  const TemplateScan scan = ScanTemplate(name, DownloadNameAllow());
  switch (scan.kind) {
    case TemplateProblemKind::kNone: return std::string();
    case TemplateProblemKind::kNotAPlaceholder:
    case TemplateProblemKind::kNotHere:
    case TemplateProblemKind::kPlaceName:
      return "name: {" + ShownText(scan.name) + "} is not a placeholder here; use {name}, {date}, {time}, {site} and {host}";
    case TemplateProblemKind::kHostBrace:
    case TemplateProblemKind::kStrayClose:
    case TemplateProblemKind::kUnclosed:
    case TemplateProblemKind::kSecret:
    case TemplateProblemKind::kPlaceAtStart: break;
  }
  return "name: " + scan.problem;
}

bool IsNamedPlaceOnly(std::string_view text) {
  constexpr std::string_view kPrefix = "{path:";
  return text.starts_with(kPrefix) && text.ends_with("}") && IsPlaceName(text.substr(kPrefix.size(), text.size() - kPrefix.size() - 1));
}

// ---- A site without the browser's parser ----

bool IsDigits(std::string_view text) { return !text.empty() && text.find_first_not_of("0123456789") == std::string_view::npos; }

// A number from 0 to `max`, written in at most `digits` digits.
bool IsNumberUpTo(std::string_view text, size_t digits, int max) {
  if (!IsDigits(text) || text.size() > digits) return false;
  int value = 0;
  for (const char c : text) value = value * 10 + (c - '0');
  return value <= max;
}

std::vector<std::string_view> SplitAt(std::string_view text, char separator) {
  std::vector<std::string_view> parts;
  size_t begin = 0;
  while (true) {
    const size_t end = text.find(separator, begin);
    parts.push_back(text.substr(begin, end == std::string_view::npos ? end : end - begin));
    if (end == std::string_view::npos) return parts;
    begin = end + 1;
  }
}

// Four decimal numbers from 0 to 255 without leading zeros: the browser reads "010" as an octal number and refuses "09".
bool IsIPv4(std::string_view host) {
  const std::vector<std::string_view> parts = SplitAt(host, '.');
  return parts.size() == 4 && std::all_of(parts.begin(), parts.end(), [](std::string_view part) {
           return IsNumberUpTo(part, 3, 255) && (part.size() == 1 || part.front() != '0');
         });
}

// The part between the brackets: eight groups of one to four hex digits, one run of them written "::", the last two optionally as an IPv4 address.
bool IsIPv6(std::string_view host) {
  const size_t gap = host.find("::");
  size_t groups = 0;
  // A second "::" leaves an empty group on the right of the first, which is refused like any other.
  const auto read = [&](std::string_view side, bool last_side) {
    if (side.empty()) return true;
    const std::vector<std::string_view> parts = SplitAt(side, ':');
    for (size_t i = 0; i < parts.size(); ++i) {
      if (last_side && i + 1 == parts.size() && IsIPv4(parts[i])) {
        groups += 2;
        continue;
      }
      if (parts[i].empty() || parts[i].size() > 4 || parts[i].find_first_not_of("0123456789abcdef") != std::string_view::npos) return false;
      ++groups;
    }
    return true;
  };
  if (gap == std::string_view::npos) return read(host, true) && groups == 8;
  return read(host.substr(0, gap), false) && read(host.substr(gap + 2), true) && groups < 8;
}

// A label of a host name. A label that is not ASCII is an international one, which only the browser can turn into what it is on the wire.
bool IsHostLabel(std::string_view label) {
  constexpr size_t kMaxLabelBytes = 63;
  if (label.empty() || label.front() == '-' || label.back() == '-') return false;
  bool ascii = true;
  for (const char c : label) {
    if (static_cast<unsigned char>(c) >= 0x80) {
      ascii = false;
    } else if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) {
      return false;
    }
  }
  return !ascii || label.size() <= kMaxLabelBytes;
}

// The host and the port as a `site` writes them, its scheme and what follows the two taken off. None for a scheme that is not http or https, and for a bracket that
// does not close.
struct WrittenSite {
  std::string_view host;
  std::string_view port;  // empty: none
};

std::optional<WrittenSite> SplitSite(std::string_view host) {
  if (const size_t scheme = host.find("://"); scheme != std::string_view::npos) {
    if (host.substr(0, scheme) != "http" && host.substr(0, scheme) != "https") return std::nullopt;
    host.remove_prefix(scheme + 3);
  }
  // A login ("user@a.com") is no site: '@' is in no label and in no port.
  host = host.substr(0, host.find_first_of("/?#\\"));
  const bool bracket = host.starts_with('[');
  const size_t close = bracket ? host.find(']') : std::string_view::npos;
  if (bracket && close == std::string_view::npos) return std::nullopt;
  const size_t colon = bracket ? host.find(':', close) : host.find(':');
  if (colon == std::string_view::npos) return WrittenSite{host, std::string_view()};
  return WrittenSite{host.substr(0, colon), host.substr(colon + 1)};
}

// A host as the browser's parser would write it, or none when this cannot tell that the browser would take it.
std::optional<std::string> PortableHost(std::string_view host) {
  if (host.starts_with('[')) {
    const size_t close = host.find(']');
    if (close + 1 != host.size() || !IsIPv6(host.substr(1, close - 1))) return std::nullopt;
    return std::string(host);
  }
  if (host.ends_with('.')) host.remove_suffix(1);
  const std::vector<std::string_view> labels = SplitAt(host, '.');
  if (!std::all_of(labels.begin(), labels.end(), IsHostLabel)) return std::nullopt;
  // A host that ends in a number is an IPv4 address to the browser, which has to be a whole one.
  if (IsDigits(labels.back()) || labels.back().starts_with("0x")) {
    if (!IsIPv4(host)) return std::nullopt;
    return std::string(host);
  }
  while (host.starts_with("www.") && host.substr(4).find('.') != std::string_view::npos) host.remove_prefix(4);
  return std::string(host);
}

// The host of a `site` as the browser's parser would write it (link_routing.h, NormalizeRouteSite), or none when the browser would not take it, or when this cannot
// tell that it would. Stricter than the browser where the two could differ.
std::optional<std::string> PortableSite(std::string_view text) {
  const std::optional<std::string> folded = DefaultPatternNormalize(LinkMatch::kSite, text);
  if (!folded) return std::nullopt;
  const std::optional<WrittenSite> written = SplitSite(*folded);
  if (!written) return std::nullopt;
  // A port may have any number of leading zeros, as in the browser.
  std::string_view port = written->port;
  port.remove_prefix(std::min(port.find_first_not_of('0'), port.size()));
  if (!port.empty() && !IsNumberUpTo(port, 5, 65535)) return std::nullopt;
  return PortableHost(written->host);
}

// A `site` by the browser's normalizer when there is one. It reads "192.0.2.010" and "0x7f.1" as addresses, so an address is taken only when the host that is written is
// that address in full.
std::optional<std::string> NormalizedSite(const std::string& word, const PatternNormalizer& normalizer) {
  if (!normalizer) return PortableSite(word);
  std::optional<std::string> pattern = normalizer(LinkMatch::kSite, word);
  if (!pattern) return std::nullopt;
  const bool ipv6 = pattern->starts_with('[');
  if (ipv6 || IsIPv4(*pattern)) {
    // The browser has taken the address, port and all, so only the host is looked at. For IPv6 the written literal is checked, its IPv4 tail too, but not compared:
    // the browser writes it shorter.
    const std::optional<std::string> folded = DefaultPatternNormalize(LinkMatch::kSite, word);
    const std::optional<WrittenSite> site = folded ? SplitSite(*folded) : std::nullopt;
    const std::optional<std::string> written = site ? PortableHost(site->host) : std::nullopt;
    if (!written || (!ipv6 && *written != *pattern)) return std::nullopt;
  }
  return pattern;
}

// One table. Empty `problem`: `rule` is good.
std::string ReadRule(const Value& table, const PatternNormalizer& normalizer, DownloadRule* rule) {
  if (!table.IsTable()) return "isn't a table; write it as [download." + rule->id + "]";
  for (size_t i = 0; i < table.size(); ++i) {
    const std::string& key = table.key(i);
    if (key != "site" && key != "type" && key != "folder" && key != "name" && key != "open_with" && key != "clean_after_days" && key != "order" && key != "profile") {
      return "unknown key " + Quoted(key) + "; use " + kDownloadRuleKeys;
    }
  }
  std::string problem;
  if (const Value* value = table.Find("site")) {
    std::vector<std::string> words;
    if (!ReadWords(*value, "site", "sites", kMaxDownloadSites, &words, &problem)) return problem;
    for (const std::string& word : words) {
      std::optional<std::string> pattern = NormalizedSite(word, normalizer);
      if (!pattern || pattern->empty() || pattern->size() > kMaxFileRoutePatternBytes) return Quoted(word) + " isn't a site; write a domain such as github.com";
      rule->sites.push_back(std::move(*pattern));
    }
  }
  if (const Value* value = table.Find("type")) {
    std::vector<std::string> words;
    if (!ReadWords(*value, "type", "types", kMaxDownloadTypes, &words, &problem)) return problem;
    for (const std::string& word : words) {
      std::string type = Lowered(word);
      if (!IsTypeWord(type)) {
        return Quoted(word) + " isn't a file type; write an extension without the dot, such as pdf, or image, video, audio, archive, document or installer";
      }
      rule->types.push_back(std::move(type));
    }
  }
  if (rule->sites.empty() && rule->types.empty()) return "needs site or type";

  bool present = false;
  if (!ReadText(table, "folder", &rule->folder, &present, &problem)) return problem;
  if (present) {
    problem = FolderFormProblem(rule->folder);
    if (!problem.empty()) return problem;
    rule->local_only = IsFullPath(rule->folder);
  }
  if (!ReadText(table, "name", &rule->name, &present, &problem)) return problem;
  if (present) {
    problem = NameTemplateProblem(rule->name);
    if (!problem.empty()) return problem;
  }
  if (!ReadText(table, "open_with", &rule->open_with, &present, &problem)) return problem;
  if (present && rule->open_with != kOpenWithDefault && !IsNamedPlaceOnly(rule->open_with)) return "open_with must be \"default\" or {path:name}";
  if (const Value* value = table.Find("clean_after_days")) {
    if (!value->IsInteger() || value->integer_value() < kMinCleanAfterDays || value->integer_value() > kMaxCleanAfterDays) {
      return "clean_after_days must be a whole number from " + std::to_string(kMinCleanAfterDays) + " to " + std::to_string(kMaxCleanAfterDays);
    }
    rule->clean_after_days = static_cast<int>(value->integer_value());
  }
  if (rule->folder.empty() && rule->name.empty() && rule->open_with.empty() && rule->clean_after_days == 0) return "needs folder, name, open_with or clean_after_days";
  if (const Value* value = table.Find("order")) {
    if (!value->IsInteger()) return "order must be a whole number";
    rule->order = value->integer_value();
  }
  if (const Value* value = table.Find("profile")) {
    if (!value->IsString()) return "profile must be text in quotes";
    const std::string_view name = TrimTitleText(value->string_value());
    if (name.empty()) return "profile is empty; leave it out to apply the rule to every Profile";
    if (name.size() > kMaxFileNameBytes) return "profile is longer than " + std::to_string(kMaxFileNameBytes) + " bytes";
    rule->profile = std::string(name);
  }
  return std::string();
}

// The folder of a folder word at the start of `folder`, or null when it starts with none.
const std::string* FolderWordInput(std::string_view folder, const PlaceInputs& places) {
  if (folder.starts_with("{home}")) return &places.home;
  if (folder.starts_with("{downloads}")) return &places.downloads;
  if (folder.starts_with("{documents}")) return &places.documents;
  if (folder.starts_with("{desktop}")) return &places.desktop;
  return nullptr;
}

std::string FolderNotUsed(std::string_view reason) { return "the folder is not used: " + std::string(reason); }

// "<name>.app", with or without a slash at the end.
bool IsMacApp(std::string_view path) {
  while (path.size() > 1 && path.back() == '/') path.remove_suffix(1);
  const size_t slash = path.rfind('/');
  return slash != std::string_view::npos && EndsWithExtension(path.substr(slash + 1), "app");
}

constexpr char kOpenWithNeedsApp[] = "open_with opens files with an app; for a program, use a download-finished hook";

// What this computer can already say about a rule that reads cleanly.
void CheckPlaces(const DownloadRule& rule, const PlaceInputs& places, const std::string& label, Warnings* warnings) {
  if (!rule.folder.empty()) {
    const std::string* word = FolderWordInput(rule.folder, places);
    if (word == nullptr || !word->empty()) {
      const ResolvedPlace place = ResolvePlace(rule.folder, places, PlaceUse::kPath);
      if (place.reason == PlaceReason::kUnknownName) {
        warnings->Add(label + place.message);
      } else if (!place.ok) {
        warnings->Add(label + FolderNotUsed("it is not a full path"));
      } else if (!places.home.empty()) {
        DownloadFolderInputs inputs;
        inputs.os = places.os;
        inputs.home = places.home;
        inputs.config_folder = places.config_folder;
        inputs.named_place = rule.folder.starts_with("{path:");
        const std::string refusal = FolderRefusal(place.path, inputs);
        if (!refusal.empty()) warnings->Add(label + FolderNotUsed(refusal));
      }
    }
  }
  if (!rule.open_with.empty() && rule.open_with != kOpenWithDefault) {
    const ResolvedPlace place = ResolvePlace(rule.open_with, places, PlaceUse::kPath);
    if (place.reason == PlaceReason::kUnknownName) {
      warnings->Add(label + place.message);
    } else if (places.os == Os::kMac && !IsMacApp(place.path)) {
      warnings->Add(label + kOpenWithNeedsApp);
    }
  }
}

bool RuleMatches(const DownloadRule& rule, const DownloadSubject& subject) {
  if (!rule.profile.empty() && !SameName(rule.profile, subject.profile)) return false;
  if (!rule.sites.empty() && std::none_of(rule.sites.begin(), rule.sites.end(), [&](const std::string& site) {
        return SiteMatches(site, subject.page_host) || SiteMatches(site, subject.file_host);
      })) {
    return false;
  }
  return rule.types.empty() ||
         std::any_of(rule.types.begin(), rule.types.end(), [&](const std::string& type) { return DownloadTypeMatches(type, FileName(subject)); });
}

DownloadOpenDecision Refused(std::string why) {
  DownloadOpenDecision decision;
  decision.refusal = std::move(why);
  return decision;
}

}  // namespace

const DownloadRule* DownloadsResolved::Find(std::string_view id) const {
  for (const DownloadRule& rule : rules) {
    if (rule.id == id) return &rule;
  }
  return nullptr;
}

std::string DownloadsCapWarning(size_t ignored) {
  return "only the first " + std::to_string(kMaxDownloadRules) + " rules are used; the other " + std::to_string(ignored) + " are ignored";
}

namespace {

// `also_used`: of the rules past the limit, those whose places are looked at all the same.
DownloadsResolved Resolve(const Value& merged, const PatternNormalizer& normalizer, const PlaceInputs* places, const std::set<std::string>& also_used) {
  DownloadsResolved result;
  Warnings warnings;
  const auto finish = [&]() {
    result.warnings = std::move(warnings.lines_);
    result.more_warnings = warnings.more_;
    return std::move(result);
  };
  if (!merged.IsTable()) return finish();
  for (size_t i = 0; i < merged.size(); ++i) {
    if (merged.key(i) != "download") warnings.Add(Quoted(merged.key(i)) + " isn't a downloads.toml key; write each rule as a [download.<id>] table");
  }
  const Value* list = merged.Find("download");
  if (list == nullptr) return finish();
  if (!list->IsTable()) {
    warnings.Add("download must be written as [download.<id>] tables, one for each rule");
    return finish();
  }
  for (size_t i = 0; i < list->size(); ++i) {
    const std::string& id = list->key(i);
    if (!IsEntryId(id)) {
      warnings.Add("download." + ShownText(id) + ": the id must be lowercase letters, digits, - and _, starting with a letter or digit, at most " +
                   std::to_string(kMaxEntryIdBytes) + " bytes");
      continue;
    }
    DownloadRule rule;
    rule.id = id;
    const std::string label = "download." + id + ": ";
    const std::string problem = ReadRule(list->item(i), normalizer, &rule);
    if (!problem.empty()) {
      warnings.Add(label + problem);
      continue;
    }
    if (result.rules.size() >= kMaxDownloadRules) {
      if (places != nullptr && also_used.contains(id)) CheckPlaces(rule, *places, label, &warnings);
      result.dropped.push_back(id);
      continue;
    }
    if (places != nullptr) CheckPlaces(rule, *places, label, &warnings);
    result.rules.push_back(std::move(rule));
  }
  if (!result.dropped.empty()) {
    warnings.Add(DownloadsCapWarning(result.dropped.size()));
  }
  std::stable_sort(result.rules.begin(), result.rules.end(), [](const DownloadRule& a, const DownloadRule& b) { return a.order < b.order; });
  return finish();
}

}  // namespace

DownloadsResolved ResolveDownloads(const Value& merged, const PatternNormalizer& normalizer, const PlaceInputs* places) { return Resolve(merged, normalizer, places, {}); }

CombinedDownloads CombineDownloadFiles(const Value& shared, const Value& local, const PatternNormalizer& normalizer, const PlaceInputs* places) {
  constexpr size_t kMaxNamed = 20;
  const std::string_view kind = OverlayKindKey(kDownloadsFileName);
  const Value* shared_rules = shared.IsTable() ? shared.Find(kind) : nullptr;
  const Value* local_rules = local.IsTable() ? local.Find(kind) : nullptr;
  const auto in = [](const Value* rules, const std::string& id) { return rules != nullptr && rules->IsTable() && rules->Find(id) != nullptr; };

  CombinedDownloads combined;
  combined.resolved = ResolveDownloads(OverlayEntries(shared, local, kind).merged, normalizer, places);
  for (DownloadRule& rule : combined.resolved.rules) {
    if (in(local_rules, rule.id)) rule.file = kLocalDownloadsFileName;
  }
  const auto of_file = [&](const Value& file, bool is_local) {
    // A rule that the file alone has no room for can be in use: a rule of the other file took the place of an earlier one. What is wrong with its places is said too.
    std::set<std::string> used;
    for (const DownloadRule& rule : combined.resolved.rules) {
      if ((rule.file == kLocalDownloadsFileName) == is_local) used.insert(rule.id);
    }
    DownloadsResolved alone = Resolve(file, normalizer, places, used);
    DownloadsFileWarnings said{std::move(alone.warnings), alone.more_warnings};
    std::vector<std::string> here;  // the ignored rules that come from this file
    for (const std::string& id : combined.resolved.dropped) {
      if (in(local_rules, id) == is_local) here.push_back(id);
    }
    // Someone who wrote a replacement has to learn that it does nothing, even when the local file is over the cap by itself.
    const auto replaces = [&](const std::string& id) { return is_local && in(shared_rules, id); };
    const bool override_ignored = std::any_of(here.begin(), here.end(), replaces);
    if (!override_ignored && std::is_permutation(here.begin(), here.end(), alone.dropped.begin(), alone.dropped.end())) return said;
    std::vector<std::string>& warnings = said.warnings;
    if (!alone.dropped.empty()) {
      const auto own = std::find(warnings.begin(), warnings.end(), DownloadsCapWarning(alone.dropped.size()));
      if (own != warnings.end()) {
        warnings.erase(own);
      } else if (said.more_warnings > 0) {
        --said.more_warnings;
      }
    }
    if (here.empty()) return said;
    // Every ignored replacement is named. Of the other ids the first kMaxNamed are, and the rest are counted.
    std::string named;
    size_t others = 0;
    for (const std::string& id : here) {
      if (!replaces(id) && ++others > kMaxNamed) continue;
      named += (named.empty() ? "" : ", ") + id;
    }
    if (others > kMaxNamed) named += " and " + std::to_string(others - kMaxNamed) + " more";
    // Behind the others, as in a file read alone: none of them is pushed out of the lines that are shown.
    std::string line = std::string(kDownloadsFileName) + " and " + kLocalDownloadsFileName + " together have more than " + std::to_string(kMaxDownloadRules) + " rules; ignored from this file: " + named;
    if (warnings.size() < kMaxDownloadsWarnings) warnings.push_back(std::move(line));
    else ++said.more_warnings;
    return said;
  };
  combined.shared = of_file(shared, false);
  combined.local = of_file(local, true);
  return combined;
}

bool IsDownloadKind(std::string_view type) { return !KindExtensions(type).empty(); }

bool DownloadTypeMatches(std::string_view type, std::string_view file_name) {
  if (!IsDownloadKind(type)) return EndsWithExtension(file_name, type);
  const std::span<const std::string_view> extensions = KindExtensions(type);
  return std::any_of(extensions.begin(), extensions.end(), [&](std::string_view extension) { return EndsWithExtension(file_name, extension); });
}

std::string FillDownloadName(std::string_view name_template, const NameValues& values) {
  TemplateValues filled;
  filled.name = values.name;
  filled.date = values.date;
  filled.time = values.time;
  filled.site = values.site;
  filled.host = values.host;
  // Whatever a value held, the whole result is looked at, not the template and the values apart.
  const std::string raw = FillTemplate(name_template, filled);
  std::string clean;
  size_t pos = 0;
  while (pos < raw.size()) {
    const Decoded d = DecodeAt(raw, pos);
    if (d.valid && !IsHiddenCodePoint(d.code) && !IsSeparator(d.code)) {
      if (IsReservedCharacter(d.code)) {
        clean.push_back('_');
      } else {
        clean.append(raw, pos, d.length);
      }
    }
    pos += d.length;
  }
  std::string out(TrimTitleText(clean));
  TrimDotsAndSpaces(&out);
  if (out.starts_with(".")) out.front() = '_';
  FitName(&out, kMaxDownloadNameBytes);
  return out;
}

std::optional<DownloadPlan> PlanDownload(const DownloadsResolved& rules, const DownloadSubject& subject, const PlaceInputs& places) {
  if (subject.off_the_record) return std::nullopt;
  for (const DownloadRule& rule : rules.rules) {
    if (!RuleMatches(rule, subject)) continue;
    DownloadPlan plan;
    plan.rule_id = rule.id;
    plan.rule_file = rule.file;
    if (!rule.folder.empty()) {
      const ResolvedPlace place = ResolvePlace(rule.folder, places, PlaceUse::kPath);
      if (!place.ok) {
        // This rule won: no later one takes its place.
        plan.skipped = place.reason == PlaceReason::kUnknownName ? place.message : FolderNotUsed("it is not a full path");
        return plan;
      }
      plan.requested_folder = place.path;
      plan.named_place = rule.folder.starts_with("{path:");
    }
    if (!rule.name.empty()) {
      std::string name = RenamedFile(rule.name, subject);
      if (name != FileName(subject)) plan.file_name = std::move(name);
    }
    plan.open_with = rule.open_with;
    plan.clean_after_days = rule.clean_after_days;
    return plan;
  }
  return std::nullopt;
}

std::string FolderRefusal(std::string_view real_path, const DownloadFolderInputs& inputs) {
  const Os os = inputs.os;
  const SplitFolder home = SplitFolderPath(os, inputs.home);
  if (!home.ok || home.parts.empty() || (os == Os::kWindows && !IsPlainWindowsPath(inputs.home))) return "your home folder is not known";
  const SplitFolder folder = SplitFolderPath(os, real_path);
  if (!folder.ok) return "it is not a full path";
  if (os == Os::kWindows && !IsPlainWindowsPath(real_path)) return "it is not a plain Windows path";
  const std::span<const std::string_view> parts = folder.parts;
  // "/" and a drive's root.
  if (parts.empty() || (os == Os::kWindows && !folder.unc && parts.size() == 1)) return "it is a system folder";
  const bool in_home = Within(os, parts, home.parts);
  if (in_home && parts.size() == home.parts.size()) return "it is your home folder";
  for (const std::string_view part : parts) {
    if (part.starts_with(".")) return "its path has a name that starts with .";
  }
  if (os == Os::kMac && in_home && parts.size() > home.parts.size() && SamePart(os, parts[home.parts.size()], "Library")) return "it is in your Library folder";
  if (os == Os::kWindows &&
      ((in_home && parts.size() > home.parts.size() && SamePart(os, parts[home.parts.size()], "AppData")) || WithinPath(os, parts, inputs.appdata))) {
    return "it is in your AppData folder";
  }
  if (WithinPath(os, parts, inputs.config_folder)) return "it is in Crescent's config folder";
  if (WithinPath(os, parts, inputs.data_folder)) return "it is in Crescent's data folder";
  if (os == Os::kMac) {
    for (const std::string_view part : parts) {
      if (Lowered(part).ends_with(".app")) return "it is inside an app";
    }
  }
  if (IsSystemFolder(inputs, parts)) return "it is a system folder";
  if (!inputs.named_place) {
    // Inside the home folder exactly as the home folder is written, on every system: a disk, and on Windows a single folder, can keep case apart, so a name that
    // differs only in case may be another folder. The refusals above compare without case, which can only refuse more.
    const bool written_in_home = in_home && std::equal(home.parts.begin(), home.parts.end(), parts.begin());
    if (!written_in_home) return "it is outside your home folder; name it in local/paths.toml to use it";
  }
  return std::string();
}

bool CheckDownloadFolder(DownloadPlan* plan, const ResolvedFolder& folder, DownloadFolderInputs inputs) {
  if (!plan->skipped.empty()) return false;
  if (plan->requested_folder.empty()) return true;
  inputs.named_place = plan->named_place;
  std::string refusal = FolderRefusal(folder.real_path, inputs);
  if (refusal.empty() && !folder.identity.Known()) refusal = "it could not be checked";
  if (refusal.empty()) {
    plan->destination = folder;
    return true;
  }
  DownloadPlan refused;
  refused.rule_id = std::move(plan->rule_id);
  refused.rule_file = std::move(plan->rule_file);
  refused.skipped = FolderNotUsed(refusal);
  *plan = std::move(refused);
  return false;
}

bool ConfirmDownloadFolder(DownloadPlan* plan, const ResolvedFolder& folder) {
  if (!plan->skipped.empty()) return false;
  if (plan->requested_folder.empty()) return true;
  const bool checked = !plan->destination.real_path.empty() && plan->destination.identity.Known();
  if (checked && folder == plan->destination) return true;
  DownloadPlan refused;
  refused.rule_id = std::move(plan->rule_id);
  refused.rule_file = std::move(plan->rule_file);
  refused.skipped = checked ? "the folder changed after it was checked" : "the folder was not checked";
  *plan = std::move(refused);
  return false;
}

namespace {

// ---- What a file starts with ----

constexpr std::string_view kAvifBrands[] = {"avif", "avis"};
constexpr std::string_view kHeifBrands[] = {"heic", "heix", "heim", "heis", "hevc", "hevx", "mif1", "msf1"};
constexpr std::string_view kMp4Brands[] = {"isom", "iso2", "iso3", "iso4", "iso5", "iso6", "iso7", "iso8", "iso9", "mp41", "mp42", "mp71", "avc1", "dash", "M4V ", "M4VH", "M4VP", "M4A ", "M4B "};

uint32_t ByteAt(std::string_view bytes, size_t at) { return static_cast<unsigned char>(bytes[at]); }
// A number of four bytes, the highest first or the lowest first.
uint32_t BigEndianAt(std::string_view bytes, size_t at) { return (ByteAt(bytes, at) << 24) | (ByteAt(bytes, at + 1) << 16) | (ByteAt(bytes, at + 2) << 8) | ByteAt(bytes, at + 3); }
uint32_t LittleEndianAt(std::string_view bytes, size_t at) { return ByteAt(bytes, at) | (ByteAt(bytes, at + 1) << 8) | (ByteAt(bytes, at + 2) << 16) | (ByteAt(bytes, at + 3) << 24); }

// An ISO media file whose first box, `ftyp`, names one of `brands`, as its main one or as one it is compatible with.
bool HasBrand(std::string_view head, std::span<const std::string_view> brands) {
  if (head.size() < 16 || head.substr(4, 4) != "ftyp") return false;
  const size_t box = BigEndianAt(head, 0);
  if (box < 16 || box > head.size()) return false;
  for (size_t at = 8; at + 4 <= box; at += 4) {
    if (at == 12) continue;  // the minor version
    if (std::find(brands.begin(), brands.end(), head.substr(at, 4)) != brands.end()) return true;
  }
  return false;
}

// "BM", the two reserved fields empty, and a picture header of a size that exists. Two letters alone would let text through.
bool IsBmp(std::string_view head) {
  if (head.size() < 18 || !head.starts_with("BM") || head.substr(6, 4) != std::string_view("\0\0\0\0", 4)) return false;
  constexpr std::array<uint32_t, 7> kHeaderSizes = {12, 40, 52, 56, 64, 108, 124};
  const uint32_t size = LittleEndianAt(head, 14);
  return std::find(kHeaderSizes.begin(), kHeaderSizes.end(), size) != kHeaderSizes.end();
}

// An ID3 tag, or the header of an MPEG layer III frame.
bool IsMp3(std::string_view head) {
  if (head.size() < 10) return false;
  if (head.starts_with("ID3")) {
    // A version there is, and a size whose bytes have no high bit.
    return ByteAt(head, 3) >= 2 && ByteAt(head, 3) <= 4 && ByteAt(head, 4) != 0xFF && ((ByteAt(head, 6) | ByteAt(head, 7) | ByteAt(head, 8) | ByteAt(head, 9)) & 0x80) == 0;
  }
  const uint32_t second = ByteAt(head, 1);
  const uint32_t third = ByteAt(head, 2);
  const bool sync = ByteAt(head, 0) == 0xFF && (second & 0xE0) == 0xE0;
  const bool version = (second & 0x18) != 0x08;
  const bool layer = (second & 0x06) == 0x02;
  const bool rates = (third & 0xF0) != 0xF0 && (third & 0xF0) != 0 && (third & 0x0C) != 0x0C;
  return sync && version && layer && rates;
}

// The signature and the IHDR chunk, which is always the first: a size, and a kind of pixel that exists.
bool IsPng(std::string_view head) {
  if (head.size() < 33 || !head.starts_with("\x89PNG\r\n\x1a\n") || BigEndianAt(head, 8) != 13 || head.substr(12, 4) != "IHDR") return false;
  const uint32_t width = BigEndianAt(head, 16);
  const uint32_t height = BigEndianAt(head, 20);
  if (width == 0 || width > 0x7FFFFFFF || height == 0 || height > 0x7FFFFFFF) return false;
  const uint32_t depth = ByteAt(head, 24);
  const uint32_t color = ByteAt(head, 25);
  const bool grey = color == 0 && (depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16);
  const bool palette = color == 3 && (depth == 1 || depth == 2 || depth == 4 || depth == 8);
  const bool direct = (color == 2 || color == 4 || color == 6) && (depth == 8 || depth == 16);
  return (grey || palette || direct) && ByteAt(head, 26) == 0 && ByteAt(head, 27) == 0 && ByteAt(head, 28) <= 1;
}

// The start mark, then a marker that can come first, with a length of its own.
bool IsJpeg(std::string_view head) {
  if (head.size() < 6 || !head.starts_with("\xFF\xD8\xFF")) return false;
  const uint32_t marker = ByteAt(head, 3);
  return marker >= 0xC0 && marker <= 0xFE && (marker < 0xD0 || marker > 0xD9) && ((ByteAt(head, 4) << 8) | ByteAt(head, 5)) >= 2;
}

// The header, a size, the colour table if it says there is one, and then an image, an extension or the end.
bool IsGif(std::string_view head) {
  if (head.size() < 13 || !(head.starts_with("GIF87a") || head.starts_with("GIF89a"))) return false;
  if ((ByteAt(head, 6) | ByteAt(head, 7)) == 0 || (ByteAt(head, 8) | ByteAt(head, 9)) == 0) return false;
  const uint32_t flags = ByteAt(head, 10);
  const size_t next = 13 + ((flags & 0x80) != 0 ? size_t{3} << ((flags & 7) + 1) : 0);
  return head.size() > next && (head[next] == 0x2C || head[next] == 0x21 || head[next] == 0x3B);
}

bool IsWebp(std::string_view head) {
  if (head.size() < 16 || !head.starts_with("RIFF") || head.substr(8, 4) != "WEBP") return false;
  const std::string_view chunk = head.substr(12, 4);
  return chunk == "VP8 " || chunk == "VP8L" || chunk == "VP8X";
}

// Either byte order, and a first directory that starts after the header.
bool IsTiff(std::string_view head) {
  if (head.size() < 8) return false;
  if (head.starts_with(std::string_view("II*\0", 4))) return LittleEndianAt(head, 4) >= 8;
  return head.starts_with(std::string_view("MM\0*", 4)) && BigEndianAt(head, 4) >= 8;
}

bool IsPdf(std::string_view head) {
  const auto digit = [head](size_t at) { return head[at] >= '0' && head[at] <= '9'; };
  return head.size() >= 8 && head.starts_with("%PDF-") && digit(5) && head[6] == '.' && digit(7);
}

// A first chunk with a name.
bool IsWav(std::string_view head) {
  if (head.size() < 20 || !head.starts_with("RIFF") || head.substr(8, 4) != "WAVE") return false;
  const std::string_view chunk = head.substr(12, 4);
  return std::all_of(chunk.begin(), chunk.end(), [](char c) { return c >= 0x20 && c < 0x7F; });
}

// The first block is the stream's own description, which has one size.
bool IsFlac(std::string_view head) {
  return head.size() >= 8 && head.starts_with("fLaC") && (ByteAt(head, 4) & 0x7F) == 0 && (BigEndianAt(head, 4) & 0xFFFFFF) == 34;
}

// An EBML header whose document type (element 42 82) is "webm".
// One number of EBML at `*at`, which moves past it: the zero bits before the first 1 say how many bytes follow. An element's name keeps that 1 bit, a length does not.
// Nothing when the number does not end in `bytes`, is longer than `longest`, or is a length that says it is not known.
std::optional<uint64_t> EbmlNumber(std::string_view bytes, size_t* at, size_t longest, bool name) {
  if (*at >= bytes.size()) return std::nullopt;
  const auto first = static_cast<uint8_t>(bytes[*at]);
  const auto length = static_cast<size_t>(std::countl_zero(first)) + 1;
  if (length > longest || bytes.size() - *at < length) return std::nullopt;
  const uint64_t mark = uint64_t{1} << (7 * length);
  uint64_t value = 0;
  for (size_t i = 0; i < length; ++i) value = (value << 8) | ByteAt(bytes, *at + i);
  *at += length;
  if (name) return value;
  value &= mark - 1;
  if (value == mark - 1) return std::nullopt;
  return value;
}

// The first element is the header, and the header's own DocType says "webm" (other Matroska says "matroska").
bool IsWebm(std::string_view head) {
  constexpr uint64_t kHeader = 0x1A45DFA3;
  constexpr uint64_t kDocType = 0x4282;
  size_t at = 0;
  if (EbmlNumber(head, &at, 4, /*name=*/true) != kHeader) return false;
  const std::optional<uint64_t> size = EbmlNumber(head, &at, 8, /*name=*/false);
  if (!size || *size > head.size() - at) return false;
  const std::string_view header = head.substr(at, static_cast<size_t>(*size));
  bool webm = false;
  for (size_t next = 0; next < header.size();) {
    const std::optional<uint64_t> element = EbmlNumber(header, &next, 4, /*name=*/true);
    const std::optional<uint64_t> length = element ? EbmlNumber(header, &next, 8, /*name=*/false) : std::nullopt;
    if (!length || *length > header.size() - next) return false;
    std::string_view value = header.substr(next, static_cast<size_t>(*length));
    next += static_cast<size_t>(*length);
    if (element != kDocType) continue;
    // A text may be filled up with zeros. Two answers are none.
    while (value.ends_with('\0')) value.remove_suffix(1);
    if (webm || value != "webm") return false;
    webm = true;
  }
  return webm;
}

// The first page of a stream: version 0, the mark of a beginning, page number 0, and something in it.
bool IsOgg(std::string_view head) {
  return head.size() >= 28 && head.starts_with(std::string_view("OggS\0\2", 6)) && LittleEndianAt(head, 18) == 0 && ByteAt(head, 26) > 0;
}

// How much of `text` ends with a whole character. The start of one at the very end is left for the next part.
size_t WholeCharacters(std::string_view text) {
  size_t cut = text.size();
  while (cut > 0 && text.size() - cut < 3 && (ByteAt(text, cut - 1) & 0xC0) == 0x80) --cut;
  return cut > 0 && ByteAt(text, cut - 1) >= 0xC0 ? cut - 1 : text.size();
}

bool HasUnprintable(std::string_view text) {
  return std::any_of(text.begin(), text.end(), [](char c) {
    const unsigned char byte = static_cast<unsigned char>(c);
    return (byte < 0x20 && c != '\t' && c != '\n' && c != '\r' && c != '\f') || byte == 0x7F;
  });
}

// Whether a text that starts so may be shown by its viewer as something else than text. `start` has no white space and no byte order mark before it.
bool StartsAsAnotherType(std::string_view start) {
  if (start.starts_with("{\\rtf") || start.starts_with("%PDF") || start.starts_with("#!")) return true;
  if (start.size() < 2 || start.front() != '<') return false;
  const char next = Lower(start[1]);
  return (next >= 'a' && next <= 'z') || next == '!' || next == '?' || next == '/';
}

constexpr size_t kTextStartBytes = 5;  // as many as StartsAsAnotherType looks at

}  // namespace

bool DownloadTypeOpens(std::string_view file_name, bool in_named_app) {
  const auto ends = [file_name](std::string_view extension) { return EndsWithExtension(file_name, extension); };
  if (std::any_of(std::begin(kOpensByDefault), std::end(kOpensByDefault), ends)) return true;
  return in_named_app && std::any_of(std::begin(kOpensInNamedApp), std::end(kOpensInNamedApp), ends);
}

DownloadContentCheck::DownloadContentCheck(std::string_view file_name) : file_name_(file_name), text_(EndsWithExtension(file_name, "txt") || EndsWithExtension(file_name, "log")) {}

void DownloadContentCheck::Add(std::string_view part) {
  if (part.empty()) return;
  empty_ = false;
  if (!text_) {
    if (head_.size() < kDownloadHeadBytes) head_.append(part.substr(0, kDownloadHeadBytes - head_.size()));
    return;
  }
  if (bad_text_) return;
  for (const char c : part) {
    if (start_.size() >= kTextStartBytes) break;
    if (start_.empty() && (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f')) continue;
    start_ += c;
    if (start_ == "\xEF\xBB\xBF") start_.clear();
  }
  pending_.append(part);
  const size_t whole = WholeCharacters(pending_);
  const std::string_view text = std::string_view(pending_).substr(0, whole);
  bad_text_ = !internal::ValidUtf8(text) || HasUnprintable(text);
  pending_.erase(0, whole);
}

bool DownloadContentCheck::Matches() const {
  if (empty_) return false;
  // What is pending is the file's last character, or the start of one that never ended.
  if (text_) return !bad_text_ && internal::ValidUtf8(pending_) && !StartsAsAnotherType(start_);
  const std::string_view head = head_;
  const auto is = [this](std::string_view extension) { return EndsWithExtension(file_name_, extension); };
  if (is("png")) return IsPng(head);
  if (is("jpg") || is("jpeg")) return IsJpeg(head);
  if (is("gif")) return IsGif(head);
  if (is("webp")) return IsWebp(head);
  if (is("bmp")) return IsBmp(head);
  if (is("tif") || is("tiff")) return IsTiff(head);
  if (is("avif")) return HasBrand(head, kAvifBrands);
  if (is("heic") || is("heif")) return HasBrand(head, kHeifBrands);
  if (is("pdf")) return IsPdf(head);
  if (is("mp4") || is("m4v") || is("m4a")) return HasBrand(head, kMp4Brands);
  if (is("mp3")) return IsMp3(head);
  if (is("wav")) return IsWav(head);
  if (is("flac")) return IsFlac(head);
  if (is("webm")) return IsWebm(head);
  if (is("ogg")) return IsOgg(head);
  return false;
}

void DownloadProgramWatch::Start(int64_t now_ms, bool nothing_before) {
  if (!since_ms_) since_ms_ = nothing_before ? now_ms - kDownloadProgramQuietMs : now_ms;
}

void DownloadProgramWatch::Seen(int64_t now_ms) {
  if (since_ms_) since_ms_ = now_ms;
}

bool DownloadProgramWatch::Quiet(int64_t now_ms, int64_t quiet_ms) const { return since_ms_ && now_ms - *since_ms_ >= quiet_ms; }

bool DownloadOpenLimit::Reserve(int64_t now_ms) {
  std::erase_if(opened_ms_, [now_ms](int64_t then) { return now_ms - then >= kDownloadOpenWindowMs; });
  if (reserved_ + opened_ms_.size() >= kMaxDownloadsOpened) return false;
  ++reserved_;
  return true;
}

void DownloadOpenLimit::Release() {
  if (reserved_ > 0) --reserved_;
}

void DownloadOpenLimit::Opened(int64_t now_ms) {
  Release();
  opened_ms_.push_back(now_ms);
}

void DownloadOpenStatus::Say(int64_t number, std::string text) {
  if (number < said_) return;
  said_ = number;
  text_ = std::move(text);
}

DownloadOpenDecision DecideDownloadOpen(std::string_view open_with, const DownloadOpenFacts& facts, const PlaceInputs& places) {
  if (open_with.empty()) return DownloadOpenDecision();
  if (facts.off_the_record) return Refused("private and guest windows open nothing");
  if (!facts.completed) return Refused("the download is not complete");
  if (facts.by_program) return Refused("an extension, a script or a debugger may have started the download");
  if (!facts.programs_quiet) return Refused("a debugger or a script was on a page in the last five minutes, or may have been");
  if (!facts.user_gesture) return Refused("no click of yours started the download");
  if (facts.interrupted) return Refused("the download was interrupted and went on later");
  if (facts.from_service_worker) return Refused("the site's service worker made the download, so where it came from is not known");
  if (facts.danger == DownloadDanger::kWarned) return Refused("Crescent warned about this file");
  if (facts.danger != DownloadDanger::kNotDangerous) return Refused("there is no answer about this download yet");
  if (!facts.url_check_passed) return Refused(kDownloadAddressesNotLookedUp);
  if (facts.security == DownloadSecurity::kInsecure) return Refused("the download was not secure");
  if (facts.security != DownloadSecurity::kSecure) return Refused("it is not known whether the download was secure");
  if (!facts.every_hop_secure) return Refused("a step of the download was not secure");
  if (!facts.local_volume) return Refused(kDownloadNotOnLocalVolume);
  if (!IsAbsolutePath(places.os, facts.file_path)) return Refused("the file is not known");
  if (places.os == Os::kWindows && !IsPlainWindowsPath(facts.file_path)) return Refused("its path is not a plain Windows path");
  if (!facts.written.Known() || !facts.regular || facts.at_path != facts.written) return Refused("it is not known to be the file that was downloaded");
  std::string_view name = facts.file_path;
  const size_t slash = name.find_last_of(places.os == Os::kWindows ? "/\\" : "/");
  if (slash != std::string_view::npos) name.remove_prefix(slash + 1);
  // Windows drops trailing dots and spaces ("setup.exe." is setup.exe). Elsewhere they are part of the name, which then ends in no type that can be trusted.
  if (places.os == Os::kWindows) {
    while (!name.empty() && (name.back() == '.' || name.back() == ' ')) name.remove_suffix(1);
  } else if (!name.empty() && (name.back() == '.' || name.back() == ' ')) {
    return Refused("its name ends in a dot or a space");
  }
  const size_t dot = name.rfind('.');
  if (dot == std::string_view::npos || dot == 0) return Refused("it has no file type");
  if (facts.executable) return Refused("it is a program or an installer");
  const bool named_app = open_with != kOpenWithDefault;
  if (!DownloadTypeOpens(name, named_app)) {
    if (!named_app && DownloadTypeOpens(name, true)) return Refused("Crescent opens this type only with an app that open_with names");
    return Refused("Crescent does not open this type of file for a rule");
  }
  if (!facts.type_opens_by_itself) return Refused("Crescent does not open this type of file by itself");
  if (!facts.content_matches) return Refused("what is in the file is not what its name says");
  if (places.os == Os::kMac && !facts.quarantined) return Refused("the file does not have macOS's quarantine mark");
  DownloadOpenDecision decision;
  if (named_app) {
    if (!IsNamedPlaceOnly(open_with)) return Refused("open_with must be \"default\" or {path:name}");
    const std::string refusal = ProgramStartRefusal(places.os, facts.programs_allowed);
    if (!refusal.empty()) return Refused(refusal);
    const ResolvedPlace place = ResolvePlace(open_with, places, PlaceUse::kPath);
    if (!place.ok) return Refused(place.message.empty() ? std::string("the program is not a full path") : place.message);
    if (places.os == Os::kMac && !IsMacApp(place.path)) return Refused(kOpenWithNeedsApp);
    decision.program = place.path;
  }
  decision.open = true;
  return decision;
}

std::string EarlyDownloadOpenRefusal(std::string_view open_with, DownloadOpenFacts facts, const PlaceInputs& places, bool looked_up) {
  if (!looked_up) {
    facts.url_check_passed = true;
    facts.local_volume = true;
  }
  facts.written = facts.at_path = FileIdentity{0, 0, 1};
  facts.regular = true;
  facts.executable = false;
  facts.content_matches = true;
  facts.quarantined = true;
  return DecideDownloadOpen(open_with, facts, places).refusal;
}

std::string LateDownloadOpenRefusal(const DownloadOpenLastFacts& facts, bool in_named_app) {
  if (!facts.in_downloads) return "the download was changed or removed while the file was read";
  if (facts.opened) return "it was opened while the file was read";
  if (!facts.list_in_force) return "Safe Browsing was turned off or got a new list while the file was read";
  if (in_named_app && !facts.programs_allowed) return kProgramsSwitchMessage;
  return std::string();
}

int CleanAfterDaysOf(const DownloadsResolved& rules, std::string_view rule_id) {
  const DownloadRule* rule = rules.Find(rule_id);
  return rule == nullptr ? 0 : rule->clean_after_days;
}

bool IsCleanupRecordStale(const CleanupRecord& record, const FileFacts& file, const ResolvedFolder& folder) {
  if (!file.exists || !file.regular) return true;
  // Every fact must be known, then and now, and the same.
  if (!record.file.Known() || file.identity != record.file) return true;
  if (!record.folder.identity.Known() || record.folder.real_path.empty() || folder != record.folder) return true;
  if (record.size < 0 || file.size != record.size) return true;
  if (record.modified_ns <= 0 || file.modified_ns != record.modified_ns) return true;
  return record.changed_ns <= 0 || file.changed_ns != record.changed_ns;
}

namespace {

constexpr int64_t kDayMs = 24 * 60 * 60 * 1000;

// What a record says about failed moves can be so: none, or some with the time of the last.
bool HasSoundRetryState(const CleanupRecord& record) {
  return record.failed_attempts == 0 || (record.failed_attempts > 0 && record.failed_ms > 0);
}

}  // namespace

CleanupSweep BeginCleanupSweep(std::vector<CleanupRecord>* records, int64_t* last_sweep_ms, int64_t now_ms) {
  const int64_t previous_ms = *last_sweep_ms;
  *last_sweep_ms = now_ms;
  CleanupSweep sweep;
  sweep.now_ms = now_ms;
  if (previous_ms <= 0) return sweep;  // the first sweep there is
  if (now_ms < previous_ms) {
    for (CleanupRecord& record : *records) record.seen_ms = 0;
    return sweep;
  }
  if (now_ms - previous_ms > kMaxCleanupSweepGapMs) return sweep;
  sweep.may_move = true;
  for (CleanupRecord& record : *records) {
    if (now_ms < record.completed_ms || (record.failed_attempts > 0 && now_ms < record.failed_ms)) {
      record.seen_ms = 0;
    } else if (record.seen_ms < record.completed_ms || record.seen_ms > now_ms) {
      record.seen_ms = now_ms;
    }
  }
  return sweep;
}

bool IsCleanupDue(const CleanupRecord& record, const FileFacts& file, const ResolvedFolder& folder, const CleanupSweep& sweep) {
  if (!sweep.may_move || IsCleanupRecordStale(record, file, folder)) return false;
  if (record.clean_after_days < kMinCleanAfterDays || record.clean_after_days > kMaxCleanAfterDays) return false;
  // Every time is looked at before it is subtracted: what was stored can be anything.
  if (!HasSoundRetryState(record) || record.failed_attempts >= kMaxCleanupAttempts) return false;
  if (record.failed_attempts > 0 && (record.failed_ms > sweep.now_ms || sweep.now_ms - record.failed_ms < kDayMs)) return false;
  // No sweep saw the file before there was one: a stored time that says so, none at all among them, counts for nothing.
  if (record.completed_ms <= 0 || record.seen_ms < record.completed_ms) return false;
  return record.seen_ms <= sweep.now_ms && sweep.now_ms - record.seen_ms >= record.clean_after_days * kDayMs;
}

CleanupAction DecideCleanup(const CleanupRecord& record, const FileFacts& file, const ResolvedFolder& folder, const CleanupSweep& sweep) {
  if (IsCleanupRecordStale(record, file, folder) || !HasSoundRetryState(record) || record.failed_attempts >= kMaxCleanupAttempts) return CleanupAction::kDrop;
  return IsCleanupDue(record, file, folder, sweep) ? CleanupAction::kTrash : CleanupAction::kKeep;
}

bool AddCleanupRecord(std::vector<CleanupRecord>* records, CleanupRecord record, const FileIdentity& written) {
  // What is at the path now is the file that was written, or nothing is known about it.
  if (record.file != written) return false;
  // Complete is what a later sweep could match: the facts of the record itself, taken as the file's own.
  const FileFacts own{true, true, record.file, record.size, record.modified_ns, record.changed_ns};
  if (record.path.empty() || record.rule_id.empty() || record.completed_ms <= 0 || IsCleanupRecordStale(record, own, record.folder)) return false;
  record.seen_ms = 0;
  record.failed_attempts = 0;
  record.failed_ms = 0;
  std::erase_if(*records, [&record](const CleanupRecord& old) { return old.path == record.path; });
  records->push_back(std::move(record));
  while (records->size() > kMaxCleanupRecords) {
    records->erase(std::min_element(records->begin(), records->end(), [](const CleanupRecord& a, const CleanupRecord& b) { return a.completed_ms < b.completed_ms; }));
  }
  return true;
}

bool NoteCleanupFailure(CleanupRecord* record, int64_t now_ms) {
  ++record->failed_attempts;
  record->failed_ms = now_ms;
  return record->failed_attempts < kMaxCleanupAttempts;
}

}  // namespace crescent::config
