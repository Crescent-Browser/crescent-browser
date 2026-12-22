// Copyright 2026 Crescent Authors. MIT License.
// Tests for the one-key change of boost.toml (boost_write.h): comments, order and line endings are kept, a missing file is made with a header, and nothing is written over
// a file that does not read cleanly or into a result that would not.
#include <cstdio>
#include <optional>
#include <string>

#include "native/core/config/boost_write.h"
#include "native/core/config/toml.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s\n", what.substr(0, 600).c_str());
  }
}
void CheckEq(const std::string& got, const std::string& want, const std::string& what) {
  Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\"");
}

bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

bool TestSuffix(std::string_view host) { return host == "co.uk" || host == "github.io"; }

PreparedWrite Turn(const std::optional<std::string>& existing, bool on, const std::string& id = "example.com") {
  return PrepareBoostWrite(id, existing, BoostFileSeen(existing), {"enabled"}, Value::MakeBool(on), Os::kMac, TestSuffix);
}

BoostFile Read(const std::string& text, const std::string& id = "example.com") { return ReadBoostFile(id, text, Os::kMac, TestSuffix); }

void CommentsAndOrderStay() {
  const std::string file =
      "# My boost\n"
      "name = \"Compact\"  # shown in the bar\n"
      "enabled = true  # the switch writes this\n"
      "sites = [\"example.com\"]\n"
      "\n"
      "[vars]\n"
      "density = \"compact\" # a variable\n";
  const PreparedWrite off = Turn(file, false);
  Check(off.status == WriteStatus::kOk, "a plain file is changed");
  std::string want = file;
  want.replace(want.find("enabled = true"), 14, "enabled = false");
  CheckEq(off.text, want, "only the value changes; the comment on its line stays");
  Check(!Read(off.text).enabled && Read(off.text).name == "Compact" && Read(off.text).vars.size() == 1, "and it reads as off");
  const PreparedWrite on = Turn(off.text, true);
  CheckEq(on.text, file, "switching it on again gives back the same bytes");
  Check(Turn(file, true).status == WriteStatus::kUnchanged, "asking for what it holds writes nothing");

  // No `enabled` line: it is added as a root key, before the first table.
  const std::string without = "# head\nsites = [\"example.com\"]\n\n[vars]\nd = 1\n";
  const PreparedWrite added = Turn(without, false);
  Check(added.status == WriteStatus::kOk && added.text.find("enabled = false") < added.text.find("[vars]") && added.text.starts_with("# head\n"), "a missing key goes above the tables: " + added.text);
  Check(Read(added.text).ok && !Read(added.text).enabled && Read(added.text).warnings.empty(), "and reads cleanly");
}

void MissingFile() {
  const PreparedWrite made = Turn(std::nullopt, false);
  Check(made.status == WriteStatus::kOk, "a boost with no boost.toml gets one");
  Check(made.text.starts_with(NewBoostFileHeader()), "with a header: " + made.text);
  CheckEq(made.text.substr(NewBoostFileHeader().size()), "enabled = false\n", "and the one key");
  const BoostFile read = Read(made.text);
  Check(read.ok && !read.enabled && read.warnings.empty() && read.sites.size() == 1, "which reads as this folder's site, switched off");
  // The folder's name is no website: with no file there is no page to switch.
  const PreparedWrite none = Turn(std::nullopt, false, "my..css");
  Check(none.status != WriteStatus::kOk, "a folder whose name is no website is not given a file that applies nowhere");
}

void LineEndingsAndBom() {
  const std::string crlf = "# c\r\nenabled = true\r\nsites = [\"example.com\"]\r\n";
  const PreparedWrite off = Turn(crlf, false);
  CheckEq(off.text, "# c\r\nenabled = false\r\nsites = [\"example.com\"]\r\n", "CRLF stays CRLF");
  const std::string added_to = "sites = [\"example.com\"]\r\n";
  const PreparedWrite added = Turn(added_to, false);
  CheckEq(added.text, "sites = [\"example.com\"]\r\nenabled = false\r\n", "and a new line takes it");
  const std::string bom = "\xEF\xBB\xBF" "enabled = true\nsites = [\"example.com\"]\n";
  const PreparedWrite kept = Turn(bom, false);
  CheckEq(kept.text, "\xEF\xBB\xBF" "enabled = false\nsites = [\"example.com\"]\n", "a byte order mark stays");
}

