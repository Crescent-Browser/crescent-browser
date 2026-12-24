// Copyright 2026 Crescent Authors. MIT License.
// What becomes of each item of a `.crescent-bundle` file on this computer, and what is written for those a person ticked (bundle.h).
#include <algorithm>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "native/core/config/boost_files.h"
#include "native/core/config/bundle.h"
#include "native/core/config/bundle_internal.h"
#include "native/core/config/command_bar_words.h"
#include "native/core/config/command_registry.h"
#include "native/core/config/commands_edit.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/keybindings_edit.h"
#include "native/core/config/layout_map.h"
#include "native/core/config/links_map.h"
#include "native/core/config/loader.h"
#include "native/core/config/menus_map.h"
#include "native/core/config/migrations.h"
#include "native/core/config/mod_manifest.h"
#include "native/core/config/program_check.h"
#include "native/core/config/unicode_normalize.h"

namespace crescent::config {

namespace {

using namespace bundle_internal;

// ---- What a verdict rests on ----

BundleRestsOn FileRest(std::string path, const BundleHereText& file) {
  BundleRestsOn rests;
  rests.path = std::move(path);
  if (file.state == BundleHereText::State::kRead) {
    rests.state = BundleRestsOn::State::kText;
    rests.hash = Sha256Hex(file.text);
  }
  return rests;
}
BundleRestsOn FolderRest(const std::string& theme, const std::vector<BundleFile>& files) {
  BundleRestsOn rests;
  rests.state = BundleRestsOn::State::kFolder;
  rests.path = std::string(FolderOf(BundleKind::kTheme)) + "/" + theme;
  std::string all;
  for (const BundleFile& file : files) all += file.path + "\n" + Sha256Hex(file.bytes) + "\n";
  rests.hash = Sha256Hex(all);
  return rests;
}
// Something that is in no file. `what` is how a sentence calls it, and `parts` all that it is; none: not known.
BundleRestsOn FactRest(std::string what, const std::optional<std::vector<std::string>>& parts) {
  BundleRestsOn rests;
  rests.state = BundleRestsOn::State::kFact;
  rests.path = std::move(what);
  if (!parts) return rests;
  std::string all;
  for (const std::string& part : *parts) all += Sha256Hex(part);
  rests.hash = Sha256Hex(all);
  return rests;
}
BundleRestsOn CommandContextRest(const BundleHere& here) {
  std::optional<std::vector<std::string>> parts;
  if (here.command_context) {
    const CommandContext& context = *here.command_context;
    parts = {context.windows ? "windows" : "", context.check_places ? "places" : "", context.home, context.downloads, context.documents, context.desktop, context.config_folder};
    for (const auto& [name, path] : context.paths) {
      parts->push_back(name);
      parts->push_back(path);
    }
  }
  return FactRest("the places that commands can name", parts);
}
BundleRestsOn SavedKeysRest(const BundleHere& here) {
  std::optional<std::vector<std::string>> parts;
  if (here.saved_keys) {
    parts.emplace();
    for (const SettingsKey& choice : *here.saved_keys) parts->push_back(choice.id + "\n" + (choice.chord ? KeyChordText(*choice.chord, here.os) : std::string()));
    std::sort(parts->begin(), parts->end());
  }
  return FactRest("the shortcuts saved in Settings", parts);
}

// The lists of BundleHere in which an item must not be.
constexpr char kThemesInUse[] = "the themes in use";
constexpr char kWordsInUse[] = "the words of the search engines";
constexpr char kKeysInUse[] = "the keys in use";
constexpr char kSitesInUse[] = "the sites of the SuperBoosts";
// Only the names a write brings: what a write before it adds to the list is no reason to stop. A theme that is written puts its base in use.
BundleRestsOn NotInUse(std::string list, std::vector<std::string> names) {
  BundleRestsOn rests;
  rests.state = BundleRestsOn::State::kNotInUse;
  rests.path = std::move(list);
  rests.names = std::move(names);
  return rests;
}
// As bundle_rules.cc writes a site: "*.example.com" is with its subdomains.
std::vector<BoostSite> SitesOf(const std::vector<std::string>& texts) {
  std::vector<BoostSite> sites;
  for (const std::string& text : texts) sites.push_back(text.starts_with("*.") ? BoostSite{text.substr(2), true} : BoostSite{text, false});
  return sites;
}
bool SameName(const std::string& a, const std::string& b) {
  if (a == b) return true;
  const std::optional<std::string> key = CaselessKey(a);
  return key && CaselessKey(b) == key;
}
// Whether the list is known and has none of the names.
bool IsNotInUse(const BundleHere& here, const BundleRestsOn& rests) {
  const auto none = [&](const auto& list, const auto& is) {
    return list && std::none_of(list->begin(), list->end(), [&](const auto& one) {
      return std::any_of(rests.names.begin(), rests.names.end(), [&](const std::string& name) { return is(one, name); });
    });
  };
  if (rests.path == kThemesInUse) return none(here.themes_in_use, SameName);
  if (rests.path == kWordsInUse) return none(here.search_keywords, [](const std::string& word, const std::string& name) { return FoldName(word) == name; });
  if (rests.path == kKeysInUse) return none(here.keys_in_use, [&](const KeyChord& chord, const std::string& name) { return KeyChordText(chord, here.os) == name; });
  if (rests.path == kSitesInUse) return here.boost_sites && SitesInBoth(SitesOf(rests.names), *here.boost_sites).empty();
  return false;
}
// Whether the list is known and has every one of the names. Only the sites are asked for in this way: that a SuperBoost is there already is said beside the item.
bool IsInUse(const BundleHere& here, const BundleRestsOn& rests) {
  return rests.path == kSitesInUse && here.boost_sites && SitesInBoth(SitesOf(rests.names), *here.boost_sites).size() == rests.names.size();
}

struct NamedText {
  std::string path;
  const BundleHereText* file;
};
// Every file that says what a command is, or names one.
std::vector<NamedText> TextsOf(const BundleHere& here) {
  return {{kCommandsFileName, &here.commands},
          {LocalFileName(kCommandsFileName), &here.local_commands},
          {kKeybindingsFileName, &here.keybindings},
          {kMenusFileName, &here.menus},
          {LocalFileName(kMenusFileName), &here.local_menus},
          {kLayoutFileName, &here.layout},
          {LocalFileName(kLayoutFileName), &here.local_layout}};
}

// One judgement of a whole file. `ticked` null: as if everything was.
class Judge {
 public:
  Judge(const std::vector<Item>& items, const BundleHere& here, const std::set<size_t>* ticked) : items_(items), here_(here), ticked_(ticked), plan_(items.size()) {}

