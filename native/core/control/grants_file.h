// Copyright 2026 Crescent Authors. MIT License.
// The "always" grants as the file on disk holds them where the system keeps a secret for Crescent (docs/plans/v0.2/cli-and-agents.md, section 2.6). The whole
// table is sealed with AES-256-GCM under a key that is never in the file: the browser keeps it in an item of its own in the macOS Keychain
// (chromium/crescent/control_grants_keychain.h). A file that was forged, changed, made with another key or for another data folder does not open, and an older
// copy that was put back is told apart by its number. No storage and no clock here; the browser reads and writes the bytes and hands in the crypto. ctest
// (crescent_control) tests it.
//
// The file: "CRESGRN1", the file's number (8 bytes, big endian), a nonce (12 bytes), then the sealed table and its tag. The label, the data folder and the
// first 16 bytes are authenticated beside the table.
//
// C++20, standard library and the other cores only. Nothing here throws.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "native/core/sync/crescent_sync.h"  // crescent_crypto

namespace crescent::control {

inline constexpr size_t kGrantsKeyBytes = 32;
// Far over what the table may be (capabilities.cc).
inline constexpr size_t kMaxGrantsFile = size_t{2} << 20;

// What the system keeps for one data folder.
struct GrantsKey {
  std::array<uint8_t, kGrantsKeyBytes> key{};
  uint64_t generation = 0;  // the number of the newest file written with it
};
// The one value the system keeps: a version byte, the key and the number.
std::string SerializeGrantsKey(const GrantsKey& key);
std::optional<GrantsKey> ParseGrantsKey(std::string_view bytes);

// The file that holds `table`, numbered key.generation, for the data folder `data_folder`. Nothing when it cannot be sealed.
std::optional<std::string> SealGrantsFile(const crescent_crypto& crypto, const GrantsKey& key, std::string_view data_folder, std::string_view table);

struct OpenedGrantsFile {
  enum class State {
    kRead,  // `table` is what was sealed
    kBad,   // it does not open: forged, changed, damaged, or made with another key or for another data folder
    kOld,   // it opens, but the system knows of a newer one: an earlier copy was put back
  };
  State state = State::kBad;
  std::string table;        // kRead only
  uint64_t generation = 0;  // the file's number, when it opened
};
OpenedGrantsFile OpenGrantsFile(const crescent_crypto& crypto, const GrantsKey& key, std::string_view data_folder, std::string_view bytes);

// Where the key comes from on a system that keeps one.
enum class GrantsKeeper {
  kKeychain,  // the system's own
  kMock,      // --use-mock-keychain, for tests: a fixed key, and nothing of the person's is touched
  kNone,      // no key at all, so nothing stored is used
};
// The switch gives a key that is written in the source, so the release never takes it: a program that started the release with it could seal its own list.
GrantsKeeper ChooseGrantsKeeper(bool mock_keychain, std::string_view bundle_id);

}  // namespace crescent::control
