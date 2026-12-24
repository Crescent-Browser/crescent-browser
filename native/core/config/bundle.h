// Copyright 2026 Crescent Authors. MIT License.
// Sharing (v0.2 step 8, docs/plans/v0.2/step-8.md, section 5): the pure core of the `.crescent-bundle` file. What may leave this computer in one, what is in one that
// somebody else made, and what may become of it here.
//
//   {"crescentBundle":1,"items":[
//   {"kind":"theme","id":"harbor","files":{"crescent.toml":{"text":"…"}}},
//   {"kind":"command","id":"user.standup","value":{"title":"Standup","url":"https://example.com/standup"}},
//   {"kind":"key","id":"Mod+Shift+U","value":"user.standup"},
//   {"kind":"mod","id":"example.tidy","files":{"icon.png":{"base64":"…"},"manifest.json":{"text":"…"}}}]}
//
// WHO WROTE IT. Somebody else, and in the worst case with bad intent. A file that is not exactly the format is refused whole (ReadBundle). An item that is written well and
// breaks a rule of its kind is not added, with the reason, and changes nothing about the others. Only an item that names it goes with it: a theme built on it, a chain or
// a key that runs it.
//
// THE KINDS
//   theme    crescent.toml, colors.toml and light.mode, which is all a theme's reader looks at. Data. light.mode is a mark: it leaves and arrives empty. A theme that something
//            here asks for already is not added: it would change how the browser looks at once.
//   boost    boost.toml, style.css, zap.css, script.js. It leaves and arrives with `enabled = false`. BuildTrustItem says whether it is data (will be added) or code (review).
//   command  one entry of commands.jsonc without its id. It is added only when MayStartProgram is a clear no, with the entries of the file and with those that are here.
//            It is not added when a key, a menu or a widget here names it already and would wake up, or when one of its aliases does something in the command bar already.
//            Nor when an alias has a dot, a slash or a colon in it: a search engine's word may be the same in another spelling.
//   key      one key of [all] in keybindings.toml that runs one of Crescent's commands or a command of the same file, and that is a key on all three systems. It is not added when
//            keybindings.toml or Settings says anything about its command: a key that the person gave it, or one that they took from it.
//   mod      its files. It always goes to review.
//   Any other word is "not added: needs a newer Crescent".
// A theme, a chain and a key may name only what comes with Crescent or is in the same file. So nothing here depends on what else a person has under that name.
//
// WHAT NEVER LEAVES: anything of local/, settings.toml, the keys of one system, whatever may start a program, a path, a switch, an item that looks like it holds a secret,
// and an item with the path of the home folder in it, also percent-encoded. The reason names the line and the kind of secret, never the text. The login name by itself does not
// keep an item here, since it may be meant: the item has a warning.
//
// WHAT ROW 8.14 DOES, in this order. All of it is on the config service's file sequence but the dialogs.
//   To save:
//     1. Fill a BundleHere with everything there is (every theme, SuperBoost and mod folder in `folders`), and `homes`.
//     2. ListShareable for the rows of the dialog. Nothing is ticked.
//     3. MakeBundle with what the person ticked, each time the ticks change: `left_out` is what stands below the list, and each of `warnings` stands beside its item, before
//        Save… can be pressed.
//     4. After the Save panel, write MadeBundle::text as it is, with SaveBundleFile. Do not build it again: it would be of another moment than the one that was shown.
//   To open:
//     1. Read the file once, at most kMaxBundleBytes + 1 bytes, and keep nothing but the Bundle that ReadBundle gives.
//     2. Fill a BundleHere. Of the folders only Bundle::FoldersToRead() are needed: ask the file system for no other name, and never for one taken from the file by hand.
//     3. PlanBundle, and show BundlePlan::items(). Only kWillBeAdded and kGoesToReview get a tick box.
//     4. On Add, fill a BundleHere again, from the disk as it is now, and call BundlePlan::Choose with the ticked places. It judges everything again, and it is the only way to get
//        bytes. What is no longer as it was shown is in `not_written`.
//     5. NoteChangeSource("shared file"), then go through BundleWrites from the top: `folders` in their order, `commands`, `keybindings`, and last `review`. Right before EACH of them,
//        fill a BundleHere once more and call BundleChangedSince with the write's own `rests_on`. An answer that is not empty: do not write it, and name it and the answer in the
//        result. This also stops what needed a write that failed: a theme whose base is not there, the keys when the commands were not written. So go on to the next one.
//     6. A folder: open the config folder and themes/ or superboosts/ as themselves (fs::Folder, no link followed), make a NEW folder there under a hidden name nothing has, write
//        each file into it through its open descriptor (WriteNewFile), look that it holds exactly these, then put it in place in one step with RenameEntryExclusive. That never goes over anything: when the name is
//        taken, or the system has no such rename, remove the hidden folder and name the item in the result. A text file: KeepConfigCopy, then PublishFile with `expects`.
//     7. For `review`: write the files (0600) into a new private folder in the same way, and call CodeTrust::PutFromSharedFile with `hash` and the shared file's name. It compares the
//        hash before it changes anything, and it is refused when a version that waits would have to go. Nothing of it goes to the config folder. Only the approval prompt does that.
//   An answer is for the BundleHere it was given. A default BundleHere says "not looked at" everywhere, and then nothing is added.
//
// HOW 8.14 SHOWS IT. What is shown is what is written, so nothing may be lost between BundleView and the screen.
//   A text: in pieces of ChunkForDisplay(text, kMaxDisplayChunkBytes), one label for each, as the approval prompt does. A piece with `continues` is followed by "(this line goes
//   on)". Long lines wrap; no label elides, fades or cuts its text, and none has a most number of lines. The text scrolls.
//   A list (facts, sites, addresses, files, items): one label or row for each, in this order, never joined with commas and never "and 5 more". It scrolls.
//   BundleShownFile::note stands above its text, always, and in the row of the item while the text is closed. A file that is not shown in full (an image, a long script) has its row
//   like every other, with its name and its note, when saving as when opening: the person may not know what is in it.
//   Texts are set as plain text, left to right, with no links, no markup and no mnemonics ("&").
//
// Pure, C++20, standard library only, no exceptions, no file I/O, no clock.
#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "native/core/config/boost_files.h"
#include "native/core/config/code_item.h"
#include "native/core/config/commands_map.h"
#include "native/core/config/keybindings_map.h"
#include "native/core/config/theme_files.h"
#include "native/core/config/toml.h"