  void Run() {
    for (size_t i = 0; i < items_.size(); ++i) {
      plan_[i].place = i;
      plan_[i].kind = Safe(items_[i].kind_word);
      plan_[i].id = Exact(items_[i].id);
      if (items_[i].kind) plan_[i].view.kind = KindText(*items_[i].kind);
      if (!items_[i].kind) plan_[i].reason = "needs a newer Crescent";
    }
    Themes();
    Boosts();
    Mods();
    Commands();
    Keys();
  }

  std::vector<BundlePlanItem> TakePlan() { return std::move(plan_); }
  BundleWrites TakeWrites() { return std::move(writes_); }

 private:
  // ---- how an item ends ----

  bool Ticked(size_t i) const { return !ticked_ || ticked_->contains(i); }
  void No(size_t i, std::string reason) { plan_[i].reason = std::move(reason); }
  void Here(size_t i) { plan_[i].verdict = BundleVerdict::kAlreadyHere; }
  bool Counts(size_t i) const { return plan_[i].verdict == BundleVerdict::kWillBeAdded || plan_[i].verdict == BundleVerdict::kAlreadyHere; }

  const CommandContext* Context() const { return here_.command_context ? &*here_.command_context : nullptr; }

  std::vector<size_t> Of(BundleKind kind) const {
    std::vector<size_t> places;
    for (size_t i = 0; i < items_.size(); ++i) {
      if (items_[i].kind == kind) places.push_back(i);
    }
    return places;
  }
  std::optional<size_t> Place(BundleKind kind, std::string_view id) const {
    for (size_t i = 0; i < items_.size(); ++i) {
      if (items_[i].kind == kind && items_[i].id == id) return i;
    }
    return std::nullopt;
  }

  // Why an item cannot stand on others of the file, or empty.
  std::string Missing(BundleKind kind, const std::vector<std::string>& names, std::string_view verb) const {
    for (const std::string& name : names) {
      const std::optional<size_t> place = Place(kind, name);
      if (!place || !Counts(*place)) return std::string(verb) + " " + PrintableCodeText(name) + ", which is not added";
    }
    return std::string();
  }

  // ---- folders ----

  const BundleHereFolder* FolderHere(BundleKind kind, std::string_view id) const {
    for (const BundleHereFolder& folder : here_.folders) {
      if (folder.kind == kind && folder.id == id) return &folder;
    }
    return nullptr;
  }

  // Whether nothing has the name: not in the same letters, and not as a file system that ignores case sees it. Else the reason.
  std::string NameProblem(BundleKind kind, const BundleHereNames& names, const std::string& id) const {
    if (!names.whole) return "cannot be added: the folder " + std::string(FolderOf(kind)) + " could not be read";
    const std::optional<std::string> key = CaselessKey(id);
    const auto same = [&](const std::string& name) { return name == id || (key && CaselessKey(name) == key); };
    if (FolderHere(kind, id) || std::any_of(names.names.begin(), names.names.end(), same)) return "is the name of something else here";
    return std::string();
  }

  // `names` are the names that are there, and those that the writes before this one add.
  static BundleRestsOn NoOther(BundleKind kind, const std::vector<std::string>& names) {
    BundleRestsOn rests;
    rests.state = BundleRestsOn::State::kNoOther;
    rests.path = std::string(FolderOf(kind));
    std::copy_if(names.begin(), names.end(), std::back_inserter(rests.names), [](const std::string& name) { return !name.starts_with('.'); });
    return rests;
  }

  void AddFolder(size_t i, std::vector<BundleFile> files, std::vector<BundleRestsOn> rests_on) {
    plan_[i].verdict = BundleVerdict::kWillBeAdded;
    BundleFolderWrite write;
    write.item = i;
    write.folder = std::string(FolderOf(*items_[i].kind)) + "/" + items_[i].id;
    write.files = std::move(files);
    write.rests_on = std::move(rests_on);
    writes_.folders.push_back(std::move(write));
  }

  void ReviewFolder(size_t i, CodeKind kind, std::vector<BundleFile> files, std::string hash, std::vector<BundleRestsOn> rests_on) {
    plan_[i].verdict = BundleVerdict::kGoesToReview;
    BundleReview review;
    review.item = i;
    review.kind = kind;
    review.id = items_[i].id;
    review.files = std::move(files);
    review.hash = std::move(hash);
    review.rests_on = std::move(rests_on);
    writes_.review.push_back(std::move(review));
  }

  // Whether the readers of the folder still read everything they read now, and the new one too: they take the first so many by name.
  template <typename Select>
  static bool HasRoom(const std::vector<std::string>& names, const std::string& id, const Select& select) {
    std::vector<std::string> more = names;
    more.push_back(id);
    const std::vector<std::string> before = select(names), after = select(std::move(more));
    return std::find(after.begin(), after.end(), id) != after.end() &&
           std::all_of(before.begin(), before.end(), [&](const std::string& name) { return std::find(after.begin(), after.end(), name) != after.end(); });
  }

  // A Profile, a Space or a file can ask for a theme whose folder is gone. It would be drawn the moment the folder is there.
  std::string ThemeInUse(const std::string& id) const {
    if (!here_.themes_in_use) return "cannot be added: it is not known which themes are in use";
    return IsNotInUse(here_, NotInUse(kThemesInUse, {id})) ? std::string() : "is a theme that something here asks for already, so Crescent would look different at once";
  }

  void Themes() {
    const std::vector<size_t> places = Of(BundleKind::kTheme);
    std::vector<ThemeItem> themes;
    themes.reserve(places.size());
    for (const size_t i : places) themes.push_back({items_[i].id, items_[i].files});
    const std::vector<ThemeJudged> judged = JudgeThemes(themes, here_.shipped_themes);
    std::vector<std::string> names = here_.theme_names.names;
    // A base comes before what is built on it. A circle has no place in the end: the loader refused it.
    std::vector<size_t> order(places.size());
    for (size_t k = 0; k < order.size(); ++k) order[k] = k;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return judged[a].bases.size() < judged[b].bases.size(); });
    for (const size_t k : order) {
      const size_t i = places[k];
      if (!judged[k].problem.empty()) {
        No(i, judged[k].problem);
        continue;
      }
      if (const BundleHereFolder* here = FolderHere(BundleKind::kTheme, items_[i].id); here && here->problem.empty() && WithEmptyMark(ThemeFilesOf(here->files)) == judged[k].files) {
        Here(i);
        continue;
      }
      std::string problem = NameProblem(BundleKind::kTheme, here_.theme_names, items_[i].id);
      if (problem.empty() && !Ticked(i)) problem = "was not chosen";
      if (problem.empty()) problem = Missing(BundleKind::kTheme, judged[k].bases, "is built on the theme");
      if (problem.empty()) problem = ThemeInUse(items_[i].id);
      if (problem.empty() && !HasRoom(names, items_[i].id, [](std::vector<std::string> all) { return SelectThemeFolders(std::move(all)).read; })) {
        problem = "is one theme too many: Crescent reads " + std::to_string(kMaxUserThemes);
      }
      if (!problem.empty()) {
        No(i, std::move(problem));
        continue;
      }
      std::vector<BundleRestsOn> rests_on = {NoOther(BundleKind::kTheme, names), NotInUse(kThemesInUse, {items_[i].id})};
      for (const std::string& base : judged[k].bases) {
        // As it is here, or as it is written before this one.
        const auto at = std::find_if(places.begin(), places.end(), [&](size_t place) { return items_[place].id == base; });
        if (at != places.end()) rests_on.push_back(FolderRest(base, judged[static_cast<size_t>(at - places.begin())].files));
      }
      names.push_back(items_[i].id);
      plan_[i].view = ViewOfTheme(items_[i].id, judged[k]);
      AddFolder(i, judged[k].files, std::move(rests_on));
    }
  }

