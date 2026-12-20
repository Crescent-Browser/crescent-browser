// Copyright 2026 Crescent Authors. MIT License.
// One scanner for every template in the config files (docs/plans/v0.2/files-and-rules.md 0.6). FillCommandUrl stays and calls FillTemplate.
//
// {secret:NAME} is reserved: it is refused, with "secrets come with Step 5's secrets work". The key `secrets` on an entry is reserved the same way.
// There is no {selection} and no page text. A value put into an argument is not split and not escaped, and it is cut at its first NUL.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace crescent::config {

inline constexpr char kSecretsMessage[] = "secrets come with Step 5's secrets work";
inline constexpr char kReservedSecretsKey[] = "secrets";
inline constexpr char kBareProgramMessage[] = "write the full path, or name it in local/paths.toml";
inline constexpr char kArgv0PlaceholderMessage[] = "the program takes no placeholder except a leading {path:name}";

inline constexpr size_t kMaxTemplateArgs = 32;
inline constexpr size_t kMaxTemplateArgBytes = 4096;

enum class PlaceholderKind {
  kQuery, kUrl, kHost, kTitle, kSpace, kDate, kTime, kValue, kLabel,
  kPath, kHome, kDownloads, kDocuments, kDesktop, kSecret,
  kName, kSite,  // a download rule's name only: elsewhere {name} and {site} are not placeholders at all
};

struct PlaceholderUse {
  PlaceholderKind kind = PlaceholderKind::kQuery;
  std::string name;  // the place name, or the secret's name; empty for the others
  size_t begin = 0;  // byte offset of '{'
  size_t end = 0;    // one past '}'
};

// Which placeholders this text may hold. `places_at_start`: {path:name} and the folder words may only begin the text. `url_host`: no brace between // and the first /.
struct TemplateAllow {
  bool query = false;
  bool url = false;
  bool host = false;
  bool title = false;
  bool space = false;
  bool date = false;
  bool time = false;
  bool value = false;
  bool label = false;
  bool path = false;
  bool folders = false;
  bool name = false;
  bool site = false;
  bool places_at_start = false;
  bool url_host = false;
};

// Why a text was refused. The sentence in `problem` is for a person; a caller that words the refusal its own way reads this and `name`.
enum class TemplateProblemKind {
  kNone,
  kHostBrace,       // a brace between // and the first /
  kStrayClose,      // a } with no { before it
  kUnclosed,        // a { with no } after it
  kNotAPlaceholder, // {name}: not a placeholder at all
  kNotHere,         // {name}: a placeholder, but not in this kind of text
  kSecret,          // {secret:NAME}: reserved
  kPlaceName,       // {path:name} with a name that is not a place name
  kPlaceAtStart,    // a place after the start of a path
};

struct TemplateScan {
  std::vector<PlaceholderUse> placeholders;
  std::string problem;  // empty when the text is allowed
  TemplateProblemKind kind = TemplateProblemKind::kNone;
  std::string name;  // what was between the braces, for kNotAPlaceholder, kNotHere and kPlaceName
};

// The sets from 0.6. A command URL and a provider's open URL check the host. A run allows the page, the date and a leading place.
TemplateAllow CommandUrlAllow();
TemplateAllow CommandRunAllow();
TemplateAllow ProviderRunAllow();
TemplateAllow ProviderOpenAllow();
TemplateAllow DownloadNameAllow();  // {name}, {date}, {time}, {site} and {host}

TemplateScan ScanTemplate(std::string_view text, const TemplateAllow& allowed);

// Values that are set, even to empty, replace their placeholder. One that is not set is left as written, so {title} survives FillCommandUrl.
// `paths` is the place name and the text to put in its stead (already decided; this does not look a place up).
struct TemplateValues {
  std::optional<std::string> query;
  std::optional<std::string> url;
  std::optional<std::string> host;
  std::optional<std::string> title;
  std::optional<std::string> space;
  std::optional<std::string> date;
  std::optional<std::string> time;
  std::optional<std::string> value;
  std::optional<std::string> label;
  std::optional<std::string> home;
  std::optional<std::string> downloads;
  std::optional<std::string> documents;
  std::optional<std::string> desktop;
  std::optional<std::string> name;  // {name} and {site}: a download rule's name
  std::optional<std::string> site;
  std::vector<std::pair<std::string, std::string>> paths;
};

// One pass. A value is copied up to its first NUL and is not scanned again, so a value that itself contains {query} is left as text.
std::string FillTemplate(std::string_view text, const TemplateValues& values);

struct FilledArgs {
  bool ok = false;
  std::vector<std::string> args;
  std::string problem;
  // When the scanner refused an element: what it found, as TemplateScan says it, so a caller words the refusal its own way.
  TemplateProblemKind kind = TemplateProblemKind::kNone;
  std::string name;
};

// How the limit of kMaxTemplateArgBytes is counted for one argument. A file is read before anything is typed or chosen, so it counts the bytes the argument is written
// with outside its placeholders (kLiteral: 4090 bytes and {query} is fine, as the text that fills {query} is not known yet). The runner counts the text it filled (kFilled,
// the default): that is the limit that holds when a program starts.
enum class ArgumentLength { kFilled, kLiteral };

// Each element is one argument. argv[0] takes no placeholder except a leading {path:name}. More than 32 arguments, or one longer than 4096 bytes (counted as `length`
// says), refuses the run.
FilledArgs FillArguments(const std::vector<std::string>& argv, const TemplateValues& values, const TemplateAllow& element_allow, ArgumentLength length = ArgumentLength::kFilled);

}  // namespace crescent::config
