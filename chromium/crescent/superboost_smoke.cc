// Copyright 2026 Crescent Authors. MIT License.
// The SuperBoost engine against a stand-in for the extension's script loader, real folders, the real config service and the real thread pool, with Chromium's own script
// types (v0.2 step 6, PR 5). What is held here:
//   * the folders: a boost with its CSS reads; one that is off is kept off; a folder with a name that is no boost is skipped and said so; a file that is a pipe, too large or not
//     UTF-8 stops a boost from loading and the last version that read cleanly stays in use, with the reason in its status; a folder that is removed goes; a superboosts/ that
//     cannot be listed changes nothing and says why;
//   * the scripts Chromium is given, as Chromium's own UserScript: id with Chromium's prefix, the host patterns, all frames or the top, document start, no private window,
//     the stylesheet inline with the address it is kept under, and a pickle that reads back; none for a boost that is off, not loaded, or for no page, and none for a boost
//     that has `paths` or `exclude` (the browser puts that one on each tab);
//   * script.js in the form row 10 registers it (the user-script world named for the boost, or the main world; the run_at it asks for), which the spike builds and this holds;
//   * registration: one pass at a time; a changed stylesheet replaces the script (and only that one); a boost turned off, or whose folder went, is unregistered; a boost
//     that stopped reading is still registered with its last good CSS; a loader that fails is not asked again until something changes; a loader that answers at once, or late,
//     leaves nothing half done; when the loader goes everything is forgotten and registered again for the next one;
//   * the whole way from the config folder: the config service tells the engine, the engine reads, the loader is given the scripts, and an edit, a new boost and a removed one
//     follow.
// The real loader (ExtensionUserScriptLoader, with the patch that lets it keep inline CSS) and a real page are in the live checks (docs/implementation-status.md).
// Everything lives in temporary folders; nothing of the person's is read.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/pickle.h"
#include "base/run_loop.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "crescent/config_service.h"
#include "crescent/superboost_engine.h"
#include "crescent/superboost_plan.h"
#include "crescent/superboost_policy.h"
#include "crescent/superboost_read.h"
#include "crescent/superboost_scripts.h"
#include "crescent/superboost_shim.h"
#include "extensions/common/mojom/execution_world.mojom.h"
#include "extensions/common/mojom/run_location.mojom.h"
#include "extensions/common/url_pattern.h"
#include "extensions/common/user_script.h"
#include "url/gurl.h"

#if BUILDFLAG(IS_POSIX)
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

namespace config = crescent::config;
using crescent::SuperBoostEngine;
using crescent::SuperBoostEntry;
using crescent::SuperBoostSnapshot;
using crescent::SuperBoostState;

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

template <typename Condition>
bool WaitUntil(Condition condition, base::TimeDelta timeout = base::Seconds(20)) {
  const base::TimeTicks deadline = base::TimeTicks::Now() + timeout;
  while (!condition()) {
    if (base::TimeTicks::Now() > deadline) return false;
    base::RunLoop loop;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), base::Milliseconds(10));
    loop.Run();
  }
  return true;
}

void Settle(base::TimeDelta how_long) {
  base::RunLoop loop;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), how_long);
  loop.Run();
}

bool Write(const base::FilePath& path, const std::string& text) { return base::CreateDirectory(path.DirName()) && base::WriteFile(path, text); }

// One temporary config folder.
struct World {
  World() { Check(dir.CreateUniqueTempDir(), "temp dir"); }
  base::FilePath Config() const { return dir.GetPath().AppendASCII("home").AppendASCII("config"); }
  base::FilePath Defaults() const { return dir.GetPath().AppendASCII("app").AppendASCII("defaults"); }
  base::FilePath UserData() const { return dir.GetPath().AppendASCII("user-data"); }
  base::FilePath Boost(const std::string& id) const { return Config().AppendASCII("superboosts").AppendASCII(id); }
  void Put(const std::string& id, const std::string& file, const std::string& text) const { Check(Write(Boost(id).AppendASCII(file), text), "write " + id + "/" + file); }
  base::ScopedTempDir dir;
};

const char kSites[] = "sites = [\"example.com\"]\n";

std::string Sites(const std::string& host) { return "sites = [\"" + host + "\"]\n"; }

const crescent::SuperBoostStatus* StatusOf(const SuperBoostSnapshot& snapshot, const std::string& id) {
  for (const crescent::SuperBoostStatus& status : snapshot.statuses) {
    if (status.id == id) return &status;
  }
  return nullptr;
}

bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

// ---- The folders ----

void Reading() {
  World w;
  const base::FilePath folder = w.Config();
  Check(crescent::ReadSuperBoosts(base::FilePath(), crescent::SuperBoostOs(), SuperBoostSnapshot()).boosts.empty(), "no config folder, no boosts");
  SuperBoostSnapshot empty = crescent::ReadSuperBoosts(folder, crescent::SuperBoostOs(), SuperBoostSnapshot());
  Check(empty.boosts.empty() && empty.folder_error.empty(), "a config folder with no superboosts/ has none, and no error");

  w.Put("notes.example", "boost.toml", Sites("notes.example") + "name = \"Notes\"\n");
  w.Put("notes.example", "style.css", "body { color: red }");
  w.Put("notes.example", "zap.css", ".ad { display: none }");
  w.Put("notes.example", "script.js", "console.log(1)");
  w.Put("off.example", "boost.toml", "enabled = false\n" + Sites("off.example"));
  w.Put("off.example", "style.css", "a { b: c }");
  w.Put("Bad Name", "boost.toml", kSites);
  w.Put("bare.example", "style.css", "p { q: r }");
  Check(Write(folder.AppendASCII("superboosts").AppendASCII("a-file.txt"), "not a folder"), "a stray file");

  SuperBoostSnapshot first = crescent::ReadSuperBoosts(folder, crescent::SuperBoostOs(), SuperBoostSnapshot());
  const SuperBoostEntry* notes = first.Find("notes.example");
  Check(notes && notes->applies && notes->status.state == SuperBoostState::kOn && notes->status.name == "Notes", "a boost with its files reads and is on");
  Check(notes && notes->css.size() == 2 && notes->css[0].part == "style" && notes->css[0].css == "body { color: red }" && notes->css[1].part == "zap", "with its style.css and zap.css as its CSS");
  Check(notes && notes->has_script, "and holds its script.js, which runs only once it is approved");
  const SuperBoostEntry* off = first.Find("off.example");
  Check(off && !off->applies && off->status.state == SuperBoostState::kOff, "a boost that is off is not applied");
  const SuperBoostEntry* bare = first.Find("bare.example");
  Check(bare && bare->applies && bare->file.sites.size() == 1 && bare->file.sites[0].host == "bare.example", "a folder with no boost.toml is for the site its name is");
  Check(!first.Find("Bad Name") && StatusOf(first, "Bad Name") && StatusOf(first, "Bad Name")->state == SuperBoostState::kNotLoaded && Has(StatusOf(first, "Bad Name")->message, "Skipped"),
        "a folder that is no boost's name is skipped, and its status says so");
  Check(first.boosts.size() == 3, "and the stray file is not a boost");

  // The last good version: a boost.toml that stops parsing, a style.css that stops being text, a pipe in its place.
  w.Put("notes.example", "boost.toml", "sites = [\n");
  SuperBoostSnapshot kept = crescent::ReadSuperBoosts(folder, crescent::SuperBoostOs(), first);
  const SuperBoostEntry* kept_notes = kept.Find("notes.example");
  Check(kept_notes && kept_notes->applies && kept_notes->status.state == SuperBoostState::kKept && kept_notes->css == notes->css, "a boost.toml that stops parsing keeps the last good version in use");
  Check(kept_notes && Has(kept_notes->status.message, "last version that read cleanly") && Has(kept_notes->status.message, "boost.toml"), "and its status says why");
  w.Put("notes.example", "boost.toml", Sites("notes.example"));
  w.Put("notes.example", "style.css", std::string("body { color: \xff\xfe }"));
  kept = crescent::ReadSuperBoosts(folder, crescent::SuperBoostOs(), kept);
  Check(kept.Find("notes.example") && kept.Find("notes.example")->status.state == SuperBoostState::kKept && Has(kept.Find("notes.example")->status.message, "style.css"), "a style.css that is not UTF-8 keeps it too");
  w.Put("notes.example", "style.css", std::string(config::kMaxBoostCssBytes + 1, 'a'));
  kept = crescent::ReadSuperBoosts(folder, crescent::SuperBoostOs(), kept);
  Check(kept.Find("notes.example") && kept.Find("notes.example")->status.state == SuperBoostState::kKept && kept.Find("notes.example")->css == notes->css, "and so does one that is too large");
#if BUILDFLAG(IS_POSIX)
  base::DeleteFile(w.Boost("notes.example").AppendASCII("style.css"));
  Check(mkfifo(w.Boost("notes.example").AppendASCII("style.css").value().c_str(), 0600) == 0, "a pipe in place of style.css");
  kept = crescent::ReadSuperBoosts(folder, crescent::SuperBoostOs(), kept);
  Check(kept.Find("notes.example") && kept.Find("notes.example")->status.state == SuperBoostState::kKept && Has(kept.Find("notes.example")->status.message, "not a regular file"),
        "a pipe is not waited on, and the last version stays in use");
  base::DeleteFile(w.Boost("notes.example").AppendASCII("style.css"));
#endif
  w.Put("notes.example", "style.css", "body { color: green }");
  SuperBoostSnapshot fixed = crescent::ReadSuperBoosts(folder, crescent::SuperBoostOs(), kept);
  Check(fixed.Find("notes.example") && fixed.Find("notes.example")->status.state == SuperBoostState::kOn && fixed.Find("notes.example")->css[0].css == "body { color: green }", "a fixed file is read again");

#if BUILDFLAG(IS_POSIX)
  // Round 2, item 5: a link that leads nowhere is not "no file". A boost.toml that is one would give the boost its defaults, which is the whole host; a style.css that is
  // one would drop the person's CSS. Each is a read that failed, and the last good version stays.
  {
    const base::FilePath nowhere = w.dir.GetPath().AppendASCII("not-there");
    base::DeleteFile(w.Boost("notes.example").AppendASCII("boost.toml"));
    Check(symlink(nowhere.value().c_str(), w.Boost("notes.example").AppendASCII("boost.toml").value().c_str()) == 0, "a boost.toml that is a link to nowhere");
    SuperBoostSnapshot dangling = crescent::ReadSuperBoosts(folder, crescent::SuperBoostOs(), fixed);
    const SuperBoostEntry* held = dangling.Find("notes.example");
    Check(held && held->status.state == SuperBoostState::kKept && Has(held->status.message, "boost.toml") && Has(held->status.message, "leads nowhere") && held->file.sites == fixed.Find("notes.example")->file.sites,
          "it keeps the last good version, with the sites it had, and says which file");
    SuperBoostSnapshot never = crescent::ReadSuperBoosts(folder, crescent::SuperBoostOs(), SuperBoostSnapshot());
    Check(never.Find("notes.example") && !never.Find("notes.example")->applies && never.Find("notes.example")->status.state == SuperBoostState::kNotLoaded,
          "and with no version before it the boost is not loaded, not applied to its folder's name");
    base::DeleteFile(w.Boost("notes.example").AppendASCII("boost.toml"));
    w.Put("notes.example", "boost.toml", Sites("notes.example"));
    base::DeleteFile(w.Boost("notes.example").AppendASCII("style.css"));
    Check(symlink(nowhere.value().c_str(), w.Boost("notes.example").AppendASCII("style.css").value().c_str()) == 0, "a style.css that is a link to nowhere");
    dangling = crescent::ReadSuperBoosts(folder, crescent::SuperBoostOs(), fixed);
    held = dangling.Find("notes.example");
    Check(held && held->status.state == SuperBoostState::kKept && Has(held->status.message, "style.css") && held->css == fixed.Find("notes.example")->css, "so does a style.css, and its CSS stays");
    base::DeleteFile(w.Boost("notes.example").AppendASCII("style.css"));
    w.Put("notes.example", "style.css", "body { color: green }");
    // A zap.css that is a link to nowhere, and a folder that is. The boost has a zap.css of its own by now, which would keep the link from being made.
    base::DeleteFile(w.Boost("notes.example").AppendASCII("zap.css"));
    Check(symlink(nowhere.value().c_str(), w.Boost("notes.example").AppendASCII("zap.css").value().c_str()) == 0, "a zap.css that is a link to nowhere");
    dangling = crescent::ReadSuperBoosts(folder, crescent::SuperBoostOs(), fixed);
    Check(dangling.Find("notes.example") && dangling.Find("notes.example")->status.state == SuperBoostState::kKept && Has(dangling.Find("notes.example")->status.message, "zap.css"), "and a zap.css");
    base::DeleteFile(w.Boost("notes.example").AppendASCII("zap.css"));
    base::DeletePathRecursively(w.Boost("bare.example"));
    Check(symlink(nowhere.value().c_str(), w.Boost("bare.example").value().c_str()) == 0, "a boost's folder that is a link to nowhere");
    dangling = crescent::ReadSuperBoosts(folder, crescent::SuperBoostOs(), fixed);
    Check(dangling.Find("bare.example") && dangling.Find("bare.example")->status.state == SuperBoostState::kKept && dangling.Find("bare.example")->applies &&
              Has(dangling.Find("bare.example")->status.message, "leads nowhere"),
          "is not a boost that was taken away: its last version stays");
    Check(StatusOf(dangling, "bare.example") && dangling.boosts.size() == fixed.boosts.size(), "and it is listed once");
    base::DeleteFile(w.Boost("bare.example"));
    w.Put("bare.example", "style.css", "p { q: r }");
    fixed = crescent::ReadSuperBoosts(folder, crescent::SuperBoostOs(), fixed);
  }
#endif

  // Never loaded, never good: nothing applies.
  w.Put("broken.example", "boost.toml", "sites = [\n");
  SuperBoostSnapshot with_broken = crescent::ReadSuperBoosts(folder, crescent::SuperBoostOs(), fixed);
  Check(with_broken.Find("broken.example") && !with_broken.Find("broken.example")->applies && with_broken.Find("broken.example")->status.state == SuperBoostState::kNotLoaded,
        "a boost that never read cleanly is not loaded");

  // A folder that is gone goes.
  base::DeletePathRecursively(w.Boost("off.example"));
  SuperBoostSnapshot after_delete = crescent::ReadSuperBoosts(folder, crescent::SuperBoostOs(), with_broken);
  Check(!after_delete.Find("off.example") && !StatusOf(after_delete, "off.example"), "a folder that is removed is no longer a boost");

#if BUILDFLAG(IS_POSIX)
  // superboosts/ that cannot be listed: nothing is lost, and the answer says why. (A user who may read anything cannot make a folder unreadable.)
  if (geteuid() != 0) {
    chmod(folder.AppendASCII("superboosts").value().c_str(), 0000);
    SuperBoostSnapshot unlisted = crescent::ReadSuperBoosts(folder, crescent::SuperBoostOs(), after_delete);
    chmod(folder.AppendASCII("superboosts").value().c_str(), 0755);
    Check(!unlisted.folder_error.empty() && unlisted.boosts.size() == after_delete.boosts.size() && unlisted.Find("notes.example"), "a superboosts/ that cannot be listed keeps every boost and says why");
    const SuperBoostEntry* held = unlisted.Find("notes.example");
    Check(held && held->has_script && held->script.empty() && held->script_hash.empty() && !held->script_problem.empty() && held->applies, "and only its CSS stays: the script cannot be read");
  }
#endif
}