  // What was said of the sites of a SuperBoost: which of them one here is for already, and that no other is. A site that only a SuperBoost of this file is for (`added`: those that
  // are written before) is in neither list, as that one may not have been written.
  std::vector<BundleRestsOn> SitesRest(const std::vector<BoostSite>& sites, const std::vector<BoostSite>& added) const {
    std::vector<std::string> taken, free;
    for (const BoostSite& site : sites) {
      const std::string text = (site.subdomains ? "*." : "") + site.host;
      if (!SitesInBoth({site}, *here_.boost_sites).empty()) taken.push_back(text);
      else if (SitesInBoth({site}, added).empty()) free.push_back(text);
    }
    std::vector<BundleRestsOn> rests = {NotInUse(kSitesInUse, std::move(free))};  // also with no name in it: the sites here still have to be known
    if (!taken.empty()) {
      rests.push_back(NotInUse(kSitesInUse, std::move(taken)));
      rests.back().state = BundleRestsOn::State::kInUse;
    }
    return rests;
  }

  void Boosts() {
    std::vector<std::string> names = here_.boost_names.names, written = names;  // `written`: without those that go to quarantine
    std::vector<BoostSite> added;                                               // the sites of those that are written
    std::vector<std::vector<BoostSite>> review_sites;                           // of each review
    for (const size_t i : Of(BundleKind::kBoost)) {
      const std::string& id = items_[i].id;
      BoostJudged judged = JudgeBoost(id, items_[i].files, here_.os);
      if (!judged.problem.empty()) {
        No(i, std::move(judged.problem));
        continue;
      }
      if (const BundleHereFolder* here = FolderHere(BundleKind::kBoost, id); here && here->problem.empty()) {
        // As it would leave here: whether it is on or off makes no other SuperBoost of it.
        const BoostJudged mine = JudgeBoost(id, WithoutHidden(here->files), here_.os);
        if (mine.problem.empty() && mine.files == judged.files) {
          Here(i);
          continue;
        }
      }
      std::string problem = NameProblem(BundleKind::kBoost, here_.boost_names, id);
      if (problem.empty() && !Ticked(i)) problem = "was not chosen";
      if (problem.empty() && !HasRoom(names, id, [](std::vector<std::string> all) { return SelectBoostFolders(std::move(all)).read; })) {
        problem = "is one SuperBoost too many: Crescent reads " + std::to_string(kMaxSuperBoosts);
      }
      if (problem.empty() && !here_.boost_sites) problem = "cannot be added: it is not known which sites the SuperBoosts here are for";
      if (!problem.empty()) {
        No(i, std::move(problem));
        continue;
      }
      plan_[i].view = ViewOfBoost(id, judged);
      for (const std::string& site : judged.boost ? SitesInBoth(judged.boost->sites, *here_.boost_sites) : std::vector<std::string>()) {
        plan_[i].view.facts.push_back("A SuperBoost here is for " + Exact(site) + " already. The command \"SuperBoost on This Site\" can ask which one you mean from then on");
      }
      std::vector<BoostSite> sites = judged.boost ? judged.boost->sites : std::vector<BoostSite>();
      if (judged.code) {
        review_sites.push_back(std::move(sites));
        ReviewFolder(i, CodeKind::kBoost, std::move(judged.files), std::move(judged.trust.hash), {});
      } else {
        std::vector<BundleRestsOn> rests_on = SitesRest(sites, added);
        rests_on.insert(rests_on.begin(), NoOther(BundleKind::kBoost, written));
        AddFolder(i, std::move(judged.files), std::move(rests_on));
        written.push_back(id);
        added.insert(added.end(), sites.begin(), sites.end());
      }
      names.push_back(id);
    }
    for (size_t i = 0; i < writes_.review.size(); ++i) {  // reviews come after every folder
      std::vector<BundleRestsOn>& rests_on = writes_.review[i].rests_on;
      rests_on = SitesRest(review_sites[i], added);
      rests_on.insert(rests_on.begin(), NoOther(BundleKind::kBoost, written));
    }
  }

  void Mods() {
    for (const size_t i : Of(BundleKind::kMod)) {
      const std::string& id = items_[i].id;
      std::string problem = CheckId(BundleKind::kMod, id);
      TrustBuild trust;
      if (problem.empty()) {
        trust = BuildItem(CodeKind::kMod, id, items_[i].files);
        if (!trust.Ok()) problem = "is not a mod that Crescent takes: " + (trust.problems.empty() ? std::string("nobody can say why") : Safe(trust.problems.front()));
      }
      if (!problem.empty()) {
        No(i, std::move(problem));
        continue;
      }
      if (const BundleHereFolder* here = FolderHere(BundleKind::kMod, id); here && here->problem.empty()) {
        const TrustBuild mine = BuildItem(CodeKind::kMod, id, WithoutHidden(here->files));
        if (mine.Ok() && mine.hash == trust.hash) {
          Here(i);
          continue;
        }
      }
      problem = NameProblem(BundleKind::kMod, here_.mod_names, id);
      if (problem.empty() && !Ticked(i)) problem = "was not chosen";
      if (!problem.empty()) {
        No(i, std::move(problem));
        continue;
      }
      plan_[i].view = ViewOfMod(trust, items_[i].files);
      ReviewFolder(i, CodeKind::kMod, items_[i].files, std::move(trust.hash), {NoOther(BundleKind::kMod, here_.mod_names.names)});
    }
  }

  // ---- several items in one text ----

