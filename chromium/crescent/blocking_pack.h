// Copyright 2026 Crescent Authors. MIT License.
// The blocking pack: a separately published, separately licensed extension that Crescent downloads and installs by itself as a hidden built-in part
// (docs/plans/content-blocking-desktop.md, "The blocking pack"). This file says which extension that is, and which copy of it is on this computer.
//
// The pack is installed by Chromium's own external-extension route (chromium/patches/0013-blocking-pack.patch): blocking_pack_loader.cc names the CRX file and
// its version, and Chromium checks the file's signature against the pack's id, unpacks it and indexes its rules. The id is therefore the pin of the pack's key.
//
// Dormant: while kBlockingPackId is empty there is no pack. Nothing is registered, fetched or hidden, and the blocker in the app (content_blocking/) does all the
// work. A test copy (never the release identity) may name a throwaway id with --crescent-blocking-pack-id.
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

// Where the browser looks for the pack's signed description, and who may have signed it (blocking_pack_service.cc). Without a key nothing is fetched.
struct BlockingPackKeyText {
  const char* key_id;
  const char* public_key;  // canonical base64 of the 32-byte Ed25519 key
};
inline constexpr BlockingPackKeyText kBlockingPackKey{"", ""};

// The id the pack's public key gives. Empty until the owner has published the pack and created its key.
inline constexpr char kBlockingPackId[] = "";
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

// What the state file says (blocking). A file that is not there, or is not a record, is an empty record: this computer never had a pack. One that cannot be read just now is
// nothing at all: it may hold a sequence that must not be forgotten, or a pack that must not be taken away, so whoever asked changes nothing and asks again later.
std::optional<blocking_pack::Record> ReadBlockingPackRecord(const base::FilePath& directory);

// Which pack Profiles are to have. `read` false: not known just now.
struct BlockingPackSelection {
  bool read = false;
  std::optional<BlockingPackFile> file;  // none: no pack
};
BlockingPackSelection ReadBlockingPackSelection(const base::FilePath& directory);

// Is this a pack Chromium will take: signed by the key our id stands for, and of this version? Chromium checks the same when it installs the file, in each Profile and long
// after the file took the place of the last good one; so it is asked first.
bool IsUsableBlockingPack(const base::FilePath& crx, const std::string& version);

// The state file was changed while the browser runs: every Profile's loader reads it again. On the UI thread.
base::CallbackListSubscription SubscribeToBlockingPackChanges(base::RepeatingClosure on_change);
void NotifyBlockingPackChanged();

}  // namespace crescent