namespace crescent::config {

// ---- The file ----

inline constexpr char kBundleFileSuffix[] = ".crescent-bundle";
inline constexpr int kBundleVersion = 1;
inline constexpr size_t kMaxBundleBytes = 16u * 1024 * 1024;
inline constexpr size_t kMaxBundleItems = 200;
inline constexpr size_t kMaxBundleItemFiles = 500;
inline constexpr size_t kMaxBundleFolders = 16;     // of a file's path, one in the other
inline constexpr size_t kMaxBundleIdBytes = 128;    // no kind has a longer id
inline constexpr size_t kMaxBundleKindBytes = 32;   // of the word in "kind"
inline constexpr int kMaxBundleDepth = 8;           // a step of a command is the deepest there is
inline constexpr size_t kMaxBundleValues = 220000;  // every item with every file, and room for the fields of commands

enum class BundleKind { kTheme, kBoost, kCommand, kKey, kMod };
std::string_view BundleKindName(BundleKind kind);  // "theme", "boost", "command", "key", "mod"
std::optional<BundleKind> BundleKindFromName(std::string_view name);

struct BundleFile {
  std::string path;   // from the item's folder, "/" separated
  std::string bytes;
  bool operator==(const BundleFile&) const = default;
};

// One item, named by its kind and its id (a key's id is the keys as they are written).
struct BundleName {
  BundleKind kind = BundleKind::kTheme;
  std::string id;
  bool operator==(const BundleName&) const = default;
};

// ---- What is here ----

// One text file of the config folder. "Not there" and "could not be read" are two answers, and "nobody looked" is a third.
struct BundleHereText {
  enum class State { kNotLookedAt, kAbsent, kRead, kProblem };
  State state = State::kNotLookedAt;
  std::string text;     // kRead
  std::string problem;  // kProblem: why, in words that follow the file's name ("is a link")
};
// Every name in a folder, whatever it is and hidden ones too. `whole` is set only when all of them were listed; a folder that is not there is whole and empty.
struct BundleHereNames {
  bool whole = false;
  std::vector<std::string> names;
};
// One folder of themes/, superboosts/ or mods/ with every file in it, hidden ones too. `problem` says why it is not whole (a link, an I/O error, too large).
struct BundleHereFolder {
  BundleKind kind = BundleKind::kTheme;
  std::string id;
  std::vector<BundleFile> files;
  std::string problem;
};

struct BundleHere {
  Os os = Os::kMac;
  std::string problem;            // why this config folder is not used at all, as a sentence, or empty. Then everything below is not known
  BundleHereText commands;        // commands.jsonc
  BundleHereText local_commands;  // local/commands.jsonc, also where the browser does not use it yet: an entry of it counts
  BundleHereText keybindings;     // keybindings.toml
  BundleHereText menus, local_menus, layout, local_layout;  // menus.toml, local/menus.toml, layout.toml, local/layout.toml: they can name a command that is not here
  Value shipped_commands, shipped_menus, shipped_layout;    // the files of these names that ship with Crescent, parsed
  std::map<std::string, ThemeFile, std::less<>> shipped_themes;  // as ResolveUserThemes takes them
  BundleHereNames theme_names, boost_names, mod_names;
  std::vector<BundleHereFolder> folders;
  // The six below are not in the files of the config folder, or not only. None: not known, and then nothing that could touch one is added. Known and empty is an empty list.
  //
  // What the browser gives ResolveCommands for commands.jsonc (config_service.cc), and exactly that: an entry that it reads and this does not could wake up unseen.
  std::optional<CommandContext> command_context;
  // Every theme id that something asks for now, whether or not the theme is here: of each Profile and each Space (light and dark), of settings.toml, local/settings.toml and
  // every mode, and the `base` of every theme in themes/.
  std::optional<std::vector<std::string>> themes_in_use;
  // Every word that does something at the start of the command bar by itself: the keywords of search engines and extensions. The words of Crescent's own rows are known here
  // (command_bar_words.h), and so are those of commands.jsonc and menus.toml.
  std::optional<std::vector<std::string>> search_keywords;
  // Keys that something the files do not show has now: a SuperBoost's or an extension's command, and a choice saved in Settings for a command that has no id.
  std::optional<std::vector<KeyChord>> keys_in_use;
  // The choices that Settings still holds (SettingsKeysForFile), which stand above keybindings.toml. That function gives an empty list for choices it cannot read: ask
  // ReadShortcutOverrides first, and leave this unset then.
  std::optional<std::vector<SettingsKey>> saved_keys;
  // The sites (BoostFile::sites) of every SuperBoost that is here, on or off: "SuperBoost on This Site" asks which one is meant where two are for the page.
  // Of those that the browser reads (SelectBoostFolders). Not known when one of these does not load as it is on the disk: the browser then goes on with the last version that did.
  std::optional<std::vector<BoostSite>> boost_sites;
  SiteNormalizer site_normalizer;  // the browser's, or none
  // To save only: every full path of the home folder (as $HOME and the account say it, and with its links followed). Empty when one of them is not known: then nothing may leave.
  std::vector<std::string> homes;
};

// ---- What a person sees of an item ----

// Everything here comes from the bytes that leave or would be written. Characters that show nothing or turn the reading order round are written out as \u{202E}, and the same
// signs typed by somebody read \\u{202E} (ExactCodeText).
struct BundleShownFile {
  std::string path;
  std::string note;  // "12 lines", "not text, 912 bytes. Its contents are not shown", "9120 lines, 3 MB. Only the first 2011 lines are shown"
  std::string text;  // empty for what is not text
  bool cut = false;  // `text` is not all that is in the file, and `note` gives its size and says so. Never for an item that will be added
  bool operator==(const BundleShownFile&) const = default;
};
struct BundleView {
  std::string kind;  // "A theme", "A SuperBoost", "A command", "A key", "A mod"
  std::string name;  // what it calls itself; may be the id
  std::vector<std::string> facts;      // sentences without a full stop: "Runs in every frame", "Mod+Shift+U runs user.standup"
  std::vector<std::string> sites;      // a SuperBoost's
  std::vector<std::string> addresses;  // every address a command opens, whole
  std::vector<BundleShownFile> files;  // the text; of a command or a key, the lines that are written
  bool operator==(const BundleView&) const = default;
};

// ---- Opening one ----

namespace bundle_internal {
struct Contents;
struct Access;
}  // namespace bundle_internal

// A file that was read and is well formed. What is in it comes out only through a plan.
class Bundle {
 public:
  Bundle();
  Bundle(const Bundle&);
  Bundle(Bundle&&) noexcept;
  Bundle& operator=(const Bundle&);
  Bundle& operator=(Bundle&&) noexcept;
  ~Bundle();