  // Puts items into a text together: `try_them` gives an empty answer when it did, or why not, and then nothing has changed. When it does not work they are tried in halves, so that
  // only the ones it hangs on are refused, and the first of two that cannot both be there is added. Each try reads whole files, so there are only so many.
  template <typename Try>
  void AddTogether(std::vector<size_t> items, const Try& try_them) {
    if (items.empty()) return;
    if (tries_left_ == 0) {
      for (const size_t i : items) No(i, "was not tried: too many others of the file cannot be added here");
      return;
    }
    --tries_left_;
    std::string problem = try_them(items);
    if (problem.empty()) return;
    if (items.size() == 1) return No(items.front(), std::move(problem));
    const auto middle = items.begin() + static_cast<std::ptrdiff_t>(items.size() / 2);
    AddTogether(std::vector<size_t>(items.begin(), middle), try_them);
    AddTogether(std::vector<size_t>(middle, items.end()), try_them);
  }

  // ---- commands ----

  // commands.jsonc with `text`, as the browser and `crescent config check` read it. `browser` has no local/commands.jsonc in it, `all` is both one after the other: an id that
  // means two things is asked about twice.
  struct Read {
    std::vector<CommandEntry> browser;
    std::vector<CommandEntry> all;
    Value user;
  };
  bool ReadCommands(const std::string& text, Read* read, std::string* problem) const {
    const ParseResult user = ParseJsonc(text);
    if (!user.ok) {
      *problem = "cannot be added: fix line " + std::to_string(user.error.line) + " of " + kCommandsFileName + " first";
      return false;
    }
    const ParseResult local = ParseJsonc(TextOf(here_.local_commands));
    if (!local.ok) {
      *problem = "cannot be added: fix line " + std::to_string(local.error.line) + " of " + LocalFileName(kCommandsFileName) + " first";
      return false;
    }
    if (const Value* list = user.value.Find("commands"); list && !list->IsArray()) {
      *problem = std::string("cannot be added: \"commands\" is not a list in ") + kCommandsFileName;
      return false;
    }
    const CommandsOverlay shared = OverlayCommandsChecked(here_.shipped_commands, user.value);
    const CommandsOverlay own = CheckLocalCommands(local.value, shared.shipped_ids);
    read->browser = ResolveCommands(shared.merged, here_.site_normalizer, &shared.origins, Context()).entries;
    read->all = read->browser;
    if (here_.local_commands.state == BundleHereText::State::kRead) {
      const CombinedCommands both = CombineCommandFiles(shared.merged, shared.origins, own.merged, own.origins, here_.site_normalizer, Context());
      read->all.insert(read->all.end(), both.resolved.entries.begin(), both.resolved.entries.end());
    }
    read->user = user.value;
    return true;
  }

  static const std::string* IdOf(const Value& entry) {
    const Value* id = entry.IsTable() ? entry.Find("id") : nullptr;
    return id && id->IsString() ? &id->string_value() : nullptr;
  }
  // How many entries of a file of commands have the id, whether the reader takes them or not. `first` is one of them.
  static size_t CountId(const Value& file, std::string_view id, const Value** first) {
    const Value* list = file.IsTable() ? file.Find("commands") : nullptr;
    size_t count = 0;
    for (size_t i = 0; list && list->IsArray() && i < list->size(); ++i) {
      const std::string* other = IdOf(list->item(i));
      if (!other || TrimTitleText(*other) != id) continue;
      ++count;
      if (first && !*first) *first = &list->item(i);
    }
    return count;
  }

  // The entries but the ones with `ids`. Where they stand in the file is no part of what they do.
  static std::vector<CommandEntry> Without(std::vector<CommandEntry> entries, const std::set<std::string>& ids) {
    std::erase_if(entries, [&ids](const CommandEntry& entry) { return ids.contains(entry.id); });
    for (CommandEntry& entry : entries) entry.number = 0;
    return entries;
  }

  // What the files that can name a command make of the entries. A command that is added may wake a line that names it: the line is the person's, and what it does was then
  // chosen by somebody else.
  struct Effects {
    KeybindingsResolved keys;
    MenusResolved menus;
    LayoutResolved layout;
  };
  Effects EffectsOf(const std::vector<CommandEntry>& entries) const {
    const CommandKeyIds ids = KeyIdsOf(entries);
    Effects effects;
    effects.keys = ResolveKeybindings(TextOf(here_.keybindings), here_.os, ids.runs, ids.waits);
    effects.menus = CombineMenuFiles(menus_, local_menus_, ids.runs, ids.waits).resolved;
    effects.layout = CombineLayoutFiles(layout_, local_layout_, ids.runs, ids.waits).resolved;
    return effects;
  }
  static std::string Wakes(const Effects& before, const Effects& after) {
    const auto wakes = [](const char* file) { return "would wake up something here: " + std::string(file) + " names it already"; };
    if (!SameButForLines(before.keys, after.keys)) return wakes(kKeybindingsFileName);
    if (before.menus != after.menus) return wakes(kMenusFileName);
    if (before.layout != after.layout) return wakes(kLayoutFileName);
    return std::string();
  }

  // The files that can name a command. Empty, or why it cannot be told what they do now.
  std::string ReadNamingFiles() {
    if (std::string problem = FileProblem(here_.keybindings, kKeybindingsFileName); !problem.empty()) return problem;
    if (const ParseResult file = Parse(TextOf(here_.keybindings)); !file.ok) return FixFirst(file.error.line, kKeybindingsFileName);
    const auto read = [](const BundleHereText& file, const std::string& name, Value* value) {
      if (std::string problem = FileProblem(file, name); !problem.empty()) return problem;
      const ParseResult parsed = Parse(TextOf(file));
      if (!parsed.ok) return FixFirst(parsed.error.line, name);
      *value = parsed.value;
      return std::string();
    };
    Value menus, layout;
    std::string problem = read(here_.menus, kMenusFileName, &menus);
    if (problem.empty()) problem = read(here_.local_menus, LocalFileName(kMenusFileName), &local_menus_);
    if (problem.empty()) problem = read(here_.layout, kLayoutFileName, &layout);
    if (problem.empty()) problem = read(here_.local_layout, LocalFileName(kLayoutFileName), &local_layout_);
    menus_ = MergeFile(kMenusFileName, here_.shipped_menus.IsTable() ? here_.shipped_menus : Value::MakeTable(), menus);
    layout_ = MergeFile(kLayoutFileName, here_.shipped_layout.IsTable() ? here_.shipped_layout : Value::MakeTable(), layout);
    return problem;
  }

