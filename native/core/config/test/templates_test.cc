// Copyright 2026 Crescent Authors. MIT License.
// Tests for templates.h, and that FillCommandUrl still fills a URL the way it did.
#include <cstdio>
#include <string>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/templates.h"

using crescent::config::CommandRunAllow;
using crescent::config::CommandUrlAllow;
using crescent::config::DownloadNameAllow;
using crescent::config::FillArguments;
using crescent::config::FillCommandUrl;
using crescent::config::FillTemplate;
using crescent::config::ProviderOpenAllow;
using crescent::config::ProviderRunAllow;
using crescent::config::ScanTemplate;
using crescent::config::TemplateAllow;
using crescent::config::TemplateScan;
using crescent::config::TemplateValues;
using crescent::config::kArgv0PlaceholderMessage;
using crescent::config::kMaxTemplateArgBytes;
using crescent::config::kMaxTemplateArgs;
using crescent::config::kSecretsMessage;

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

void CheckEq(const std::string& got, const std::string& want, const std::string& what) {
  Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\"");
}

TemplateValues Values() {
  TemplateValues values;
  values.query = "q";
  values.url = "https://example.com/a";
  values.host = "example.com";
  values.title = "Hello";
  values.space = "Work";
  values.date = "2026-12-13";
  values.time = "141502";
  values.value = "ABC-1";
  values.label = "Fix";
  values.home = "/Users/example";
  values.downloads = "/Users/example/Downloads";
  values.paths = {{"notes", "/Users/example/Documents/Notes"}};
  return values;
}

void Scan() {
  const TemplateScan url = ScanTemplate("https://example.com/{query}?u={url}&h={host}", CommandUrlAllow());
  Check(url.problem.empty() && url.placeholders.size() == 3, "a URL's three placeholders");
  const TemplateScan host = ScanTemplate("https://{host}/x", CommandUrlAllow());
  CheckEq(host.problem, "a placeholder cannot sit in the host", "no placeholder in the host");
  const TemplateScan path_host = ScanTemplate("https://example.com/{host}", CommandUrlAllow());
  Check(path_host.problem.empty(), "a host placeholder in the path is allowed");
  const TemplateScan secret = ScanTemplate("https://example.com/{secret:TOKEN}", CommandUrlAllow());
  CheckEq(secret.problem, kSecretsMessage, "{secret:NAME} is reserved");
  CheckEq(std::string(kSecretsMessage), "secrets come with Step 5's secrets work", "the reserved sentence");
  const TemplateScan open_brace = ScanTemplate("https://example.com/{query", CommandUrlAllow());
  CheckEq(open_brace.problem, "a { with no } after it", "an unclosed brace");
  const TemplateScan close_brace = ScanTemplate("https://example.com/}", CommandUrlAllow());
  CheckEq(close_brace.problem, "a } with no { before it", "a stray brace");
  const TemplateScan unknown = ScanTemplate("{selection}", CommandUrlAllow());
  Check(unknown.problem.find("not a placeholder") != std::string::npos, "there is no {selection}");

  const TemplateScan run = ScanTemplate("{downloads}/notes-{date}", CommandRunAllow());
  Check(run.problem.empty() && run.placeholders.size() == 2, "a place at the start and a date");
  const TemplateScan late = ScanTemplate("save {downloads}", CommandRunAllow());
  CheckEq(late.problem, "a place is only at the start of a path", "a place that is not at the start");
  const TemplateScan provider = ScanTemplate("{url}", ProviderRunAllow());
  Check(provider.problem.find("not a placeholder here") != std::string::npos, "a provider run allows {query} only");
  Check(ScanTemplate("{query}", ProviderRunAllow()).problem.empty(), "a provider run allows {query}");
  Check(ScanTemplate("https://x/{value}", ProviderOpenAllow()).problem.empty(), "a provider open allows {value}");
  CheckEq(ScanTemplate("https://{value}/x", ProviderOpenAllow()).problem, "a placeholder cannot sit in the host", "a provider open refuses a placeholder in the host");
  Check(ScanTemplate("{label}", ProviderOpenAllow()).problem.empty() && ScanTemplate("{url}", ProviderOpenAllow()).problem.find("here") != std::string::npos,
        "a provider open does not take the page");
  Check(ScanTemplate("invoice-{date}-{time}", DownloadNameAllow()).problem.empty(), "a download name allows the date and the time");
  Check(!ScanTemplate("{query}", DownloadNameAllow()).problem.empty(), "a download name does not allow {query}");
  Check(ScanTemplate("{name}-{site}-{host}", DownloadNameAllow()).problem.empty(), "a download name allows the name, the site and the host");
  for (const char* text : {"{name}", "{site}"}) {
    const auto scan = ScanTemplate(text, crescent::config::CommandRunAllow());
    Check(scan.kind == crescent::config::TemplateProblemKind::kNotAPlaceholder, "{name} and {site} are not placeholders of a command");
    CheckEq(scan.problem, std::string(text) + " is not a placeholder", "and are said as any other word is");
  }
  const TemplateScan bad_place = ScanTemplate("{path:Finance}/x", CommandRunAllow());
  Check(bad_place.problem.find("not a place name") != std::string::npos, "{path:Finance} is not a place name");
}

