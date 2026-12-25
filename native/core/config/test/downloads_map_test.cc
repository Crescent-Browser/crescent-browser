// Copyright 2026 Crescent Authors. MIT License.
// Tests for downloads.toml (downloads_map.h): each key and limit of a rule with the other tables still applying, every warning word for word, order and the local file,
// matching, every folder refusal for macOS, Linux and Windows paths, names with hostile values, the plan of one download, the open decision for each danger state and
// kind of file, the cleanup decision, and the shipped default file (the argument). Nothing here reads or writes a folder of this computer: every path is text.
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "native/core/config/commands_map.h"  // ShownText
#include "native/core/config/downloads_map.h"
#include "native/core/config/loader.h"
#include "native/core/config/program_rules.h"
#include "native/core/config/reset.h"
#include "native/core/config/safe_mode.h"
#include "native/core/config/templates.h"
#include "native/core/config/toml.h"
#include "native/core/config/secrets.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;
const char* g_section = "";

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section, what.c_str());
  }
}
void CheckEq(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\""); }

Value ParseOrDie(const std::string& text) {
  ParseResult result = Parse(text);
  if (!result.ok) {
    std::fprintf(stderr, "test document does not parse: %s\n", result.error.message.c_str());
    ++g_failures;
  }
  return result.value;
}

DownloadsResolved Resolve(const std::string& text, const PlaceInputs* places = nullptr) { return ResolveDownloads(ParseOrDie(text), PatternNormalizer(), places); }

std::string Joined(const std::vector<std::string>& lines) {
  std::string out;
  for (const std::string& line : lines) out += (out.empty() ? "" : " | ") + line;
  return out;
}

std::string Ids(const DownloadsResolved& r) {
  std::string out;
  for (const DownloadRule& rule : r.rules) out += (out.empty() ? "" : " ") + rule.id;
  return out;
}

std::string Table(const std::string& lines) { return "[download.x]\n" + lines; }
const std::string kGood = "type = \"pdf\"\nfolder = \"{downloads}/Papers\"\n";

void Refused(const std::string& lines, const std::string& warning) {
  const DownloadsResolved r = Resolve(Table(lines));
  Check(r.rules.empty(), "no rule is kept for " + lines);
  CheckEq(Joined(r.warnings), "download.x: " + warning, "the warning for " + lines);
}

// A table that reads cleanly with no warning.
DownloadRule Kept(const std::string& lines) {
  const DownloadsResolved r = Resolve(Table(lines));
  Check(r.warnings.empty(), "no warning for " + lines + ", got \"" + Joined(r.warnings) + "\"");
  Check(r.rules.size() == 1, "one rule for " + lines);
  return r.rules.empty() ? DownloadRule() : r.rules[0];
}

PlaceInputs Places(Os os = Os::kMac) {
  PlaceInputs places;
  places.os = os;
  places.home = "/Users/me";
  places.downloads = "/Users/me/Downloads";
  places.documents = "/Users/me/Documents";
  places.desktop = "/Users/me/Desktop";
  places.config_folder = "/Users/me/.config/crescent";
  places.paths = {{"finance", "/Volumes/Work/Finance"}, {"preview", "/System/Applications/Preview.app"}, {"notes", "~/Documents/Notes"}, {"dot", "~/.hidden"}};
  return places;
}

DownloadSubject Subject(const std::string& file_name) {
  DownloadSubject subject;
  subject.page_host = "www.mybank.com";
  subject.file_host = "files.cdn.example";
  subject.site = "mybank.com";
  // As Chromium splits a name: the last extension, ".tar.gz" as one, and none for a name that only starts with a dot.
  size_t dot = file_name.rfind('.');
  if (dot == std::string::npos || dot == 0) dot = file_name.size();
  if (file_name.ends_with(".tar.gz") && dot > 4) dot -= 4;
  subject.file_stem = file_name.substr(0, dot);
  subject.file_extension = file_name.substr(dot);
  subject.profile = "Personal";
  subject.date = "2026-12-13";
  subject.time = "141502";
  subject.off_the_record = false;
  return subject;
}

// The id of the rule that wins, or "-".
std::string Winner(const DownloadsResolved& rules, const DownloadSubject& subject) {
  const std::optional<DownloadPlan> plan = PlanDownload(rules, subject, Places());
  return plan ? plan->rule_id : "-";
}

bool Matches(const std::string& conditions, const DownloadSubject& subject) {
  const DownloadsResolved r = Resolve(Table(conditions + "clean_after_days = 1\n"));
  Check(r.rules.size() == 1, "the conditions read: " + conditions + " " + Joined(r.warnings));
  return Winner(r, subject) == "x";
}

// ---- The file ----

void Lists() {
  g_section = "lists";
  bool listed = false;
  for (const char* known : kKnownFiles) listed = listed || std::string(known) == kDownloadsFileName;
  Check(listed && std::string(kDownloadsFileName) == "downloads.toml" && IsKnownFile("downloads.toml"), "kKnownFiles lists downloads.toml");
  Check(FormatOfFile("downloads.toml") == FileFormat::kToml && HasLocalOverlay("downloads.toml") && OverlayKindKey("downloads.toml") == "download", "a TOML file with a local twin");
  Check(HasExample("downloads.toml"), "it has a shipped example");
  Check(IsSafeModeFirstName("downloads.toml"), "safe mode always lists it");
  Check(DeclaresPrograms("downloads.toml") && DeclaresPrograms("local/downloads.toml"), "open_with can name a program, so the file declares programs");
}

void Keys() {
  g_section = "keys";
  const DownloadRule all = Kept("site = [\"MyBank.com\", \"example.org\"]\ntype = [\"PDF\", \"tar.gz\", \"image\"]\nfolder = \"{path:finance}/sub\"\nname = \"{date}-{name}\"\n"
                                "open_with = \"{path:preview}\"\nclean_after_days = 7\norder = -3\nprofile = \" Personal \"\n");
  CheckEq(all.id, "x", "the id is the table's name");
  CheckEq(Joined(all.sites), "mybank.com | example.org", "sites are normalized");
  CheckEq(Joined(all.types), "pdf | tar.gz | image", "types are lower case");
  CheckEq(all.folder, "{path:finance}/sub", "folder as written");
  CheckEq(all.name, "{date}-{name}", "name as written");
  CheckEq(all.open_with, "{path:preview}", "open_with as written");
  Check(all.clean_after_days == 7 && all.order == -3, "days and order");
  CheckEq(all.profile, "Personal", "profile is trimmed");
  Check(!all.local_only, "a place is not local only");
  Check(Kept("type = \"pdf\"\nfolder = \"/Users/me/x\"\n").local_only, "a full path is local only");
  Check(Kept("type = \"pdf\"\nfolder = \"C:\\\\x\"\n").local_only, "a Windows full path is local only");
  Check(!Kept("type = \"pdf\"\nfolder = \"~/x\"\n").local_only, "~/ is not");
  Kept("type = \"pdf\"\nfolder = \"{home}\"\n");
  Kept("type = \"pdf\"\nfolder = \"{documents}/a b/c\"\n");
  Kept("type = \"pdf\"\nfolder = \"{desktop}\"\n");
  Kept("site = \"a.com\"\nname = \"{name} {time} {site} {host} {date}\"\n");
  Kept("site = \"a.com\"\nopen_with = \"default\"\n");
  Kept("site = \"a.com\"\nclean_after_days = 1\n");
  Kept("site = \"a.com\"\nclean_after_days = 365\n");

  // The normalizer of the browser is used when there is one.
  const DownloadsResolved normalized = ResolveDownloads(ParseOrDie(Table("site = \"https://www.a.com/x\"\nname = \"n\"\n")),
                                                        [](LinkMatch match, std::string_view) -> std::optional<std::string> {
                                                          if (match != LinkMatch::kSite) return std::nullopt;
                                                          return std::string("a.com");
                                                        });
  Check(normalized.rules.size() == 1 && Joined(normalized.rules[0].sites) == "a.com", "the normalizer's answer is the pattern");

  g_section = "sites by the browser's parser";
  // What the browser's parser answers for each spelling.
  const std::vector<std::pair<std::string, std::string>> parsed = {
      {"192.0.2.010", "192.0.2.8"},
      {"0x7f.1", "127.0.0.1"},
      {"3232235521", "192.168.0.1"},
      {"http://0300.0.2.1/x", "192.0.2.1"},
      {"%31%39%32.0.2.8", "192.0.2.8"},
      {"\xEF\xBC\x91\xEF\xBC\x99\xEF\xBC\x92.0.2.8", "192.0.2.8"},
      {"192\xE3\x80\x82" "0\xE3\x80\x82" "2\xE3\x80\x82" "8", "192.0.2.8"},
      {"[::ffff:192.0.2.010]", "[::ffff:c000:208]"},
      {"[::ffff:0xc0.0.2.1]", "[::ffff:c000:201]"},
      {"192.0.2.8", "192.0.2.8"},
      {"https://192.0.2.8:443/x", "192.0.2.8"},
      {"192.0.2.8.", "192.0.2.8"},
      {"[::ffff:192.0.2.1]", "[::ffff:c000:201]"},
      {"[2001:DB8:0::1]", "[2001:db8::1]"},
      {"https://192.0.2.8:000443/x", "192.0.2.8"},
      {"https://[::ffff:192.0.2.1]:000443/x", "[::ffff:c000:201]"},
      // The browser has judged the port: whatever it reads here, only the host is looked at again.
      {"https://192.0.2.8:65536/x", "192.0.2.8"},
      {"GitHub.com", "github.com"},
      {"b\xC3\xBC" "cher.example", "xn--bcher-kva.example"},
  };
  const PatternNormalizer browser = [&parsed](LinkMatch, std::string_view text) -> std::optional<std::string> {
    for (const auto& [written, answer] : parsed) {
      if (written == text) return answer;
    }
    return std::nullopt;
  };
  for (size_t i = 0; i < parsed.size(); ++i) {
    const bool taken = i >= 9;
    const DownloadsResolved by_browser = ResolveDownloads(ParseOrDie(Table("site = '" + parsed[i].first + "'\nname = \"n\"\n")), browser);
    if (taken) {
      Check(by_browser.rules.size() == 1 && Joined(by_browser.rules[0].sites) == parsed[i].second, "taken as the browser writes it: " + parsed[i].first);
    } else {
      Check(by_browser.rules.empty() && by_browser.warnings.size() == 1, "not an address written in full: " + parsed[i].first);
    }
  }
  for (const std::string bad : {"192.0.2.010", "0x7f.1", "[::ffff:192.0.2.010]", "[::ffff:0xc0.0.2.1]", "3232235521", "https://192.0.2.010:000443/x"}) {
    Refused("site = '" + bad + "'\nname = \"n\"\n", "\"" + bad + "\" isn't a site; write a domain such as github.com");
  }

  g_section = "warnings";
  Refused("folder = \"~/x\"\n", "needs site or type");
  Refused("type = \"pdf\"\n", "needs folder, name, open_with or clean_after_days");
  Refused(kGood + "colour = 1\n", "unknown key \"colour\"; use site, type, folder, name, open_with, clean_after_days, order and profile");
  Refused("site = 4\nname = \"n\"\n", "site must be text in quotes, or a list of them");
  Refused("site = [\"a.com\", 4]\nname = \"n\"\n", "site must be text in quotes, or a list of them");
  Refused("site = []\nname = \"n\"\n", "site is empty");
  Refused("site = \"  \"\nname = \"n\"\n", "site is empty");
  Refused("site = \"a b.com\"\nname = \"n\"\n", "\"a b.com\" isn't a site; write a domain such as github.com");
  std::string sites = "site = [";
  for (int i = 0; i < 10; ++i) sites += "\"s" + std::to_string(i) + ".com\",";
  Kept(sites + "]\nname = \"n\"\n");
  Refused(sites + "\"s10.com\"]\nname = \"n\"\n", "site lists more than 10 sites");
  g_section = "sites";
  const auto site = [](const std::string& written, const std::string& want) { CheckEq(Joined(Kept("site = '" + written + "'\nname = \"n\"\n").sites), want, written); };
  site("GitHub.com", "github.com");
  site("https://www.GitHub.com:443/x?y#z", "github.com");
  site("http://a.com", "a.com");
  site("a.com/path", "a.com");
  site("a.com:", "a.com");
  site("a.com:65535", "a.com");
  // A port may be padded with zeros, as in the browser.
  site("https://192.0.2.8:000443/x", "192.0.2.8");
  site("a.com:0000065535", "a.com");
  site("a.com:000", "a.com");
  site("[::1]:000443", "[::1]");
  site("www.www.a.com", "a.com");
  site("www.com", "www.com");
  site("sub.www.a.com", "sub.www.a.com");
  site("a_b.a-b.com.", "a_b.a-b.com");
  site("localhost", "localhost");
  site("b\xC3\xBC" "cher.example", "b\xC3\xBC" "cher.example");
  site("192.0.2.8", "192.0.2.8");
  site("0.0.0.0", "0.0.0.0");
  site("10.200.255.1", "10.200.255.1");
  site("[2001:db8::1]", "[2001:db8::1]");
  site("[::1]:8080", "[::1]");
  site("[::]", "[::]");
  site("[1:2:3:4:5:6:7:8]", "[1:2:3:4:5:6:7:8]");
  site("[::ffff:192.0.2.1]", "[::ffff:192.0.2.1]");
  site(std::string(63, 'a') + ".com", std::string(63, 'a') + ".com");
  for (const std::string bad : {"a..b", ".a.com", "a.com..", "-a.com", "a-.com", "a.-b.com", "*.a.com", "a!.com", "a%20b.com", "a,b.com", "user@a.com", "ftp://a.com",
                                "file:///x", "https://", "a.com:x", "a.com:65536", "a.com:0000065536", "a.com:100000", "a.com:00x", "1.2.3", "1.2.3.4.5", "1.2.3.256",
                                "192.0.2.09", "192.0.2.010", "192.0.2.00", "01.2.3.4", "1.02.3.4", "[::ffff:192.0.2.09]", "0x7f.1", "a.0x1", "a.123", "[::1", "[::1]x", "[1:2]", "[:::]",
                                "[1::2::3]", "[12345::]", "[g::]", "[1:2:3:4:5:6:7:8:9]", "[1:2:3:4::5:6:7:8]", "[1.2.3.4::]", "a[::1]"}) {
    Refused("site = '" + bad + "'\nname = \"n\"\n", "\"" + bad + "\" isn't a site; write a domain such as github.com");
  }
  Refused("site = \"" + std::string(64, 'a') + ".com\"\nname = \"n\"\n", "\"" + ShownText(std::string(64, 'a') + ".com") + "\" isn't a site; write a domain such as github.com");
  g_section = "warnings";
  std::string long_site;
  for (int i = 0; i < 4; ++i) long_site += std::string(60, 'a') + ".";
  long_site += "com";
  Refused("site = \"" + long_site + "\"\nname = \"n\"\n", "\"" + ShownText(long_site) + "\" isn't a site; write a domain such as github.com");
  std::string types = "type = [";
  for (int i = 0; i < 20; ++i) types += "\"t" + std::to_string(i) + "\",";
  Kept(types + "]\nname = \"n\"\n");
  Refused(types + "\"t20\"]\nname = \"n\"\n", "type lists more than 20 types");
  const std::string not_type = " isn't a file type; write an extension without the dot, such as pdf, or image, video, audio, archive, document or installer";
  Refused("type = \".pdf\"\nname = \"n\"\n", "\".pdf\"" + not_type);
  Refused("type = \"pdf.\"\nname = \"n\"\n", "\"pdf.\"" + not_type);
  Refused("type = \"a b\"\nname = \"n\"\n", "\"a b\"" + not_type);
  Refused("type = \"a/b\"\nname = \"n\"\n", "\"a/b\"" + not_type);
  Refused("type = \"abcdefghijklmnopqrstu\"\nname = \"n\"\n", "\"abcdefghijklmnopqrstu\"" + not_type);
  Refused("type = 3\nname = \"n\"\n", "type must be text in quotes, or a list of them");
  Refused("type = []\nname = \"n\"\n", "type is empty");

  Refused("type = \"pdf\"\nfolder = 3\n", "folder must be text in quotes");
  Refused("type = \"pdf\"\nfolder = \" \"\n", "folder is empty");
  Refused("type = \"pdf\"\nfolder = \"~/a\\nb\"\n", "folder has a line break or another control character");
  Refused("type = \"pdf\"\nfolder = \"~/a/../b\"\n", "folder cannot contain ..");
  Refused("type = \"pdf\"\nfolder = \"{downloads}/..\"\n", "folder cannot contain ..");
  Refused("type = \"pdf\"\nfolder = \"C:\\\\a\\\\..\\\\b\"\n", "folder cannot contain ..");
  const std::string forms = "folder must start with ~/, {path:name}, {home}, {downloads}, {documents} or {desktop}, or be a full path";
  Refused("type = \"pdf\"\nfolder = \"Papers\"\n", forms);
  Refused("type = \"pdf\"\nfolder = \"~\"\n", forms);
  Refused("type = \"pdf\"\nfolder = \"{downloads}x\"\n", forms);
  Refused("type = \"pdf\"\nfolder = \"{date}/x\"\n", forms);
  Refused("type = \"pdf\"\nfolder = \"{path:No}\"\n", forms);
  Refused("type = \"pdf\"\nfolder = \"{downloads\"\n", forms);
  Refused("type = \"pdf\"\nfolder = \"~/x/{date}\"\n", "folder takes a placeholder only at its start");
  Refused("type = \"pdf\"\nfolder = \"{downloads}/{site}\"\n", "folder takes a placeholder only at its start");

  Refused("type = \"pdf\"\nname = 3\n", "name must be text in quotes");
  Refused("type = \"pdf\"\nname = \"\"\n", "name is empty");
  Kept("type = \"pdf\"\nname = \"" + std::string(200, 'n') + "\"\n");
  Refused("type = \"pdf\"\nname = \"" + std::string(201, 'n') + "\"\n", "name is longer than 200 bytes");
  Refused("type = \"pdf\"\nname = \"bank/{name}\"\n", "name is a file name and cannot hold / or \\; set the folder with folder");
  Refused("type = \"pdf\"\nname = \"a\\\\b\"\n", "name is a file name and cannot hold / or \\; set the folder with folder");
  Refused("type = \"pdf\"\nname = \"{url}\"\n", "name: {url} is not a placeholder here; use {name}, {date}, {time}, {site} and {host}");
  Refused("type = \"pdf\"\nname = \"{nom}\"\n", "name: {nom} is not a placeholder here; use {name}, {date}, {time}, {site} and {host}");
  Refused("type = \"pdf\"\nname = \"{name\"\n", "name: a { with no } after it");
  Refused("type = \"pdf\"\nname = \"a}\"\n", "name: a } with no { before it");
  Refused("type = \"pdf\"\nname = \"{secret:K}\"\n", std::string("name: ") + kSecretTemplateMessage);

  const std::string open = "open_with must be \"default\" or {path:name}";
  Refused("type = \"pdf\"\nopen_with = \"Preview\"\n", open);
  Refused("type = \"pdf\"\nopen_with = \"/usr/bin/open\"\n", open);
  Refused("type = \"pdf\"\nopen_with = \"{path:a}/b\"\n", open);
  Refused("type = \"pdf\"\nopen_with = \"{path:}\"\n", open);
  Refused("type = \"pdf\"\nopen_with = true\n", "open_with must be text in quotes");

  const std::string days = "clean_after_days must be a whole number from 1 to 365";
  Refused("type = \"pdf\"\nclean_after_days = 0\n", days);
  Refused("type = \"pdf\"\nclean_after_days = 366\n", days);
  Refused("type = \"pdf\"\nclean_after_days = \"7\"\n", days);
  Refused("type = \"pdf\"\nclean_after_days = 1.5\n", days);
  Refused(kGood + "order = \"1\"\n", "order must be a whole number");
  Refused(kGood + "profile = 1\n", "profile must be text in quotes");
  Refused(kGood + "profile = \" \"\n", "profile is empty; leave it out to apply the rule to every Profile");
  Refused(kGood + "profile = \"" + std::string(769, 'p') + "\"\n", "profile is longer than 768 bytes");

  CheckEq(Joined(Resolve("[download.Bank]\n" + kGood).warnings),
          "download.Bank: the id must be lowercase letters, digits, - and _, starting with a letter or digit, at most 48 bytes", "a bad id");
  CheckEq(Joined(Resolve("[download]\nx = 1\n").warnings), "download.x: isn't a table; write it as [download.x]", "not a table");
  CheckEq(Joined(Resolve("download = 1\n").warnings), "download must be written as [download.<id>] tables, one for each rule", "download is not a table");
  CheckEq(Joined(Resolve("[[download]]\n" + kGood).warnings), "download must be written as [download.<id>] tables, one for each rule", "an array of tables");
  const DownloadsResolved stray = Resolve("[downloads.x]\n" + kGood + "[download.y]\n" + kGood);
  CheckEq(Joined(stray.warnings), "\"downloads\" isn't a downloads.toml key; write each rule as a [download.<id>] table", "a stray key");
  CheckEq(Ids(stray), "y", "the rest of the file applies");
  const DownloadsResolved mixed = Resolve("[download.a]\n" + kGood + "[download.b]\ntype = \"pdf\"\n[download.c]\n" + kGood);
  CheckEq(Ids(mixed), "a c", "a bad table is ignored on its own");
}