// ---- The scripts ----

std::vector<std::string> PatternsOf(const extensions::UserScript& script) { return script.url_patterns().ToStringVector(); }

void Scripts() {
  const SuperBoostEntry entry = crescent::MakeSuperBoostEntry([] {
    crescent::SuperBoostFiles files;
    files.id = "notes.example";
    files.toml = "sites = [\"*.notes.example\"]\nframes = \"all\"\n[vars]\ndensity = \"compact\"\n";
    files.style = "body { color: red }";
    files.zap = ".ad { display: none }";
    return files;
  }(), crescent::SuperBoostOs(), &crescent::SuperBoostIsPublicSuffix, nullptr);
  Check(entry.applies, "the entry applies");
  crescent::SuperBoostSnapshot snapshot;
  snapshot.boosts.push_back(entry);
  const std::vector<crescent::SuperBoostRegistration> plan = crescent::PlanRegistrations(snapshot);
  Check(plan.size() == 1, "one registration");
  if (plan.size() != 1) return;
  std::vector<std::string> refused;
  std::unique_ptr<extensions::UserScript> script = crescent::BuildSuperBoostCssScript(plan[0], &refused);
  Check(script && refused.empty(), "the script is built, and no pattern is refused");
  if (!script) return;
  Check(script->id() == "_dc_crescent-superboost.notes.example" && script->id() == crescent::SuperBoostCssFullId(plan[0].script_id), "its id has Chromium's prefix for scripts of the scripting API");
  Check(script->GetSource() == extensions::UserScript::Source::kDynamicContentScript, "so Chromium knows it for a dynamic content script");
  Check(script->host_id().type == extensions::mojom::HostID::HostType::kExtensions && script->host_id().id == crescent::kSuperBoostExtensionId, "it belongs to the SuperBoost extension");
  Check(PatternsOf(*script) == config::BoostMatchPatterns(entry.file), "its patterns are the core's host patterns");
  Check(script->match_all_frames() && script->run_location() == extensions::mojom::RunLocation::kDocumentStart, "all frames (frames = \"all\"), at document start");
  Check(!script->is_incognito_enabled(), "never in a private window");
  Check(script->js_scripts().empty() && script->css_scripts().size() == 3, "no JS, and three stylesheets: variables, style and zap");
  bool contents_ok = script->css_scripts().size() == 3;
  for (size_t i = 0; i < script->css_scripts().size() && i < plan[0].css.size(); ++i) {
    extensions::UserScript::Content& content = *script->css_scripts()[i];
    contents_ok = contents_ok && content.source() == extensions::UserScript::Content::Source::kInlineCode && std::string(content.GetContent()) == plan[0].css[i].css &&
                  content.url().spec() == plan[0].css[i].url && GURL(plan[0].css[i].url).spec() == plan[0].css[i].url && crescent::SuperBoostCssKey(plan[0].css[i].url) == plan[0].css[i].url;
  }
  Check(contents_ok, "each stylesheet is inline, holds its text, and its address is the key that takes it off a page");
  Check(plan[0].css[0].part == "vars" && Has(plan[0].css[0].css, "density"), "the variables are the first stylesheet");

  // It survives the pickle Chromium puts it through to keep it.
  base::Pickle pickle;
  script->Pickle(&pickle);
  extensions::UserScript read_back;
  base::PickleIterator iterator(pickle);
  read_back.Unpickle(&iterator);
  bool urls_ok = read_back.css_scripts().size() == 3;
  for (size_t i = 0; urls_ok && i < 3; ++i) urls_ok = read_back.css_scripts()[i]->url() == script->css_scripts()[i]->url();
  Check(read_back.id() == script->id() && PatternsOf(read_back) == PatternsOf(*script) && urls_ok && read_back.match_all_frames(),
        "and reads back from a pickle, with the addresses the renderer finds each stylesheet's text by");

  // Round 2, item 2: a script for every site of google.com is never for the Chrome Web Store, in Chromium's own matching.
  crescent::SuperBoostRegistration google = plan[0];
  google.patterns = {"https://*.google.com/*", "http://*.google.com/*"};
  std::unique_ptr<extensions::UserScript> google_script = crescent::BuildSuperBoostCssScript(google, nullptr);
  Check(google_script && !google_script->exclude_url_patterns().is_empty(), "a registered script carries exclude patterns");
  if (google_script) {
    Check(google_script->MatchesURL(GURL("https://mail.google.com/mail/u/0/")) && google_script->MatchesURL(GURL("https://chrome.google.com/other")), "it is for the pages of the site");
    Check(!google_script->MatchesURL(GURL("https://chromewebstore.google.com/")) && !google_script->MatchesURL(GURL("https://chromewebstore.google.com/detail/x/abc")) &&
              !google_script->MatchesURL(GURL("https://chrome.google.com/webstore")) && !google_script->MatchesURL(GURL("https://chrome.google.com/webstore/detail/x")) &&
              !google_script->MatchesURL(GURL("http://chromewebstore.google.com/")),
          "and for neither Web Store, on either scheme");
  }

  // A one-site boost with the top frame only.
  crescent::SuperBoostRegistration top = plan[0];
  top.all_frames = false;
  top.patterns = {"https://example.com/*"};
  std::unique_ptr<extensions::UserScript> top_script = crescent::BuildSuperBoostCssScript(top, &refused);
  Check(top_script && !top_script->match_all_frames() && PatternsOf(*top_script) == std::vector<std::string>({"https://example.com/*"}), "frames = \"top\" is the top frame");

  // Never a script with no pattern: Chromium would take it for every page.
  crescent::SuperBoostRegistration none = plan[0];
  none.patterns.clear();
  Check(!crescent::BuildSuperBoostCssScript(none, nullptr), "a registration with no pattern builds no script");
  crescent::SuperBoostRegistration bad = plan[0];
  bad.patterns = {"not a pattern", "ftp://example.com/*"};
  std::vector<std::string> bad_refused;
  const std::unique_ptr<extensions::UserScript> bad_script = crescent::BuildSuperBoostCssScript(bad, &bad_refused);
  Check(!bad_script && bad_refused.size() == 2, "patterns Chromium refuses, and ones that are not http or https, build no script, and are listed");
  bad.patterns = {"not a pattern", "https://example.com/*"};
  bad_refused.clear();
  const std::unique_ptr<extensions::UserScript> half = crescent::BuildSuperBoostCssScript(bad, &bad_refused);
  Check(half && PatternsOf(*half) == std::vector<std::string>({"https://example.com/*"}) && bad_refused.size() == 1, "a good pattern beside a refused one is kept");

  // script.js as row 10 registers it: the user-scripts API's form.
  config::BoostFile file = config::ReadBoostFile("notes.example", std::string_view("sites = [\"example.com\"]\nrun_at = \"start\"\nframes = \"all\"\n"), crescent::SuperBoostOs(),
                                                  &crescent::SuperBoostIsPublicSuffix);
  const std::optional<crescent::SuperBoostUserScript> user = crescent::PlanUserScript(file);
  Check(user.has_value(), "a script is planned for a boost that is on");
  if (user) {
    std::unique_ptr<extensions::UserScript> js = crescent::BuildSuperBoostUserScript(*user, "", "console.log(1)", nullptr);
    Check(js && js->id() == "_du_crescent-superboost-js.notes.example" && js->GetSource() == extensions::UserScript::Source::kDynamicUserScript, "the user-scripts API's id prefix");
    Check(js && js->execution_world() == extensions::mojom::ExecutionWorld::kUserScript && js->world_id() == std::optional<std::string>("notes.example"), "a user-script world named for the boost");
    Check(js && js->run_location() == extensions::mojom::RunLocation::kDocumentStart && js->match_all_frames() && js->css_scripts().empty(), "at the boost's run_at, in all frames, with no CSS");
    Check(js && js->js_scripts().size() == 1 && std::string(js->js_scripts()[0]->GetContent()) == "console.log(1)" &&
              js->js_scripts()[0]->source() == extensions::UserScript::Content::Source::kInlineCode,
          "the code inline");
  }
  config::BoostFile main_file = config::ReadBoostFile("notes.example", std::string_view("sites = [\"example.com\"]\nworld = \"main\"\nrun_at = \"end\"\n"), crescent::SuperBoostOs(),
                                                       &crescent::SuperBoostIsPublicSuffix);
  const std::optional<crescent::SuperBoostUserScript> main_user = crescent::PlanUserScript(main_file);
  if (main_user) {
    std::unique_ptr<extensions::UserScript> js = crescent::BuildSuperBoostUserScript(*main_user, "", "x", nullptr);
    Check(js && js->execution_world() == extensions::mojom::ExecutionWorld::kMain && !js->world_id() && js->run_location() == extensions::mojom::RunLocation::kDocumentEnd, "the main world, at document end");
  } else {
    Check(false, "a script is planned for a main-world boost");
  }
}