  // Every word that does something in the command bar with the commands as they are now, but those of the search engines.
  using Words = std::set<std::string, std::less<>>;
  Words WordsNow() const {
    Words words;
    for (const CommandBarWords& row : kCommandBarWords) {
      for (const std::u16string_view word : row.words) words.insert(std::string(word.begin(), word.end()));
    }
    for (const CommandEntry& other : commands_now_.all) words.insert(other.aliases.begin(), other.aliases.end());
    for (const MenuNode& node : effects_now_.menus.nodes) words.insert(node.aliases.begin(), node.aliases.end());
    return words;
  }
  // Why the command cannot have its aliases, or empty.
  std::string AliasTaken(const std::string& id, const Words& words) const {
    const CommandEntry* entry = FindEntry(of_the_file_, id);
    if (!entry || entry->aliases.empty()) return std::string();
    if (!here_.search_keywords) return "cannot be added: it is not known which words the search engines have";
    for (const std::string& alias : entry->aliases) {
      if (!IsNotInUse(here_, NotInUse(kWordsInUse, {alias}))) return "answers to " + Exact(alias) + ", which is the word of a search engine here";
      if (words.contains(alias)) return "answers to " + Exact(alias) + ", and so does something else here";
    }
    return std::string();
  }

  // Whether `after` is `before` with something put in, and nothing taken out or changed.
  static bool OnlyAdds(std::string_view before, std::string_view after) {
    size_t at = 0;
    for (size_t i = 0; i < after.size() && at < before.size(); ++i) at += after[i] == before[at] ? 1 : 0;
    return at == before.size();
  }

  static std::string FixFirst(size_t line, const std::string& name) { return "cannot be added: fix line " + std::to_string(line) + " of " + name + " first"; }
  static std::string TextOf(const BundleHereText& file) { return file.state == BundleHereText::State::kRead ? file.text : std::string(); }
  static std::string FileProblem(const BundleHereText& file, const std::string& name) {
    if (file.state == BundleHereText::State::kNotLookedAt) return "cannot be added: " + name + " was not looked at";
    if (file.state == BundleHereText::State::kProblem) return "cannot be added: " + name + " " + Safe(file.problem);
    return std::string();
  }

  // The entries here and those of the file at once: what is asked about an id must be a clear no for both of its meanings.
  std::vector<CommandEntry> WithTheFile(std::vector<CommandEntry> entries) const {
    entries.insert(entries.end(), of_the_file_.begin(), of_the_file_.end());
    return entries;
  }

  void Commands() {
    const std::vector<size_t> places = Of(BundleKind::kCommand);
    std::vector<CommandItem> commands;
    commands.reserve(places.size());
    for (const size_t i : places) commands.push_back({items_[i].id, items_[i].value});
    CommandsJudged judged = JudgeCommands(commands, here_.site_normalizer, Context());
    of_the_file_ = std::move(judged.entries);
    commands_problem_ = FileProblem(here_.commands, kCommandsFileName);
    if (commands_problem_.empty()) commands_problem_ = FileProblem(here_.local_commands, LocalFileName(kCommandsFileName));
    if (commands_problem_.empty() && !here_.command_context) commands_problem_ = "cannot be added: it is not known how Crescent reads commands here";
    const std::string naming_problem = ReadNamingFiles();
    commands_text_ = TextOf(here_.commands);
    if (commands_problem_.empty()) ReadCommands(commands_text_, &commands_now_, &commands_problem_);
    if (commands_problem_.empty() && naming_problem.empty()) effects_now_ = EffectsOf(commands_now_.browser);
    const Value local = commands_problem_.empty() ? ParseJsonc(TextOf(here_.local_commands)).value : Value();

    // What a chain runs comes before the chain.
    std::vector<size_t> order(places.size());
    for (size_t k = 0; k < order.size(); ++k) order[k] = k;
    std::stable_partition(order.begin(), order.end(), [&](size_t k) { return judged.names[k].empty(); });
    const std::vector<CommandEntry> both = WithTheFile(commands_now_.all);
    std::vector<size_t> added, together;
    const auto add = [&] {
      AddTogether(std::exchange(together, {}), [&](const std::vector<size_t>& items) {
        std::string problem = TryCommands(items);
        if (problem.empty()) added.insert(added.end(), items.begin(), items.end());
        return problem;
      });
    };
    const Words words_now = WordsNow();
    bool chains = false;
    for (const size_t k : order) {
      const size_t i = places[k];
      if (!chains && !judged.names[k].empty()) {
        chains = true;
        add();
      }
      std::string problem = judged.problems[k];
      if (problem.empty()) problem = commands_problem_;
      if (!problem.empty()) {
        No(i, std::move(problem));
        continue;
      }
      const Value entry = EntryOf(commands[k]);
      const Value* mine = nullptr;
      const size_t count = CountId(commands_now_.user, commands[k].id, &mine);
      if (count == 1 && Equivalent(*mine, entry)) {
        Here(i);
        continue;
      }
      if (count > 0 || CountId(local, commands[k].id, nullptr) > 0 || CountId(here_.shipped_commands, commands[k].id, nullptr) > 0) {
        No(i, "is another command here");
        continue;
      }
      if (!Ticked(i)) {
        No(i, "was not chosen");
        continue;
      }
      // First what it would run, as things are here: that is the reason a person has to hear.
      problem = ProgramReason(CheckCommandId(commands[k].id, both));
      if (problem.empty()) problem = Missing(BundleKind::kCommand, judged.names[k], "runs");
      if (problem.empty()) problem = naming_problem;
      if (problem.empty()) problem = AliasTaken(commands[k].id, words_now);
      if (!problem.empty()) {
        No(i, std::move(problem));
        continue;
      }
      together.push_back(i);
    }
    add();
    for (const size_t i : added) plan_[i].view = ViewOfCommand({items_[i].id, items_[i].value}, of_the_file_);
    if (added.empty()) return;
    BundleTextWrite write;
    write.file = kCommandsFileName;
    if (here_.commands.state == BundleHereText::State::kRead) write.expects = here_.commands.text;
    write.text = commands_text_;
    write.items = std::move(added);
    for (const NamedText& one : TextsOf(here_)) write.rests_on.push_back(FileRest(one.path, *one.file));
    write.rests_on.push_back(CommandContextRest(here_));
    std::vector<std::string> words;
    for (const size_t i : write.items) {
      if (const CommandEntry* entry = FindEntry(of_the_file_, items_[i].id)) words.insert(words.end(), entry->aliases.begin(), entry->aliases.end());
    }
    if (!words.empty()) write.rests_on.push_back(NotInUse(kWordsInUse, std::move(words)));
    writes_.commands = std::move(write);
  }