void Limits() {
  g_section = "limits";
  std::string many;
  for (int i = 0; i < 103; ++i) many += "[download.r" + std::to_string(i) + "]\n" + kGood + (i == 101 ? "order = -5\n" : "");
  const DownloadsResolved r = Resolve(many);
  Check(r.rules.size() == 100 && kMaxDownloadRules == 100, "100 rules are used");
  CheckEq(Joined(r.dropped), "r100 | r101 | r102", "and the others named");
  Check(r.Find("r99") != nullptr && r.Find("r100") == nullptr && r.Find("r101") == nullptr, "the first 100 of the file, whatever their order");
  CheckEq(Joined(r.warnings), "only the first 100 rules are used; the other 3 are ignored", "the rest are said");
  std::string bad;
  for (int i = 0; i < 25; ++i) bad += "[download.r" + std::to_string(i) + "]\n";
  const DownloadsResolved warned = Resolve(bad);
  Check(warned.warnings.size() == 20 && warned.more_warnings == 5, "20 warnings, the rest counted");

  g_section = "order";
  const DownloadsResolved ordered = Resolve("[download.a]\n" + kGood + "[download.b]\n" + kGood + "order = -1\n[download.c]\n" + kGood + "order = 5\n[download.d]\n" + kGood +
                                            "[download.e]\n" + kGood + "order = -1\n");
  CheckEq(Ids(ordered), "b e a d c", "by order, then by place in the file");

  g_section = "local";
  const Value shared = ParseOrDie("[download.a]\n" + kGood + "[download.b]\n" + kGood);
  const Value local = ParseOrDie("[download.c]\n" + kGood + "[download.a]\ntype = \"zip\"\nname = \"n\"\n");
  const OverlayResult over = OverlayEntries(shared, local, OverlayKindKey(kDownloadsFileName));
  const DownloadsResolved both = ResolveDownloads(over.merged);
  CheckEq(Ids(both), "b c a", "local rules come after the shared ones");
  const DownloadRule* a = both.Find("a");
  Check(a != nullptr && a->folder.empty() && Joined(a->types) == "zip", "a local rule replaces the shared one as a whole");

  // The two read together: the rules the browser follows and what `crescent config check` says are one result (its test has the cap's sentences).
  g_section = "the two files together";
  const CombinedDownloads combined = CombineDownloadFiles(shared, local);
  CheckEq(Ids(combined.resolved), "b c a", "the same rules");
  const auto file_of = [&combined](std::string_view id) {
    const DownloadRule* rule = combined.resolved.Find(id);
    return rule ? rule->file : std::string("none");
  };
  CheckEq(file_of("a") + " " + file_of("b") + " " + file_of("c"), "local/downloads.toml downloads.toml local/downloads.toml", "each rule says which file declares it");
  CheckEq(Winner(combined.resolved, Subject("x.pdf")) + " " + Winner(combined.resolved, Subject("x.zip")), "b a", "a local rule decides about a download");
  const std::optional<DownloadPlan> planned = PlanDownload(combined.resolved, Subject("x.zip"), Places());
  CheckEq(planned ? planned->rule_file : "none", "local/downloads.toml", "and the plan says which file holds the rule that won");
  const CombinedDownloads none = CombineDownloadFiles(shared, Value());
  Check(none.resolved == ResolveDownloads(shared) && none.local.warnings.empty() && none.shared.warnings.empty(), "with no local file it is the shared file alone");
  const PlaceInputs places = Places();
  const CombinedDownloads wrong = CombineDownloadFiles(ParseOrDie("[download.a]\n[download.b]\n" + kGood), ParseOrDie("[download.a]\n" + kGood + "[download.b]\ntype = \"pdf\"\nfolder = \"{path:music}\"\n"),
                                                       PatternNormalizer(), &places);
  Check(wrong.shared.warnings.size() == 1 && wrong.shared.warnings[0].starts_with("download.a: "), "a shared table that is replaced still says what is wrong: " + Joined(wrong.shared.warnings));
  CheckEq(Joined(wrong.local.warnings), "download.b: choose a folder for `music` on this computer", "the local file's own, with the places of this computer");
  std::string full, more;
  for (size_t i = 0; i < kMaxDownloadRules; ++i) full += "[download.s" + std::to_string(i) + "]\n" + kGood;
  more = "[download.s0]\n" + kGood + "[download.l]\n" + kGood;
  const CombinedDownloads full_up = CombineDownloadFiles(ParseOrDie(full), ParseOrDie(more));
  Check(full_up.resolved.rules.size() == kMaxDownloadRules && Joined(full_up.resolved.dropped) == "l", "the cap is of the two together: " + Joined(full_up.resolved.dropped));
  CheckEq(Joined(full_up.local.warnings), "downloads.toml and local/downloads.toml together have more than 100 rules; ignored from this file: l", "said by the file that holds the rule");
  Check(full_up.shared.warnings.empty(), "and not by the other");
  // The shared file has one rule too many. A local rule takes the place of an earlier one, so that last one is in use, and what is wrong with its folder is said.
  const std::string last = "[download.last]\ntype = \"pdf\"\nfolder = \"{path:music}\"\n";
  const auto said = [&](const Value& local_file) {
    const CombinedDownloads both = CombineDownloadFiles(ParseOrDie(full + last), local_file, PatternNormalizer(), &places);
    return std::string(both.resolved.Find("last") ? "used" : "ignored") + ": " + Joined(both.shared.warnings);
  };
  CheckEq(said(Value()), "ignored: " + DownloadsCapWarning(1), "one too many");
  CheckEq(said(ParseOrDie("[download.s0]\n" + kGood)), "used: download.last: choose a folder for `music` on this computer", "the one that comes into use says what is wrong with it");
  CheckEq(said(ParseOrDie("[download.s0]\nname = 1\n")), "used: download.last: choose a folder for `music` on this computer", "also when the local rule has a mistake and only frees the place");
  // In the order of the file, also when more is wrong than is shown; and a file with no other beside it says what it says alone.
  std::string mistakes;
  for (size_t i = 0; i < kMaxDownloadsWarnings; ++i) mistakes += "[download.bad" + std::to_string(i) + "]\nname = 1\n";
  const Value crowded = ParseOrDie(full + last + mistakes);
  const CombinedDownloads freed = CombineDownloadFiles(crowded, ParseOrDie("[download.s0]\n" + kGood), PatternNormalizer(), &places);
  Check(freed.shared.warnings.size() == kMaxDownloadsWarnings && freed.shared.warnings.front().starts_with("download.last: ") && freed.shared.more_warnings == 1, "the rule comes before the mistakes after it: " + freed.shared.warnings.front());
  // The line about the limit of both files pushes none of them out either.
  const CombinedDownloads crowded_local = CombineDownloadFiles(ParseOrDie(full), ParseOrDie(mistakes + "[download.l]\n" + kGood));
  Check(crowded_local.local.warnings.size() == kMaxDownloadsWarnings && crowded_local.local.warnings.front().starts_with("download.bad0: ") &&
            crowded_local.local.warnings.back().starts_with("download.bad19: ") && crowded_local.local.more_warnings == 1,
        "the mistakes before it: " + crowded_local.local.warnings.front());
  const DownloadsResolved read_alone = ResolveDownloads(crowded, PatternNormalizer(), &places);
  const CombinedDownloads one = CombineDownloadFiles(crowded, Value(), PatternNormalizer(), &places);
  Check(one.shared.warnings == read_alone.warnings && one.shared.more_warnings == read_alone.more_warnings && read_alone.more_warnings == 1, "a file alone");
}

void PlaceWarnings() {
  g_section = "place warnings";
  const PlaceInputs places = Places();
  const auto warning = [&](const std::string& lines) {
    const DownloadsResolved r = Resolve(Table("type = \"pdf\"\n" + lines), &places);
    Check(r.rules.size() == 1, "the rule is kept: " + lines);
    return Joined(r.warnings);
  };
  CheckEq(warning("folder = \"{path:music}\"\n"), "download.x: choose a folder for `music` on this computer", "an unknown place");
  CheckEq(warning("open_with = \"{path:vlc}\"\n"), "download.x: choose a folder for `vlc` on this computer", "an unknown app");
  CheckEq(warning("folder = \"{home}\"\n"), "download.x: the folder is not used: it is your home folder", "a refused folder");
  CheckEq(warning("folder = \"/Volumes/Other\"\n"), "download.x: the folder is not used: it is outside your home folder; name it in local/paths.toml to use it",
          "a full path outside home");
  CheckEq(warning("folder = \"{path:dot}\"\n"), "download.x: the folder is not used: its path has a name that starts with .", "a named place is checked too");
  CheckEq(warning("folder = \"{path:finance}\"\n"), "", "a named place outside home is fine");
  CheckEq(warning("folder = \"{downloads}/x\"\nopen_with = \"{path:preview}\"\n"), "", "a good rule");
  CheckEq(warning("open_with = \"{path:notes}\"\n"), "download.x: open_with opens files with an app; for a program, use a download-finished hook", "a place that is not an app");
  CheckEq(warning("folder = \"C:\\\\x\"\n"), "download.x: the folder is not used: it is not a full path", "a Windows path on a Mac");
  PlaceInputs own = Places();
  own.config_folder = "/Users/me/cfg";
  CheckEq(Joined(Resolve(Table("type = \"pdf\"\nfolder = \"~/cfg/themes\"\n"), &own).warnings), "download.x: the folder is not used: it is in Crescent's config folder",
          "the config folder");
  PlaceInputs tool;  // the command-line tool knows no Downloads folder
  tool.os = Os::kMac;
  tool.home = "/Users/me";
  Check(Resolve(Table("type = \"pdf\"\nfolder = \"{downloads}/x\"\n"), &tool).warnings.empty(), "a folder word that is not known is not looked at");
  Check(Resolve(Table("type = \"pdf\"\nfolder = \"{home}\"\n"), &tool).warnings.size() == 1, "one that is known is");
  PlaceInputs nowhere;
  Check(Resolve(Table("type = \"pdf\"\nfolder = \"/x\"\n"), &nowhere).warnings.empty(), "without a home folder nothing is judged");
}

// ---- Matching ----