void Fill() {
  const TemplateValues values = Values();
  CheckEq(FillTemplate("https://e.com/{query}", values), "https://e.com/q", "{query}");
  CheckEq(FillTemplate("{downloads}/n-{date}", values), "/Users/example/Downloads/n-2026-12-13", "a folder word and a date");
  CheckEq(FillTemplate("{path:notes}/2026", values), "/Users/example/Documents/Notes/2026", "{path:name}");
  CheckEq(FillTemplate("{path:missing}", values), "{path:missing}", "an unknown place is left as written");
  CheckEq(FillTemplate("x{query}y", values), "xqy", "the value is put inside the argument");
  TemplateValues nul = values;
  nul.query = std::string("a\0b", 3);
  CheckEq(FillTemplate("x{query}y", nul), "xay", "a value is cut at its first NUL");
  TemplateValues once = values;
  once.query = "{url}";
  CheckEq(FillTemplate("{query}", once), "{url}", "one pass: the filled text is not filled again");
  CheckEq(FillCommandUrl("https://e.com/{query}", "{url}", "U", "H"), "https://e.com/{url}", "FillCommandUrl does not fill twice");
  CheckEq(FillCommandUrl("https://e.com/{title}", "Q", "U", "H"), "https://e.com/{title}", "FillCommandUrl leaves {title}");
  CheckEq(FillCommandUrl("https://e.com/{host}/{host}?{query}#{url}", "Q", "U", "H"), "https://e.com/H/H?Q#U", "FillCommandUrl still fills every placeholder");

  std::vector<std::string> argv = {"{path:notes}", "{title}", "plain"};
  const crescent::config::FilledArgs args = FillArguments(argv, values, CommandRunAllow());
  Check(args.ok && args.args.size() == 3 && args.args[0] == "/Users/example/Documents/Notes" && args.args[1] == "Hello" && args.args[2] == "plain", "each element stays one argument");
  const crescent::config::FilledArgs home = FillArguments({"{home}/bin"}, values, CommandRunAllow());
  Check(!home.ok && home.problem == kArgv0PlaceholderMessage, "argv[0] refuses a folder word");
  const crescent::config::FilledArgs query = FillArguments({"{query}"}, values, CommandRunAllow());
  CheckEq(query.problem, kArgv0PlaceholderMessage, "argv[0] refuses {query}");
  const crescent::config::FilledArgs secret = FillArguments({"echo", "{secret:TOKEN}"}, values, CommandRunAllow());
  CheckEq(secret.problem, kSecretsMessage, "a later argument still reserves {secret:NAME}");
  const crescent::config::FilledArgs leading = FillArguments({"{path:notes}/bin"}, values, CommandRunAllow());
  Check(leading.ok && leading.args.size() == 1 && leading.args[0] == "/Users/example/Documents/Notes/bin", "a leading {path:name} on argv[0]");

  std::vector<std::string> many(kMaxTemplateArgs, "a");
  Check(FillArguments(many, values, CommandRunAllow()).ok, "32 arguments");
  many.push_back("a");
  const crescent::config::FilledArgs too_many = FillArguments(many, values, CommandRunAllow());
  CheckEq(too_many.problem, "has 33 arguments; at most 32 are allowed", "33 arguments");
  const crescent::config::FilledArgs long_arg = FillArguments({std::string(kMaxTemplateArgBytes + 1, 'a')}, values, CommandRunAllow());
  CheckEq(long_arg.problem, "an argument is longer than 4096 bytes", "4097 bytes");
  Check(FillArguments({std::string(kMaxTemplateArgBytes, 'a')}, values, CommandRunAllow()).ok, "4096 bytes");
  // A file is read before anything is filled in: it counts the bytes outside the placeholders. The runner counts what it filled.
  using crescent::config::ArgumentLength;
  const std::string head(kMaxTemplateArgBytes - 6, 'a');
  Check(FillArguments({"/bin/echo", head + "{query}"}, crescent::config::TemplateValues(), CommandRunAllow(), ArgumentLength::kLiteral).ok, "literal: 4,090 bytes and {query} (4,097 written)");
  Check(FillArguments({"/bin/echo", std::string(kMaxTemplateArgBytes, 'a') + "{query}{title}"}, crescent::config::TemplateValues(), CommandRunAllow(), ArgumentLength::kLiteral).ok,
        "literal: 4,096 bytes and two placeholders");
  CheckEq(FillArguments({"/bin/echo", std::string(kMaxTemplateArgBytes + 1, 'a') + "{query}"}, crescent::config::TemplateValues(), CommandRunAllow(), ArgumentLength::kLiteral).problem,
          "an argument is longer than 4096 bytes", "literal: 4,097 bytes and {query}");
  CheckEq(FillArguments({"/bin/echo", head + "{query}"}, crescent::config::TemplateValues(), CommandRunAllow()).problem, "an argument is longer than 4096 bytes",
          "the default counts the text as it is: 4,090 bytes and a {query} left as written are 4,097");
  crescent::config::TemplateValues ten = values;
  ten.query = "0123456789";
  CheckEq(FillArguments({"/bin/echo", head + "{query}"}, ten, CommandRunAllow()).problem, "an argument is longer than 4096 bytes", "filled: 4,090 bytes and a 10-byte query");
  crescent::config::TemplateValues six = values;
  six.query = "012345";
  Check(FillArguments({"/bin/echo", head + "{query}"}, six, CommandRunAllow()).ok, "filled: 4,090 bytes and a 6-byte query is 4,096");
  CheckEq(FillArguments({"/bin/echo", head + "{query}"}, ten, CommandRunAllow(), ArgumentLength::kLiteral).problem, "", "literal: what fills the placeholder is not counted");
}

}  // namespace

int main() {
  Scan();
  Fill();
  std::printf("templates: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