  // Puts the entries into commands.jsonc and reads it all again.
  std::string TryCommands(const std::vector<size_t>& items) {
    std::set<std::string> ids;
    std::vector<Value> entries;
    Words words = WordsNow();
    for (const size_t i : items) {
      if (std::string taken = AliasTaken(items_[i].id, words); !taken.empty()) return taken;
      if (const CommandEntry* entry = FindEntry(of_the_file_, items_[i].id)) words.insert(entry->aliases.begin(), entry->aliases.end());
      ids.insert(items_[i].id);
      entries.push_back(EntryOf({items_[i].id, items_[i].value}));
    }
    EditResult edit = AddCommandEntries(commands_text_, entries);
    if (edit.status != EditStatus::kOk) return "cannot be added to " + std::string(kCommandsFileName) + ": " + Safe(edit.message);
    Read tried;
    std::string problem;
    if (!ReadCommands(edit.text, &tried, &problem)) return problem;
    const std::vector<CommandEntry> both = WithTheFile(tried.all);
    for (const std::string& id : ids) {
      if (std::string runs = ProgramReason(CheckCommandId(id, both)); !runs.empty()) return runs;
      if (!FindEntry(tried.browser, id)) return "would not be read here";
    }
    // An entry of the person's that waits for one of these ids would start to work, or stop.
    if (Without(tried.all, ids) != Without(commands_now_.all, ids)) return "would change what another command does here";
    // And so may a key, a menu or a widget.
    if (std::string wakes = Wakes(effects_now_, EffectsOf(tried.browser)); !wakes.empty()) return wakes;
    if (!OnlyAdds(commands_text_, edit.text)) return "cannot be added to " + std::string(kCommandsFileName) + " without changing what is written there";
    commands_text_ = std::move(edit.text);
    commands_now_ = std::move(tried);
    for (const size_t i : items) plan_[i].verdict = BundleVerdict::kWillBeAdded;
    return std::string();
  }

  // ---- keys ----

  // Every line of keybindings.toml, also of another system, and one that the reader passes over.
  struct KeyLine {
    std::string_view section;
    Os os = Os::kMac;                // whose key it is; of [all] this one
    std::string written;
    std::optional<KeyChord> chord;  // none: another trigger, or a mistake
    std::string command;            // what it names, or empty
  };
  std::vector<KeyLine> LinesOf(const Value& file) const {
    std::vector<KeyLine> lines;
    for (const auto& [section, os] : {std::pair("all", here_.os), std::pair("macos", Os::kMac), std::pair("linux", Os::kLinux), std::pair("windows", Os::kWindows)}) {
      const Value* table = file.Find(section);
      for (size_t k = 0; table && table->IsTable() && k < table->size(); ++k) {
        const Value* id = table->item(k).IsTable() ? table->item(k).Find("command") : &table->item(k);
        lines.push_back({section, os, table->key(k), ParseKeyChord(table->key(k), os).chord, id && id->IsString() ? std::string(TrimTitleText(id->string_value())) : std::string()});
      }
    }
    return lines;
  }

  // What the person did with the command's keys, in words behind "is for a command whose keys were chosen here: ", or empty. A key more would undo a part of it: a command that was
  // left without a key would have one again, and its fallback key with it.
  std::string KeysChosen(const std::string& command, const std::vector<KeyLine>& lines, const KeybindingsResolved& now) const {
    const auto keys_of = [&command](Os os) {
      const CommandInfo* info = FindCommand(command);
      std::vector<KeyChord> keys = info ? DefaultKeyChords(*info, os) : std::vector<KeyChord>();
      for (const PresetKey& preset : ChromePresetKeys()) {
        if (preset.id != command) continue;
        if (const std::optional<KeyChord> chord = ParseKeyChord(preset.chord, os).chord) keys.push_back(*chord);
      }
      return keys;
    };
    const std::string in_the_file = std::string(kKeybindingsFileName) + " says something about ";
    const std::map<Os, std::vector<KeyChord>> its_own = {{Os::kMac, keys_of(Os::kMac)}, {Os::kLinux, keys_of(Os::kLinux)}, {Os::kWindows, keys_of(Os::kWindows)}};
    for (const KeyLine& line : lines) {
      if (line.command == command) return in_the_file + PrintableCodeText(command);
      const std::vector<KeyChord>& keys = its_own.at(line.os);
      if (line.chord && std::find(keys.begin(), keys.end(), *line.chord) != keys.end()) return in_the_file + "a key of " + PrintableCodeText(command);
    }
    // A key that omit_defaults, the preset or a sequence took, and one that Settings gave to something else.
    for (const KeyChord& chord : its_own.at(here_.os)) {
      const KeyBinding* binding = now.Find(chord);
      if (binding && binding->source != KeySource::kShipped && binding->id != command) return in_the_file + "a key of " + PrintableCodeText(command);
      if (std::any_of(here_.saved_keys->begin(), here_.saved_keys->end(), [&](const SettingsKey& choice) { return choice.chord == chord; })) return "Settings holds a choice for a key of " + PrintableCodeText(command);
    }
    return std::string();
  }

  // Why the key cannot be given to the command, or empty.
  std::string KeyTaken(const std::string& id, const KeyChord& chord, const std::string& command, const std::vector<KeyLine>& lines, const KeybindingsResolved& now) const {
    for (const KeyLine& line : lines) {
      if (line.section != "all" && line.section != OsSection()) continue;
      if (line.written == id || line.chord == chord) return "is already in " + std::string(kKeybindingsFileName) + " for something else";
    }
    for (const SettingsKey& choice : *here_.saved_keys) {
      if (choice.chord == chord) return "does something here already: " + PrintableCodeText(choice.id);
      if (choice.id == command) return "would do nothing here: Settings holds a choice of its own for " + PrintableCodeText(command);
    }
    if (const std::optional<std::string> holder = HolderOfKey(now, here_.os, chord)) {
      return holder->empty() ? std::string("is turned off here, or starts a sequence") : "does something here already: " + PrintableCodeText(*holder);
    }
    if (!here_.keys_in_use) return "cannot be added: it is not known which other keys do something here";
    if (!IsNotInUse(here_, NotInUse(kKeysInUse, {KeyChordText(chord, here_.os)}))) return "does something here already";
    // The keys that the system, text editing or the other preset has. The command is one that no line can name: which keys it has does not matter here.
    if (!DefaultKeyIsFree(chord, "no command", &now, here_.os)) return "is a key that the system or Crescent uses";
    if (std::string chosen = KeysChosen(command, lines, now); !chosen.empty()) return "is for a command whose keys were chosen here: " + chosen;
    return std::string();
  }

  std::string_view OsSection() const {
    switch (here_.os) {
      case Os::kMac: return "macos";
      case Os::kLinux: return "linux";
      case Os::kWindows: return "windows";
    }
    return "all";
  }