void Kinds() {
  g_section = "kinds";
  const struct {
    const char* kind;
    std::vector<std::string> extensions;
  } kinds[] = {
      {"image", {"jpg", "jpeg", "png", "gif", "webp", "avif", "heic", "svg", "tiff", "bmp", "ico", "jxl"}},
      {"video", {"mp4", "m4v", "mov", "mkv", "webm", "avi", "mpeg"}},
      {"audio", {"mp3", "m4a", "aac", "flac", "wav", "ogg", "opus", "aiff"}},
      {"archive", {"zip", "rar", "7z", "tar", "gz", "tgz", "bz2", "xz", "zst", "tar.gz"}},
      {"document", {"pdf", "doc", "docx", "xlsx", "pptx", "odt", "txt", "csv", "epub", "pages"}},
      {"installer", {"dmg", "pkg", "mpkg", "exe", "msi", "deb", "rpm", "appimage", "apk", "iso", "msix"}},
  };
  for (const auto& kind : kinds) {
    Check(IsDownloadKind(kind.kind), std::string(kind.kind) + " is a kind");
    for (const std::string& extension : kind.extensions) {
      Check(DownloadTypeMatches(kind.kind, "a." + extension), extension + " is a " + kind.kind);
    }
    Check(!DownloadTypeMatches(kind.kind, "a.unknown"), std::string("not every file is a ") + kind.kind);
  }
  Check(!IsDownloadKind("pdf") && !IsDownloadKind("Image"), "an extension is not a kind");
  Check(!DownloadTypeMatches("image", "a.pdf"), "a pdf is not an image");
  Check(DownloadTypeMatches("pdf", "A.PDF"), "capitals do not matter");
  Check(DownloadTypeMatches("image", "PHOTO.JpG"), "nor in a kind");
  Check(DownloadTypeMatches("tar.gz", "a.tar.gz") && DownloadTypeMatches("gz", "a.tar.gz"), "both of a double extension");
  Check(!DownloadTypeMatches("tar.gz", "a.gz") && !DownloadTypeMatches("tar", "a.tar.gz"), "but not the first part");
  Check(!DownloadTypeMatches("pdf", "pdf") && !DownloadTypeMatches("pdf", ".pdf") && !DownloadTypeMatches("pdf", "apdf"), "a name with no extension has no type");
  Check(!DownloadTypeMatches("df", "a.pdf"), "an extension is whole");


}

void Matching() {
  g_section = "matching";
  const DownloadSubject pdf = Subject("statement.pdf");
  Check(Matches("site = \"mybank.com\"\n", pdf), "the page's site");
  Check(Matches("site = \"cdn.example\"\n", pdf), "the file's site");
  Check(Matches("site = \"files.cdn.example\"\n", pdf), "the host itself");
  Check(Matches("site = [\"other.com\", \"mybank.com\"]\n", pdf), "any of a list");
  Check(!Matches("site = \"bank.com\"\n", pdf), "not a suffix of the name");
  Check(!Matches("site = \"login.mybank.com\"\n", pdf), "not a narrower domain");
  Check(!Matches("site = \"other.com\"\n", pdf), "another site");
  DownloadSubject dotted = pdf;
  dotted.page_host = "MyBank.com.";
  Check(Matches("site = \"mybank.com\"\n", dotted), "a trailing dot and capitals");
  DownloadSubject ip = pdf;
  ip.page_host = "192.0.2.8";
  ip.file_host.clear();
  Check(Matches("site = \"192.0.2.8\"\n", ip), "an address matches itself");
  Check(!Matches("site = \"192.0.2.9\"\n", ip), "and no other");
  ip.page_host = "[2001:db8::1]";
  Check(Matches("site = \"[2001:db8::1]\"\n", ip), "an IPv6 address matches itself");
  DownloadSubject none = pdf;
  none.page_host.clear();
  none.file_host.clear();
  Check(!Matches("site = \"mybank.com\"\n", none), "no host matches no site");
  Check(Matches("type = \"pdf\"\n", pdf), "the type alone");
  Check(Matches("type = [\"zip\", \"document\"]\n", pdf), "any of a list of types");
  Check(!Matches("type = \"zip\"\n", pdf), "another type");
  Check(Matches("site = \"mybank.com\"\ntype = \"pdf\"\n", pdf), "both conditions");
  Check(!Matches("site = \"mybank.com\"\ntype = \"zip\"\n", pdf), "a type that is wrong");
  Check(!Matches("site = \"other.com\"\ntype = \"pdf\"\n", pdf), "a site that is wrong");
  Check(Matches("type = \"pdf\"\nprofile = \"personal\"\n", pdf), "the Profile, whatever its capitals");
  Check(!Matches("type = \"pdf\"\nprofile = \"Work\"\n", pdf), "another Profile");

  g_section = "private";
  DownloadSubject hidden = pdf;
  hidden.off_the_record = true;
  Check(!Matches("type = \"pdf\"\n", hidden), "a private window has no rules");
  Check(DownloadSubject().off_the_record, "a caller that does not say gets no rules");

  g_section = "first wins";
  const DownloadsResolved rules = Resolve("[download.zip]\ntype = \"zip\"\nname = \"z\"\n[download.first]\ntype = \"pdf\"\nfolder = \"{downloads}/First\"\n"
                                          "[download.second]\ntype = \"pdf\"\nname = \"second\"\nclean_after_days = 3\n");
  CheckEq(Winner(rules, pdf), "first", "the first that matches");
  const std::optional<DownloadPlan> plan = PlanDownload(rules, pdf, Places());
  Check(plan && plan->file_name.empty() && plan->clean_after_days == 0, "nothing of a later rule is added");
  CheckEq(Winner(rules, Subject("a.txt")), "-", "no rule, no plan");
  const DownloadsResolved inert = Resolve("[download.first]\ntype = \"pdf\"\nfolder = \"{path:music}\"\nname = \"n\"\nclean_after_days = 2\nopen_with = \"default\"\n"
                                          "[download.second]\ntype = \"pdf\"\nname = \"second\"\n");
  const std::optional<DownloadPlan> skipped = PlanDownload(inert, pdf, Places());
  Check(skipped.has_value(), "a plan that says why");
  if (skipped) {
    CheckEq(skipped->rule_id, "first", "no later rule takes its place");
    CheckEq(skipped->skipped, "choose a folder for `music` on this computer", "why");
    Check(skipped->requested_folder.empty() && skipped->file_name.empty() && skipped->open_with.empty() && skipped->clean_after_days == 0, "nothing of the rule applies");
  }
}

// ---- The plan ----

void Plans() {
  g_section = "plan";
  const auto plan = [](const std::string& actions, const DownloadSubject& subject, const PlaceInputs& places = Places()) {
    const std::optional<DownloadPlan> out = PlanDownload(Resolve(Table("site = \"mybank.com\"\n" + actions)), subject, places);
    Check(out.has_value(), "a plan for " + actions);
    return out.value_or(DownloadPlan());
  };
  const DownloadSubject pdf = Subject("statement.pdf");
  const DownloadPlan all = plan("folder = \"{downloads}/Bank\"\nname = \"{date}-{name}\"\nopen_with = \"default\"\nclean_after_days = 4\n", pdf);
  CheckEq(all.requested_folder, "/Users/me/Downloads/Bank", "a folder word");
  Check(!all.named_place, "not a named place");
  Check(all.destination == ResolvedFolder(), "nowhere to write until the folder is checked");
  CheckEq(all.file_name, "2026-12-13-statement.pdf", "the name with its extension");
  CheckEq(all.open_with, "default", "open_with");
  Check(all.clean_after_days == 4 && all.skipped.empty(), "days, nothing skipped");
  const DownloadPlan named = plan("folder = \"{path:finance}/2026\"\n", pdf);
  CheckEq(named.requested_folder, "/Volumes/Work/Finance/2026", "a named place");
  Check(named.named_place && named.file_name.empty(), "which says so, and renames nothing");
  CheckEq(plan("folder = \"~/Papers\"\n", pdf).requested_folder, "/Users/me/Papers", "~/");
  CheckEq(plan("folder = \"/Users/me/Papers\"\n", pdf).requested_folder, "/Users/me/Papers", "a full path");
  CheckEq(plan("folder = \"{documents}\"\n", pdf).requested_folder, "/Users/me/Documents", "documents");
  CheckEq(plan("folder = \"{desktop}\"\n", pdf).requested_folder, "/Users/me/Desktop", "desktop");
  PlaceInputs unknown = Places();
  unknown.downloads.clear();
  CheckEq(plan("folder = \"{downloads}/x\"\nname = \"n\"\n", pdf, unknown).skipped, "the folder is not used: it is not a full path", "a folder that is not known");

  CheckEq(plan("name = \"{site} {host} {time}\"\n", pdf).file_name, "mybank.com files.cdn.example 141502.pdf", "every value");
  DownloadSubject blob = pdf;
  blob.file_host.clear();
  blob.site.clear();
  CheckEq(plan("name = \"{site} {host}\"\n", blob).file_name, "mybank.com www.mybank.com.pdf", "without a site, the host without www.; without a file host, the page's");
  blob.page_host.clear();
  blob.file_host = "www.mybank.com";
  CheckEq(plan("name = \"{site}\"\n", blob).file_name, "mybank.com.pdf", "without a page, the file's host");

  CheckEq(plan("name = \"{name}\"\n", pdf).file_name, "", "a name that stays is not a change");
  CheckEq(plan("name = \"new\"\n", Subject("a.tar.gz")).file_name, "new.tar.gz", "both parts of a double extension stay");
  CheckEq(plan("name = \"{name}\"\n", Subject("setup.EXE")).file_name, "", "as written");
  CheckEq(plan("name = \"invoice.pdf\"\n", Subject("run.command")).file_name, "invoice.pdf.command", "a template cannot change the type");
  CheckEq(plan("name = \"a.command\"\n", Subject("README")).file_name, "a_command", "nor give a file that has none one");
  CheckEq(plan("name = \"{host}\"\n", Subject("README")).file_name, "files_cdn_example", "dots in a value too");
  CheckEq(plan("name = \"{name}\"\n", Subject("...")).file_name, "", "nothing left: the name stays");
  const auto parts = [&](const std::string& stem, const std::string& extension) {
    DownloadSubject subject = pdf;
    subject.file_stem = stem;
    subject.file_extension = extension;
    return plan("name = \"report\"\n", subject).file_name;
  };
  CheckEq(parts("backup", ".cpio.gz"), "report.cpio.gz", "the whole extension the browser gives stays");
  CheckEq(parts("a.b", ".user.js"), "report.user.js", "whatever it is");
  CheckEq(parts("backup.cpio", ".gz"), "report.gz", "and no more than it gives");
  CheckEq(parts("backup", "gz"), "", "an extension without its dot is not one");
  CheckEq(parts("", ""), "", "without the parts nothing is renamed");
  CheckEq(parts("a", ".p/df"), "", "nor with a separator in either");
  Check(!Matches("type = \"pdf\"\n", [&] {
          DownloadSubject none = pdf;
          none.file_stem.clear();
          none.file_extension.clear();
          return none;
        }()),
        "and no type matches");
  DownloadSubject cpio = pdf;
  cpio.file_stem = "backup";
  cpio.file_extension = ".cpio.gz";
  Check(Matches("type = \"cpio.gz\"\n", cpio) && Matches("type = \"gz\"\n", cpio), "the type is read from both parts");

  // Whatever the template and the two parts, the new name ends in the original's last extension. That is what the browser compares: its idea of a whole extension
  // (".cpio.gz") depends on what stands before the last one, so a new stem may change it.
  const auto final_extension = [](const std::string& name) {
    const size_t dot = name.rfind('.');
    return dot == std::string::npos || dot == 0 ? std::string() : name.substr(dot);
  };
  struct Renaming {
    std::string stem, extension, name_template, want;
  };
  for (const Renaming& r : std::vector<Renaming>{{"report", ".cpio.gz", "{date}", "2026-12-13.cpio.gz"},
                                                 {"report.cpio", ".gz", "{name}", ""},
                                                 {"report", ".gz", "report.cpio", "report.cpio.gz"},
                                                 {"backup", ".tar.gz", "{site}", "mybank.com.tar.gz"},
                                                 {"backup", ".gz", "a.tar", "a.tar.gz"},
                                                 {"page", ".user.js", "script", "script.user.js"},
                                                 {"x", ".pdf", "a.exe", "a.exe.pdf"},
                                                 {std::string(300, 'n'), ".pdf", "{name}", std::string(196, 'n') + ".pdf"},
                                                 {"x", "", "a.tar.gz", "a_tar_gz"}}) {
    DownloadSubject subject = pdf;
    subject.file_stem = r.stem;
    subject.file_extension = r.extension;
    const std::string got = plan("name = \"" + r.name_template + "\"\n", subject).file_name;
    CheckEq(got, r.want, r.stem + r.extension + " as " + r.name_template);
    if (!got.empty()) CheckEq(final_extension(got), final_extension(r.stem + r.extension), "the last extension is the original's: " + got);
  }

  CheckEq(plan("name = \"n\"\n", Subject("a/b.pdf")).file_name, "", "a name with a separator is left alone");
  CheckEq(plan("name = \"n\"\n", Subject("a\\b.pdf")).file_name, "", "either separator");
  CheckEq(plan("name = \"n\"\n", Subject("a.p\xE2\x80\xAE" "df")).file_name, "", "an extension with a direction character is left alone");
  CheckEq(plan("name = \"n\"\n", Subject("a.pdf ")).file_name, "", "or one that ends in a space");
  CheckEq(plan("name = \"n\"\n", Subject("a." + std::string(40, 'x'))).file_name, "", "or one that is very long");
  CheckEq(plan("name = \"{name}\"\n", Subject("con" + std::string(196, ' ') + "x.pdf")).file_name, "_con.pdf", "nor does the cut that makes room for the extension");
  const std::string long_name = std::string(400, 'n') + ".pdf";
  CheckEq(plan("name = \"{name}\"\n", Subject(long_name)).file_name, std::string(196, 'n') + ".pdf", "200 bytes with the extension");
  std::string two;
  for (int i = 0; i < 150; ++i) two += "\xC3\xA9";
  const std::string cut = plan("name = \"a{name}\"\n", Subject(two + ".pdf")).file_name;
  CheckEq(cut, "a" + two.substr(0, 194) + ".pdf", "cut between characters");
  CheckEq(plan("name = \"{name}\"\n", Subject(std::string(195, 'n') + " x.pdf")).file_name, std::string(195, 'n') + ".pdf", "no space is left before the extension");
}

// ---- Names ----

void Names() {
  g_section = "names";
  const auto fill = [](const std::string& name_template, const std::string& name) {
    NameValues values;
    values.name = name;
    values.date = "2026-12-13";
    values.time = "141502";
    values.site = "a.com";
    values.host = "b.a.com";
    return FillDownloadName(name_template, values);
  };
  CheckEq(fill("{date}-{time}-{name}-{site}-{host}", "x"), "2026-12-13-141502-x-a.com-b.a.com", "every placeholder");
  CheckEq(fill("{name}", "{date}"), "{date}", "one pass: a value is not filled again");
  CheckEq(fill("{name}", "../../etc/passwd"), "_...etcpasswd", "separators go, then a leading dot");
  CheckEq(fill("{name}", "a/b\\c"), "abc", "both separators");
  CheckEq(fill("{name}", ".."), "", "..");
  CheckEq(fill("{name}", "."), "", ".");
  CheckEq(fill("{name}", "..."), "", "...");
  CheckEq(fill("{name}", "//\\"), "", "only separators");
  CheckEq(fill("{name}", ".bashrc"), "_bashrc", "a hidden name");
  CheckEq(fill("{name}", "  .x  "), "_x", "spaces do not hide the dot");
  CheckEq(fill("{name}", "a. . "), "a", "trailing dots and spaces");
  CheckEq(fill("{name}", std::string("a\0b", 3)), "a", "a value is cut at its first NUL");
  CheckEq(fill("{name}", "a\n\tb\x1b[1m\x7f"), "ab[1m", "control characters");
  CheckEq(fill("{name}", "a\xC2\x85" "b\xE2\x80\xA8" "c"), "abc", "C1 and line separators");
  CheckEq(fill("{name}", "invoice\xE2\x80\xAE" "fdp.exe"), "invoicefdp.exe", "a right-to-left override");
  CheckEq(fill("{name}", "a\xE2\x80\x8F\xE2\x81\xA6\xE2\x80\x8B\xEF\xBB\xBF\xD8\x9C" "b"), "ab", "marks, isolates and invisible characters");
  CheckEq(fill("{name}", "a\xE2\x80\x8D" "b"), "a\xE2\x80\x8D" "b", "a joiner stays");
  CheckEq(fill("{name}", "a\xFF\xC0\xAF" "b"), "ab", "bytes that are not UTF-8");
  CheckEq(fill("{name}", "a<b>c:d\"e|f?g*h"), "a_b_c_d_e_f_g_h", "characters Windows does not allow");
  CheckEq(fill("{host}:{name}", "x"), "b.a.com_x", "also from the template");
  for (const std::string reserved : {"CON", "con", "Prn", "AUX", "nul", "COM1", "com9", "LPT0", "lpt9", "CONIN$", "CONOUT$", "clock$", "com\xC2\xB9", "lpt\xC2\xB3", "CON.txt",
                                     "nul .log", "aux.tar.gz"}) {
    CheckEq(fill("{name}", reserved), "_" + reserved, "a Windows name");
  }
  for (const std::string fine : {"cons", "com", "com10", "lpta", "conin", "a.con", "nul_"}) CheckEq(fill("{name}", fine), fine, "not a Windows name");
  CheckEq(fill("{name}", std::string(300, 'a')), std::string(200, 'a'), "200 bytes");
  CheckEq(fill("{name}", std::string(199, 'a') + " b"), std::string(199, 'a'), "cut, then trimmed");
  CheckEq(fill("{name}", "CON." + std::string(300, 'a')), "_CON." + std::string(195, 'a'), "a long reserved name stays within 200 bytes");
  CheckEq(fill("{name}", "CON." + std::string(194, 'a') + " bbb"), "_CON." + std::string(194, 'a'), "no space is left by the cut that makes room for _");
  CheckEq(fill("{name}", "con" + std::string(197, ' ') + "xy"), "_con", "a cut that makes a device name");
  std::string two;
  for (int i = 0; i < 150; ++i) two += "\xC3\xA9";
  CheckEq(fill("a{name}", two), "a" + two.substr(0, 198), "cut between characters");
}

