// Copyright 2026 Crescent Authors. MIT License.
// The theme templates, the browser half (v0.2 step 6, docs/plans/v0.2/themes-boosts-mods.md A2): one pass that reads the templates (the person's `themed/*.tpl` over the
// ones Crescent ships), renders them with the look it is given (native/core/config/theme_template.h), writes each result to `themed/out/`, and writes the ones that
// local/themed.toml binds to a file of the person's. Every rule that decides is in native/core/config/themed.h; this file reads the disk, hashes and writes.
//
// Threading. A pass runs on a blocking-allowed sequence and touches only files: it needs no Profile, no window and no UI-thread object (the look is handed in). It
// never runs twice at once (the service, crescent/themed_service.h, sees to that).
//
// What it writes, and only that:
//   * <config>/themed/ and <config>/themed/out/ (made 0700 when missing; never through a link), and the files in out/ (0600). Nothing else in the config folder.
//   * The file of each target of local/themed.toml, only when the hash rule allows (themed.h, DecideThemedTarget), and a `<file>.crescent-bak` beside it when the person
//     chose Replace. The parent folder must exist: no folder outside the config folder is ever made.
//   * The record of what it wrote (`record_file`, in the browser's data folder), by name of target: the path and the SHA-256 of the bytes, and the bytes the person chose
//     Leave for. Also a second name a new file was left with (a file system without a rename that does not replace, and the first name could not be removed): the next pass
//     takes it away before it looks at anything, because a file with two names is refused.
// A check (`write` false) makes, changes and removes nothing: no folder, output, target, backup or record.
// Every file is written the same way (crescent/themed_files.h): the folder it goes in is opened once and everything is done through it; a temporary file is made
// exclusively there and written and flushed through its handle; the entry is looked at again just before the rename, and the write gives up with TARGET_CHANGED when it is
// not what was judged; a file that was not there is never put over one that appeared. A failure at any step leaves the old file as it was.
// Where a target may be is judged by what the files are, not only by what they are called: the folder it goes in, and every folder above it, are compared by identity
// (volume and number) with the app, the browser's data folder and the config folder, so case, composed and decomposed letters, links and junctions do not matter. Two
// targets (or a target and a generated output) that come to one file are found before anything is written, and refused.
#ifndef CRESCENT_THEMED_ENGINE_H_
#define CRESCENT_THEMED_ENGINE_H_

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "crescent/read_regular_file.h"
#include <native/core/config/places.h>
#include <native/core/config/theme_files.h>
#include <native/core/config/theme_template.h>
#include <native/core/config/themed.h>

namespace crescent {

// The folder of the shipped templates, in the defaults folder.
inline constexpr char kShippedThemedFolderName[] = "themed";
// The record of what a pass wrote to each target, in the browser's data folder.
inline constexpr char kThemedRecordFileName[] = "Themed Targets.json";

// A look a template follows: the colours and the name, and the palette where the theme is one.
struct ThemedLook {
  ThemedLook();
  ThemedLook(const ThemedLook&);
  ThemedLook(ThemedLook&&);
  ThemedLook& operator=(const ThemedLook&);
  ThemedLook& operator=(ThemedLook&&);
  ~ThemedLook();
  bool operator==(const ThemedLook& other) const;

  config::TemplateLook look;
  std::optional<config::PaletteTheme> palette;
};

// The person's answer about one target whose file was changed by something else. It carries what the person was shown: the target's name, the path it resolved to, the
// file's identity (device and inode) and the SHA-256 of its bytes. It is used only if every one of them is still so when the pass looks; else the answer is not used and the
// question is asked again, about what is there now. (A name that the config rebinds to another file, even one with the same bytes, is another question.)
struct ThemedAnswer {
  ThemedAnswer();
  ThemedAnswer(std::string name, std::string path, unsigned long long device, unsigned long long inode, std::string seen);
  ThemedAnswer(const ThemedAnswer&);
  ThemedAnswer(ThemedAnswer&&);
  ThemedAnswer& operator=(const ThemedAnswer&);
  ThemedAnswer& operator=(ThemedAnswer&&);
  ~ThemedAnswer();

  std::string name;
  std::string path;  // the target's resolved path
  unsigned long long device = 0;
  unsigned long long inode = 0;
  std::string seen;  // SHA-256 of the bytes
};

// What one pass is asked to do.
struct ThemedRunRequest {
  ThemedRunRequest();
  ThemedRunRequest(const ThemedRunRequest&);
  ThemedRunRequest(ThemedRunRequest&&);
  ThemedRunRequest& operator=(const ThemedRunRequest&);
  ThemedRunRequest& operator=(ThemedRunRequest&&);
  ~ThemedRunRequest();

  base::FilePath config_folder;    // where themed/ and local/themed.toml are
  base::FilePath defaults_folder;  // Crescent's shipped defaults: its templates are in themed/ there
  base::FilePath record_file;      // where the hash record is kept
  base::FilePath data_folder;      // the browser's data folder: no target may be inside it
  base::FilePath app_bundle;       // the app, or the folder of the program: no target may be inside it
  config::PlaceInputs places;      // this computer's home and the names of local/paths.toml, and which system this is
  // Run on the pass's own sequence, to fill in the folders that cost a call to the system (Documents, Desktop, Downloads): not for the UI thread, and it makes none.
  base::RepeatingCallback<void(config::PlaceInputs*)> fill_places;
  ThemedLook profile_look;         // what `follow = "profile"` follows
  std::optional<ThemedLook> space_look;  // what `follow = "space"` follows: the look of the Space in front; none where no window shows one (the Profile's is used)
  bool write = true;               // false: a check, nothing is written, made or removed
  std::string only;                // one template, by its file name or its output name; empty: every template and every target
  std::vector<ThemedAnswer> replace;  // the person's Replace: the target's file is written over even though it was changed; the old file is kept first
  std::vector<ThemedAnswer> leave;    // the person's Leave: the file is kept, and not asked about again until it (or the target) changes
  // Set when the service goes away: a pass that has not started does not start, and one that has finishes the file it is writing and starts no other.
  std::shared_ptr<std::atomic<bool>> cancel;
};

class ThemedEngine {
 public:
  ThemedEngine();
  ThemedEngine(const ThemedEngine&) = delete;
  ThemedEngine& operator=(const ThemedEngine&) = delete;
  ~ThemedEngine();

  // One pass. Never fails as a whole: each template and each target says how it came out. May block.
  config::ThemedStatus Run(const ThemedRunRequest& request);

  // Tests only. Runs for every file about to take its destination's place, after it has been written and flushed and before the rename, with the destination. Returning
  // false makes that write fail there (the temporary file is removed and the destination is as it was).
  void SetBeforeRenameForTesting(base::RepeatingCallback<bool(const base::FilePath&)> callback);
  // Tests only. The same for the moment after the last look and just before the file takes its place.
  void SetBeforePublishForTesting(base::RepeatingCallback<bool(const base::FilePath&)> callback);

 private:
  base::RepeatingCallback<bool(const base::FilePath&)> before_rename_;
  base::RepeatingCallback<bool(const base::FilePath&)> before_publish_;
};

}  // namespace crescent

#endif  // CRESCENT_THEMED_ENGINE_H_