void Refusals() {
  // `enabled` in a table of its own by mistake: the boost is for no page, and writing the root key would not change that.
  for (const std::string& file : {std::string("sites = [\"example.com\"]\n[vars]\nenabled = false\n"), std::string("sites = [\"example.com\"]\n[command.a]\ntitle = \"A\"\nenabled = true\n"),
                                  std::string("enbled = false\nsites = [\"example.com\"]\n")}) {
    const PreparedWrite refused = Turn(file, false);
    Check(refused.status == WriteStatus::kEditRefused && Has(refused.message, "superboosts/example.com/boost.toml"), "a file that is for no page is left alone: " + refused.message);
  }
  Check(Turn("enabled = \n", false).status == WriteStatus::kRefusedParseError, "a file that does not parse is not edited");
  const PreparedWrite later = Turn("v = 2\nsites = [\"example.com\"]\n", false);
  Check(later.status == WriteStatus::kEditRefused && Has(later.message, Read("v = 2\n").error), "a file for a later version is not edited, and the message says why: " + later.message);
  Check(Turn("[enabled]\nx = 1\n", false).status != WriteStatus::kOk, "a table where the key is wanted is refused");
  Check(Turn("sites = [\"*.co.uk\"]\n", false).status == WriteStatus::kEditRefused, "no site left is no page");
  // A wrong value is put right by the switch: there is one warning fewer.
  const PreparedWrite fixed = Turn("enabled = \"yes\"\nsites = [\"example.com\"]\n", true);
  Check(fixed.status == WriteStatus::kOk && Read(fixed.text).enabled && Read(fixed.text).warnings.empty(), "a wrong value is replaced: " + fixed.message);
  for (const std::string& bad : {std::string("../x"), std::string("UPPER"), std::string(""), std::string("a/b"), std::string(".hidden")}) {
    const PreparedWrite refused = Turn(std::nullopt, false, bad);
    Check(refused.status == WriteStatus::kEditRefused && refused.message == "That is not a SuperBoost's folder name", "not a folder's name, and said so before anything is read: " + bad);
  }
  Check(Turn(std::string(kMaxBoostFileBytes + 1, '#'), false).status == WriteStatus::kRefusedTooLarge, "a file over 64 KiB is not edited");
  // A change that leaves the file over the limit is not a clean boost.toml.
  std::string nearly = "sites = [\"example.com\"]\n";
  nearly += "#" + std::string(kMaxBoostFileBytes - nearly.size() - 2, 'x') + "\n";
  Check(Turn(nearly, false).status != WriteStatus::kOk, "a result over 64 KiB is refused");
}

void OtherKeys() {
  const std::string file = "sites = [\"example.com\"]\n";
  const PreparedWrite name = PrepareBoostWrite("example.com", file, BoostFileSeen(file), {"name"}, Value::MakeString("New"), Os::kMac, TestSuffix);
  Check(name.status == WriteStatus::kOk && Read(name.text).name == "New", "any one key of a clean file can be set");
  const PreparedWrite wrong = PrepareBoostWrite("example.com", file, BoostFileSeen(file), {"frames"}, Value::MakeString("some"), Os::kMac, TestSuffix);
  Check(wrong.status == WriteStatus::kEditRefused, "a value the file would warn about is refused: " + wrong.message);
  const PreparedWrite unknown = PrepareBoostWrite("example.com", file, BoostFileSeen(file), {"nope"}, Value::MakeBool(true), Os::kMac, TestSuffix);
  Check(unknown.status == WriteStatus::kEditRefused, "a key the file does not have would keep it from every page");
}

// The pages a boost reaches, apart from `enabled`.
std::string Reach(const BoostFile& file) {
  std::string reach = file.http ? "http " : "https ";
  for (const BoostSite& site : file.sites) reach += (site.subdomains ? "*." : "") + site.host + " ";
  for (const std::string& path : file.paths) reach += "path " + path + " ";
  for (const std::string& path : file.exclude) reach += "exclude " + path + " ";
  return reach + (file.all_frames ? "all frames" : "top");
}

// A switch is for the file it was shown from: there or not, and its bytes. Whatever is there when it is written, no write leaves a boost for more pages than were shown.
void ShownAndWritten() {
  const std::optional<std::string> absent;
  const std::optional<std::string> narrow = "sites = [\"example.com\"]\npaths = [\"/mail/*\"]\nexclude = [\"/mail/out/*\"]\nenabled = false\n";
  const std::optional<std::string> wide = "sites = [\"*.example.com\"]\nhttp = true\nframes = \"all\"\nenabled = true\n";
  Check(BoostFileSeen(absent) != BoostFileSeen(std::string()), "no file is not an empty file");
  const auto write = [](const std::optional<std::string>& shown, const std::optional<std::string>& now, bool on) {
    return PrepareBoostWrite("example.com", now, BoostFileSeen(shown), {"enabled"}, Value::MakeBool(on), Os::kMac, TestSuffix);
  };

  Check(write(narrow, narrow, true).status == WriteStatus::kOk, "shown there, written there: changed");
  const PreparedWrite gone = write(narrow, absent, true);
  Check(gone.status == WriteStatus::kFileChanged && gone.text.empty() && Has(gone.message, "changed since it was shown"), "shown there, gone when written: no file is made: " + gone.message);
  Check(write(absent, narrow, true).status == WriteStatus::kFileChanged, "shown with none, there when written: left alone");
  Check(write(absent, absent, false).status == WriteStatus::kOk, "shown with none, none when written: made");
  Check(write(narrow, wide, false).status == WriteStatus::kFileChanged, "other bytes than were shown are left alone");
  // Also when the file already says what is asked: the row was drawn from another file.
  Check(write(narrow, wide, true).status == WriteStatus::kFileChanged, "and are not answered as unchanged");

  for (const std::optional<std::string>& shown : {absent, narrow, wide}) {
    for (const std::optional<std::string>& now : {absent, narrow, wide}) {
      for (const bool on : {false, true}) {
        const PreparedWrite made = write(shown, now, on);
        if (made.status != WriteStatus::kOk) continue;
        std::optional<std::string_view> before;
        if (shown) before = std::string_view(*shown);
        const BoostFile was = ReadBoostFile("example.com", before, Os::kMac, TestSuffix);
        CheckEq(Reach(Read(made.text)), Reach(was), "a write leaves the pages as they were shown");
      }
    }
  }
}

}  // namespace

int main() {
  CommentsAndOrderStay();
  MissingFile();
  LineEndingsAndBom();
  Refusals();
  OtherKeys();
  ShownAndWritten();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