// ---- The stand-in loader ----

// What the extension's loader keeps, by Chromium's id. It answers as the real one does: a script with an id it holds replaces it; removing an id it does not hold is fine.
class FakeLoader : public crescent::SuperBoostLoader {
 public:
  enum class Answer { kNow, kLater, kHeld, kFail };

  void Replace(extensions::UserScriptList list, std::set<std::string> ids, Done done) override {
    ++replaces;
    last_replaced = ids;
    ++in_flight;
    max_in_flight = std::max(max_in_flight, in_flight);
    if (answer != Answer::kFail) {
      for (std::unique_ptr<extensions::UserScript>& script : list) scripts[script->id()] = std::move(script);
    }
    Finish(std::move(done));
  }
  void Remove(std::set<std::string> ids, Done done) override {
    ++removes;
    last_removed = ids;
    ++in_flight;
    max_in_flight = std::max(max_in_flight, in_flight);
    for (const std::string& id : ids) scripts.erase(id);
    Finish(std::move(done));
  }

  void ConfigureWorlds(const std::set<std::string>& ids) override { worlds = ids; }

  // Answers the calls that were held.
  void Release() {
    held_ = false;
    std::vector<base::OnceClosure> runs = std::move(held_runs_);
    held_runs_.clear();
    for (base::OnceClosure& run : runs) std::move(run).Run();
  }

  std::set<std::string> Ids() const {
    std::set<std::string> ids;
    for (const auto& [id, script] : scripts) ids.insert(id);
    return ids;
  }
  std::string Css(const std::string& id) const {
    const auto it = scripts.find(id);
    if (it == scripts.end() || it->second->css_scripts().empty()) return std::string();
    std::string all;
    for (const auto& content : it->second->css_scripts()) all += std::string(content->GetContent()) + "|";
    return all;
  }

  Answer answer = Answer::kLater;
  std::set<std::string> worlds;
  std::map<std::string, std::unique_ptr<extensions::UserScript>> scripts;
  int replaces = 0;
  int removes = 0;
  int in_flight = 0;
  int max_in_flight = 0;
  std::set<std::string> last_replaced;
  std::set<std::string> last_removed;

 private:
  void Finish(Done done) {
    auto reply = base::BindOnce(
        [](FakeLoader* loader, Done inner, bool ok) {
          --loader->in_flight;
          std::move(inner).Run(ok);
        },
        base::Unretained(this), std::move(done), answer != Answer::kFail);
    switch (answer) {
      case Answer::kNow:
      case Answer::kFail:
        if (held_) {
          held_runs_.push_back(std::move(reply));
        } else {
          std::move(reply).Run();
        }
        return;
      case Answer::kLater:
        if (held_) {
          held_runs_.push_back(std::move(reply));
        } else {
          base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, std::move(reply));
        }
        return;
      case Answer::kHeld:
        held_runs_.push_back(std::move(reply));
        return;
    }
  }

  bool held_ = false;
  std::vector<base::OnceClosure> held_runs_;
};

scoped_refptr<base::SequencedTaskRunner> BlockingRunner() { return base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock()}); }

size_t ConfirmedCss(SuperBoostEngine* engine) {
  size_t count = 0;
  for (const crescent::SuperBoostRegistration& registration : engine->registered()->confirmed) count += registration.css.size();
  return count;
}

bool NothingRegistered(SuperBoostEngine* engine) { return engine->registered()->confirmed.empty() && engine->registered()->possible.empty(); }

bool ReadDone(SuperBoostEngine* engine, int reads) { return engine->reads_for_testing() >= reads && engine->has_read(); }

bool Registered(SuperBoostEngine* engine) { return WaitUntil([&] { return engine->registration_current(); }); }

std::string Id(const std::string& boost) { return std::string("_dc_") + crescent::kSuperBoostCssScriptIdBase + boost; }

// ---- The Scripts switch (row 10) ----

std::string UserId(const std::string& boost) { return std::string("_du_") + crescent::kSuperBoostUserScriptIdBase + boost; }

crescent::SuperBoostScriptGate ApprovalsOf(SuperBoostEngine* engine, const std::vector<std::string>& ids) {
  crescent::SuperBoostScriptGate gate;
  for (const std::string& id : ids) {
    const SuperBoostEntry* entry = engine->snapshot()->Find(id);
    const std::optional<crescent::SuperBoostScriptApproval> approval = entry ? crescent::SuperBoostApprovalFor(*entry) : std::nullopt;
    Check(approval.has_value(), "there is a script to approve in " + id);
    if (approval) gate.approvals[id] = *approval;
  }
  return gate;
}

std::string Code(const FakeLoader& loader, const std::string& id) {
  const auto found = loader.scripts.find(id);
  if (found == loader.scripts.end() || found->second->js_scripts().empty()) return std::string();
  return std::string(found->second->js_scripts().back()->GetContent());
}

// The boosts that have a world, whatever their versions.
std::set<std::string> WorldBoosts(const FakeLoader& loader) {
  std::set<std::string> boosts;
  for (const std::string& world : loader.worlds) boosts.insert(std::string(crescent::SuperBoostWorldBoost(world)));
  return boosts;
}

void ScriptSwitch() {
  World w;
  w.Put("a.example", "boost.toml", Sites("a.example") + "run_at = \"start\"\n");
  w.Put("a.example", "script.js", "one();");
  w.Put("b.example", "boost.toml", Sites("b.example") + "world = \"main\"\n");
  w.Put("b.example", "script.js", "two();");
  w.Put("scoped.example", "boost.toml", Sites("scoped.example") + "paths = [\"/x/*\"]\n");
  w.Put("scoped.example", "script.js", "three();");

  SuperBoostEngine engine(w.Config(), crescent::SuperBoostOs(), BlockingRunner());
  FakeLoader loader;
  engine.SetLoader(&loader);
  engine.Rescan();
  Check(Registered(&engine) && loader.scripts.empty() && loader.worlds.empty(), "with no record no script is given to Chromium, and no world is set up");

  engine.SetScriptGate(ApprovalsOf(&engine, {"a.example", "b.example", "scoped.example"}));
  Check(Registered(&engine) && loader.Ids() == std::set<std::string>({UserId("a.example"), UserId("b.example")}), "an approved script is registered; one with paths is not");
  Check(WorldBoosts(loader) == std::set<std::string>({"a.example", "scoped.example"}), "each boost that is not in the page's world has one of its own, set up also for the one put on tabs");
  const auto* a = loader.scripts.count(UserId("a.example")) ? loader.scripts.at(UserId("a.example")).get() : nullptr;
  Check(a && a->world_id() && a->world_id()->starts_with("a.example/") && loader.worlds.count(*a->world_id()) == 1 && a->execution_world() == extensions::mojom::ExecutionWorld::kUserScript &&
            a->run_location() == extensions::mojom::RunLocation::kDocumentStart && !a->is_incognito_enabled() && a->js_scripts().size() == 2,
        "in its own world, at its run_at, never in a private window, the shim before the code");
  Check(Code(loader, UserId("a.example")) == crescent::SuperBoostGuardedCode("one();"), "the bytes are the ones that were approved");
  const auto* b = loader.scripts.count(UserId("b.example")) ? loader.scripts.at(UserId("b.example")).get() : nullptr;
  Check(b && b->execution_world() == extensions::mojom::ExecutionWorld::kMain && b->js_scripts().size() == 1, "the page's own world gets no shim");

  std::vector<std::string> revoked;
  engine.SetRevokedCallback(base::BindRepeating([](std::vector<std::string>* out, const std::vector<std::string>& ids) { out->insert(out->end(), ids.begin(), ids.end()); }, base::Unretained(&revoked)));
  const std::string first_world = a ? a->world_id().value_or(std::string()) : std::string();
  w.Put("a.example", "script.js", "one(); more();");
  engine.Rescan();
  Check(WaitUntil([&] { return engine.registration_current() && !loader.scripts.count(UserId("a.example")); }), "an edited script is taken out until it is approved again");
  Check(loader.scripts.count(UserId("b.example")) == 1, "and the others stay");
  Check(revoked == std::vector<std::string>({"a.example"}) && !engine.script_gate().approvals.count("a.example"), "its record is taken away");
  engine.SetScriptGate(ApprovalsOf(&engine, {"a.example", "b.example", "scoped.example"}));
  Check(Registered(&engine) && Code(loader, UserId("a.example")) == crescent::SuperBoostGuardedCode("one(); more();"), "approved again, the new bytes are registered");
  Check(loader.scripts.count(UserId("a.example")) && loader.scripts.at(UserId("a.example"))->world_id() != std::optional<std::string>(first_world), "in another world");

  // Changed and changed back: it stays off, though the bytes are those that were approved.
  w.Put("a.example", "script.js", "other();");
  engine.Rescan();
  Check(WaitUntil([&] { return engine.registration_current() && !loader.scripts.count(UserId("a.example")); }), "other bytes take it out");
  w.Put("a.example", "script.js", "one(); more();");
  const int reads_before = engine.reads_for_testing();
  engine.Rescan();
  Check(WaitUntil([&] { return ReadDone(&engine, reads_before + 1) && engine.registration_current(); }) && !loader.scripts.count(UserId("a.example")),
        "and the old bytes do not bring it back");
  engine.SetScriptGate(ApprovalsOf(&engine, {"a.example", "b.example", "scoped.example"}));
  Check(Registered(&engine) && loader.scripts.size() == 2, "until it is turned on again");

  crescent::SuperBoostScriptGate windows = engine.script_gate();
  windows.unsupported = true;
  engine.SetScriptGate(windows);
  Check(Registered(&engine) && loader.scripts.empty() && loader.worlds.empty(), "where code trust is not built nothing is registered");
  windows.unsupported = false;
  engine.SetScriptGate(windows);
  Check(Registered(&engine) && loader.scripts.size() == 2, "and back");

  // Switched off while the registration is on its way: what was added comes out again.
  const crescent::SuperBoostScriptGate on = engine.script_gate();
  engine.SetScriptGate(crescent::SuperBoostScriptGate());
  Check(Registered(&engine) && loader.scripts.empty(), "off");
  loader.answer = FakeLoader::Answer::kHeld;
  engine.SetScriptGate(on);
  Check(WaitUntil([&] { return loader.in_flight == 1; }) && !loader.scripts.empty(), "a registration under way");
  engine.SetScriptGate(crescent::SuperBoostScriptGate());
  loader.answer = FakeLoader::Answer::kNow;
  loader.Release();
  Check(Registered(&engine) && loader.scripts.empty() && loader.worlds.empty(), "the switch off wins over it");
  engine.SetScriptGate(on);
  Check(Registered(&engine) && loader.scripts.size() == 2, "and on");

  crescent::SuperBoostScriptGate safe = engine.script_gate();
  safe.safe_mode = true;
  engine.SetScriptGate(safe);
  Check(Registered(&engine) && loader.scripts.empty() && loader.worlds.empty(), "safe mode takes every script and world out");
  safe.safe_mode = false;
  engine.SetScriptGate(safe);
  Check(Registered(&engine) && loader.scripts.size() == 2, "and back");

  // A replacement that fails leaves the script in an unknown state: turned off, it is still removed.
  loader.answer = FakeLoader::Answer::kFail;
  w.Put("a.example", "script.js", "one(); last();");
  engine.Rescan();
  Check(WaitUntil([&] { return ReadDone(&engine, 3); }), "read");
  const int passes = engine.passes_for_testing();
  engine.SetScriptGate(ApprovalsOf(&engine, {"a.example"}));
  Check(WaitUntil([&] { return engine.passes_for_testing() > passes; }), "a pass that fails");
  loader.answer = FakeLoader::Answer::kLater;
  loader.last_removed.clear();
  engine.SetScriptGate(crescent::SuperBoostScriptGate());
  Check(Registered(&engine) && loader.last_removed.count(UserId("a.example")) == 1 && loader.scripts.empty(), "a script that may be registered is removed when it is to run no more");
}

