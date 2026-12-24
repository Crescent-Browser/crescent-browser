// Copyright 2026 Crescent Authors. MIT License.
// Shared files on a disk (v0.2 step 8, row 8.14): how a BundleHere is filled from the config folder, and how each write of BundleWrites is made. What may leave, what may be
// added and in which order is bundle.h's; its "WHAT ROW 8.14 DOES" is what this follows. The browser's half is chromium/crescent/shared_files.h.
//
// THE PROMISES
//   * Nothing here waits for a person or for another program, and nothing is remembered between two calls: LookForBundle reads everything again each time.
//   * Each write is made after a fresh look, and only when BundleChangedSince has nothing to say to it.
//   * A theme or a SuperBoost is written in a new folder under a hidden name, and then gets its name in one step that never goes over anything. Until then the readers of the config
//     folder pass over it. So a stop leaves whole items only, and at most one hidden folder.
//   * Before that folder is made, a record in the data folder names it, the config folder it is in, and the files that Crescent writes in it with their hashes. Right after it also says
//     which folder it is (device and inode). RemoveBundleLeftovers removes it only when all of that is so: below the config folder of this run, that very folder, and nothing in it but
//     those files as they were written. Else all of it stays, and a sentence says so. A name proves nothing, and a folder without a record is not touched.
//   * Right before it gets its name, the hidden name still has to lead to the folder that was written, and that has to hold exactly the files that were written. When the disk then
//     does not confirm the name, the note says so and the record stays: RemoveBundleLeftovers finds the folder in place and drops the record, or finds the hidden folder back.
//   * commands.jsonc and keybindings.toml are replaced only while they hold the text that the new one was made from, after a copy of it was kept.
//   * Code goes to a private folder in the data folder, and from there only where `put` takes it. Nothing of it touches the config folder.
//   * A run with a data folder of its own does not read, write or clean up the person's own config folder, told by device and inode of the folder that is open, each time it is opened.
//   * What could not be read is "not known" in the BundleHere, never "not there".
//
// Every call blocks. The browser makes them one after another, on the config service's file sequence. POSIX only, like the file layer. C++20, standard library only, no exceptions.
#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "native/core/config/boost_files.h"
#include "native/core/config/bundle.h"

namespace crescent::config {

// ---- Reading the shared file ----

// The file at `path`, read once and never past kMaxBundleBytes. Anything that is no file is refused without waiting on it.
BundleRead ReadBundleFile(const std::string& path);

// ---- What is here ----

struct BundlePlaces {
  std::string config_folder;    // full paths
  std::string home_folder;
  std::string defaults_folder;  // what ships with Crescent
  std::string data_folder;
  std::string persons_folder;   // in a run with a data folder of its own: the config folder that the person's own runs use. Empty in any other run
  bool may_write = false;       // false in safe mode, and in a run that does not change the person's files: every write is refused
};

// What the caller knows and no file of the config folder says. None: not known.
struct BundleFacts {
  Os os = Os::kMac;
  std::optional<CommandContext> command_context;
  std::optional<std::vector<std::string>> themes_in_use;  // by the Profiles and the Spaces. Those of the files are added here
  std::optional<std::vector<std::string>> search_keywords;
  std::optional<std::vector<KeyChord>> keys_in_use;  // by extensions, and choices saved for a command without an id. Those of the SuperBoosts are added here
  std::optional<std::vector<SettingsKey>> saved_keys;
  SiteNormalizer site_normalizer;
  BoostSuffixCheck is_public_suffix = nullptr;
  std::map<std::string, ThemeFile, std::less<>> shipped_themes;
  // The paths of the home folder that the caller knows: the environment's and the account's. The real path of each is added here. One that is not there is looked for as it is
  // written; when none is there, or one could not be looked at, the home folder is not known. None: the caller does not know one of them, so the home folder is not known either. Then
  // nothing can be shared.
  std::optional<std::vector<std::string>> homes;
};

// `look_for`: the folders to read (Bundle::FoldersToRead), or none for every folder there is, which is what saving needs.
// A link in the place of a file or a folder of the config folder is a problem and is not followed, since nothing may be written through it. Only the facts about themes and
// SuperBoosts follow one, as the browser does when it reads them. In a run that may not use this config folder `problem` says so, and nothing is known. Hidden
// folders inside an item (".git") are not entered: nothing hidden leaves or is compared.
BundleHere LookForBundle(const BundlePlaces& places, const BundleFacts& facts, const std::optional<std::vector<BundleName>>& look_for);

// Why nothing at all can be written, as a sentence, or empty.
std::string BundleCannotWrite(const BundlePlaces& places);

// ---- The writes ----

// The steps of a write, for a test that stops after one or changes something there.
enum class BundleStep {
  kRecorded,      // the hidden folder is on record by its name
  kFolderMade,    // it is there, empty
  kFolderKnown,   // the record says which folder it is
  kFileWritten,   // one file of it, or of the private folder of code
  kFilesFlushed,  // all of them
  kInPlace,       // it has its name
  kCopyKept,      // of commands.jsonc or keybindings.toml
};

// What this layer does not do by itself.
struct BundleHands {
  BundleHands();
  BundleHands(const BundleHands&);
  BundleHands& operator=(const BundleHands&);
  ~BundleHands();