// ---- Folders ----

DownloadFolderInputs MacFolders() {
  DownloadFolderInputs in;
  in.os = Os::kMac;
  in.home = "/Users/me";
  in.config_folder = "/Users/me/dotfiles/crescent";
  in.data_folder = "/Users/me/Data/Crescent";
  return in;
}

void Folders() {
  const std::string outside = "it is outside your home folder; name it in local/paths.toml to use it";
  const std::string home = "it is your home folder";
  const std::string hidden = "its path has a name that starts with .";
  const std::string system = "it is a system folder";
  const std::string config = "it is in Crescent's config folder";
  const std::string data = "it is in Crescent's data folder";

  const auto refused = [](const DownloadFolderInputs& in, const std::string& path, const std::string& why) {
    CheckEq(FolderRefusal(path, in), why, path);
    DownloadFolderInputs named = in;
    named.named_place = true;
    if (why.empty()) CheckEq(FolderRefusal(path, named), "", path + " as a named place");
  };
  // Refused also when it is named in local/paths.toml.
  const auto always = [](DownloadFolderInputs in, const std::string& path, const std::string& why) {
    CheckEq(FolderRefusal(path, in), why, path);
    in.named_place = true;
    CheckEq(FolderRefusal(path, in), why, path + " as a named place");
  };

  g_section = "folders mac";
  const DownloadFolderInputs mac = MacFolders();
  refused(mac, "/Users/me/Downloads", "");
  refused(mac, "/Users/me/Downloads/Installers", "");
  refused(mac, "/Users/me/Pictures/Figma/", "");
  refused(mac, "/Users/me//x", "");
  refused(mac, "/Users/me/Library Books", "");
  refused(mac, "/Users/me/x/Library", "");
  refused(mac, "/Users/me/dotfiles", "");
  refused(mac, "/Users/me/app/x.apps", "");
  always(mac, "/Users/me", home);
  always(mac, "/Users/me/", home);
  always(mac, "/users/ME", home);
  always(mac, "/Users/me/.ssh", hidden);
  always(mac, "/Users/me/x/.git/y", hidden);
  always(mac, "/Volumes/Disk/.Trashes", hidden);
  always(mac, "/Users/me/Library", "it is in your Library folder");
  always(mac, "/Users/me/Library/LaunchAgents", "it is in your Library folder");
  always(mac, "/Users/me/library/x", "it is in your Library folder");
  always(mac, "/Users/me/dotfiles/crescent", config);
  always(mac, "/Users/me/dotfiles/crescent/scripts", config);
  always(mac, "/Users/me/dotfiles/Crescent/hooks", config);
  always(mac, "/Users/me/Data/Crescent", data);
  always(mac, "/Users/me/Data/Crescent/Default", data);
  always(mac, "/Users/me/Applications/Tool.app", "it is inside an app");
  always(mac, "/Users/me/Applications/Tool.APP/Contents/MacOS", "it is inside an app");
  always(mac, "/Applications/Safari.app/Contents", "it is inside an app");
  for (const std::string path : {"/", "/System", "/System/Library/x", "/Library", "/Library/LaunchDaemons", "/library", "/usr", "/usr/local/bin", "/bin", "/sbin", "/etc",
                                 "/private/etc", "/private/etc/periodic"}) {
    always(mac, path, system);
  }
  refused(mac, "/private/tmp", outside);
  refused(mac, "/Volumes/Work", outside);
  refused(mac, "/Users/other", outside);
  refused(mac, "/Users/meadow", outside);
  refused(mac, "/Users", outside);
  refused(mac, "/usrx", outside);
  refused(mac, "/users/me/x", outside);  // not how the home folder is written
  DownloadFolderInputs named = mac;
  named.named_place = true;
  CheckEq(FolderRefusal("/Volumes/Work/Finance", named), "", "a named place may be outside home");
  CheckEq(FolderRefusal("/private/tmp/x", named), "", "anywhere not refused");
  always(mac, "Downloads", "it is not a full path");
  always(mac, "", "it is not a full path");
  always(mac, "/Users/me/a/../../..", "it is not a full path");
  always(mac, std::string("/Users/me/a\0b", 13), "it is not a full path");
  always(mac, "/Users/me/./x/.", "");
  DownloadFolderInputs no_home = mac;
  no_home.home.clear();
  always(no_home, "/Users/me/x", "your home folder is not known");
  no_home.home = "/";
  always(no_home, "/x", "your home folder is not known");

  g_section = "folders linux";
  DownloadFolderInputs linux_in;
  linux_in.os = Os::kLinux;
  linux_in.home = "/home/me";
  linux_in.config_folder = "/home/me/cfg/crescent";
  linux_in.data_folder = "/home/me/data";
  refused(linux_in, "/home/me/Downloads", "");
  refused(linux_in, "/home/me/Library", "");  // macOS only
  refused(linux_in, "/home/me/x.app", "");
  refused(linux_in, "/home/me/CFG/crescent", "");  // names keep case
  always(linux_in, "/home/me", home);
  always(linux_in, "/home/me/.config/autostart", hidden);
  always(linux_in, "/home/me/cfg/crescent/scripts", config);
  always(linux_in, "/home/me/data/x", data);
  for (const std::string path : {"/", "/usr/share", "/bin", "/sbin", "/etc/cron.d", "/Library", "/System"}) always(linux_in, path, system);
  refused(linux_in, "/library", outside);
  refused(linux_in, "/mnt/x", outside);
  refused(linux_in, "/home/Me/x", outside);

  g_section = "folders windows";
  DownloadFolderInputs win;
  win.os = Os::kWindows;
  win.home = "C:\\Users\\Me";
  win.config_folder = "D:\\cfg\\Crescent";
  win.data_folder = "C:\\Users\\Me\\Data";
  win.appdata = "D:\\Roaming";
  win.system_folders = {"D:\\WINNT"};
  refused(win, "C:\\Users\\Me\\Downloads", "");
  refused(win, "c:\\users\\me\\Pictures", outside);  // only the case differs, which may be another folder
  refused(win, "C:/Users/Me/Documents", "");
  refused(win, "D:\\cfg", outside);
  refused(win, "E:\\files", outside);
  refused(win, "\\\\server\\share\\x", outside);
  always(win, "C:\\Users\\ME", home);
  always(win, "C:\\Users\\Me\\.ssh", hidden);
  always(win, "C:\\Users\\Me\\AppData", "it is in your AppData folder");
  always(win, "C:\\Users\\Me\\appdata\\Roaming\\Microsoft\\Windows\\Start Menu", "it is in your AppData folder");
  always(win, "C:\\Users\\Me\\AppData.\\x", "it is in your AppData folder");
  always(win, "D:\\Roaming\\x", "it is in your AppData folder");
  always(win, "d:\\CFG\\crescent\\scripts", config);
  always(win, "C:\\Users\\Me\\Data\\x", data);
  for (const std::string path : {"C:\\", "D:\\", "C:\\Windows", "C:\\windows\\System32", "C:\\Windows. \\x", "C:\\Program Files\\x", "C:\\Program Files (x86)",
                                 "D:\\ProgramData", "D:\\WINNT\\system32"}) {
    always(win, path, system);
  }
  // A full path on Windows starts with a drive or two backslashes.
  for (const std::string path : {"C:\\a\\...\\b", "C:x", "\\Windows", "//?/C:/x", "\\/.\\C:\\x", "//server/share/x", "\\\\server\\ ",
                                 "\\\\server\\..\\Reports", "\\\\server\\...\\Reports", "\\\\server\\ \\Reports", "\\\\..\\share\\Reports"}) {
    always(win, path, "it is not a full path");
  }
  const std::string not_plain = "it is not a plain Windows path";
  for (const std::string path :
       {"\\\\?\\C:\\Windows", "\\\\.\\C:\\x", "\\\\./C:/x", "\\\\?/C:/x", "\\\\.\\pipe\\x", "\\\\.\\PhysicalDrive0", "\\\\?\\Volume{abc}\\x", "\\\\?\\UNC\\server\\share\\x", "C:/Users/Me/nul/x", "\\\\?", "\\\\.", "C:\\Users\\Me\\x:stream", "C:\\Users\\Me\\x::$DATA\\y", "\\\\server\\share\\x:y",
        "\\\\server", "\\\\server\\", "\\\\server\\.", "\\\\\\share\\x",
        // The server and the share are where they are: what follows a part that is neither does not move up.
        "\\\\server\\.\\Reports", "\\\\server\\\\Reports",
        "C:\\Test\\NUL\\child", "C:\\Users\\Me\\con", "C:\\Users\\Me\\Con\\x", "C:\\Users\\Me\\prn.d", "C:\\Users\\Me\\Aux.tar.gz\\x", "C:\\Users\\Me\\nul .log",
        "C:\\Users\\Me\\NUL.\\x", "C:\\Users\\Me\\NUL . . \\x", "C:\\Users\\Me\\com0", "C:\\Users\\Me\\COM9\\x", "C:\\Users\\Me\\lpt0.x", "C:\\Users\\Me\\LPT9",
        "C:\\Users\\Me\\com\xC2\xB9", "C:\\Users\\Me\\COM\xC2\xB2.txt", "C:\\Users\\Me\\lpt\xC2\xB3\\x", "\\\\server\\share\\nul", "\\\\server\\con\\x"}) {
    always(win, path, not_plain);
  }
  for (const std::string path : {"C:\\Users\\Me\\cons", "C:\\Users\\Me\\com10", "C:\\Users\\Me\\com", "C:\\Users\\Me\\a.con", "C:\\Users\\Me\\nul_\\x", "C:/Users/Me/lpta"}) {
    refused(win, path, "");
  }
  for (const std::string path : {"\\\\server\\share", "\\\\server\\share\\x", "\\\\server/share/x", "\\\\server\\share\\.\\x", "\\\\server\\share\\\\x"}) {
    DownloadFolderInputs share = win;
    share.named_place = true;
    CheckEq(FolderRefusal(path, share), "", path + " as a named place");
  }
  for (const std::string home_path : {"\\\\?\\C:\\Users\\Me", "C:\\Users\\NUL", "\\\\server"}) {
    DownloadFolderInputs odd = win;
    odd.home = home_path;
    CheckEq(FolderRefusal("C:\\Users\\Me\\x", odd), "your home folder is not known", home_path);
  }
  refused(linux_in, "/home/me/nul", "");  // Windows only
  refused(mac, "/Users/me/con:1", "");

  g_section = "folders windows case";
  DownloadFolderInputs cased = win;
  cased.home = "C:\\Users\\Example";
  refused(cased, "C:\\Users\\Example\\x", "");
  refused(cased, "C:\\Users\\example\\x", outside);
  refused(cased, "C:\\users\\Example\\x", outside);
  always(cased, "C:\\Users\\example", home);
  always(cased, "C:\\Users\\example\\AppData\\x", "it is in your AppData folder");
  DownloadFolderInputs cased_named = cased;
  cased_named.named_place = true;
  CheckEq(FolderRefusal("C:\\Users\\example\\x", cased_named), "", "a named place");

  g_section = "plan folder check";
  const FileIdentity folder_id{1, 0, 42};
  DownloadPlan plan;
  plan.rule_id = "x";
  plan.requested_folder = "/Users/me/Papers";
  plan.file_name = "n.pdf";
  plan.open_with = "default";
  plan.clean_after_days = 3;
  DownloadPlan good = plan;
  Check(CheckDownloadFolder(&good, {"/Users/me/Documents/Papers", folder_id}, mac), "a good folder");
  CheckEq(good.destination.real_path, "/Users/me/Documents/Papers", "the place to write is the resolved one, not what the rule names");
  Check(good.destination.identity == folder_id, "with the identity to hold it to at the write");
  Check(good.file_name == "n.pdf" && good.requested_folder == "/Users/me/Papers" && good.open_with == "default", "the rest of the plan stays");
  const auto refused_plan = [&](const DownloadPlan& from, const ResolvedFolder& folder, const DownloadFolderInputs& in, const std::string& reason) {
    DownloadPlan refused_one = from;
    Check(!CheckDownloadFolder(&refused_one, folder, in), "refused: " + reason);
    CheckEq(refused_one.rule_id, "x", "which rule");
    CheckEq(refused_one.skipped, "the folder is not used: " + reason, "why");
    Check(refused_one.requested_folder.empty() && refused_one.destination == ResolvedFolder() && refused_one.file_name.empty() && refused_one.open_with.empty() &&
              refused_one.clean_after_days == 0 && !refused_one.named_place,
          "nothing of the rule applies");
    Check(!CheckDownloadFolder(&refused_one, {"/Users/me/Papers", folder_id}, mac), "and it stays so");
  };
  DownloadFolderInputs wrong = mac;
  wrong.named_place = true;  // the plan's own answer counts, not the caller's
  refused_plan(plan, {"/Volumes/Elsewhere", folder_id}, wrong, outside);
  refused_plan(plan, {"/Users/me/Papers", FileIdentity()}, mac, "it could not be checked");
  refused_plan(plan, {"/Users/me/Papers", FileIdentity{5, 0, 0}}, mac, "it could not be checked");
  refused_plan(plan, {"", folder_id}, mac, "it is not a full path");
  refused_plan(plan, ResolvedFolder(), mac, "it is not a full path");
  refused_plan(good, {"/Users/me/Library/x", folder_id}, mac, "it is in your Library folder");
  DownloadPlan place = plan;
  place.named_place = true;
  Check(CheckDownloadFolder(&place, {"/Volumes/Elsewhere", folder_id}, mac), "a named place may lead there");
  CheckEq(place.destination.real_path, "/Volumes/Elsewhere", "and that is where the file goes");
  Check(FileIdentity{0, 1, 0}.Known() && FileIdentity{0, 0, 1}.Known() && !FileIdentity{1, 0, 0}.Known(), "either half of a file number is one");
  DownloadPlan nowhere;
  nowhere.rule_id = "x";
  nowhere.file_name = "n.pdf";
  Check(CheckDownloadFolder(&nowhere, ResolvedFolder(), mac) && nowhere.file_name == "n.pdf" && nowhere.destination == ResolvedFolder(), "a plan with no folder has nothing to check");

  g_section = "plan folder again";
  const ResolvedFolder papers{"/Users/me/Documents/Papers", folder_id};
  DownloadPlan again = good;
  Check(ConfirmDownloadFolder(&again, papers) && again == good, "the same folder: the plan stays");
  const auto swapped = [&](const DownloadPlan& from, const ResolvedFolder& now, const std::string& reason) {
    DownloadPlan refused_one = from;
    Check(!ConfirmDownloadFolder(&refused_one, now), "not confirmed: " + reason);
    DownloadPlan want;
    want.rule_id = "x";
    want.skipped = reason;
    Check(refused_one == want, "only the rule and the reason are left: no folder, nothing to open or clean up");
    Check(!ConfirmDownloadFolder(&refused_one, papers) && refused_one == want, "and it stays so");
  };
  const std::string changed = "the folder changed after it was checked";
  swapped(good, {"/Users/me/Elsewhere", folder_id}, changed);
  swapped(good, {"/Users/me/Documents/papers", folder_id}, changed);
  swapped(good, {"/Users/me/Documents/Papers", FileIdentity{1, 0, 43}}, changed);
  swapped(good, {"/Users/me/Documents/Papers", FileIdentity{2, 0, 42}}, changed);
  swapped(good, {"/Users/me/Documents/Papers", FileIdentity()}, changed);
  swapped(good, ResolvedFolder(), changed);
  swapped(plan, ResolvedFolder(), "the folder was not checked");
  swapped(plan, papers, "the folder was not checked");
  DownloadPlan unknown = good;
  unknown.destination.identity = FileIdentity();
  swapped(unknown, unknown.destination, "the folder was not checked");
  Check(ConfirmDownloadFolder(&nowhere, papers) && nowhere.file_name == "n.pdf", "a plan with no folder passes");
}