// ---- Registration ----

void Registration() {
  World w;
  w.Put("plain.example", "boost.toml", Sites("plain.example"));
  w.Put("plain.example", "style.css", "a { b: c }");
  w.Put("wide.example", "boost.toml", "sites = [\"*.wide.example\"]\nframes = \"all\"\n");
  w.Put("wide.example", "style.css", "d { e: f }");
  w.Put("scoped.example", "boost.toml", Sites("scoped.example") + "paths = [\"/guide/*\"]\n");
  w.Put("scoped.example", "style.css", "g { h: i }");
  w.Put("hidden.example", "boost.toml", Sites("hidden.example") + "exclude = [\"/print*\"]\n");
  w.Put("hidden.example", "style.css", "g { h: i }");
  w.Put("off.example", "boost.toml", "enabled = false\n" + Sites("off.example"));
  w.Put("off.example", "style.css", "j { k: l }");
  // A boost for every site of google.com: its hosts could be the Web Store's, so Chromium is not given it.
  w.Put("google.com", "boost.toml", "sites = [\"*.google.com\"]\n");
  w.Put("google.com", "style.css", "s { t: u }");
  w.Put("empty.example", "boost.toml", Sites("empty.example"));
  w.Put("nopage.example", "boost.toml", "sites = []\n");
  w.Put("nopage.example", "style.css", "m { n: o }");

  SuperBoostEngine engine(w.Config(), crescent::SuperBoostOs(), BlockingRunner());
  FakeLoader loader;
  int told = 0;
  base::CallbackListSubscription subscription = engine.Subscribe(base::BindLambdaForTesting([&] { ++told; }));
  Check(!engine.has_read() && engine.snapshot()->boosts.empty(), "before a read there is nothing");

  // No loader yet: the engine reads and holds the answer, and registers nothing.
  engine.Rescan();
  Check(WaitUntil([&] { return ReadDone(&engine, 1); }), "the folders are read");
  Check(engine.snapshot()->boosts.size() == 8 && told > 0, "all eight boosts are held, and the subscribers are told");
  Check(loader.scripts.empty() && NothingRegistered(&engine) && !engine.registration_current(), "and with no loader nothing is registered");

  engine.SetLoader(&loader);
  Check(Registered(&engine), "with a loader everything that is to be registered is");
  Check(loader.Ids() == std::set<std::string>({Id("plain.example"), Id("wide.example")}),
        "only the boosts that are on and have no paths and no exclude are registered (not a boost that is off, one for no page, one with no CSS, one the tabs carry, or one for *.google.com, which could be the Web Store)");
  Check(engine.snapshot()->Find("google.com")->applies, "the *.google.com boost still applies: the tabs carry it, page by page");
  Check(loader.Css(Id("plain.example")) == "a { b: c }|" && loader.Css(Id("wide.example")) == "d { e: f }|", "each with its CSS");
  Check(loader.scripts[Id("wide.example")]->match_all_frames() && !loader.scripts[Id("plain.example")]->match_all_frames(), "and its frames");
  Check(ConfirmedCss(&engine) == 2, "the stylesheets registered are known to the tabs");
  Check(loader.replaces == 1 && loader.removes == 0 && loader.max_in_flight == 1, "in one pass, one call");
  Check(engine.snapshot()->Find("scoped.example")->applies && engine.snapshot()->Find("hidden.example")->applies && !engine.snapshot()->Find("off.example")->applies,
        "the boosts with paths and exclude are applying, and left to the tabs; the boost that is off is not applying");

  // A read that finds the same thing registers nothing again and tells nobody.
  const int told_before = told;
  const int replaces_before = loader.replaces;
  engine.Rescan();
  Check(WaitUntil([&] { return ReadDone(&engine, 2) && engine.registration_current(); }), "another read ends");
  Settle(base::Milliseconds(50));
  Check(told == told_before && loader.replaces == replaces_before && loader.removes == 0, "which changes nothing, tells nobody and registers nothing");

  // An edit replaces that script only.
  w.Put("plain.example", "style.css", "a { b: changed }");
  engine.Rescan();
  Check(WaitUntil([&] { return loader.Css(Id("plain.example")) == "a { b: changed }|" && engine.registration_current(); }), "an edited style.css is registered in its place");
  Check(loader.last_replaced == std::set<std::string>({Id("plain.example")}) && loader.Css(Id("wide.example")) == "d { e: f }|", "and only that script is replaced");
  Check(loader.scripts.size() == 2, "and not registered twice");

  // A boost that stops reading cleanly stays registered with its last good CSS, and the status says why.
  w.Put("wide.example", "boost.toml", "sites = [\n");
  engine.Rescan();
  Check(WaitUntil([&] { return engine.snapshot()->Find("wide.example") && engine.snapshot()->Find("wide.example")->status.state == SuperBoostState::kKept && engine.registration_current(); }),
        "a boost.toml that stops parsing is kept");
  Check(loader.Css(Id("wide.example")) == "d { e: f }|" && loader.scripts.count(Id("wide.example")) == 1, "still registered, with its last good CSS");
  Check(Has(engine.snapshot()->Find("wide.example")->status.message, "last version that read cleanly"), "and its status says so");

  // Turned off, it is unregistered.
  w.Put("plain.example", "boost.toml", "enabled = false\n" + Sites("plain.example"));
  engine.Rescan();
  Check(WaitUntil([&] { return !loader.scripts.count(Id("plain.example")) && engine.registration_current(); }), "a boost turned off is unregistered");
  Check(loader.removes >= 1 && loader.last_removed == std::set<std::string>({Id("plain.example")}) && loader.scripts.count(Id("wide.example")) == 1, "and only that one");
  Check(ConfirmedCss(&engine) == 1, "and its stylesheet is no longer known as registered");

  // Turned on again, registered again.
  w.Put("plain.example", "boost.toml", Sites("plain.example"));
  engine.Rescan();
  Check(WaitUntil([&] { return loader.scripts.count(Id("plain.example")) == 1 && engine.registration_current(); }), "turned on again it is registered again");

  // A folder removed is unregistered; a boost whose sites change is registered with the new patterns.
  w.Put("plain.example", "boost.toml", Sites("other.example"));
  engine.Rescan();
  Check(WaitUntil([&] { return loader.scripts.count(Id("plain.example")) && PatternsOf(*loader.scripts[Id("plain.example")]) == config::BoostMatchPatterns(engine.snapshot()->Find("plain.example")->file) &&
                               engine.registration_current(); }),
        "a boost with other sites is registered for them");
  Check(PatternsOf(*loader.scripts[Id("plain.example")]) != std::vector<std::string>() && Has(PatternsOf(*loader.scripts[Id("plain.example")])[0], "other.example"), "and the pattern says them");
  base::DeletePathRecursively(w.Boost("plain.example"));
  engine.Rescan();
  Check(WaitUntil([&] { return !loader.scripts.count(Id("plain.example")) && engine.registration_current(); }), "a boost whose folder is removed is unregistered");

  // A boost that gets paths is no longer registered: the tabs carry it.
  w.Put("wide.example", "boost.toml", "sites = [\"*.wide.example\"]\npaths = [\"/a/*\"]\n");
  engine.Rescan();
  Check(WaitUntil([&] { return loader.scripts.empty() && engine.registration_current(); }), "a boost that gets `paths` is unregistered, and left to the tabs");
  Check(engine.snapshot()->Find("wide.example")->applies, "and still applies");
}

void LoaderComes() {
  World w;
  w.Put("plain.example", "boost.toml", Sites("plain.example"));
  w.Put("plain.example", "style.css", "a { b: c }");
  SuperBoostEngine engine(w.Config(), crescent::SuperBoostOs(), BlockingRunner());
  FakeLoader first;
  engine.SetLoader(&first);
  Check(first.scripts.empty() && !engine.registration_current(), "a loader that comes before the first read is given nothing");
  engine.Rescan();
  Check(WaitUntil([&] { return engine.registration_current(); }) && first.scripts.size() == 1, "and what the first read finds is registered");

  // The extension unloads: the engine forgets, and tells; the next loader gets it all.
  int told = 0;
  base::CallbackListSubscription subscription = engine.Subscribe(base::BindLambdaForTesting([&] { ++told; }));
  engine.SetLoader(nullptr);
  Check(NothingRegistered(&engine) && !engine.registration_current() && told > 0, "when the loader goes the registered stylesheets are forgotten, and the subscribers told");
  FakeLoader second;
  engine.SetLoader(&second);
  Check(WaitUntil([&] { return engine.registration_current(); }) && second.Ids() == std::set<std::string>({Id("plain.example")}) && ConfirmedCss(&engine) == 1,
        "the next loader is given everything");
  Check(first.removes == 0, "and the old one is not asked anything");
}

