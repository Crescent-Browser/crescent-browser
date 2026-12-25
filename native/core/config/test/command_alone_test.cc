// Copyright 2026 Crescent Authors. MIT License.
// Tests for command_alone.h: what one command of commands.jsonc is by itself, the home folder in a text, which of its words are taken here, and what a person reads of it.
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/command_alone.h"
#include "native/core/config/commands_map.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/links_map.h"
#include "native/core/config/toml.h"

using namespace crescent::config;

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  std::cerr << "FAIL " << what << "\n";
}
using Strings = std::vector<std::string>;
using Verdict = CommandVerdict;
using Taken = CommandWord::Taken;

CommandAlone Judged(const std::string& fields, const std::string& id = "user.x") { return JudgeCommandAlone(id, ParseJsonc(fields).value, SiteNormalizer()); }
void Is(Verdict verdict, const std::string& fields, const std::string& what) { Check(Judged(fields).verdict == verdict, what + ": " + fields + " is " + std::to_string(static_cast<int>(Judged(fields).verdict))); }

void TestVerdicts() {
  Is(Verdict::kOk, R"({"title": "T", "url": "https://a.example/?q={query}", "aliases": ["w"], "sites": ["a.example"]})", "a page");
  Is(Verdict::kOk, R"({"title": "T", "open": {"url": "https://a.example/", "in": "split"}})", "a page in a split");
  Is(Verdict::kOk, R"({"title": "T", "steps": ["tab.archive", {"wait_ms": 50}, {"open": {"url": "https://a.example/"}}]})", "steps");
  Is(Verdict::kProgram, R"({"title": "T", "run": ["/usr/bin/true"]})", "a program");
  Is(Verdict::kProgram, R"({"title": 4, "run": "x"})", "also when the reader refuses the rest");
  Is(Verdict::kProgram, R"({"title": 4, "steps": [{"open": {"path": "/x"}}]})", "and for a file in a step");
  Is(Verdict::kProgram, R"({"title": "T", "provider": {"run": ["/usr/bin/true", "{query}"]}})", "a provider");
  Is(Verdict::kProgram, R"({"title": "T", "open": {"path": "/x"}})", "a file");
  Is(Verdict::kProgram, R"({"title": "T", "steps": ["tab.archive", {"open": {"path": "/x"}}]})", "a file in a step");
  Is(Verdict::kProgram, R"({"title": "T", "steps": [{"run": ["/usr/bin/true"]}, "user.a"]})", "a program is said before the rest");
  Is(Verdict::kProgram, R"({"title": "T", "url": "https://a.example/", "timeout": 5})", "a field that only a program has");
  Is(Verdict::kOwnCommand, R"({"title": "T", "steps": ["user.a"]})", "a command of the person's");
  Is(Verdict::kOwnCommand, R"({"title": "T", "steps": [{"command": "crescent.a"}]})", "one that Crescent ships");
  Is(Verdict::kStays, R"({"title": "T", "steps": [{"mode": "focus"}]})", "a mode");
  Is(Verdict::kUnknownCommand, R"({"title": "T", "steps": ["mods.panel.me.notes"]})", "a mod's panel, in which a program can run, is not one that a step can name");
  Is(Verdict::kUnknownCommand, R"({"title": "T", "steps": ["mods.page.me.notes"]})", "nor is a mod's page");
  Is(Verdict::kUnknownCommand, R"({"title": "T", "steps": ["no.such"]})", "no command");
  Is(Verdict::kHost, "{\"title\": \"T\", \"url\": \"https://b\u00e4nk.example/\"}", "a site in other letters");
  Is(Verdict::kWord, R"({"title": "T", "url": "https://a.example/", "aliases": ["a.example"]})", "a word that can pass for an address");
  for (const char* bad : {"{}", "5", "[]", R"({"title": "T"})", R"({"title": "T", "url": "ftp://a.example/"})", R"({"title": "T", "url": "https://a.example/", "later": 1})", R"({"title": "T", "url": "https://a.example/", "steps": ["tab.archive"]})"}) Is(Verdict::kMistake, bad, "a mistake");
  Check(Judged(R"({"title": "T", "url": "https://a.example/"})").entry && !Judged("{}").entry, "the entry, when it can be read");
}

void TestHome() {
  const Strings homes = {"/Users/me", ""};
  Check(NamesHomeFolder("x /Users/me/y", homes) && NamesHomeFolder("%2FUsers%2Fme", homes) && NamesHomeFolder(R"(\/Users\/me)", homes), "in the ways it is written");
  Check(!NamesHomeFolder("/Users/meadow", homes) && !NamesHomeFolder("/Users", homes) && !NamesHomeFolder("/Users/me", {}) && !NamesHomeFolder("anything", {""}), "and nothing else");
}

void TestTaken() {
  const CommandEntry entry = *Judged(R"({"title": "T", "url": "https://a.example/", "aliases": ["free", "w"]})").entry;
  const auto here = [](const std::string& text) { return ResolveCommands(ParseJsonc("{\"commands\": [" + text + "]}").value).entries; };
  const std::optional<Strings> none = Strings();
  Check(TakenWord(entry, none, {}, {}, FoldName) == CommandWord(), "both are free");
  Check(TakenWord(entry, Strings{"g", "W"}, {}, {}, FoldName) == CommandWord{Taken::kSearch, "w"}, "a search engine, whatever the case of its word");
  Check(TakenWord(entry, std::nullopt, {}, {}, FoldName) == CommandWord{Taken::kNotKnown, "free"}, "not known is not free");
  Check(TakenWord(entry, none, here(R"({"id": "user.y", "title": "Y", "url": "https://y.example/", "aliases": ["w"]})"), {}, FoldName) == CommandWord{Taken::kOther, "w"}, "another command");
  Check(TakenWord(entry, none, {}, {{"w", "tab.archive"}}, FoldName) == CommandWord{Taken::kOther, "w"} && TakenWord(entry, none, {}, {{"w", ""}}, FoldName) == CommandWord{Taken::kOther, "w"}, "a menu entry, or a group");
  Check(TakenWord(entry, none, {}, {{"w", "user.x"}}, FoldName) == CommandWord() && TakenWord(entry, none, {}, {{"W", "user.y"}}, FoldName) == CommandWord{Taken::kOther, "w"}, "a menu entry for this very command takes nothing from it");
  Check(TakenWord(entry, Strings{"w"}, {}, {{"W", "user.x"}}, FoldName) == CommandWord() && TakenWord(entry, none, {}, {{"w", "user.y"}, {"w", "user.x"}}, FoldName) == CommandWord() && TakenWord(entry, std::nullopt, {}, {{"w", "user.x"}, {"free", "user.x"}}, FoldName) == CommandWord(),
        "what menus.toml gave this command here is its own before a search engine is looked at");
  // The bar knows more letters: here one that makes "ẃ" of "Ẃ", which FoldName does not.
  const auto bar = [](std::string_view word) { return word == "\u1e82" ? std::string("\u1e83") : FoldName(word); };
  const CommandEntry letter = *Judged("{\"title\": \"T\", \"url\": \"https://a.example/\", \"aliases\": [\"\u1e82\"]}").entry;
  Check(FoldName("\u1e82") != FoldName("\u1e83"), "a letter that FoldName leaves");
  Check(TakenWord(letter, Strings{"\u1e83"}, {}, {}, bar).taken == Taken::kSearch && TakenWord(letter, none, {}, {{"\u1e83", ""}}, bar).taken == Taken::kOther, "words are one as the command bar has it");
  Check(TakenWord(letter, none, here("{\"id\": \"user.y\", \"title\": \"Y\", \"url\": \"https://y.example/\", \"aliases\": [\"\u1e83\"]}"), {}, bar).taken == Taken::kOther, "also those of a command");
  const std::vector<CommandEntry> mine = here(R"({"id": "user.x", "title": "X", "url": "https://y.example/", "aliases": ["w", "free"]})");
  Check(TakenWord(entry, none, mine, {}, FoldName) == CommandWord() && TakenWord(entry, std::nullopt, mine, {}, FoldName) == CommandWord() && TakenWord(entry, Strings{"w"}, mine, {}, FoldName) == CommandWord(), "what the command here has already is its own");
  const CommandEntry row = *Judged(R"({"title": "T", "url": "https://a.example/", "aliases": ["preferences"]})").entry;
  Check(TakenWord(row, none, {}, {}, FoldName) == CommandWord{Taken::kOther, "preferences"}, "a word of Crescent's own");
  const CommandEntry silent = *Judged(R"({"title": "T", "url": "https://a.example/"})").entry;
  Check(TakenWord(silent, std::nullopt, {}, {}, FoldName) == CommandWord(), "one without words asks nothing");
}

void TestKeys() {
  const Value keys = Parse("[all]\n\"Mod+K\" = \"user.a\"\n\"Mod+user.c\" = \"tab.archive\"\n[macos]\n\"Mod+J\" = { command = \"user.b\", priority = \"browser\" }\n").value;
  Check(NamesCommand(keys, "user.a") && NamesCommand(keys, "user.b"), "a key, in either of the ways to write one");
  Check(!NamesCommand(keys, "user.c") && !NamesCommand(keys, "user") && !NamesCommand(Value::MakeTable(), "user.a"), "and no other");

  const Value file = ParseJsonc(R"({"commands": [null, 3, {"title": "no id"}, {"id": 4}, {"id": "user.a"}, {"id": "user.b", "title": "B", "url": "https://b.example/"}]})").value;
  const std::vector<CommandEntry> local_ones = [&file] {
    std::vector<CommandEntry> read = ResolveCommands(file).entries;
    for (CommandEntry& entry : read) entry.local = true;
    return read;
  }();
  Check(local_ones.size() == 1 && LocalCommandHere(&file, local_ones, "user.b") == LocalCommand::kUsed, "the entry of local/commands.jsonc that is in use");
  Check(LocalCommandHere(&file, local_ones, "user.a") == LocalCommand::kNotUsed, "one with a mistake is not, and is there");
  std::vector<CommandEntry> shared_ones = local_ones;
  for (CommandEntry& entry : shared_ones) entry.local = false;
  Check(LocalCommandHere(&file, shared_ones, "user.b") == LocalCommand::kNone && LocalCommandHere(nullptr, shared_ones, "user.b") == LocalCommand::kNone, "one of commands.jsonc is what is in use");
  const auto none = [&local_ones](const Value& local, std::string_view id) { return LocalCommandHere(&local, local_ones, id) == LocalCommand::kNone; };
  Check(none(file, "user.c") && none(file, "") && none(Value(), "user.a") && none(ParseJsonc(R"({"commands": {"id": "user.a"}})").value, "user.a") && LocalCommandHere(nullptr, {}, "user.a") == LocalCommand::kNone, "and nothing else does");
}

void TestLines() {
  const auto whole = [](const std::string& fields) {
    const CommandAlone alone = Judged(fields);
    return alone.entry ? CommandLines(*alone.entry) : Strings{"refused"};
  };
  const auto lines = [&whole](const std::string& fields) {
    Strings all = whole(fields);
    Check(all.front() == "Called T", "its title first: " + all.front());
    all.erase(all.begin());
    return all;
  };
  Check(lines(R"({"title": "T", "open": "https://a.example/?q={query}&at={url}&t={title}", "aliases": ["a", "b"], "sites": ["c.example"]})") ==
            Strings{"Opens https://a.example/?q={query}&at={url}&t={title} where a typed page opens", "What you type goes where {query} is", "The address of the page you are on goes where {url} or {host} is",
                    "The title of the page you are on goes where {title} is", "Answers to a, b", "Only offered on c.example"},
        "a page, whole");
  Check(lines(R"({"title": "T", "steps": ["tab.archive", {"command": "tab.duplicate", "optional": true}, {"wait_ms": 50}, {"open": {"url": "https://a.example/", "in": "background", "space": "Work"}}], "notify": "always"})") ==
            Strings{"Step 1 runs tab.archive", "Step 2 runs tab.duplicate (goes on when it cannot)", "Step 3 waits 50 milliseconds", "Step 4 opens https://a.example/ in a tab in the background, in the Space Work", "Always says when it is done"},
        "every step");
  Check(lines(R"({"title": "T", "open": {"url": "https://a.example/", "in": "window"}})") == Strings{"Opens https://a.example/ in a new window"}, "and where");
  Check(lines(R"({"title": "T", "steps": ["tab.archive"], "notify": "never"})") == Strings{"Step 1 runs tab.archive", "Does not say when it fails"}, "and what it keeps to itself");
}

// Every field that is there. One that is new stops this from compiling: then TestEveryField needs it too, and so does the card.
void Fields(const CommandEntry& entry) {
  [[maybe_unused]] const auto& [number, shipped, local, id, title, url, aliases, sites, uses_query, uses_page, kind, open, steps, argv, provider, timeout_s, notify, uses_title, local_only, inert, inert_code, status, secrets] = entry;
  [[maybe_unused]] const auto& [open_url, path, in, in_set, space, open_query, open_page, open_title, open_local, open_inert, open_code, open_status] = open;
  for (const CommandStep& step : steps) {
    [[maybe_unused]] const auto& [step_kind, optional, command, step_open, step_argv, wait, wait_ms, mode, step_local, step_inert, step_code, step_status] = step;
  }
}

// Two versions that differ in one field alone read otherwise. (Programs, modes, secrets and timeouts never travel, and the rest of a CommandEntry follows from these.)
void TestEveryField() {
  const SiteNormalizer normalizer = [](std::string_view text) -> std::optional<std::string> {  // as the browser's: the address or "www." of a site is the site
    std::string site(text);
    if (site.starts_with("https://")) site = site.substr(8, site.find('/', 8) - 8);
    return site.starts_with("www.") ? site.substr(4) : site;
  };
  const auto lines = [&normalizer](const std::string& fields) {
    const CommandAlone alone = JudgeCommandAlone("user.x", ParseJsonc(fields).value, normalizer);
    Check(alone.verdict == Verdict::kOk && alone.entry, "it can travel: " + fields);
    if (alone.entry) Fields(*alone.entry);
    return alone.entry ? CommandLines(*alone.entry) : Strings();
  };
  const std::string page = R"("title": "T", "url": "https://a.example/")", steps = R"("title": "T", "steps": )";
  std::vector<Strings> groups = {
      {page, R"("title": "U", "url": "https://a.example/")", R"("title": "T", "url": "https://b.example/")", page + R"(, "aliases": ["a"])", page + R"(, "aliases": ["b"])", page + R"(, "aliases": ["a", "b"])",
       page + R"(, "sites": ["a.example"])", page + R"(, "sites": ["b.example"])", page + R"(, "sites": ["a.example", "b.example"])"},
      {R"("title": "T", "open": {"url": "https://a.example/"})", R"("title": "T", "open": {"url": "https://b.example/"})", R"("title": "T", "open": {"url": "https://a.example/", "in": "tab"})",
       R"("title": "T", "open": {"url": "https://a.example/", "in": "background"})", R"("title": "T", "open": {"url": "https://a.example/", "in": "split"})", R"("title": "T", "open": {"url": "https://a.example/", "in": "window"})",
       R"("title": "T", "open": {"url": "https://a.example/", "space": "Work"})", R"("title": "T", "open": {"url": "https://a.example/", "space": "Home"})"},
      {steps + R"(["tab.archive"])", steps + R"(["tab.archive"], "notify": "always")", steps + R"(["tab.archive"], "notify": "never")", steps + R"(["tab.duplicate"])", steps + R"(["tab.archive", "tab.duplicate"])", steps + R"(["tab.duplicate", "tab.archive"])", steps + R"([{"command": "tab.archive", "optional": true}])",
       steps + R"([{"wait_ms": 50}])", steps + R"([{"wait_ms": 51}])", steps + R"([{"wait_ms": 50, "optional": true}])", steps + R"([{"open": {"url": "https://a.example/"}}])", steps + R"([{"open": {"url": "https://b.example/"}}])",
       steps + R"([{"open": {"url": "https://a.example/"}, "optional": true}])", steps + R"([{"open": {"url": "https://a.example/", "in": "tab"}}])", steps + R"([{"open": {"url": "https://a.example/", "in": "split"}}])",
       steps + R"([{"open": {"url": "https://a.example/", "space": "Work"}}])"},
  };
  // Another kind reads otherwise, but for `url` and `open` without a place, which the browser runs in the same way (PlanCommandEntryRun).
  const std::string typed = R"("title": "T", "open": "https://a.example/")";
  Check(lines("{" + typed + "}") == lines("{" + page + "}") && lines("{" + groups[1].front() + "}") == lines("{" + page + "}") && lines("{" + page + "}").back() == "Opens https://a.example/ where a typed page opens", "a page without a place");
  groups.push_back({page, groups[1][2], groups[1][3], groups[1][6], steps + R"([{"open": "https://a.example/"}])", steps + R"(["tab.archive"])"});
  for (const Strings& group : groups) {
    std::map<Strings, std::string> read;
    for (const std::string& fields : group) {
      const auto [other, is_new] = read.emplace(lines("{" + fields + "}"), fields);
      Check(is_new, "these two read the same: " + fields + " and " + other->second);
    }
  }
  Check(lines("{" + page + R"(, "sites": ["https://www.example.com/docs"]})").back() == "Only offered on example.com", "a site is said as it is used: " + lines("{" + page + R"(, "sites": ["https://www.example.com/docs"]})").back());
}

}  // namespace

int main() {
  TestVerdicts();
  TestHome();
  TestTaken();
  TestKeys();
  TestLines();
  TestEveryField();
  std::cout << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