// ---- Opening ----

DownloadOpenFacts Facts(const std::string& path = "/Users/me/Downloads/a.png") {
  DownloadOpenFacts facts;
  facts.off_the_record = false;
  facts.completed = true;
  facts.danger = DownloadDanger::kNotDangerous;
  facts.security = DownloadSecurity::kSecure;
  facts.url_check_passed = true;
  facts.every_hop_secure = true;
  facts.type_opens_by_itself = true;
  facts.executable = false;
  facts.user_gesture = true;
  facts.by_program = false;
  facts.programs_quiet = true;
  facts.interrupted = false;
  facts.local_volume = true;
  facts.from_service_worker = false;
  facts.content_matches = true;
  facts.quarantined = true;
  facts.programs_allowed = true;
  facts.written = FileIdentity{1, 0, 7};
  facts.at_path = FileIdentity{1, 0, 7};
  facts.regular = true;
  facts.file_path = path;
  return facts;
}

void Opening() {
  g_section = "open";
  const PlaceInputs places = Places();
  const auto why = [&](const DownloadOpenFacts& facts, const std::string& open_with = "default") {
    const DownloadOpenDecision decision = DecideDownloadOpen(open_with, facts, places);
    Check(decision.open == decision.refusal.empty(), "open, or a reason");
    Check(decision.open || decision.program.empty(), "no program for a file that is not opened");
    return decision.refusal;
  };
  CheckEq(why(Facts()), "", "a clean, finished, secure image opens");
  Check(DecideDownloadOpen("default", Facts(), places).program.empty(), "with the system's app");
  const DownloadOpenDecision nothing = DecideDownloadOpen("", Facts(), places);
  Check(!nothing.open && nothing.refusal.empty(), "no open_with: nothing to do, nothing to say");
  const DownloadOpenDecision with = DecideDownloadOpen("{path:preview}", Facts(), places);
  Check(with.open, "a named app");
  CheckEq(with.program, "/System/Applications/Preview.app", "its full path");

  // What a caller does not say refuses.
  DownloadOpenFacts blank;
  blank.file_path = "/Users/me/Downloads/a.png";
  Check(!DecideDownloadOpen("default", blank, places).open, "nothing said, nothing opened");
  Check(blank.off_the_record && !blank.completed && blank.danger == DownloadDanger::kUnknown && blank.security == DownloadSecurity::kUnknown &&
            !blank.url_check_passed && !blank.every_hop_secure && !blank.type_opens_by_itself && blank.executable && !blank.programs_allowed && !blank.written.Known() &&
            !blank.at_path.Known() && !blank.regular && !blank.user_gesture && blank.by_program && !blank.programs_quiet && blank.interrupted && !blank.local_volume && blank.from_service_worker && !blank.content_matches && !blank.quarantined,
        "every fact starts at the answer that refuses");

  DownloadOpenFacts facts = Facts();
  facts.off_the_record = true;
  CheckEq(why(facts), "private and guest windows open nothing", "private");
  facts = Facts();
  facts.completed = false;
  CheckEq(why(facts), "the download is not complete", "not complete");
  facts = Facts();
  facts.danger = DownloadDanger::kWarned;
  CheckEq(why(facts), "Crescent warned about this file", "a warning");
  CheckEq(why(facts, "{path:preview}"), "Crescent warned about this file", "a warning, with a named app");
  facts.danger = DownloadDanger::kUnknown;
  CheckEq(why(facts), "there is no answer about this download yet", "no verdict");
  facts = Facts();
  facts.security = DownloadSecurity::kInsecure;
  CheckEq(why(facts), "the download was not secure", "insecure");
  facts.security = DownloadSecurity::kUnknown;
  CheckEq(why(facts), "it is not known whether the download was secure", "unknown transport");
  facts = Facts();
  facts.url_check_passed = false;
  CheckEq(why(facts), kDownloadAddressesNotLookedUp, "no address check, though nothing was warned");
  CheckEq(why(facts, "{path:preview}"), kDownloadAddressesNotLookedUp, "with a named app too");
  facts = Facts();
  facts.every_hop_secure = false;
  CheckEq(why(facts), "a step of the download was not secure", "a plain step, though the download passed for secure");
  CheckEq(why(facts, "{path:preview}"), "a step of the download was not secure", "with a named app too");
  facts = Facts();
  facts.type_opens_by_itself = false;
  CheckEq(why(facts), "Crescent does not open this type of file by itself", "a type Chromium would not open");
  for (const std::string& opener : {std::string("default"), std::string("{path:preview}")}) {
    facts = Facts();
    facts.user_gesture = false;
    CheckEq(why(facts, opener), "no click of yours started the download", "a page that starts a download by itself, " + opener);
    facts = Facts();
    facts.by_program = true;
    CheckEq(why(facts, opener), "an extension, a script or a debugger may have started the download", "an extension or a script, " + opener);
    facts = Facts();
    facts.programs_quiet = false;
    CheckEq(why(facts, opener), "a debugger or a script was on a page in the last five minutes, or may have been", "one that let go again, " + opener);
    facts = Facts();
    facts.interrupted = true;
    CheckEq(why(facts, opener), "the download was interrupted and went on later", "a resumed download, " + opener);
    facts = Facts();
    facts.local_volume = false;
    CheckEq(why(facts, opener), kDownloadNotOnLocalVolume, "a network volume, " + opener);
    facts = Facts();
    facts.from_service_worker = true;
    CheckEq(why(facts, opener), "the site's service worker made the download, so where it came from is not known", "a service worker's answer, " + opener);
    facts = Facts();
    facts.content_matches = false;
    CheckEq(why(facts, opener), "what is in the file is not what its name says", "a name that lies, " + opener);
    facts = Facts();
    facts.quarantined = false;
    CheckEq(why(facts, opener), "the file does not have macOS's quarantine mark", "no quarantine mark, " + opener);
  }
  Check(DecideDownloadOpen("default", facts, Places(Os::kLinux)).open, "a system with no quarantine mark is not asked for one");
  facts = Facts();
  facts.executable = true;
  CheckEq(why(facts), "it is a program or an installer", "an execute bit");
  facts.file_path = "/Users/me/Downloads/a.exe";
  CheckEq(why(facts), "it is a program or an installer", "whatever its type");
  CheckEq(why(Facts("/Users/me/Downloads/README")), "it has no file type", "no extension");
  CheckEq(why(Facts("/Users/me/Downloads/.profile")), "it has no file type", "a hidden name is no extension");
  for (const std::string ending : {".", " ", ". ", " ."}) {
    CheckEq(why(Facts("/Users/me/Downloads/a.txt" + ending)), "its name ends in a dot or a space", "a.txt" + ending);
    CheckEq(why(Facts("/Users/me/Downloads/a.pdf" + ending), "{path:preview}"), "its name ends in a dot or a space", "with a named app");
  }
  PlaceInputs linux_places = Places(Os::kLinux);
  CheckEq(DecideDownloadOpen("default", Facts("/home/me/a.txt."), linux_places).refusal, "its name ends in a dot or a space", "on Linux too");
  CheckEq(why(Facts("/Users/me/a.pdf/tool")), "it has no file type", "the file's own name");
  CheckEq(why(Facts("a.pdf")), "the file is not known", "not a full path");
  CheckEq(why(Facts("")), "the file is not known", "no path");

  // The verdict is about the file that was written. Another file at its path, put there after the check, gets none of it.
  g_section = "open the written file";
  const std::string not_written = "it is not known to be the file that was downloaded";
  for (const FileIdentity& other : {FileIdentity{1, 0, 8}, FileIdentity{1, 1, 7}, FileIdentity{2, 0, 7}, FileIdentity{}}) {
    facts = Facts();
    facts.at_path = other;
    CheckEq(why(facts), not_written, "another file at the path: " + std::to_string(other.volume) + " " + std::to_string(other.high) + " " + std::to_string(other.low));
    CheckEq(why(facts, "{path:preview}"), not_written, "with a named app too");
  }
  facts = Facts();
  facts.written = FileIdentity{};
  CheckEq(why(facts), not_written, "the written file is not known");
  facts.at_path = FileIdentity{};
  CheckEq(why(facts), not_written, "and two unknown files are not one");
  facts = Facts();
  facts.regular = false;
  CheckEq(why(facts), not_written, "not a plain file");
  facts = Facts();
  facts.written = facts.at_path = FileIdentity{1, 7, 0};
  CheckEq(why(facts), "", "a number in the high half alone is known");

  g_section = "open list";
  const std::string not_listed = "Crescent does not open this type of file for a rule";
  const std::string needs_app = "Crescent opens this type only with an app that open_with names";
  for (const std::string extension : {"png", "jpg", "jpeg", "gif", "webp", "heic", "heif", "bmp", "tif", "tiff", "avif", "txt", "log"}) {
    CheckEq(why(Facts("/Users/me/Downloads/a." + extension)), "", extension);
    CheckEq(why(Facts("/Users/me/Downloads/a." + extension), "{path:preview}"), "", extension + " with a named app");
    Check(DownloadTypeOpens("a." + extension, false) && DownloadTypeOpens("a." + extension, true), extension + " opens");
  }
  for (const std::string extension : {"pdf", "mp3", "m4a", "wav", "flac", "mp4", "m4v", "webm", "ogg"}) {
    CheckEq(why(Facts("/Users/me/Downloads/a." + extension)), needs_app, extension);
    CheckEq(why(Facts("/Users/me/Downloads/a." + extension), "{path:preview}"), "", extension + " with a named app");
    Check(!DownloadTypeOpens("a." + extension, false) && DownloadTypeOpens("a." + extension, true), extension + " opens in a named app only");
  }
  for (const std::string extension :
       {"zzz",     "unknown",  "appinstaller", "msix",     "msixbundle", "appx",     "appxbundle", "application", "jnlp",       "command",  "terminal", "workflow",
        "pkg",     "mpkg",     "dmg",          "iso",      "img",        "exe",      "msi",        "app",         "sh",         "py",       "js",       "jar",
        "bat",     "cmd",      "ps1",          "vbs",      "hta",        "reg",      "lnk",        "url",         "desktop",    "webloc",   "fileloc",  "inetloc",
        "scpt",    "dylib",    "so",           "dll",      "deb",        "rpm",      "appimage",   "apk",         "flatpakref", "snap",     "crx",      "xpi",
        "mobileconfig",        "zip",          "rar",      "7z",         "tar",      "gz",         "tgz",         "bz2",        "tbz",      "tbz2",     "xz",
        "txz",     "zst",      "tzst",         "rtf",      "rtfd",       "doc",      "docx",       "xls",         "xlsx",       "ppt",      "pptx",     "docm",
        "xlsm",    "pptm",     "odt",          "ods",      "odp",        "pages",    "numbers",    "key",         "epub",       "csv",      "tsv",      "md",
        "svg",     "html",     "htm",          "xhtml",    "xml",        "mov",      "mkv",        "avi",         "flv",        "mpg",      "mpeg",     "3gp",
        "ogv",     "oga",      "opus",         "aac",      "aif",        "aiff",     "wmv",        "wma",         "m3u",        "jpe",      "ico",      "jxl",
        "pdfx",    "exe_"}) {
    CheckEq(why(Facts("/Users/me/Downloads/a." + extension)), not_listed, extension);
    CheckEq(why(Facts("/Users/me/Downloads/a." + extension), "{path:preview}"), not_listed, extension + " with a named app");
    Check(!DownloadTypeOpens("a." + extension, false) && !DownloadTypeOpens("a." + extension, true), extension + " does not open");
  }
  CheckEq(why(Facts("/Users/me/Downloads/PHOTO.PNG")), "", "capitals");
  CheckEq(why(Facts("/Users/me/Downloads/REPORT.PDF"), "{path:preview}"), "", "capitals in a named app");
  CheckEq(why(Facts("/Users/me/Downloads/report.png.exe")), not_listed, "the last extension counts");
  CheckEq(why(Facts("/Users/me/Downloads/invoice.pdf.command"), "{path:preview}"), not_listed, "the last extension counts");
  CheckEq(why(Facts("/Users/me/Downloads/setup.exe.png")), "", "and only the last");
  Check(!DownloadTypeOpens("png", true) && !DownloadTypeOpens(".png", true) && !DownloadTypeOpens("apng", true), "a name with no extension");
  Check(!DownloadTypeOpens("a.png.", true) && !DownloadTypeOpens("a.pdf ", true), "the name as it is given");

  g_section = "open windows";
  PlaceInputs windows;
  windows.os = Os::kWindows;
  windows.paths = {{"viewer", "C:\\Tools\\viewer.exe"}};
  const DownloadOpenFacts png = Facts("C:\\Users\\Me\\a.png");
  Check(DecideDownloadOpen("default", png, windows).open, "the system's app on Windows");
  CheckEq(DecideDownloadOpen("{path:viewer}", png, windows).refusal, kProgramsPlatformMessage, "no programs on Windows");
  Check(DecideDownloadOpen("default", Facts("C:\\Users\\Me\\a.txt. ."), windows).open, "Windows drops trailing dots and spaces: a.txt. . is a.txt");
  CheckEq(DecideDownloadOpen("default", Facts("C:\\Users\\Me\\setup.exe. "), windows).refusal, not_listed, "and setup.exe. is setup.exe");
  CheckEq(DecideDownloadOpen("default", Facts("C:\\Users\\Me\\README. "), windows).refusal, "it has no file type", "with no extension left");
  CheckEq(DecideDownloadOpen("default", Facts("C:\\Files\\a.png\\tool"), windows).refusal, "it has no file type", "a backslash separates");

  g_section = "open windows paths";
  const std::string not_plain = "its path is not a plain Windows path";
  for (const std::string path : {"C:\\Test\\report:preview.png", "C:\\Test\\NUL.txt", "C:\\Test\\nul\\a.png", "C:\\Test\\Con .png", "C:\\Test\\com1.png", "C:\\Test\\lpt\xC2\xB3.txt",
                                 "C:\\Test\\AUX.. \\a.txt", "\\\\server\\.\\photo.png", "\\\\server\\..\\photo.png", "\\\\server\\\\photo.png", "\\\\..\\share\\photo.png", "\\\\server\\...\\photo.png", "\\\\server\\ \\photo.png", "\\\\...\\share\\photo.png", "\\\\?\\C:\\Test\\a.png", "\\\\.\\C:\\a.png", "\\\\?\\Volume{abc}\\a.png", "\\\\.\\pipe\\a.png", "\\\\a.png", "C:\\Test\\a.png::$DATA"}) {
    CheckEq(DecideDownloadOpen("default", Facts(path), windows).refusal, not_plain, path);
  }
  for (const std::string path : {"C:\\Test\\console.png", "C:/Test/a.png", "C:\\.\\a.png", "C:\\Test\\\\a.png", "\\\\server\\share\\a.png", "\\\\server\\share\\.\\a.png", "C:\\Test\\com10.txt"}) {
    Check(DecideDownloadOpen("default", Facts(path), windows).open, "opens: " + path);
  }
  CheckEq(why(Facts("/Users/me/Downloads/NUL.txt")), "", "a device name is Windows only");

  g_section = "open final name";
  for (const std::string& opener : {std::string("default"), std::string("{path:preview}")}) {
    CheckEq(why(Facts("/Users/me/Downloads/x.tar.gz"), opener), not_listed, "x.tar.gz " + opener);
    CheckEq(why(Facts("/Users/me/Downloads/x.pdf.app"), opener), not_listed, "x.pdf.app " + opener);
    CheckEq(why(Facts("/Users/me/Downloads/x.\xD1\x80" "ng"), opener), not_listed, "a Cyrillic letter in the extension " + opener);
    CheckEq(why(Facts("/Users/me/Downloads/x"), opener), "it has no file type", "no extension " + opener);
  }
  // The name on disk is what is judged, not the one the download started with or the one a rule planned.
  const std::optional<DownloadPlan> planned = PlanDownload(Resolve(Table("type = \"png\"\nname = \"report\"\nopen_with = \"default\"\n")), Subject("photo.png"), places);
  Check(planned && planned->file_name == "report.png", "planned as report.png");
  const std::string opener = planned ? planned->open_with : std::string();
  CheckEq(why(Facts("/Users/me/Downloads/report.command"), opener), not_listed, "it ended up a command file");
  CheckEq(why(Facts("/Users/me/Downloads/report.png.exe"), opener), not_listed, "or a program");
  CheckEq(why(Facts("/Users/me/Downloads/report.pdf"), opener), "Crescent opens this type only with an app that open_with names", "or a PDF");
  CheckEq(why(Facts("/Users/me/Downloads/report (1).png"), opener), "", "a number for a second copy keeps the type");

  g_section = "open programs";
  facts = Facts();
  facts.programs_allowed = false;
  CheckEq(why(facts, "{path:preview}"), kProgramsSwitchMessage, "Run my programs is off");
  CheckEq(why(facts), "", "which the system's app does not need");
  CheckEq(why(Facts(), "{path:vlc}"), "choose a folder for `vlc` on this computer", "an app this computer does not have");
  const std::string needs_an_app = "open_with opens files with an app; for a program, use a download-finished hook";
  for (const std::string path : {"/opt/homebrew/bin/mpv", "/Applications/App.app/Contents/MacOS/app", "/Applications/.app", "/Applications/Viewer.app.sh", "/Applications/Viewerapp"}) {
    PlaceInputs other = Places();
    other.paths = {{"tool", path}};
    CheckEq(DecideDownloadOpen("{path:tool}", Facts(), other).refusal, needs_an_app, "not an app: " + path);
    other.os = Os::kLinux;
    Check(DecideDownloadOpen("{path:tool}", Facts(), other).open, "which only macOS has: " + path);
  }
  for (const std::string path : {"/Applications/Viewer.app/", "/Applications/VIEWER.APP"}) {
    PlaceInputs other = Places();
    other.paths = {{"tool", path}};
    CheckEq(DecideDownloadOpen("{path:tool}", Facts(), other).refusal, "", "an app: " + path);
  }
  CheckEq(why(Facts(), "/bin/sh"), "open_with must be \"default\" or {path:name}", "nothing else is a program");
  CheckEq(why(Facts(), "Preview"), "open_with must be \"default\" or {path:name}", "nor a bare name");
}