  size_t size() const;  // how many items
  // The folders of themes/, superboosts/ and mods/ to look for here, by ids that are safe as a folder's name.
  std::vector<BundleName> FoldersToRead() const;

 private:
  friend struct bundle_internal::Access;
  std::shared_ptr<const bundle_internal::Contents> contents_;
};

struct BundleRead {
  std::optional<Bundle> bundle;
  std::string problem;  // when there is none: one sentence without a full stop
};
// Strict JSON and exactly the format: no member that is not named above, no key twice, no item twice, at least one item, no more than the limits, file names that
// CheckCodePath takes and that are different files on every system, base64 in its one spelling and only for what is not text. The number must be written 1.
BundleRead ReadBundle(std::string_view text);

enum class BundleVerdict {
  kWillBeAdded,   // it cannot run anything, and nothing here has its name
  kGoesToReview,  // code: to quarantine, and to the approval that exists
  kAlreadyHere,   // the same thing is here (a SuperBoost may be on here)
  kNotAdded,
};

struct BundlePlanItem {
  size_t place = 0;  // in the file, from 0
  std::string kind;  // the word in the file, safe to show
  std::string id;    // safe to show, and cut when it is long. Not a name to look for on the disk
  BundleVerdict verdict = BundleVerdict::kNotAdded;
  std::string reason;  // kNotAdded: why, in words that follow the id ("runs a program")
  BundleView view;     // without files unless it will be added or reviewed
};

// One thing a verdict rested on, as it has to be when the write begins (what the writes before it make of it is counted in).
struct BundleRestsOn {
  enum class State {
    kNotThere,  // there is no such file
    kText,      // the file `path` holds the text with `hash`
    kFolder,    // the folder `path` holds the theme with `hash`
    kNoOther,   // the folder `path` has no name but `names` (some may be gone) and hidden ones
    kNotInUse,  // the list `path` of BundleHere ("the themes in use") is known and has none of `names`. Others may have come to it: a theme that is written puts its base in use
    kInUse,     // the list `path` is known and has all of `names`: the sites that a SuperBoost here is for already, as the item says
    kFact,      // `path` says what it is in words ("the shortcuts saved in Settings"): something of BundleHere that is no file, as `hash` has it
  };
  State state = State::kNotThere;
  std::string path;  // below the config folder
  std::string hash;  // SHA-256
  std::vector<std::string> names;
  bool operator==(const BundleRestsOn&) const = default;
};
// Whether everything is still so: empty, or the first that is not, as words that follow the item's id ("was not written: commands.jsonc has changed since"). `now` is read from
// the disk right before the write, by the same code as the one that Choose was given. What `now` does not know has changed.
std::string BundleChangedSince(const std::vector<BundleRestsOn>& rests_on, const BundleHere& now);

// What is to be written, and nothing that is not. Every item in it was ticked, was shown with the same verdict, and still has it.
struct BundleFolderWrite {
  size_t item = 0;     // its place in BundlePlan::items()
  std::string folder;  // "themes/harbor", "superboosts/mail.example.com": below the config folder
  std::vector<BundleFile> files;
  std::vector<BundleRestsOn> rests_on;
};
struct BundleReview {
  size_t item = 0;
  CodeKind kind = CodeKind::kMod;
  std::string id;
  std::vector<BundleFile> files;
  std::string hash;  // what CodeItemHash gives for these files, none of them executable
  std::vector<BundleRestsOn> rests_on;
};
struct BundleTextWrite {
  std::string file;                    // "commands.jsonc" or "keybindings.toml"
  std::optional<std::string> expects;  // the text it was made from; none: there was no file
  std::string text;
  std::vector<size_t> items;
  std::vector<BundleRestsOn> rests_on;  // of keybindings: with commands.jsonc as `commands` leaves it
};
struct BundleNotWritten {
  size_t item = 0;
  std::string reason;  // as BundlePlanItem::reason
};
struct BundleWrites {
  std::vector<BundleFolderWrite> folders;
  std::optional<BundleTextWrite> commands;
  std::optional<BundleTextWrite> keybindings;
  std::vector<BundleReview> review;
  std::vector<BundleNotWritten> not_written;  // the ticked ones that are in none of the others
};

class BundlePlan {
 public:
  BundlePlan();
  BundlePlan(const BundlePlan&);
  BundlePlan(BundlePlan&&) noexcept;
  BundlePlan& operator=(const BundlePlan&);
  BundlePlan& operator=(BundlePlan&&) noexcept;
  ~BundlePlan();

