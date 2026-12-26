// Copyright 2026 Crescent Authors. MIT License.
// The blocking pack: a separately published, separately licensed extension that Crescent downloads and installs by itself as a hidden built-in part
// (docs/plans/content-blocking-desktop.md, "The blocking pack"). This file says which extension that is, and which copy of it is on this computer.
//
// The pack is installed by Chromium's own external-extension route (chromium/patches/0013-blocking-pack.patch): blocking_pack_loader.cc names the CRX file and
// its version, and Chromium checks the file's signature against the pack's id, unpacks it and indexes its rules. The id is therefore the pin of the pack's key.
//
// Without a pack (none came yet, or "no pack" was published) the blocker in the app (content_blocking/) does all the work. A test copy (never the release identity)
// may name a throwaway id with --crescent-blocking-pack-id.
#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/version.h"
#include "native/core/blocking_pack/manifest.h"

namespace extensions {
class Extension;
}

namespace crescent {

// Who may have signed the pack's description (blocking_pack_service.cc). The secret half is only on the computer that checks each pack.
struct BlockingPackKeyText {
  const char* key_id;
  const char* public_key;  // canonical base64 of the 32-byte Ed25519 key
};
inline constexpr BlockingPackKeyText kBlockingPackKey{"blocking-pack-1", "aZT3f3n/GTjN5gZH/WYTHlHWVSU3tPDGyGVn5B73+WY="};

// The id the pack's public key gives. For good: another id is another extension, for which every browser needs an update of the app.
inline constexpr char kBlockingPackId[] = "kgoodemfahkljoiegjggjhkhkckffipa";
inline constexpr char kBlockingPackTestIdSwitch[] = "crescent-blocking-pack-id";
inline constexpr char kBlockingPackTestUrlSwitch[] = "crescent-blocking-pack-url";  // of a manifest on a loopback server; the pack is next to it
inline constexpr char kBlockingPackTestKeySwitch[] = "crescent-blocking-pack-key";  // "<key id>:<base64>"

// A test switch's value; always empty in the release identity.
std::string BlockingPackTestValue(const char* name);

// The id in use: the pinned one, or a test copy's throwaway one. Empty when there is no pack.
const std::string& BlockingPackId();
bool IsBlockingPack(std::string_view extension_id);
// The pack as this browser installs it, and not an extension that a developer loaded under the same id: only this one is told the person's sites, believed, hidden and removed.
bool IsManagedBlockingPack(const extensions::Extension* extension);

// The folder, in the browser's user data directory, that holds the pack for every Profile, and the file in it that names the one to install.
base::FilePath BlockingPackDirectory();
inline constexpr char kBlockingPackStateFile[] = "pack.json";

// The pack a Profile is to have: the file and the version inside it.
struct BlockingPackFile {
  base::FilePath crx;
  base::Version version;
};

// What the state file says (blocking).
struct BlockingPackState {
  enum class Read {
    kGood,        // `record` is what it says; empty where there is no file: this computer never had a pack
    kNotNow,      // it cannot be read at the moment: it may hold a sequence that must not be forgotten, so nobody does anything and everybody asks again later
    kDamaged,     // it is not a record. No Profile loses its pack for that, and the next check writes a new one
  };
  Read read = Read::kNotNow;
  blocking_pack::Record record;
};
BlockingPackState ReadBlockingPackState(const base::FilePath& directory);

// Is this a pack Chromium will take: signed by the key our id stands for, and of this version? Chromium checks the same when it installs the file, in each Profile and long
// after the file took the place of the last good one; so it is asked first.
bool IsUsableBlockingPack(const base::FilePath& crx, const std::string& version);

// The state file was changed while the browser runs: every Profile's loader reads it again. On the UI thread.
// A Profile the browser loads for itself, with no window (cloud_account.cc), is given no new pack and loses none: it keeps what it has until it has a window.
void HoldBlockingPackFor(const base::FilePath& profile);
void ReleaseBlockingPackFor(const base::FilePath& profile);
bool BlockingPackHeldFor(const base::FilePath& profile);

base::CallbackListSubscription SubscribeToBlockingPackChanges(base::RepeatingClosure on_change);
void NotifyBlockingPackChanged();

}  // namespace crescent