void Answers() {
  World w;
  w.Put("plain.example", "boost.toml", Sites("plain.example"));
  w.Put("plain.example", "style.css", "a { b: c }");

  // A loader that answers before it returns.
  {
    SuperBoostEngine engine(w.Config(), crescent::SuperBoostOs(), BlockingRunner());
    FakeLoader loader;
    loader.answer = FakeLoader::Answer::kNow;
    engine.SetLoader(&loader);
    engine.Rescan();
    Check(WaitUntil([&] { return engine.registration_current(); }) && loader.Ids() == std::set<std::string>({Id("plain.example")}), "a loader that answers at once is registered with");
    w.Put("plain.example", "style.css", "a { b: second }");
    engine.Rescan();
    Check(WaitUntil([&] { return loader.Css(Id("plain.example")) == "a { b: second }|" && engine.registration_current(); }), "and again after an edit");
  }

  // A loader that is slow: one pass at a time, and a change that comes meanwhile is taken up after.
  {
    w.Put("plain.example", "style.css", "a { b: c }");
    SuperBoostEngine engine(w.Config(), crescent::SuperBoostOs(), BlockingRunner());
    FakeLoader loader;
    loader.answer = FakeLoader::Answer::kHeld;
    engine.SetLoader(&loader);
    engine.Rescan();
    Check(WaitUntil([&] { return loader.replaces == 1; }), "the first pass asks the loader");
    w.Put("plain.example", "style.css", "a { b: d }");
    engine.Rescan();
    Check(WaitUntil([&] { return ReadDone(&engine, 2); }), "a read ends while the pass waits");
    Settle(base::Milliseconds(50));
    Check(loader.replaces == 1 && loader.max_in_flight == 1, "and the loader is not asked a second time while it has not answered the first");
    loader.answer = FakeLoader::Answer::kLater;
    loader.Release();
    Check(WaitUntil([&] { return engine.registration_current() && loader.Css(Id("plain.example")) == "a { b: d }|"; }), "when it answers, the change that came meanwhile is registered");
    Check(loader.max_in_flight == 1, "never two calls at once");
  }

  // A loader that fails: not asked again until something changes.
  {
    w.Put("plain.example", "style.css", "a { b: c }");
    SuperBoostEngine engine(w.Config(), crescent::SuperBoostOs(), BlockingRunner());
    FakeLoader loader;
    loader.answer = FakeLoader::Answer::kFail;
    engine.SetLoader(&loader);
    engine.Rescan();
    Check(WaitUntil([&] { return engine.passes_for_testing() >= 1; }), "a pass ends");
    Settle(base::Milliseconds(100));
    Check(loader.replaces == 1 && engine.passes_for_testing() == 1 && !engine.registration_current() && engine.registered()->confirmed.empty(), "a loader that fails is not asked again, and nothing is taken to be registered");
    loader.answer = FakeLoader::Answer::kLater;
    w.Put("plain.example", "style.css", "a { b: e }");
    engine.Rescan();
    Check(WaitUntil([&] { return engine.registration_current() && loader.Css(Id("plain.example")) == "a { b: e }|"; }), "a change is registered once the loader works");
  }

  // A loader that goes while a pass is waiting: its answer is not the engine's any more.
  {
    SuperBoostEngine engine(w.Config(), crescent::SuperBoostOs(), BlockingRunner());
    FakeLoader gone;
    gone.answer = FakeLoader::Answer::kHeld;
    engine.SetLoader(&gone);
    engine.Rescan();
    Check(WaitUntil([&] { return gone.replaces == 1; }), "a pass is waiting");
    FakeLoader next;
    engine.SetLoader(&next);
    Check(WaitUntil([&] { return engine.registration_current(); }) && next.Ids() == std::set<std::string>({Id("plain.example")}), "a new loader is given everything");
    gone.answer = FakeLoader::Answer::kLater;
    gone.Release();
    Settle(base::Milliseconds(50));
    Check(engine.registration_current() && ConfirmedCss(&engine) == 1, "and the old loader's late answer changes nothing");
  }
}

bool Possible(SuperBoostEngine* engine, const std::string& boost) {
  for (const crescent::SuperBoostRegistration& registration : engine->registered()->possible) {
    if (registration.boost_id == boost) return true;
  }
  return false;
}
bool Confirmed(SuperBoostEngine* engine, const std::string& boost) {
  for (const crescent::SuperBoostRegistration& registration : engine->registered()->confirmed) {
    if (registration.boost_id == boost) return true;
  }
  return false;
}

// ---- What may be registered, and a loader that does not answer ----

void Reconciling() {
  World w;
  w.Put("plain.example", "boost.toml", Sites("plain.example"));
  w.Put("plain.example", "style.css", "a { b: c }");

  // Round 2, item 3: a boost is turned off while Chromium is taking its script away. A page that begins to load then may be given its CSS, and the pages have to know that
  // the script may still be there although nothing wants it.
  {
    SuperBoostEngine engine(w.Config(), crescent::SuperBoostOs(), BlockingRunner());
    FakeLoader loader;
    engine.SetLoader(&loader);
    engine.Rescan();
    Check(WaitUntil([&] { return engine.registration_current(); }) && Confirmed(&engine, "plain.example") && !Possible(&engine, "plain.example"), "a registered boost is confirmed, and not only possible");
    loader.answer = FakeLoader::Answer::kHeld;
    w.Put("plain.example", "boost.toml", "enabled = false\n" + Sites("plain.example"));
    engine.Rescan();
    Check(WaitUntil([&] { return loader.removes == 1; }), "the removal is asked of the loader");
    Check(!engine.snapshot()->Find("plain.example")->applies, "the snapshot no longer wants the boost");
    Check(Possible(&engine, "plain.example") && !Confirmed(&engine, "plain.example") && loader.scripts.empty(), "but the script may be registered until the loader answers, and is no longer taken for certain");
    loader.answer = FakeLoader::Answer::kLater;
    loader.Release();
    Check(WaitUntil([&] { return engine.registration_current(); }) && NothingRegistered(&engine), "when it answers nothing is registered, or possible");
  }

  // The same while a changed script is being put in its place: both versions may be there.
  {
    w.Put("plain.example", "boost.toml", Sites("plain.example"));
    SuperBoostEngine engine(w.Config(), crescent::SuperBoostOs(), BlockingRunner());
    FakeLoader loader;
    engine.SetLoader(&loader);
    engine.Rescan();
    Check(WaitUntil([&] { return engine.registration_current(); }), "registered");
    const std::string old_url = engine.registered()->confirmed[0].css[0].url;
    loader.answer = FakeLoader::Answer::kHeld;
    w.Put("plain.example", "style.css", "a { b: new }");
    engine.Rescan();
    Check(WaitUntil([&] { return loader.replaces == 2; }), "the replacement is asked of the loader");
    size_t versions = 0;
    bool old_kept = false;
    for (const crescent::SuperBoostRegistration& registration : engine.registered()->possible) {
      ++versions;
      old_kept = old_kept || registration.css[0].url == old_url;
    }
    Check(versions == 2 && old_kept && engine.registered()->confirmed.empty(), "both the old and the new version may be registered meanwhile");
    loader.answer = FakeLoader::Answer::kLater;
    loader.Release();
    Check(WaitUntil([&] { return engine.registration_current(); }) && ConfirmedCss(&engine) == 1 && engine.registered()->possible.empty() && engine.registered()->confirmed[0].css[0].url != old_url,
          "and afterwards only the new one, for certain");
  }

  // A loader that fails leaves the script in an unknown state, and the pages are told so: it is never taken to be absent.
  {
    SuperBoostEngine engine(w.Config(), crescent::SuperBoostOs(), BlockingRunner());
    SuperBoostEngine::Timing timing;
    timing.answer = base::Seconds(30);
    timing.retry_first = base::Seconds(30);
    timing.retry_max = base::Seconds(30);
    engine.SetTimingForTesting(timing);
    FakeLoader loader;
    loader.answer = FakeLoader::Answer::kFail;
    engine.SetLoader(&loader);
    engine.Rescan();
    Check(WaitUntil([&] { return engine.passes_for_testing() >= 1; }), "a pass fails");
    Check(Possible(&engine, "plain.example") && engine.registered()->confirmed.empty(), "and the script may or may not be registered");
  }

  // Round 2, item 8: Chromium keeps the old scripts and never answers (it could not allocate the memory it hands its renderers). The pass ends as a failure, what it asked
  // for is not taken to be done, and it is tried again until the loader takes it.
  {
    SuperBoostEngine engine(w.Config(), crescent::SuperBoostOs(), BlockingRunner());
    SuperBoostEngine::Timing timing;
    timing.answer = base::Milliseconds(150);
    timing.retry_first = base::Milliseconds(100);
    timing.retry_max = base::Milliseconds(200);
    engine.SetTimingForTesting(timing);
    FakeLoader loader;
    loader.answer = FakeLoader::Answer::kHeld;
    engine.SetLoader(&loader);
    engine.Rescan();
    Check(WaitUntil([&] { return loader.replaces == 1; }), "the first pass asks the loader, which never answers");
    Check(WaitUntil([&] { return engine.passes_for_testing() >= 1; }), "the pass ends anyway");
    Check(!engine.registration_current() && Possible(&engine, "plain.example") && engine.registered()->confirmed.empty(), "as a failure: nothing is taken to be registered");
    Check(WaitUntil([&] { return loader.replaces >= 2; }), "and the loader is asked again");
    // The old call is answered late: it is no longer the engine's.
    const int passes = engine.passes_for_testing();
    loader.answer = FakeLoader::Answer::kLater;
    loader.Release();
    Check(WaitUntil([&] { return engine.registration_current(); }) && ConfirmedCss(&engine) == 1 && !Possible(&engine, "plain.example"), "when the loader answers, the boost is registered, for certain");
    Check(engine.passes_for_testing() >= passes, "and a late answer to an earlier call changed nothing");
    // A change comes in the meantime, and is taken up.
    w.Put("plain.example", "style.css", "a { b: later }");
    engine.Rescan();
    Check(WaitUntil([&] { return engine.registration_current() && loader.Css(Id("plain.example")) == "a { b: later }|"; }), "and the engine goes on as before");
  }

  // The retry does not wait for a change: nothing needs to happen for a boost to be registered after a failure.
  {
    SuperBoostEngine engine(w.Config(), crescent::SuperBoostOs(), BlockingRunner());
    SuperBoostEngine::Timing timing;
    timing.answer = base::Seconds(30);
    timing.retry_first = base::Milliseconds(80);
    timing.retry_max = base::Milliseconds(160);
    engine.SetTimingForTesting(timing);
    FakeLoader loader;
    loader.answer = FakeLoader::Answer::kFail;
    engine.SetLoader(&loader);
    engine.Rescan();
    Check(WaitUntil([&] { return loader.replaces >= 3; }), "a loader that keeps failing is asked again, and again");
    loader.answer = FakeLoader::Answer::kLater;
    Check(WaitUntil([&] { return engine.registration_current(); }) && Confirmed(&engine, "plain.example"), "and the first time it works the boost is registered, with no edit");
  }
}

// ---- Through the config service ----