  // What a reading says of every key but `chords`. A key that does what it ships with is as good as one the reading does not name.
  static KeybindingsResolved Rest(KeybindingsResolved resolved, const std::set<KeyChord>& chords) {
    std::erase_if(resolved.keys, [&](const KeyBinding& binding) { return chords.contains(binding.chord) || binding.source == KeySource::kShipped; });
    // Menus show the file's first key of a command, and warnings name their lines. Both may change; how many warnings there are may not.
    resolved.shown.clear();
    for (std::string& warning : resolved.warnings) warning.clear();
    resolved.first_warning.clear();
    for (KeyNote& note : resolved.notes) note.text.clear();
    return resolved;
  }

  // Puts the keys into keybindings.toml and reads it all again. On an empty answer `text` and `now` are the file with them.
  std::string TryKeys(const std::vector<size_t>& items, const std::map<size_t, KeyJudged>& judged, const CommandKeyIds& ids, std::set<KeyChord>* taken, std::string* text,
                      KeybindingsResolved* now) const {
    std::set<KeyChord> chords;
    std::vector<std::pair<std::string, Value>> lines;
    for (const size_t i : items) {
      const KeyJudged& key = judged.at(i);
      if (taken->contains(*key.chord) || !chords.insert(*key.chord).second) return "is the same key as another one of the file, which is added";
      lines.emplace_back(items_[i].id, Value::MakeString(key.command));
    }
    const EditResult edit = AddValues(*text, {"all"}, lines);
    if (edit.reason == EditReason::kInlineTable) {
      return "cannot be added to " + std::string(kKeybindingsFileName) + " without writing its [all] again: write that as [all] with a line for each key";
    }
    if (edit.status != EditStatus::kOk) return "cannot be added to " + std::string(kKeybindingsFileName) + ": " + Safe(edit.message);
    if (!OnlyAdds(*text, edit.text)) return "cannot be added to " + std::string(kKeybindingsFileName) + " without changing what is written there";
    KeybindingsReading reading = ReadKeybindings(edit.text, here_.os, ids.runs, ids.waits);
    for (const size_t i : items) {
      const KeyJudged& key = judged.at(i);
      const bool used = std::any_of(reading.rows.begin(), reading.rows.end(), [&](const KeybindingsRow& row) {
        return row.binding.written == items_[i].id && row.binding.chord == *key.chord && row.binding.id == key.command && row.use == KeyRowUse::kUsed;
      });
      if (!used) return "would not be read here";
    }
    if (!SameButForLines(Rest(reading.resolved, chords), Rest(*now, chords))) return "would change what another key does here";
    *text = edit.text;
    *now = std::move(reading.resolved);
    taken->merge(chords);
    return std::string();
  }

  void Keys() {
    std::string file_problem = FileProblem(here_.keybindings, kKeybindingsFileName);
    std::string text = here_.keybindings.state == BundleHereText::State::kRead ? here_.keybindings.text : NewFileHeader(kKeybindingsFileName);
    const ParseResult file = Parse(text);
    if (file_problem.empty() && !file.ok) file_problem = FixFirst(file.error.line, kKeybindingsFileName);
    // Which lines are good hangs on the commands.
    if (file_problem.empty()) file_problem = commands_problem_;
    if (file_problem.empty() && !here_.saved_keys) file_problem = "cannot be added: it is not known which keys Settings holds";
    const CommandKeyIds ids = KeyIdsOf(commands_now_.browser);
    const std::vector<CommandEntry> both = WithTheFile(commands_now_.all);
    const KeybindingsResolved before = ResolveKeybindings(file.ok ? std::string_view(text) : std::string_view(), here_.os, ids.runs, ids.waits);
    const std::vector<KeyLine> lines = LinesOf(file.value);
    std::map<size_t, KeyJudged> judged;
    std::vector<size_t> together;
    for (const size_t i : Of(BundleKind::kKey)) {
      const std::string& id = items_[i].id;
      const KeyJudged& key = judged[i] = JudgeKey(id, items_[i].value, here_.os, of_the_file_);
      std::string problem = key.problem.empty() ? file_problem : key.problem;
      if (!problem.empty()) {
        No(i, std::move(problem));
        continue;
      }
      // What the key does on this computer counts, wherever that is written.
      if (KeyRunsHere(before, here_.os, *here_.saved_keys, *key.chord, key.command)) {
        Here(i);
        continue;
      }
      problem = KeyTaken(id, *key.chord, key.command, lines, before);
      if (problem.empty() && !Ticked(i)) problem = "was not chosen";
      if (problem.empty()) problem = ProgramReason(CheckCommandId(key.command, both));
      if (problem.empty() && FindCommand(key.command) == nullptr) problem = Missing(BundleKind::kCommand, {key.command}, "runs");
      // The line by itself, as this system reads it.
      if (problem.empty()) {
        const EditResult alone = AddValues(std::string_view(), {"all"}, {{id, Value::MakeString(key.command)}});
        if (const KeybindingsReading reading = ReadKeybindings(alone.text, here_.os, ids.runs, ids.waits); !reading.warnings.empty()) problem = "would come with a warning here: " + Safe(reading.warnings.front().text);
      }
      if (!problem.empty()) {
        No(i, std::move(problem));
        continue;
      }
      together.push_back(i);
    }
    KeybindingsResolved now = before;
    std::set<KeyChord> taken;
    std::vector<size_t> added;
    AddTogether(std::move(together), [&](const std::vector<size_t>& items) {
      std::string problem = TryKeys(items, judged, ids, &taken, &text, &now);
      if (problem.empty()) added.insert(added.end(), items.begin(), items.end());
      return problem;
    });
    std::vector<std::string> chords;
    for (const size_t i : added) {
      const KeyJudged& key = judged.at(i);
      chords.push_back(KeyChordText(*key.chord, here_.os));
      plan_[i].verdict = BundleVerdict::kWillBeAdded;
      plan_[i].view = ViewOfKey(items_[i].id, key, of_the_file_, here_.os);
      // The command keeps its other keys, but menus have room for one, and show one of the file first. That is so whichever of the command's keys in the shared file are chosen.
      if (const std::vector<CommandKey> shown = KeysInEffect(before, here_.os, key.command); !shown.empty()) {
        plan_[i].view.facts.push_back("Menus no longer show " + KeyChordText(shown.front().chord, here_.os) + " for it, but a key from this file. Both keys work");
      }
    }
    if (added.empty()) return;
    BundleTextWrite write;
    write.file = kKeybindingsFileName;
    if (here_.keybindings.state == BundleHereText::State::kRead) write.expects = here_.keybindings.text;
    write.text = std::move(text);
    write.items = std::move(added);
    // The commands are written first, and which lines are good hangs on them.
    BundleHereText commands = here_.commands;
    if (writes_.commands) {
      commands.state = BundleHereText::State::kRead;
      commands.text = writes_.commands->text;
    }
    write.rests_on = {FileRest(kCommandsFileName, commands), FileRest(LocalFileName(kCommandsFileName), here_.local_commands), FileRest(kKeybindingsFileName, here_.keybindings),
                      CommandContextRest(here_), SavedKeysRest(here_), NotInUse(kKeysInUse, std::move(chords))};
    writes_.keybindings = std::move(write);
  }