// What can be refused before a file is read, and what is asked again after it.
void OpeningSteps() {
  g_section = "open early";
  const PlaceInputs places = Places();
  // As it is before the file is read: nothing about the disk is known.
  DownloadOpenFacts facts = Facts();
  const DownloadOpenFacts blank;
  facts.executable = blank.executable;
  facts.content_matches = blank.content_matches;
  facts.quarantined = blank.quarantined;
  facts.written = blank.written;
  facts.at_path = blank.at_path;
  facts.regular = blank.regular;
  const auto early = [&](const DownloadOpenFacts& known, bool looked_up, const std::string& open_with = "default") {
    return EarlyDownloadOpenRefusal(open_with, known, places, looked_up);
  };
  Check(!DecideDownloadOpen("default", facts, places).open, "it is no leave to open");
  CheckEq(early(facts, true), "", "nothing to refuse yet");
  DownloadOpenFacts other = facts;
  other.url_check_passed = false;
  CheckEq(early(other, false), "", "the addresses are not looked up yet");
  other = facts;
  other.local_volume = false;
  CheckEq(early(other, false), "", "nor is the volume");
  CheckEq(early(other, true), kDownloadNotOnLocalVolume, "and then it is");
  other = facts;
  other.url_check_passed = false;
  CheckEq(early(other, true), kDownloadAddressesNotLookedUp, "and then they are");
  other = facts;
  other.user_gesture = false;
  CheckEq(early(other, false), "no click of yours started the download", "a click");
  other = facts;
  other.danger = DownloadDanger::kWarned;
  CheckEq(early(other, false), "Crescent warned about this file", "a verdict");
  other = facts;
  other.file_path = "/Users/me/Downloads/a.zip";
  CheckEq(early(other, false), "Crescent does not open this type of file for a rule", "a type");
  other = facts;
  other.programs_allowed = false;
  CheckEq(early(other, false, "{path:preview}"), kProgramsSwitchMessage, "a named app with the switch off");
  CheckEq(early(facts, false, "{path:vlc}"), "choose a folder for `vlc` on this computer", "an app this computer does not have");

  g_section = "open: who was on a page";
  static_assert(kDownloadProgramQuietMs == 300'000);
  DownloadProgramWatch watch;
  Check(!watch.running() && !watch.Quiet(10'000'000), "no watch, nothing known");
  watch.Seen(5);
  Check(!watch.running() && !watch.Quiet(10'000'000), "and nothing seen starts it");
  watch.Start(1'000);
  Check(watch.running() && !watch.Quiet(1'000) && !watch.Quiet(300'999), "a watch that has not run for long enough");
  Check(watch.Quiet(301'000), "and then it has");
  watch.Start(301'000);
  Check(watch.Quiet(301'000), "it starts once");
  watch.Seen(400'000);
  Check(!watch.Quiet(400'000) && !watch.Quiet(699'999), "one that let go less than five minutes ago");
  Check(watch.Quiet(700'000), "and longer ago");
  watch.Stop();
  Check(!watch.running() && !watch.Quiet(9'000'000), "a watch that ended");
  DownloadProgramWatch first;
  first.Start(1'000, /*nothing_before=*/true);
  Check(first.Quiet(1'000), "a watch that began with the browser: there was nobody before it");
  first.Seen(2'000);
  Check(!first.Quiet(2'000) && !first.Quiet(301'999) && first.Quiet(302'000), "and who comes then is seen as ever");
  first.Start(400'000, /*nothing_before=*/true);
  first.Seen(400'001);
  first.Start(400'002, /*nothing_before=*/true);
  Check(!first.Quiet(400'002), "and it does not start again");
  watch.Start(800'000);
  Check(!watch.Quiet(1'099'999) && watch.Quiet(1'100'000), "starts from nothing");
  Check(!watch.Quiet(700'000), "a clock that went back");

  g_section = "open late";
  Check(!LateDownloadOpenRefusal(DownloadOpenLastFacts(), false).empty(), "nothing said, nothing opened");
  DownloadOpenLastFacts good;
  good.in_downloads = true;
  good.opened = false;
  good.list_in_force = true;
  CheckEq(LateDownloadOpenRefusal(good, false), "", "all is as it was");
  CheckEq(LateDownloadOpenRefusal(good, true), kProgramsSwitchMessage, "Run my programs was turned off");
  good.programs_allowed = true;
  CheckEq(LateDownloadOpenRefusal(good, true), "", "or not");
  DownloadOpenLastFacts late = good;
  late.in_downloads = false;
  CheckEq(LateDownloadOpenRefusal(late, false), "the download was changed or removed while the file was read", "removed");
  late = good;
  late.opened = true;
  CheckEq(LateDownloadOpenRefusal(late, false), "it was opened while the file was read", "opened by the person");
  late = good;
  late.list_in_force = false;
  CheckEq(LateDownloadOpenRefusal(late, false), "Safe Browsing was turned off or got a new list while the file was read", "a stale proof");
}

// The answer for a content given whole, cut in two at every place, and byte by byte, which must not matter.
bool ContentMatches(const std::string& name, std::string_view content) {
  const auto in_parts = [&](size_t first, size_t rest) {
    DownloadContentCheck check(name);
    check.Add(content.substr(0, first));
    for (size_t at = first; at < content.size(); at += rest) check.Add(content.substr(at, rest));
    return check.Matches();
  };
  const bool whole = in_parts(content.size(), 1);
  Check(in_parts(0, 1) == whole, "byte by byte: " + name);
  if (content.size() <= 100) {
    for (size_t cut = 1; cut < content.size(); ++cut) Check(in_parts(cut, content.size()) == whole, "in two parts: " + name);
  }
  return whole;
}

// What a file holds against what its name says.
void Contents() {
  g_section = "contents";
  const auto bytes = [](std::string_view text) { return std::string(text); };
  const std::string mp4 = bytes({"\0\0\0\x18" "ftypisom\0\0\2\0isommp42", 24}) + "rest";
  const std::string m4a = bytes({"\0\0\0\x14" "ftypM4A \0\0\0\0isom", 20});
  const std::string quicktime = bytes({"\0\0\0\x14" "ftypqt  \0\0\0\0qt  ", 20});
  const std::string avif = bytes({"\0\0\0\x18" "ftypavif\0\0\0\0mif1miaf", 24});
  const std::string heic = bytes({"\0\0\0\x18" "ftypmif1\0\0\0\0mif1heic", 24});
  const std::string bmp = bytes({"BM\x46\0\0\0\0\0\0\0\x36\0\0\0\x28\0\0\0more", 22});
  const std::string webm = bytes({"\x1A\x45\xDF\xA3\x8B\x42\x86\x81\1\x42\x82\x84webm", 16});
  const std::string matroska = bytes({"\x1A\x45\xDF\xA3\x9F\x42\x86\x81\1\x42\x82\x88matroska", 20});
  const std::string png = bytes({"\x89PNG\r\n\x1a\n\0\0\0\x0DIHDR\0\0\0\1\0\0\0\2\x08\6\0\0\0crc!", 33});
  const std::string gif = bytes({"GIF89a\1\0\1\0\x80\0\0rgbRGB\x21\xF9", 21});
  const std::string pdf = "%PDF-1.7\n";
  const std::string wav = bytes({"RIFF\1\0\0\0WAVEfmt \x10\0\0\0", 20});
  const std::string flac = bytes({"fLaC\0\0\0\x22", 8});
  const std::string ogg = bytes({"OggS\0\2\0\0\0\0\0\0\0\0\1\2\3\4\0\0\0\0\5\6\7\x08\1\x1E", 28});
  const std::string webp = bytes({"RIFF\1\0\0\0WEBPVP8 ", 16});
  const std::string tif = bytes({"II*\0\x08\0\0\0", 8});
  const std::string jpg = bytes({"\xFF\xD8\xFF\xE0\0\x10JFIF", 10});
  const std::string id3 = bytes({"ID3\4\0\0\0\0\0\0", 10});
  const std::vector<std::pair<std::string, std::string>> good = {
      {"png", png}, {"jpg", jpg}, {"jpeg", bytes({"\xFF\xD8\xFF\xE1\1\0Exif", 10})}, {"gif", gif}, {"gif", bytes({"GIF87a\1\0\1\0\0\0\0,", 14})}, {"webp", webp},
      {"bmp", bmp}, {"tif", tif}, {"tiff", bytes({"MM\0*\0\0\0\x08", 8})}, {"avif", avif}, {"heic", heic}, {"heif", heic}, {"txt", "Hello.\n"},
      {"log", "12:00 started\r\n\t42 \xE2\x82\xAC\n"}, {"pdf", pdf}, {"mp4", mp4}, {"m4v", mp4}, {"m4a", m4a}, {"mp3", id3},
      {"mp3", bytes({"\xFF\xFB\x90\x64\0\0\0\0\0\0", 10})}, {"wav", wav}, {"flac", flac}, {"webm", webm}, {"ogg", ogg}};
  for (const auto& [extension, content] : good) {
    Check(ContentMatches("a." + extension, content), "is " + extension);
    Check(ContentMatches("A." + extension, content + "more"), "is " + extension + ", when there is more of it");
    Check(DownloadTypeOpens("a." + extension, true), "a type that opens: " + extension);
    // Under every other name it is not that type, but for the names of one format.
    for (const auto& [other, unused] : good) {
      const auto family = [](const std::string& type) {
        if (type == "jpeg") return std::string("jpg");
        if (type == "tiff") return std::string("tif");
        if (type == "log") return std::string("txt");
        if (type == "heif") return std::string("heic");
        if (type == "m4v" || type == "m4a") return std::string("mp4");
        return type;
      };
      // AVIF names HEIF's own brand too: an image under the name of an image.
      if (family(other) == family(extension) || (extension == "avif" && family(other) == "heic")) continue;
      Check(!ContentMatches("a." + other, content), extension + " is not " + other);
    }
    Check(!ContentMatches("a." + extension, "") && !ContentMatches("a." + extension, std::string(1, '\0')), "nothing is no " + extension);
    // Not a byte more is read than there is.
    if (extension != "txt" && extension != "log") {
      for (size_t size = 0; size < std::min<size_t>(content.size(), 6); ++size) Check(!ContentMatches("a." + extension, content.substr(0, size)), "the start alone is no " + extension);
    }
    Check(!ContentMatches("a", content) && !ContentMatches("a." + extension + ".zip", content), "the last extension says: " + extension);
  }
  // Every type that opens has a check of its own: what no format starts with is refused for each.
  for (const std::string extension : {"png", "jpg", "jpeg", "gif", "webp", "heic", "heif", "bmp", "tif", "tiff", "avif", "txt", "log", "pdf", "mp3", "m4a", "wav", "flac", "mp4", "m4v", "webm", "ogg"}) {
    Check(!ContentMatches("a." + extension, bytes({"\xCF\xFA\xED\xFE\7\0\0\1\0\0\0\0\0\0\0\0\0\0\0\0", 20})), "a program named ." + extension);
    Check(!ContentMatches("a." + extension, "<!DOCTYPE html><script>1</script>"), "a page named ." + extension);
    Check(!ContentMatches("a." + extension, "PK\3\4 and more of the archive"), "an archive named ." + extension);
  }
  Check(!ContentMatches("a.mp4", quicktime), "QuickTime alone is no MP4");
  Check(!ContentMatches("a.webm", matroska), "other Matroska is no WebM");
  Check(!ContentMatches("a.bmp", "BMW is a maker of cars"), "two letters are no picture");
  std::string reserved = bmp;
  reserved[7] = 'x';
  Check(!ContentMatches("a.bmp", reserved), "nor is one whose empty fields are not empty");
  Check(!ContentMatches("a.mp4", mp4.substr(0, 20)), "a first box that is cut off");
  Check(!ContentMatches("a.mp3", bytes({"\xFF\xFE" "a\0b\0c\0d\0", 10})), "a UTF-16 mark is no MP3 frame");

  g_section = "contents text";
  const auto text = [](std::string_view content) { return ContentMatches("a.txt", content); };
  for (const std::string_view content : {"<html>", "<!doctype html>", "<?xml version=\"1.0\"?>", "</p>", "  \r\n\t<Body>", "\xEF\xBB\xBF<html>", "\xEF\xBB\xBF \n<a>", "{\\rtf1 x}", " {\\rtf1 x}", "%PDF-1.4",
                                         "#!/bin/sh\n", "a\x1b[31m", "a\x7f", "\xFF\xFEh\0i\0", "caf\xE9", "\xC0\xAF", "a\x08" "b"}) {
    Check(!text(content), "not plain text: " + ShownText(content));
  }
  Check(!text(std::string_view("a\0b", 3)), "a zero byte");
  for (const std::string_view content : {"a < b", "<", "< b", "<3 you", "<<<< HEAD", "a <html> tag", "\xEF\xBB\xBFhello", "caf\xC3\xA9", " \n", "{a}", "# heading", "page\fpage"}) {
    Check(text(content), "plain text: " + ShownText(content));
  }
  for (const std::string_view cut : {"\xE2", "\xE2\x82", "\xF0\x9F\x98"}) Check(!text("a" + std::string(cut)), "a character that the file's own end cuts");
  // To the last byte, wherever the parts end.
  const std::string long_text(3 * kDownloadHeadBytes, 'a');
  Check(text(long_text + "\xF0\x9F\x98\x80" + long_text), "a long text");
  Check(!text(long_text + "\xFF"), "a bad byte far in");
  Check(!text(long_text + std::string(1, '\0') + long_text), "a zero byte far in");
  Check(!text(long_text + "\x1b]"), "a control character far in");
  Check(!text(std::string(3 * kDownloadHeadBytes, ' ') + "<html>"), "a page after a lot of white space");
  Check(!text(" \xEF\xBB\xBF\n<html>") && !text("\xEF\xBB\xBF\xEF\xBB\xBF<html>"), "or after byte order marks wherever they are");

  g_section = "contents headers";
  // Each with one field that no file of the kind has.
  const auto with = [](std::string content, size_t at, std::string_view put) { return content.replace(at, put.size(), put); };
  const auto is_no = [&](const std::string& extension, const std::string& content, const std::string& what) { Check(!ContentMatches("a." + extension, content), what); };
  for (const auto& [extension, content] : good) {
    if (extension == "txt" || extension == "log") continue;
    const size_t at = content.substr(0, 3) == std::string(3, '\0') ? 4 : 0;  // ISO media has the size of its first box first
    is_no(extension, with(content, at, "x"), "another signature: " + extension);
  }
  is_no("png", with(png, 11, "\x0E"), "a PNG whose first chunk has another size");
  is_no("png", with(png, 12, "IDAT"), "or another name");
  is_no("png", with(png, 19, std::string_view("\0", 1)), "no width");
  is_no("png", with(png, 16, "\xFF"), "too much width");
  is_no("png", with(png, 23, std::string_view("\0", 1)), "no height");
  is_no("png", with(png, 20, "\xFF"), "too much height");
  is_no("png", with(png, 24, "\3"), "a depth that does not exist");
  is_no("png", with(png, 24, "\4"), "or not for its colours");
  is_no("png", with(png, 25, "\5"), "colours that do not exist");
  is_no("png", with(png, 26, "\1"), "another compression");
  is_no("png", with(png, 27, "\1"), "another filter");
  is_no("png", with(png, 28, "\2"), "another order of lines");
  is_no("png", png.substr(0, 32), "a PNG cut in its header");
  is_no("jpg", with(jpg, 3, "\xD9"), "a JPEG that ends as it starts");
  is_no("jpg", with(jpg, 3, "\x01"), "a marker that cannot come first");
  is_no("jpg", with(jpg, 5, "\1"), "a segment shorter than its own length");
  is_no("gif", with(gif, 6, std::string_view("\0", 1)), "a GIF with no width");
  is_no("gif", with(gif, 8, std::string_view("\0", 1)), "a GIF with no height");
  is_no("gif", with(gif, 19, "x"), "a GIF with neither image nor extension after its colours");
  is_no("gif", gif.substr(0, 19), "a GIF that ends in its colours");
  is_no("webp", with(webp, 12, "ALPH"), "a WebP that starts with another chunk");
  is_no("tif", with(tif, 4, "\7"), "a TIFF whose directory is in its header");
  is_no("pdf", "%PDF-x.7\n", "a PDF of no version");
  is_no("wav", with(wav, 13, "\1"), "a WAV whose first chunk has no name");
  is_no("flac", with(flac, 4, "\1"), "a FLAC that starts with another block");
  is_no("flac", with(flac, 7, "\x21"), "or one of another size");
  // `fields` in a header of their own size.
  const auto ebml = [](std::string_view fields) { return std::string("\x1A\x45\xDF\xA3") + static_cast<char>(0x80 | fields.size()) + std::string(fields); };
  is_no("webm", with(webm, 10, "\x83"), "a WebM with the word in another field");
  is_no("webm", ebml("webm\x42\x82\x88matroska"), "or before the field");
  is_no("webm", ebml("\x42\x82\x88matroska\x42\x83\x84webm"), "or in a field after it");
  is_no("webm", ebml("\x42\x82\x88matroska") + "webm", "or after the header");
  is_no("webm", ebml("\x42\x82\x88webmwebm"), "a longer type that starts as it");
  is_no("webm", ebml("\x42\x82\x83webm"), "a shorter one");
  is_no("webm", ebml("\x42\x82\x84webm\x42\x82\x88matroska"), "two types");
  is_no("webm", ebml("\x42\x82\x85webm"), "a field that is longer than its header");
  is_no("webm", ebml("\x42\x86\x81\1"), "a header with no type");
  is_no("webm", with(webm, 4, "\x8C"), "a header that is longer than the file");
  is_no("webm", with(webm, 4, "\xFF"), "or of no known length");
  is_no("webm", "\x1A\x45\xDF\xA3\xFF\x42\x82\x84webm\xEC\xF6" + std::string(118, 'x'), "also when the file goes on as far as that reads");
  Check(ContentMatches("a.webm", ebml("\x42\x82\x84webm\xEC\xF5" + std::string(117, 'x'))), "a header of nearly that size");
  is_no("webm", ebml("\x42\x82\x88matroska\x42\x82\x84webm"), "two types the other way round");
  is_no("webm", ebml("\x08name\x80\x42\x82\x84webm"), "a field whose name is too long");
  is_no("webm", ebml(std::string_view("\0webm", 5)), "a number that never ends");
  Check(ContentMatches("a.webm", ebml(std::string_view("\x42\x82\x86webm\0\0", 9))), "a type filled up with zeros");
  Check(ContentMatches("a.webm", bytes({"\x1A\x45\xDF\xA3\x01\0\0\0\0\0\0\x08\x42\x82\x40\x04webm", 20}) + "more"), "lengths of eight and of two bytes");
  is_no("ogg", with(ogg, 5, std::string_view("\0", 1)), "an Ogg that starts in the middle");
  is_no("ogg", with(ogg, 18, "\1"), "or on another page");
  is_no("ogg", with(ogg, 26, std::string_view("\0", 1)), "or with an empty one");
  is_no("mp3", with(id3, 3, "\7"), "an ID3 tag of no version");
  is_no("mp3", with(id3, 6, "\x80"), "or with a size that cannot be");

  g_section = "open bound";
  DownloadOpenLimit limit;
  const auto open_one = [&](int64_t now) {
    if (!limit.Reserve(now)) return false;
    limit.Opened(now);
    return true;
  };
  Check(open_one(1000) && open_one(1000) && open_one(2000), "three files");
  Check(!open_one(2000) && !open_one(60999), "and not a fourth in that minute");
  Check(open_one(61000) && open_one(61000) && !open_one(61999), "each is free again a minute after its own opening");
  Check(open_one(62000) && !open_one(62000), "one by one");
  Check(!open_one(0), "a clock that went back frees nothing");
  DownloadOpenLimit reading;
  Check(reading.Reserve(0) && reading.Reserve(0) && reading.Reserve(0) && !reading.Reserve(0), "no more than three are read at a time");
  Check(!reading.Reserve(10 * kDownloadOpenWindowMs), "however long they take");
  reading.Release();
  Check(reading.Reserve(0) && !reading.Reserve(0), "one that is not opened gives its place back");
  reading.Opened(0);
  Check(!reading.Reserve(1), "one that is opened keeps it");
  Check(reading.Reserve(kDownloadOpenWindowMs) && !reading.Reserve(kDownloadOpenWindowMs), "for a minute");
  DownloadOpenLimit unused;
  unused.Release();
  Check(unused.Reserve(0) && unused.Reserve(0) && unused.Reserve(0) && !unused.Reserve(0), "a place given back twice is not two");

  g_section = "open status";
  DownloadOpenStatus status;
  CheckEq(status.text(), "", "nothing to say");
  const int64_t older = status.Start();
  const int64_t newer = status.Start();
  status.Refused(newer, "the newer one was refused");
  status.Opened(older);
  CheckEq(status.text(), "the newer one was refused", "an older opening's late success clears nothing");
  status.Refused(older, "the older one was refused");
  CheckEq(status.text(), "the newer one was refused", "nor does its late refusal say anything");
  const int64_t newest = status.Start();
  status.Opened(newest);
  CheckEq(status.text(), "", "a newer success does");
  status.Refused(newest, "macOS did not open it");
  CheckEq(status.text(), "macOS did not open it", "and the last word about one download counts");
}

// ---- Cleaning up ----

void Cleanup() {
  g_section = "cleanup";
  constexpr int64_t kHour = 60 * 60 * 1000;
  constexpr int64_t kDay = 24 * kHour;
  const int64_t done = 1'800'000'000'000;
  const ResolvedFolder folder{"/Users/me/Downloads", FileIdentity{7, 0, 100}};
  CleanupRecord record;
  record.path = "/Users/me/Downloads/a.dmg";
  record.folder = folder;
  record.file = FileIdentity{7, 3, 200};
  record.size = 100;
  record.modified_ns = 1'800'000'000'000'000'001;
  record.changed_ns = 1'800'000'000'000'000'002;
  record.completed_ms = done;
  record.seen_ms = done;
  record.rule_id = "installers";
  record.clean_after_days = 7;
  FileFacts same;
  same.exists = true;
  same.regular = true;
  same.identity = record.file;
  same.size = 100;
  same.modified_ns = record.modified_ns;
  same.changed_ns = record.changed_ns;
  // A sweep that may move files.
  const auto at = [](int64_t now_ms) { return CleanupSweep{now_ms, true}; };
  Check(!IsCleanupRecordStale(record, same, folder), "the same file");
  Check(IsCleanupDue(record, same, folder, at(done + 7 * kDay)), "due after 7 days");
  Check(IsCleanupDue(record, same, folder, at(done + 70 * kDay)), "and later");
  Check(!IsCleanupDue(record, same, folder, at(done + 7 * kDay - 1)), "not a millisecond before");
  Check(!IsCleanupDue(record, same, folder, at(done - kDay)), "nor before the download");
  Check(!IsCleanupDue(record, same, folder, CleanupSweep{done + 70 * kDay, false}), "not in a sweep that may not move");
  Check(!CleanupSweep().may_move && !IsCleanupDue(record, same, folder, CleanupSweep()), "which is what a sweep is until it is begun");
  CleanupRecord unseen = record;
  unseen.seen_ms = 0;
  Check(!IsCleanupDue(unseen, same, folder, at(done + 70 * kDay)), "not before a sweep has seen it");
  unseen.seen_ms = done + 3 * kDay;
  Check(!IsCleanupDue(unseen, same, folder, at(done + 10 * kDay - 1)), "the days run from the first sweep too");
  Check(IsCleanupDue(unseen, same, folder, at(done + 10 * kDay)), "a whole 7 after it");

  // Never due, and the record dropped.
  const auto stale = [&](const CleanupRecord& r, const FileFacts& file, const ResolvedFolder& in, const std::string& what) {
    Check(IsCleanupRecordStale(r, file, in), "stale: " + what);
    Check(!IsCleanupDue(r, file, in, at(done + 800 * kDay)), "never due: " + what);
  };
  FileFacts facts = same;
  facts.exists = false;
  stale(record, facts, folder, "gone or renamed");
  facts = same;
  facts.regular = false;
  stale(record, facts, folder, "a link or a folder in its place");
  facts = same;
  facts.identity.low += 1;
  stale(record, facts, folder, "another file of the same size and times");
  facts = same;
  facts.identity.high += 1;
  stale(record, facts, folder, "the other half of the number");
  facts = same;
  facts.identity.volume += 1;
  stale(record, facts, folder, "the same number on another disk");
  facts = same;
  facts.size = 101;
  stale(record, facts, folder, "edited: the size");
  facts = same;
  facts.modified_ns += 1;
  stale(record, facts, folder, "edited: a nanosecond later");
  facts = same;
  facts.modified_ns -= 1;
  stale(record, facts, folder, "an earlier time too");
  facts = same;
  facts.changed_ns += 1;
  stale(record, facts, folder, "changed, with its write time put back");
  ResolvedFolder moved = folder;
  moved.real_path = "/Users/me/Elsewhere";
  stale(record, same, moved, "a link above it now leads elsewhere");
  moved = folder;
  moved.identity.low += 1;
  stale(record, same, moved, "another folder at the same path");
  stale(record, same, ResolvedFolder(), "a folder that could not be read");

  // A fact that is not known, then and now, is not a match.
  CleanupRecord other = record;
  other.file = FileIdentity();
  facts = same;
  facts.identity = FileIdentity();
  stale(other, facts, folder, "no file identity");
  stale(record, facts, folder, "none now");
  other = record;
  other.folder.identity = FileIdentity();
  stale(other, same, other.folder, "no folder identity");
  other = record;
  other.folder.real_path.clear();
  stale(other, same, other.folder, "no folder path");
  other = record;
  other.size = -1;
  facts = same;
  facts.size = -1;
  stale(other, facts, folder, "a size nobody recorded");
  other = record;
  other.modified_ns = 0;
  facts = same;
  facts.modified_ns = 0;
  stale(other, facts, folder, "no write time");
  other = record;
  other.changed_ns = 0;
  facts = same;
  facts.changed_ns = 0;
  stale(other, facts, folder, "no change time");
  stale(record, FileFacts(), folder, "nothing known about the file");
  stale(CleanupRecord(), same, folder, "nothing recorded");

  other = record;
  other.clean_after_days = 0;
  Check(!IsCleanupDue(other, same, folder, at(done + 800 * kDay)) && !IsCleanupRecordStale(other, same, folder), "a rule that no longer cleans: never");
  other.clean_after_days = -1;
  Check(!IsCleanupDue(other, same, folder, at(done + 800 * kDay)), "a negative number");
  other.clean_after_days = 366;
  Check(!IsCleanupDue(other, same, folder, at(done + 800 * kDay)), "past the limit");
  other = record;
  other.completed_ms = 0;
  Check(!IsCleanupDue(other, same, folder, at(done + 800 * kDay)), "no completion time");

  const DownloadsResolved rules = Resolve("[download.installers]\ntype = \"dmg\"\nclean_after_days = 7\n[download.other]\ntype = \"pdf\"\nname = \"n\"\n");
  Check(CleanAfterDaysOf(rules, "installers") == 7, "the rule's days as they read now");
  Check(CleanAfterDaysOf(rules, "other") == 0, "a rule that does not clean");
  Check(CleanAfterDaysOf(rules, "gone") == 0, "a rule that is gone");
  Check(kMaxCleanupRecords == 5000 && kMaxCleanupPerPass == 100, "the limits of a pass");

  g_section = "cleanup decision";
  Check(DecideCleanup(record, same, folder, at(done + 7 * kDay)) == CleanupAction::kTrash, "due: to the Trash");
  Check(DecideCleanup(record, same, folder, at(done + 7 * kDay - 1)) == CleanupAction::kKeep, "not yet: kept");
  Check(DecideCleanup(record, same, folder, CleanupSweep{done + 70 * kDay, false}) == CleanupAction::kKeep, "a sweep that may not move: kept");
  other = record;
  other.clean_after_days = 0;
  Check(DecideCleanup(other, same, folder, at(done + 800 * kDay)) == CleanupAction::kKeep, "a rule that stopped cleaning: kept");
  facts = same;
  facts.exists = false;
  Check(DecideCleanup(record, facts, folder, at(done + 7 * kDay)) == CleanupAction::kDrop, "gone: dropped, due or not");
  Check(DecideCleanup(record, facts, folder, at(done)) == CleanupAction::kDrop, "before it is due too");
  Check(DecideCleanup(record, facts, folder, CleanupSweep()) == CleanupAction::kDrop, "and in a sweep that may not move");
  facts = same;
  facts.changed_ns += 1;
  Check(DecideCleanup(record, facts, folder, at(done + 7 * kDay)) == CleanupAction::kDrop, "changed: dropped");

  g_section = "cleanup failures";
  Check(kMaxCleanupAttempts == 3, "three attempts");
  CleanupRecord failing = record;
  const int64_t first = done + 7 * kDay;
  Check(NoteCleanupFailure(&failing, first), "one failure: kept");
  Check(failing.failed_attempts == 1 && failing.failed_ms == first, "counted");
  Check(DecideCleanup(failing, same, folder, at(first)) == CleanupAction::kKeep, "not again at once");
  Check(DecideCleanup(failing, same, folder, at(first + kDay - 1)) == CleanupAction::kKeep, "nor within a day");
  Check(DecideCleanup(failing, same, folder, at(first - 1)) == CleanupAction::kKeep, "nor on a clock that went back");
  Check(DecideCleanup(failing, same, folder, at(first + kDay)) == CleanupAction::kTrash, "a day later");
  Check(NoteCleanupFailure(&failing, first + kDay), "two: kept");
  Check(DecideCleanup(failing, same, folder, at(first + 2 * kDay - 1)) == CleanupAction::kKeep, "a day from the last one");
  Check(DecideCleanup(failing, same, folder, at(first + 2 * kDay)) == CleanupAction::kTrash, "the third try");
  Check(!NoteCleanupFailure(&failing, first + 2 * kDay), "three: given up");
  Check(DecideCleanup(failing, same, folder, at(first + 800 * kDay)) == CleanupAction::kDrop, "and dropped");
  Check(!IsCleanupDue(failing, same, folder, at(first + 800 * kDay)), "never due again");

  g_section = "cleanup stored state";
  // What was stored can be anything. No time is subtracted before it is looked at (the sanitizers check the arithmetic).
  const CleanupSweep late = at(done + 800 * kDay);
  const auto retry = [&](int attempts, int64_t failed_ms, CleanupAction want, const std::string& what) {
    CleanupRecord stored = record;
    stored.failed_attempts = attempts;
    stored.failed_ms = failed_ms;
    Check(DecideCleanup(stored, same, folder, late) == want, what);
    Check(IsCleanupDue(stored, same, folder, late) == (want == CleanupAction::kTrash), what + ", as due");
  };
  retry(1, 0, CleanupAction::kDrop, "a failure with no time");
  retry(2, -1, CleanupAction::kDrop, "with a time before 1970");
  retry(1, std::numeric_limits<int64_t>::min(), CleanupAction::kDrop, "with the smallest number");
  retry(-1, done, CleanupAction::kDrop, "a count below none");
  retry(1, late.now_ms + 1, CleanupAction::kKeep, "a failure later than now");
  retry(1, std::numeric_limits<int64_t>::max(), CleanupAction::kKeep, "the largest number");
  retry(1, late.now_ms - kDay, CleanupAction::kTrash, "a failure a day ago");
  retry(0, std::numeric_limits<int64_t>::min(), CleanupAction::kTrash, "no failure: its time says nothing");
  // A sweep made by hand can hold any time too.
  CleanupRecord furthest = record;
  furthest.failed_attempts = 1;
  furthest.failed_ms = std::numeric_limits<int64_t>::max();
  Check(!IsCleanupDue(furthest, same, folder, at(std::numeric_limits<int64_t>::min())), "the two ends of the range");
  for (const int64_t stored_ms : {std::numeric_limits<int64_t>::min(), int64_t{0}, std::numeric_limits<int64_t>::max()}) {
    CleanupRecord stored = record;
    stored.completed_ms = stored_ms;
    Check(!IsCleanupDue(stored, same, folder, late), "a completion time of " + std::to_string(stored_ms));
    stored = record;
    stored.seen_ms = stored_ms;
    Check(!IsCleanupDue(stored, same, folder, late), "a first sweep at " + std::to_string(stored_ms));
    Check(!IsCleanupDue(record, same, folder, at(stored_ms == std::numeric_limits<int64_t>::max() ? 0 : stored_ms)), "a sweep at " + std::to_string(stored_ms));
  }

  g_section = "cleanup clock";
  Check(kMaxCleanupSweepGapMs == 2 * kDay, "two days between sweeps");
  // The records and the last sweep's time as the browser keeps them, for one fresh download that is cleaned after `days`.
  struct Kept {
    std::vector<CleanupRecord> records;
    int64_t last_sweep_ms = 0;
  };
  const auto kept = [&](int days, int64_t last_sweep_ms) {
    Kept out;
    out.records = {record};
    out.records[0].seen_ms = 0;
    out.records[0].clean_after_days = days;
    out.last_sweep_ms = last_sweep_ms;
    return out;
  };
  const auto sweep = [&](Kept* state, int64_t now_ms) {
    const CleanupSweep begun = BeginCleanupSweep(&state->records, &state->last_sweep_ms, now_ms);
    Check(begun.now_ms == now_ms && state->last_sweep_ms == now_ms, "the time is taken and kept");
    return std::make_pair(begun.may_move, DecideCleanup(state->records[0], same, folder, begun) == CleanupAction::kTrash);
  };
  const std::pair<bool, bool> deferred{false, false};
  const std::pair<bool, bool> waits{true, false};
  const std::pair<bool, bool> trashes{true, true};

  // Normal days: a sweep every hour.
  Kept hourly = kept(1, done - kHour);
  for (int hour = 0; hour < 24; ++hour) Check(sweep(&hourly, done + hour * kHour) == waits, "hour " + std::to_string(hour));
  Check(hourly.records[0].seen_ms == done, "the first sweep is remembered");
  Check(sweep(&hourly, done + kDay) == trashes, "a day after the first sweep");
  // And every other day, the longest that still counts.
  Kept sparse = kept(7, done - kDay);
  for (int day = 0; day < 8; day += 2) Check(sweep(&sparse, done + day * kDay) == waits, "day " + std::to_string(day));
  Check(sweep(&sparse, done + 8 * kDay) == trashes, "day 8");

  // The first sweep there ever was moves nothing and counts nothing.
  Kept fresh = kept(1, 0);
  Check(sweep(&fresh, done + 30 * kDay) == deferred && fresh.records[0].seen_ms == 0, "no sweep before it");
  Check(sweep(&fresh, done + 30 * kDay) == waits, "the next one, even at the same time, starts the count");
  Check(sweep(&fresh, done + 31 * kDay) == trashes, "and a day later it is due");

  // Forward jumps. A fresh download is not due at the sweep that meets the jump.
  Kept jumped = kept(1, done - kHour);
  Check(sweep(&jumped, done) == waits, "seen");
  Check(sweep(&jumped, done + 2 * kDay + 1) == deferred, "more than two days at once: nothing is moved");
  Check(sweep(&jumped, done + 2 * kDay + kHour) == trashes, "the time has passed by the clock: the next sweep acts");
  Kept unwatched = kept(1, done - kHour);
  Check(sweep(&unwatched, done + 365 * kDay) == deferred, "a jump before any sweep saw the file");
  Check(sweep(&unwatched, done + 365 * kDay + kHour) == waits, "the count starts after it");
  Check(sweep(&unwatched, done + 366 * kDay) == waits, "not a whole day yet");
  Check(sweep(&unwatched, done + 366 * kDay + kHour) == trashes, "a day after the first sweep that counted");
  Kept edge = kept(1, done - kHour);
  Check(sweep(&edge, done) == waits && sweep(&edge, done + 2 * kDay) == trashes, "exactly two days still counts");

  // Backward jumps. The count starts again.
  Kept back = kept(7, done - kHour);
  Check(sweep(&back, done) == waits && sweep(&back, done + 2 * kDay) == waits && sweep(&back, done + 4 * kDay) == waits, "four days of sweeps");
  Check(sweep(&back, done + 3 * kDay) == deferred && back.records[0].seen_ms == 0, "the clock went back: nothing is moved, and the first sweep is forgotten");
  Check(sweep(&back, done + 3 * kDay + kHour) == waits && back.records[0].seen_ms == done + 3 * kDay + kHour, "counted afresh");
  Check(sweep(&back, done + 5 * kDay) == waits && sweep(&back, done + 7 * kDay) == waits && sweep(&back, done + 9 * kDay) == waits, "day 7 and 9 are too soon now");
  Check(sweep(&back, done + 10 * kDay + kHour) == trashes, "a whole 7 days after the jump");
  // Behind the download itself, though not behind the last sweep.
  Kept behind = kept(1, done - 3 * kHour);
  behind.records[0].seen_ms = done - kDay;
  Check(sweep(&behind, done - 2 * kHour) == waits && behind.records[0].seen_ms == 0, "the clock reads earlier than the download");
  // Behind the last failed move.
  Kept failed = kept(1, done + 5 * kDay);
  failed.records[0].seen_ms = done;
  failed.records[0].failed_attempts = 1;
  failed.records[0].failed_ms = done + 6 * kDay;
  Check(sweep(&failed, done + 5 * kDay + kHour) == waits && failed.records[0].seen_ms == 0, "the clock reads earlier than the failure");
  // A first sweep the clock is now behind, with no trace of the jump.
  Kept ahead = kept(1, done + kHour);
  ahead.records[0].seen_ms = done + 100 * kDay;
  Check(sweep(&ahead, done + 2 * kHour) == waits && ahead.records[0].seen_ms == done + 2 * kHour, "is counted anew");

  // A first sweep from before the download cannot have been: it is not counted, and the next sweep marks the record anew.
  Kept impossible = kept(1, done + kDay - kHour);
  impossible.records[0].seen_ms = done - kDay;
  Check(!IsCleanupDue(impossible.records[0], same, folder, at(done + kDay)), "seen before it was downloaded");
  impossible.records[0].seen_ms = done - 1;
  Check(!IsCleanupDue(impossible.records[0], same, folder, at(done + kDay)), "by a millisecond");
  Check(sweep(&impossible, done + kDay) == waits && impossible.records[0].seen_ms == done + kDay, "the mark is set again");
  Check(sweep(&impossible, done + 2 * kDay) == trashes, "and a day from there it is due");

  // A retry waits a day by the same clock, and the same rules.
  Kept retried = kept(1, done + kDay);
  retried.records[0].seen_ms = done;
  Check(NoteCleanupFailure(&retried.records[0], done + kDay), "a move failed");
  Check(sweep(&retried, done + kDay + kHour) == waits, "not an hour later");
  Check(sweep(&retried, done + 4 * kDay) == deferred, "nor at the sweep that meets a jump");
  Check(sweep(&retried, done + 4 * kDay + kHour) == trashes, "then again");

  for (const int64_t stored_ms : {std::numeric_limits<int64_t>::min(), int64_t{-1}, int64_t{0}}) {
    Kept odd = kept(1, stored_ms);
    Check(sweep(&odd, done) == deferred, "a stored last sweep of " + std::to_string(stored_ms));
  }
  Kept unclocked = kept(1, done);
  Check(!BeginCleanupSweep(&unclocked.records, &unclocked.last_sweep_ms, 0).may_move, "a clock that reads nothing");
  Kept huge = kept(1, 1);
  Check(!BeginCleanupSweep(&huge.records, &huge.last_sweep_ms, std::numeric_limits<int64_t>::max()).may_move, "or the end of time");

  g_section = "cleanup replacement";
  std::vector<CleanupRecord> captured;
  // The file at the path was swapped before the browser looked: what it reads there is whole, and is not what was written.
  CleanupRecord swapped = record;
  swapped.file = FileIdentity{7, 3, 201};
  swapped.size = 9;
  swapped.modified_ns += 50;
  swapped.changed_ns += 50;
  Check(!AddCleanupRecord(&captured, swapped, record.file) && captured.empty(), "replaced before the record: none is made");
  for (const FileIdentity written : {FileIdentity{8, 3, 200}, FileIdentity{7, 4, 200}, FileIdentity{7, 3, 0}, FileIdentity()}) {
    Check(!AddCleanupRecord(&captured, record, written) && captured.empty(), "nor without the same identity from both");
  }
  Check(AddCleanupRecord(&captured, record, record.file) && captured.size() == 1, "the written file at its path");
  // Swapped after the record: the look just before the move sees it. A swap after that look is the known limit.
  facts = same;
  facts.identity = swapped.file;
  Check(DecideCleanup(captured[0], facts, folder, at(done + 800 * kDay)) == CleanupAction::kDrop, "replaced afterwards: dropped, not moved");

  g_section = "cleanup store";
  std::vector<CleanupRecord> store;
  Check(AddCleanupRecord(&store, record, record.file) && store.size() == 1, "a whole record is added");
  CleanupRecord incomplete = record;
  incomplete.path = "/Users/me/Downloads/b.dmg";
  const auto not_added = [&](const CleanupRecord& r, const std::string& what) {
    Check(!AddCleanupRecord(&store, r, r.file) && store.size() == 1, "not added: " + what);
  };
  CleanupRecord bad = incomplete;
  bad.path.clear();
  not_added(bad, "no path");
  bad = incomplete;
  bad.rule_id.clear();
  not_added(bad, "no rule");
  bad = incomplete;
  bad.completed_ms = 0;
  not_added(bad, "no completion time");
  bad = incomplete;
  bad.file = FileIdentity();
  not_added(bad, "no file identity");
  bad = incomplete;
  bad.folder.identity = FileIdentity();
  not_added(bad, "no folder identity");
  bad = incomplete;
  bad.folder.real_path.clear();
  not_added(bad, "no folder path");
  bad = incomplete;
  bad.size = -1;
  not_added(bad, "no size");
  bad = incomplete;
  bad.modified_ns = 0;
  not_added(bad, "no write time");
  bad = incomplete;
  bad.changed_ns = 0;
  not_added(bad, "no change time");
  Check(AddCleanupRecord(&store, incomplete, incomplete.file) && store.size() == 2, "the same record when whole");
  CleanupRecord newer = record;
  newer.size = 200;
  newer.failed_attempts = 2;
  newer.failed_ms = done;
  Check(AddCleanupRecord(&store, newer, newer.file) && store.size() == 2, "a record of the same path is replaced");
  Check(store.back().path == record.path && store.back().size == 200, "by the new one");
  Check(store.back().seen_ms == 0 && store.back().failed_attempts == 0 && store.back().failed_ms == 0, "a new record starts unseen, with no failures");

  store.clear();
  for (size_t i = 0; i < kMaxCleanupRecords; ++i) {
    CleanupRecord one = record;
    one.path = "/Users/me/Downloads/" + std::to_string(i);
    one.completed_ms = done + static_cast<int64_t>(i);
    // The oldest is not the first in the store.
    if (i == 17) one.completed_ms = done - 1;
    AddCleanupRecord(&store, one, one.file);
  }
  const auto has = [&](const std::string& name) {
    return std::any_of(store.begin(), store.end(), [&](const CleanupRecord& r) { return r.path == "/Users/me/Downloads/" + name; });
  };
  Check(store.size() == kMaxCleanupRecords && has("17") && has("0"), "5000 are kept");
  CleanupRecord one_more = record;
  one_more.path = "/Users/me/Downloads/new";
  one_more.completed_ms = done + 100000;
  Check(AddCleanupRecord(&store, one_more, one_more.file) && store.size() == kMaxCleanupRecords, "no more than that");
  Check(!has("17") && has("0") && has("new"), "the oldest made room");
  one_more.path = "/Users/me/Downloads/newer";
  Check(AddCleanupRecord(&store, one_more, one_more.file) && !has("0") && has("new") && has("newer"), "then the next oldest");
}

// ---- The shipped file ----

void Shipped(const std::string& path) {
  g_section = "shipped";
  std::ifstream in(path, std::ios::binary);
  Check(in.good(), "the shipped file is there: " + path);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const ParseResult parsed = Parse(text);
  Check(parsed.ok, "it parses");
  const DownloadsResolved shipped = ResolveDownloads(parsed.value);
  Check(shipped.rules.empty() && shipped.warnings.empty(), "it sets nothing");
  CheckEq(UserExample("downloads.toml", text).substr(0, 33), "# Your own downloads.toml for Cre", "its header is the kind Copy example replaces");
  // The commented examples, uncommented.
  std::string examples;
  std::istringstream lines(text);
  std::string line;
  bool inside = false;
  while (std::getline(lines, line)) {
    if (line.starts_with("# [download.")) inside = true;
    if (line.empty()) inside = false;
    if (inside && line.starts_with("# ")) examples += line.substr(2) + "\n";
  }
  const PlaceInputs places = Places();
  const DownloadsResolved rules = Resolve(examples, &places);
  CheckEq(Ids(rules), "bank installers figures", "the three examples");
  CheckEq(Joined(rules.warnings), "", "which are good rules");
}

}  // namespace

int main(int argc, char** argv) {
  Lists();
  Keys();
  Limits();
  PlaceWarnings();
  Kinds();
  Matching();
  Plans();
  Names();
  Folders();
  Opening();
  OpeningSteps();
  Contents();
  Cleanup();
  if (argc > 1) Shipped(argv[1]);
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