void ThroughStartup() {
#if BUILDFLAG(IS_POSIX)
  World w;
  Check(Write(w.Defaults().AppendASCII("settings.toml"), "[sidebar]\nwidth = 240\n"), "defaults");
  w.Put("wiki.example", "boost.toml", Sites("wiki.example"));
  w.Put("wiki.example", "style.css", "a { b: c }");
  w.Put("docs.example", "boost.toml", Sites("docs.example") + "paths = [\"/g/*\"]\n");
  w.Put("docs.example", "style.css", "d { e: f }");

  crescent::ConfigServiceOptions options;
  options.config_folder = w.Config();
  options.defaults_folder = w.Defaults();
  options.status_file = w.UserData().AppendASCII("config-status.json");
  crescent::ConfigService service(std::move(options));
  service.Start();
  Check(WaitUntil([&] { return service.loaded(); }), "the config service loads");

  // What the browser does at start: the engine on the service's folder, told by the service, with the extension's loader when it is there.
  SuperBoostEngine engine(service.config_folder(), crescent::SuperBoostOs(), BlockingRunner());
  FakeLoader loader;
  base::CallbackListSubscription config_subscription = service.SubscribeToSuperBoosts(base::BindRepeating(&SuperBoostEngine::Rescan, base::Unretained(&engine)));
  engine.Rescan();
  engine.SetLoader(&loader);
  Check(WaitUntil([&] { return engine.registration_current(); }), "the folders are read at start and registered");
  Check(loader.Ids() == std::set<std::string>({Id("wiki.example")}), "a boost with no paths is registered");
  Check(engine.snapshot()->Find("docs.example") && engine.snapshot()->Find("docs.example")->applies, "and one with paths is held for the tabs");
  Settle(base::Milliseconds(300));

  // Edits follow, by the config service's watch.
  w.Put("wiki.example", "style.css", "a { b: edited by the person }");
  Check(WaitUntil([&] { return loader.Css(Id("wiki.example")) == "a { b: edited by the person }|"; }), "an edited style.css is registered in its place, with no restart");
  w.Put("news.example", "boost.toml", Sites("news.example"));
  w.Put("news.example", "style.css", "n { o: p }");
  Check(WaitUntil([&] { return loader.scripts.count(Id("news.example")) == 1; }), "a new boost folder is registered");
  w.Put("news.example", "boost.toml", "enabled = false\n" + Sites("news.example"));
  Check(WaitUntil([&] { return !loader.scripts.count(Id("news.example")); }), "and turning it off unregisters it");
  base::DeletePathRecursively(w.Boost("wiki.example"));
  Check(WaitUntil([&] { return !loader.scripts.count(Id("wiki.example")); }), "a removed folder is unregistered");
  Check(WaitUntil([&] { return engine.registration_current(); }), "and the engine is current");
#endif
}

// ---- The page bar's button, popover and command (superboost_policy.h) ----

std::vector<std::string> Ids(const std::vector<crescent::SuperBoostRow>& rows) {
  std::vector<std::string> ids;
  for (const crescent::SuperBoostRow& row : rows) ids.push_back(row.id);
  return ids;
}

void Policy() {
  using crescent::DecideSuperBoostCommand;
  using crescent::SuperBoostCommandAction;
  using crescent::SuperBoostRows;
  World w;
  w.Put("one.example", "boost.toml", Sites("one.example") + "name = \"One\"\n");
  w.Put("one.example", "style.css", "a { b: c }");
  w.Put("two-off.example", "boost.toml", "enabled = false\n" + Sites("two.example"));
  w.Put("two-on.example", "boost.toml", Sites("two.example"));
  w.Put("deep.example", "boost.toml", Sites("deep.example") + "paths = [\"/in/*\"]\n");
  w.Put("store", "boost.toml", Sites("*.google.com"));
  SuperBoostSnapshot snapshot = crescent::ReadSuperBoosts(w.Config(), crescent::SuperBoostOs(), SuperBoostSnapshot());

  const auto one = SuperBoostRows(snapshot, "https", "one.example", "/", true);
  Check(Ids(one) == std::vector<std::string>({"one.example"}) && one[0].name == "One" && one[0].on && one[0].block.empty() && one[0].status_line.empty(), "a page a boost is for has its row");
  Check(SuperBoostRows(snapshot, "https", "other.example", "/", true).empty(), "a page no boost is for has none: no button");
  Check(SuperBoostRows(snapshot, "http", "one.example", "/", true).empty(), "a boost for https only is not for http");
  const auto two = SuperBoostRows(snapshot, "https", "two.example", "/", true);
  Check(Ids(two) == std::vector<std::string>({"two-off.example", "two-on.example"}) && !two[0].on && two[1].on, "boosts that are off are listed too, so they can be switched on");
  Check(SuperBoostRows(snapshot, "https", "deep.example", "/out", true).empty() && SuperBoostRows(snapshot, "https", "deep.example", "/in/a?q=1", true).size() == 1,
        "a boost with paths is for those only");
  Check(SuperBoostRows(snapshot, "https", "chromewebstore.google.com", "/", true).empty() && SuperBoostRows(snapshot, "https", "mail.google.com", "/", true).size() == 1,
        "the Chrome Web Store is no boost's page");

  Check(DecideSuperBoostCommand({}) == SuperBoostCommandAction::kNone, "no boost, nothing to do");
  Check(DecideSuperBoostCommand(one) == SuperBoostCommandAction::kToggle, "one boost is toggled");
  Check(DecideSuperBoostCommand(two) == SuperBoostCommandAction::kOpenPopover, "several open the popover");
  Check(std::u16string(crescent::SuperBoostCommandTitle(one)) == u"Turn Off SuperBoost on This Site", "the command says what it will do");
  Check(std::u16string(crescent::SuperBoostCommandTitle(two)) == u"SuperBoosts on This Site…", "with several it names them");
  Check(std::u16string(crescent::SuperBoostCommandTitle(SuperBoostRows(snapshot, "https", "none.example", "/", true))) == u"Toggle SuperBoost on This Site", "and with none it has its plain name");
  auto only_off = std::vector<crescent::SuperBoostRow>({two[0]});
  Check(std::u16string(crescent::SuperBoostCommandTitle(only_off)) == u"Turn On SuperBoost on This Site", "one that is off is turned on");
  Check(crescent::SuperBoostAllOff(only_off) && !crescent::SuperBoostAllOff(two) && !crescent::SuperBoostAllOff({}), "the button is drawn off only when every boost of the page is");
  Check(crescent::SuperBoostButtonName(only_off) == u"SuperBoost, off" && crescent::SuperBoostButtonName(one) == u"SuperBoost, on" && crescent::SuperBoostButtonName(two) == u"SuperBoosts, on",
        "the button says its state");

  const auto read_only = SuperBoostRows(snapshot, "https", "one.example", "/", /*may_write=*/false);
  Check(read_only.size() == 1 && Has(read_only[0].block, "does not write"), "a run that may not write says so instead of a switch that works");
  Check(DecideSuperBoostCommand(read_only) == SuperBoostCommandAction::kOpenPopover, "and the command shows why");
  SuperBoostEntry entry = *snapshot.Find("one.example");
  entry.status.write_block = "one.example/boost.toml is read-only.";
  Check(crescent::SuperBoostSwitchBlock(snapshot, entry, true) == entry.status.write_block, "a file that cannot be written gives the reason");
  entry.file.sites.clear();
  entry.status.write_block.clear();
  Check(Has(crescent::SuperBoostSwitchBlock(snapshot, entry, true), "no page"), "a boost for no page cannot be switched");

  Check(one[0].seen == config::BoostFileSeen(Sites("one.example") + "name = \"One\"\n"), "a row carries the file it was made from");
  w.Put("bare.example", "style.css", "p { q: r }");
  const SuperBoostSnapshot with_bare = crescent::ReadSuperBoosts(w.Config(), crescent::SuperBoostOs(), snapshot);
  Check(SuperBoostRows(with_bare, "https", "bare.example", "/", true).at(0).seen == config::BoostFileSeen(std::nullopt), "and that there was none");

  SuperBoostSnapshot unlisted = snapshot;
  unlisted.folder_error = "superboosts/ cannot be listed, so every boost stays as it was";
  const auto unlisted_rows = SuperBoostRows(unlisted, "https", "two.example", "/", true);
  Check(unlisted_rows.size() == 2 && unlisted_rows[0].block == unlisted.folder_error && unlisted_rows[1].block == unlisted.folder_error,
        "while superboosts/ cannot be listed every switch is off, and says why");
  const auto unlisted_one = SuperBoostRows(unlisted, "https", "one.example", "/", true);
  Check(DecideSuperBoostCommand(unlisted_one) == SuperBoostCommandAction::kOpenPopover, "and the command shows that instead of writing");
  Check(crescent::SuperBoostSwitchBlock(unlisted, *unlisted.Find("one.example"), true) == unlisted.folder_error, "as Settings does");

  using crescent::SuperBoostDocumentEligible;
  Check(SuperBoostDocumentEligible("https", "a.example", "text/html", false, false) && SuperBoostDocumentEligible("http", "a.example", "application/xhtml+xml", false, false),
        "an HTML page at http or https is one the SuperBoost acts on");
  Check(!SuperBoostDocumentEligible("https", "a.example", "application/pdf", false, false) && !SuperBoostDocumentEligible("https", "a.example", "image/png", false, false) &&
            !SuperBoostDocumentEligible("https", "a.example", "text/plain", false, false),
        "a PDF, an image and plain text are not");
  Check(!SuperBoostDocumentEligible("https", "a.example", "text/html", true, false), "nor an error page");
  Check(!SuperBoostDocumentEligible("https", "a.example", "text/html", false, true), "nor a page's source");
  Check(!SuperBoostDocumentEligible("file", "a.example", "text/html", false, false) && !SuperBoostDocumentEligible("chrome", "newtab", "text/html", false, false) &&
            !SuperBoostDocumentEligible("https", "", "text/html", false, false),
        "nor another scheme or no host");

  w.Put("one.example", "boost.toml", "sites = [\n");
  SuperBoostSnapshot kept = crescent::ReadSuperBoosts(w.Config(), crescent::SuperBoostOs(), snapshot);
  const auto kept_rows = SuperBoostRows(kept, "https", "one.example", "/", true);
  Check(kept_rows.size() == 1 && Has(kept_rows[0].status_line, "last version") && !kept_rows[0].block.empty(), "a boost that keeps its last good version says so, and its switch is off");

  SuperBoostSnapshot changed = snapshot;
  changed.statuses.front().write_block = "boost.toml is read-only.";
  Check(crescent::SuperBoostSnapshotKey(changed) != crescent::SuperBoostSnapshotKey(snapshot), "a file that becomes read-only is told to the switches");
  SuperBoostSnapshot resaved = snapshot;
  resaved.statuses.front().toml_seen = config::BoostFileSeen("# saved again\n");
  Check(crescent::SuperBoostSnapshotKey(resaved) != crescent::SuperBoostSnapshotKey(snapshot), "so is a file saved again with only its comments changed");

  Check(crescent::SuperBoostSitesText(snapshot.Find("store")->file) == "*.google.com", "sites as Settings lists them");
  Check(std::string(crescent::SuperBoostStateText(SuperBoostState::kKept)) == "Using its last good version", "and the state in words");
}