  // KeepConfigCopy of a file of the config folder. False: there is none, and the file is not changed.
  std::function<bool(const std::string& file)> keep_copy;
  // CodeTrust::PutFromSharedFile, with the private folder that holds the files. Empty when the item waits for review; else why not, as a sentence.
  std::function<std::string(const BundleReview& review, const std::string& folder)> put;
  // The history of the config folder: called with the path below the config folder and the bytes, right after the file got its name. May be empty.
  std::function<void(const std::string& path, const std::string& bytes)> note;
  // Tests only. False: stop here and leave everything as it is, as a crash would.
  std::function<bool(BundleStep step)> go_on;
};

struct BundleWritten {
  std::vector<size_t> items;  // of BundlePlan::items()
  std::string problem;        // empty: written. Else words that follow the id: "was not written: commands.jsonc has changed since"
  std::string note;           // a sentence about what is left over, or empty
  bool stopped = false;       // `go_on` said so
};

// The writes are numbered in their order: the folders, commands.jsonc, keybindings.toml, the reviews.
size_t BundleWriteCount(const BundleWrites& writes);
bool BundleWriteIsReview(const BundleWrites& writes, size_t number);
// Makes one of them. `facts` are as fresh as the caller can have them; everything else is looked at here. A write that fails is no reason not to go on to the next: what needed it
// finds that something is not as it has to be.
BundleWritten WriteOfBundle(const BundlePlaces& places,
                            const BundleFacts& facts,
                            const std::vector<BundleName>& look_for,
                            const BundleWrites& writes,
                            size_t number,
                            const BundleHands& hands);

// The folder of the records in the data folder.
inline constexpr char kBundleRecordsFolder[] = "Shared File Writes";
// Ends what a stop left, below the config folder of this run. A record goes when nothing of it is left to do. One whose folder cannot be looked at now, or is in another config
// folder, stays for the next time. Gives a sentence for each folder that stays because it is not all as Crescent wrote it. Does nothing in a run that may not write.
std::vector<std::string> RemoveBundleLeftovers(const BundlePlaces& places);

// ---- Saving the file that was made ----

struct BundleSaved {
  bool saved = false;
  std::string problem;  // when it is not: a sentence
  std::string note;     // when it is: a sentence about what is left over, or empty
};
// Writes the text to `path`, which the person has just chosen, for this user alone (0600). When nothing has the name, a file that comes meanwhile is not replaced. When a file has it,
// the person agreed to replace that one: it is replaced while it still is what it was at the start of this call, in one step. A link is neither followed nor replaced.
// `before_last_step` is for tests.
BundleSaved SaveBundleFile(const std::string& path, const std::string& text, const std::function<void()>& before_last_step = nullptr);

}  // namespace crescent::config
