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

// The folder, in the browser's user data directory, that holds the pack for every Profile, and the file in it that names the copy to install.
base::FilePath BlockingPackDirectory();
inline constexpr char kBlockingPackStateFile[] = "pack.json";

struct InstalledBlockingPack {
  base::FilePath crx;
  base::Version version;
};

// The parsed contents of the state file, `{"version": "2026.1223.1", "file": "pack-2026.1223.1.crx"}`: the file is a plain name inside `directory`. Nothing when it
// says anything else.
std::optional<InstalledBlockingPack> ParseBlockingPackState(const base::FilePath& directory, std::string_view json);

// Reads the state file (blocking). Nothing when there is no usable copy, its CRX file included: the pack is then not listed and Chromium removes an installed one.
std::optional<InstalledBlockingPack> ReadBlockingPackState(const base::FilePath& directory);

// The state file was changed while the browser runs: every Profile's loader reads it again. On the UI thread.
base::CallbackListSubscription SubscribeToBlockingPackChanges(base::RepeatingClosure on_change);
void NotifyBlockingPackChanged();

}  // namespace crescent