// ---- The switch's write (ConfigService::WriteBoostValue) ----

#if BUILDFLAG(IS_POSIX)
std::string Read(const base::FilePath& path) {
  std::string text;
  base::ReadFileToString(path, &text);
  return text;
}

// What a switch drawn now would carry: the boost.toml of `id` as it is on disk.
std::string Seen(crescent::ConfigService* service, const std::string& id) {
  std::string text;
  if (!base::ReadFileToString(service->config_folder().AppendASCII("superboosts").AppendASCII(id).AppendASCII("boost.toml"), &text)) return config::BoostFileSeen(std::nullopt);
  return config::BoostFileSeen(text);
}

// The answer of a write, owned with the callback: a write that answers after its wait has given up writes to nothing that is gone.
using WriteAnswer = std::shared_ptr<std::optional<crescent::ConfigWriteResult>>;

WriteAnswer Ask(crescent::ConfigService* service, const std::string& id, bool on, const std::string& seen) {
  WriteAnswer answer = std::make_shared<std::optional<crescent::ConfigWriteResult>>();
  service->WriteBoostValue(id, {"enabled"}, config::Value::MakeBool(on), seen,
                           base::BindOnce([](WriteAnswer to, crescent::ConfigWriteResult written) { *to = std::move(written); }, answer));
  return answer;
}

crescent::ConfigWriteResult Answered(const WriteAnswer& answer) {
  Check(WaitUntil([&] { return answer->has_value(); }), "the write answers");
  if (answer->has_value()) return **answer;
  crescent::ConfigWriteResult none;
  none.status = config::WriteStatus::kIoError;
  return none;
}

crescent::ConfigWriteResult Switch(crescent::ConfigService* service, const std::string& id, bool on) { return Answered(Ask(service, id, on, Seen(service, id))); }

crescent::ConfigServiceOptions Options(const World& w) {
  crescent::ConfigServiceOptions options;
  options.config_folder = w.Config();
  options.home_folder = w.dir.GetPath().AppendASCII("home");
  options.defaults_folder = w.Defaults();
  options.status_file = w.UserData().AppendASCII("config-status.json");
  return options;
}
#endif

void Writes() {
#if BUILDFLAG(IS_POSIX)
  World w;
  const std::string original = "# my boost\nname = \"One\"   # keep\nsites = [\"one.example\"]\n\n[vars]\ndensity = \"compact\"\n";
  w.Put("one.example", "boost.toml", original);
  w.Put("one.example", "style.css", "a { b: c }");
  w.Put("bare.example", "style.css", "p { q: r }");
  // The editor's save in the middle of a write: the hook has its text by value and is armed through an atomic, and it owns both, since the service's file thread runs it
  // and can outlive this function.
  const std::string editor_text = "# the editor's\nsites = [\"one.example\"]\nenabled = false\n";
  const auto editor_armed = std::make_shared<std::atomic<bool>>(false);
  crescent::ConfigServiceOptions options = Options(w);
  const base::FilePath raced = w.Boost("one.example").AppendASCII("boost.toml");
  options.before_replace_for_testing = base::BindLambdaForTesting([editor_armed, editor_text, raced](int phase) {
    if (phase == 1 && editor_armed->load()) base::WriteFile(raced, editor_text);
  });
  crescent::ConfigService service(std::move(options));
  service.Start();
  Check(WaitUntil([&] { return service.loaded(); }), "the config service loads");

  // The engine as the browser has it: told by the service after its own write, so the switch is registered without a second edit and with no restart.
  SuperBoostEngine engine(service.config_folder(), crescent::SuperBoostOs(), BlockingRunner(), service.home_folder());
  FakeLoader loader;
  base::CallbackListSubscription config_subscription = service.SubscribeToSuperBoosts(base::BindRepeating(&SuperBoostEngine::Rescan, base::Unretained(&engine)));
  engine.Rescan();
  engine.SetLoader(&loader);
  Check(WaitUntil([&] { return engine.registration_current() && loader.scripts.count(Id("one.example")) == 1; }), "the boost is registered");

  crescent::ConfigWriteResult r = Switch(&service, "one.example", false);
  Check(r.status == config::WriteStatus::kOk, "the switch writes: " + r.message);
  Check(WaitUntil([&] { return !loader.scripts.count(Id("one.example")); }), "and the boost's CSS is unregistered by the service's own write");
  const std::string off = Read(raced);
  Check(Has(off, "# my boost") && Has(off, "name = \"One\"   # keep") && Has(off, "enabled = false") && Has(off, "density = \"compact\""), "one key is changed; comments and layout stay: " + off);
  Check(Read(raced.AddExtensionASCII("bak")) == original, "boost.toml.bak holds the file as it was");
  SuperBoostSnapshot after = crescent::ReadSuperBoosts(w.Config(), crescent::SuperBoostOs(), SuperBoostSnapshot(), w.dir.GetPath().AppendASCII("home"));
  Check(after.Find("one.example") && !after.Find("one.example")->applies && after.Find("one.example")->status.write_block.empty(), "the engine's reader sees it off, and a file it can write");
  Check(Switch(&service, "one.example", false).status == config::WriteStatus::kUnchanged && Read(raced) == off, "the same value again writes nothing");

  Check(Switch(&service, "one.example", true).ok() && WaitUntil([&] { return loader.scripts.count(Id("one.example")) == 1; }), "switched on again, it is registered again");
  Check(Has(Read(raced), "# my boost") && Has(Read(raced), "enabled = true"), "with its comments");
  Check(Switch(&service, "one.example", false).ok(), "and off");

  r = Switch(&service, "bare.example", false);
  const std::string made = Read(w.Boost("bare.example").AppendASCII("boost.toml"));
  Check(r.ok() && Has(made, "Crescent made this file") && Has(made, "enabled = false") && !Has(made, "sites ="), "a folder with no boost.toml gets one, with a header: " + made);

  Check(!Switch(&service, "Bad Name", true).ok() && !Switch(&service, "../one.example", true).ok() && !Switch(&service, "", true).ok(), "an id that is no boost's folder is refused");
  Check(!Switch(&service, "gone.example", true).ok() && !base::PathExists(w.Boost("gone.example")), "a boost with no folder is refused, and none is made");

  editor_armed->store(true);
  r = Switch(&service, "one.example", true);
  Check(!r.ok() && Read(raced) == editor_text, "a file saved between the read and the write is left as the editor saved it: " + r.message);
  editor_armed->store(false);

  // A switch that is queued is for the file it was shown from. A boost for /mail/* whose file a sync tool takes away for a moment is not made anew for the whole site.
  w.Put("mail.example", "boost.toml", "enabled = false\n" + Sites("mail.example") + "paths = [\"/mail/*\"]\n");
  w.Put("mail.example", "style.css", "a { b: c }");
  const base::FilePath mail = w.Boost("mail.example").AppendASCII("boost.toml");
  const std::string shown = Seen(&service, "mail.example");
  const std::string mail_text = Read(mail);
  base::DeleteFile(mail);
  r = Answered(Ask(&service, "mail.example", true, shown));
  Check(r.status == config::WriteStatus::kFileChanged && !base::PathExists(mail), "a boost.toml that is gone is not made again: " + r.message);
  w.Put("mail.example", "boost.toml", "# saved elsewhere\n" + mail_text);
  r = Answered(Ask(&service, "mail.example", true, shown));
  Check(r.status == config::WriteStatus::kFileChanged && Read(mail) == "# saved elsewhere\n" + mail_text, "other bytes than were shown are left: " + r.message);
  r = Answered(Ask(&service, "mail.example", true, config::BoostFileSeen(std::nullopt)));
  Check(r.status == config::WriteStatus::kFileChanged, "and a file that was not there when shown is left");

  // Two presses before the first has answered: one write, one answer that says so.
  const std::string before_two = Seen(&service, "mail.example");
  const WriteAnswer first = Ask(&service, "mail.example", true, before_two);
  const WriteAnswer second = Ask(&service, "mail.example", true, before_two);
  const crescent::ConfigWriteResult second_result = Answered(second);
  Check(!second_result.ok() && Has(second_result.message, "still being switched"), "the second is refused while the first is under way: " + second_result.message);
  Check(Answered(first).status == config::WriteStatus::kOk && Has(Read(mail), "enabled = true"), "and the first writes");
  r = Answered(Ask(&service, "mail.example", true, before_two));
  Check(r.status == config::WriteStatus::kFileChanged, "a press from the row drawn before it is not a second switch: " + r.message);
  Check(Switch(&service, "mail.example", false).status == config::WriteStatus::kOk, "and the next one is taken");

  // A result that would not read cleanly is not written.
  w.Put("one.example", "boost.toml", "sites = [\"*.co.uk\"]\n");
  const std::string no_page = Read(raced);
  Check(!Switch(&service, "one.example", false).ok() && Read(raced) == no_page, "a boost for no page is not written");

  w.Put("one.example", "boost.toml", original);
  Check(chmod(raced.value().c_str(), 0400) == 0, "read-only");
  if (geteuid() != 0) {
    r = Switch(&service, "one.example", false);
    Check(r.status == config::WriteStatus::kRefusedReadOnly && Read(raced) == original, "a read-only file is refused");
    Check(Has(crescent::ReadSuperBoosts(w.Config(), crescent::SuperBoostOs(), SuperBoostSnapshot()).Find("one.example")->status.write_block, "read-only"), "and the switch knows before it is pressed");
  }
  chmod(raced.value().c_str(), 0600);

  // superboosts/ that cannot be listed, though its files can still be opened: the write itself looks, whatever was read before.
  const base::FilePath unlisted = w.Config().AppendASCII("superboosts");
  Check(chmod(unlisted.value().c_str(), 0300) == 0, "superboosts/ cannot be listed");
  if (geteuid() != 0) {
    const std::string held = Read(raced);
    r = Switch(&service, "one.example", false);
    Check(!r.ok() && Has(r.message, "cannot be listed") && Read(raced) == held, "no boost is changed then: " + r.message);
  }
  chmod(unlisted.value().c_str(), 0700);

  // A linked file, a linked folder.
  const base::FilePath elsewhere = w.dir.GetPath().AppendASCII("dotfiles");
  Check(Write(elsewhere.AppendASCII("boost.toml"), original), "a dotfile");
  base::DeleteFile(raced);
  Check(base::CreateSymbolicLink(elsewhere.AppendASCII("boost.toml"), raced), "boost.toml is a link");
  r = Switch(&service, "one.example", false);
  Check(r.status == config::WriteStatus::kRefusedSymlink && Read(elsewhere.AppendASCII("boost.toml")) == original && base::IsLink(raced), "a linked boost.toml is refused and left");
  Check(Has(crescent::ReadSuperBoosts(w.Config(), crescent::SuperBoostOs(), SuperBoostSnapshot()).Find("one.example")->status.write_block, "link"), "and the reader says so");
  base::DeleteFile(raced);
  base::DeletePathRecursively(w.Boost("one.example"));
  Check(base::CreateSymbolicLink(elsewhere, w.Boost("one.example")), "the folder is a link");
  r = Switch(&service, "one.example", false);
  Check(r.status == config::WriteStatus::kRefusedSymlink && Read(elsewhere.AppendASCII("boost.toml")) == original, "a linked boost folder is refused");

  // superboosts/ itself a link, as a dotfile manager makes it.
  World linked;
  const base::FilePath real = linked.dir.GetPath().AppendASCII("dotfiles-superboosts");
  Check(Write(real.AppendASCII("one.example").AppendASCII("boost.toml"), original) && base::CreateDirectory(linked.Config()) &&
            base::CreateSymbolicLink(real, linked.Config().AppendASCII("superboosts")),
        "a linked superboosts/");
  Check(crescent::CheckBoostWrite(linked.Config(), linked.dir.GetPath().AppendASCII("home"), "one.example").status == config::WriteStatus::kRefusedSymlink,
        "a linked superboosts/ is refused");

  // A run that may not change the person's files.
  World other;
  other.Put("one.example", "boost.toml", original);
  crescent::ConfigServiceOptions no_writes = Options(other);
  no_writes.may_save_themes = false;
  crescent::ConfigService locked(std::move(no_writes));
  locked.Start();
  Check(WaitUntil([&] { return locked.loaded(); }), "a second service loads");
  // Every Profile's engine is told of an answered write, with no folder watch to do it (there is none on Windows): here nothing on disk has changed.
  const auto told = std::make_shared<int>(0);
  const base::CallbackListSubscription counting = locked.SubscribeToSuperBoosts(base::BindRepeating([](std::shared_ptr<int> count) { ++*count; }, told));
  r = Switch(&locked, "one.example", false);
  Check(*told == 1, "the subscribers are told when a write is answered: " + std::to_string(*told));
  Check(!r.ok() && Has(r.message, "does not write") && Read(other.Boost("one.example").AppendASCII("boost.toml")) == original, "a run with its own data folder writes nothing: " + r.message);
#endif
}