  const std::vector<Item>& items_;
  const BundleHere& here_;
  const std::set<size_t>* ticked_;
  std::vector<BundlePlanItem> plan_;
  BundleWrites writes_;
  std::vector<CommandEntry> of_the_file_;  // the file's commands as they read together, those that are refused too
  std::string commands_problem_;           // why no command can be added
  std::string commands_text_;
  Read commands_now_;
  size_t tries_left_ = 100;  // of AddTogether, for the commands and the keys of the file
  Value menus_, local_menus_, layout_, local_layout_;
  Effects effects_now_;  // and after every command that is added: one that changes them is not
};

bool IsStillSo(const BundleRestsOn& rests, const BundleHere& now) {
  switch (rests.state) {
    case BundleRestsOn::State::kNotThere:
    case BundleRestsOn::State::kText:
      for (const NamedText& one : TextsOf(now)) {
        if (one.path != rests.path) continue;
        if (rests.state == BundleRestsOn::State::kNotThere) return one.file->state == BundleHereText::State::kAbsent;
        return one.file->state == BundleHereText::State::kRead && Sha256Hex(one.file->text) == rests.hash;
      }
      return false;
    case BundleRestsOn::State::kFolder:
      return std::any_of(now.folders.begin(), now.folders.end(), [&](const BundleHereFolder& folder) {
        return folder.kind == BundleKind::kTheme && folder.problem.empty() && FolderRest(folder.id, WithEmptyMark(ThemeFilesOf(folder.files))) == rests;
      });
    case BundleRestsOn::State::kNoOther:
      for (const BundleKind kind : {BundleKind::kTheme, BundleKind::kBoost, BundleKind::kMod}) {
        if (rests.path != FolderOf(kind)) continue;
        const BundleHereNames& there = kind == BundleKind::kTheme ? now.theme_names : kind == BundleKind::kBoost ? now.boost_names : now.mod_names;
        return there.whole && std::all_of(there.names.begin(), there.names.end(), [&](const std::string& name) {
          return name.starts_with('.') || std::find(rests.names.begin(), rests.names.end(), name) != rests.names.end();
        });
      }
      return false;
    case BundleRestsOn::State::kNotInUse: return IsNotInUse(now, rests);
    case BundleRestsOn::State::kInUse: return IsInUse(now, rests);
    case BundleRestsOn::State::kFact: return !rests.hash.empty() && (rests == CommandContextRest(now) || rests == SavedKeysRest(now));
  }
  return false;
}

}  // namespace

std::string BundleChangedSince(const std::vector<BundleRestsOn>& rests_on, const BundleHere& now) {
  if (rests_on.empty()) return "was not written: nothing says what it rests on";
  for (const BundleRestsOn& rests : rests_on) {
    if (IsStillSo(rests, now)) continue;
    return "was not written: " + rests.path + (rests.state == BundleRestsOn::State::kFact || rests.state == BundleRestsOn::State::kNotInUse || rests.state == BundleRestsOn::State::kInUse ? " have" : " has") + " changed since";
  }
  return std::string();
}

BundlePlan::BundlePlan() = default;
BundlePlan::BundlePlan(const BundlePlan&) = default;
BundlePlan::BundlePlan(BundlePlan&&) noexcept = default;
BundlePlan& BundlePlan::operator=(const BundlePlan&) = default;
BundlePlan& BundlePlan::operator=(BundlePlan&&) noexcept = default;
BundlePlan::~BundlePlan() = default;

BundlePlan PlanBundle(Bundle bundle, const BundleHere& here) {
  const std::vector<Item>& items = Access::Of(bundle).items;
  Judge judge(items, here, nullptr);
  judge.Run();
  std::vector<BundlePlanItem> judged = judge.TakePlan();
  const BundleWrites writes = judge.TakeWrites();
  // In the order of the writes, and then the rest. The items are put in the same order, so that a place means the same in both.
  std::vector<size_t> order;
  for (const BundleFolderWrite& write : writes.folders) order.push_back(write.item);
  for (const std::optional<BundleTextWrite>& write : {writes.commands, writes.keybindings}) {
    if (write) order.insert(order.end(), write->items.begin(), write->items.end());
  }
  for (const BundleReview& review : writes.review) order.push_back(review.item);
  const std::set<size_t> written(order.begin(), order.end());
  for (size_t i = 0; i < items.size(); ++i) {
    if (!written.contains(i)) order.push_back(i);
  }
  BundlePlan plan;
  auto contents = std::make_shared<Contents>();
  for (const size_t i : order) {
    plan.items_.push_back(std::move(judged[i]));
    contents->items.push_back(items[i]);
  }
  plan.bundle_ = Access::Make(std::move(contents));
  return plan;
}

BundleWrites BundlePlan::Choose(const std::set<size_t>& ticked, const BundleHere& now) const {
  const std::vector<Item>& items = Access::Of(bundle_).items;
  // Everything ticked, as in what was shown: where the two differ, something here has changed.
  Judge all(items, now, nullptr);
  all.Run();
  const std::vector<BundlePlanItem> again = all.TakePlan();
  std::set<size_t> good;
  for (const size_t i : ticked) {
    if (i >= items_.size() || (items_[i].verdict != BundleVerdict::kWillBeAdded && items_[i].verdict != BundleVerdict::kGoesToReview)) continue;
    if (again[i].verdict == items_[i].verdict && again[i].view == items_[i].view) good.insert(i);
  }
  // Then only those. One that needs another that is not among them is refused, and is in none of the writes.
  Judge judge(items, now, &good);
  judge.Run();
  const std::vector<BundlePlanItem> chosen = judge.TakePlan();
  BundleWrites writes = judge.TakeWrites();
  for (const size_t i : ticked) {
    std::string reason = "is not in the file";
    if (i < items_.size()) {
      const BundlePlanItem& answer = good.contains(i) ? chosen[i] : again[i];
      if (good.contains(i) && answer.verdict == items_[i].verdict) continue;
      reason = answer.verdict == BundleVerdict::kAlreadyHere ? "is already here" : answer.reason;
      if (reason.empty()) reason = "is not as it was shown";
    }
    writes.not_written.push_back({i, std::move(reason)});
  }
  return writes;
}

}  // namespace crescent::config