  // First those that will be added or reviewed, in the order in which they are written, then the others in the order of the file. Show them in this order.
  const std::vector<BundlePlanItem>& items() const { return items_; }
  // `ticked` are places in items(). A place whose verdict is not kWillBeAdded or kGoesToReview gives nothing but a line in `not_written`.
  // Each is compared once with what was shown, in a plan for `now` in which everything is ticked, as the one that was shown. So only the computer can make a difference, and never
  // a box that is not ticked. What needs an item that is not ticked is not written, and says so.
  BundleWrites Choose(const std::set<size_t>& ticked, const BundleHere& now) const;

 private:
  friend BundlePlan PlanBundle(Bundle bundle, const BundleHere& here);
  Bundle bundle_;
  std::vector<BundlePlanItem> items_;
};
// As if everything was ticked.
BundlePlan PlanBundle(Bundle bundle, const BundleHere& here);

// ---- Making one ----

struct BundleShareRow {
  BundleName name;      // what MakeBundle takes. Of an item with a private finding in its own name: a place ("entry 3")
  std::string left_out;  // why it cannot leave, in words that follow the name; empty: it can
  BundleView view;       // empty for one that cannot leave
  std::vector<BundleName> needs;  // what has to be ticked with it: a theme's base, the commands that a chain or a key runs
  std::vector<std::string> warnings;  // it can leave, and this has to stand beside it: "crescent.toml line 3 has your login name in it"
};
struct BundleShareList {
  std::vector<BundleShareRow> rows;  // themes, SuperBoosts, mods, commands, keys
  // The lines of [macos], [linux] and [windows], which never leave. The dialog says so when there is no row of a key.
  size_t keys_of_one_system = 0;
};
// What is here, as if everything was ticked.
BundleShareList ListShareable(const BundleHere& here);

struct BundleLeftOut {
  BundleName name;
  std::string reason;
};
struct MadeBundle {
  bool ok = false;         // there is something in it
  std::string text;        // the file
  std::vector<BundleName> items;       // what is in it
  std::vector<BundleLeftOut> left_out;  // what was ticked and is not
  std::vector<BundleLeftOut> warnings;  // of what is in it: BundleShareRow::warnings, one by one
};
MadeBundle MakeBundle(const BundleHere& here, const std::vector<BundleName>& ticked);

}  // namespace crescent::config