// ---- Zap's write (ConfigService::WriteBoostZap) ----

#if BUILDFLAG(IS_POSIX)
using ZapAnswer = std::shared_ptr<std::optional<crescent::BoostZapResult>>;

ZapAnswer AskZap(crescent::ConfigService* service, crescent::BoostZapChange change) {
  ZapAnswer answer = std::make_shared<std::optional<crescent::BoostZapResult>>();
  service->WriteBoostZap(std::move(change), base::BindOnce([](ZapAnswer to, crescent::BoostZapResult written) { *to = std::move(written); }, answer));
  return answer;
}

crescent::BoostZapResult ZapAnswered(const ZapAnswer& answer) {
  Check(WaitUntil([&] { return answer->has_value(); }), "the Zap answers");
  if (answer->has_value()) return **answer;
  crescent::BoostZapResult none;
  none.write.status = config::WriteStatus::kIoError;
  return none;
}

// A change for what is on disk now.
crescent::BoostZapChange Change(const World& w, const std::string& id, const std::string& selector) {
  crescent::BoostZapChange change;
  change.id = id;
  change.selector = selector;
  change.date = "2026-12-22";
  std::string text;
  change.toml_seen = config::BoostFileSeen(base::ReadFileToString(w.Boost(id).AppendASCII("boost.toml"), &text) ? std::optional<std::string>(text) : std::nullopt);
  change.zap_seen = config::BoostFileSeen(base::ReadFileToString(w.Boost(id).AppendASCII("zap.css"), &text) ? std::optional<std::string>(text) : std::nullopt);
  return change;
}
#endif

void ZapWrites() {
#if BUILDFLAG(IS_POSIX)
  World w;
  crescent::ConfigServiceOptions options = Options(w);
  const auto editor_saves = std::make_shared<std::string>();
  const base::FilePath hand_zap = w.Boost("hand.example").AppendASCII("zap.css");
  // And boost.toml, saved while the new zap.css is already staged.
  const auto editor_turns_off = std::make_shared<bool>(false);
  const base::FilePath hand_toml = w.Boost("hand.example").AppendASCII("boost.toml");
  options.before_replace_for_testing = base::BindLambdaForTesting([editor_saves, hand_zap, editor_turns_off, hand_toml](int phase) {
    if (phase == 1 && !editor_saves->empty()) base::WriteFile(hand_zap, *editor_saves);
    if (phase == 2 && *editor_turns_off) base::WriteFile(hand_toml, "enabled = false\n");
  });
  crescent::ConfigService service(std::move(options));
  service.Start();
  Check(WaitUntil([&] { return service.loaded(); }), "the config service loads for Zap");

  SuperBoostEngine engine(service.config_folder(), crescent::SuperBoostOs(), BlockingRunner(), service.home_folder());
  FakeLoader loader;
  base::CallbackListSubscription config_subscription = service.SubscribeToSuperBoosts(base::BindRepeating(&SuperBoostEngine::Rescan, base::Unretained(&engine)));
  engine.Rescan();
  engine.SetLoader(&loader);

  // A site with no boost: the folder and zap.css are made, and no boost.toml.
  crescent::BoostZapChange change = Change(w, "new.example", "div#ad");
  change.create = true;
  crescent::BoostZapResult r = ZapAnswered(AskZap(&service, change));
  const std::string rule = "/* zapped 2026-12-22 */\ndiv#ad { display: none !important; }\n";
  Check(r.write.status == config::WriteStatus::kOk && Read(w.Boost("new.example").AppendASCII("zap.css")) == rule, "a new boost has the one rule: " + r.write.message);
  Check(!base::PathExists(w.Boost("new.example").AppendASCII("boost.toml")) && !base::PathExists(w.Boost("new.example").AppendASCII("style.css")), "and nothing else");
  Check(r.zap_seen == config::BoostFileSeen(rule) && r.toml_seen == config::BoostFileSeen(std::nullopt), "the answer says what the files are now");
  Check(WaitUntil([&] { return loader.scripts.count(Id("new.example")) == 1; }), "and the engine registers it by the write itself");

  // The same folder again as if it were not there: refused, nothing changed.
  r = ZapAnswered(AskZap(&service, change));
  Check(r.write.status == config::WriteStatus::kFileChanged && Read(w.Boost("new.example").AppendASCII("zap.css")) == rule, "a folder that is there is not made again");

  // An http page: a boost.toml that takes http and nothing more.
  change = Change(w, "127.0.0.1", "div.card");
  change.create = true;
  change.http_toml = true;
  change.toml_seen = config::BoostFileSeen(config::NewZapBoostToml());
  r = ZapAnswered(AskZap(&service, change));
  Check(r.write.ok() && Read(w.Boost("127.0.0.1").AppendASCII("boost.toml")) == config::NewZapBoostToml(), "an http boost: " + r.write.message);

  // A hand-edited zap.css: the rule is added after what was there, and taken out again it is as before.
  const std::string hand = "/* mine */\n.x { color: red }\n";
  w.Put("hand.example", "zap.css", hand);
  r = ZapAnswered(AskZap(&service, Change(w, "hand.example", "div#ad")));
  Check(r.write.ok() && Read(hand_zap) == hand + rule, "added at the end: " + r.write.message);
  Check(Read(hand_zap.AddExtensionASCII("bak")) == hand, "zap.css.bak holds the file as it was");
  crescent::BoostZapChange take = Change(w, "hand.example", "div#ad");
  take.remove = true;
  r = ZapAnswered(AskZap(&service, take));
  Check(r.write.ok() && Read(hand_zap) == hand, "and taking it out leaves what the person wrote");

  // Only over what was seen.
  change = Change(w, "hand.example", "div#ad");
  w.Put("hand.example", "zap.css", hand + ".later { }\n");
  r = ZapAnswered(AskZap(&service, change));
  Check(r.write.status == config::WriteStatus::kFileChanged && Read(hand_zap) == hand + ".later { }\n", "a zap.css changed since it was seen is left");
  change = Change(w, "hand.example", "div#ad");
  w.Put("hand.example", "boost.toml", "enabled = false\n");
  r = ZapAnswered(AskZap(&service, change));
  Check(r.write.status == config::WriteStatus::kFileChanged, "so is a boost.toml that appeared");
  base::DeleteFile(w.Boost("hand.example").AppendASCII("boost.toml"));

  *editor_saves = "/* the editor's */\n";
  r = ZapAnswered(AskZap(&service, Change(w, "hand.example", "div#ad")));
  Check(!r.write.ok() && Read(hand_zap) == *editor_saves, "a file saved between the read and the write is left as the editor saved it: " + r.write.message);
  editor_saves->clear();

  const std::string before_toml = Read(hand_zap);
  *editor_turns_off = true;
  r = ZapAnswered(AskZap(&service, Change(w, "hand.example", "div#ad")));
  Check(r.write.status == config::WriteStatus::kFileChanged && Read(hand_zap) == before_toml, "a boost.toml saved before the rename stops the write of zap.css");
  *editor_turns_off = false;
  base::DeleteFile(hand_toml);

  // One write at a time for a boost.
  change = Change(w, "hand.example", "p#one");
  const ZapAnswer first = AskZap(&service, change);
  const ZapAnswer second = AskZap(&service, change);
  Check(ZapAnswered(second).write.message == "That SuperBoost is still being written", "the second is refused while the first is under way");
  Check(ZapAnswered(first).write.ok(), "and the first writes");

  // A bad selector, a broken file, a link.
  change = Change(w, "bad.example", "a{}");
  change.create = true;
  Check(!ZapAnswered(AskZap(&service, change)).write.ok() && !base::PathExists(w.Boost("bad.example")), "a selector outside the grammar makes nothing");
  w.Put("open.example", "zap.css", "/* open");
  Check(!ZapAnswered(AskZap(&service, Change(w, "open.example", "div#ad"))).write.ok() && Read(w.Boost("open.example").AppendASCII("zap.css")) == "/* open",
        "nothing is added after an open comment");
  const base::FilePath elsewhere = w.dir.GetPath().AppendASCII("dotfiles-zap.css");
  Check(Write(elsewhere, hand), "a dotfile");
  w.Put("link.example", "style.css", "a { b: c }");
  Check(base::CreateSymbolicLink(elsewhere, w.Boost("link.example").AppendASCII("zap.css")), "zap.css is a link");
  change = Change(w, "link.example", "div#ad");
  Check(!ZapAnswered(AskZap(&service, change)).write.ok() && Read(elsewhere) == hand, "a linked zap.css is refused");

  // A run that may not change the person's files.
  World other;
  crescent::ConfigServiceOptions no_writes = Options(other);
  no_writes.may_save_themes = false;
  crescent::ConfigService locked(std::move(no_writes));
  locked.Start();
  Check(WaitUntil([&] { return locked.loaded(); }), "a second service loads");
  change = Change(other, "new.example", "div#ad");
  change.create = true;
  Check(!ZapAnswered(AskZap(&locked, change)).write.ok() && !base::PathExists(other.Boost("new.example")), "nothing is made by a run with its own data folder");
#endif
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  // Never the person's own Omarchy folder (config_service.h).
  base::CommandLine::ForCurrentProcess()->AppendSwitchASCII(crescent::kOmarchyStateDirSwitch, "/nonexistent/omarchy");
  TestTimeouts::Initialize();
  base::test::TaskEnvironment task_environment;
  Reading();
  Scripts();
  ScriptSwitch();
  Registration();
  LoaderComes();
  Answers();
  Reconciling();
  ThroughStartup();
  Policy();
  Writes();
  ZapWrites();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
