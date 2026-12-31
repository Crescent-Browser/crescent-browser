// Copyright 2026 Crescent Authors. MIT License.
// The update signing keys this browser pins, from release/update-signing-keys.json. Written by
// `python3 -B tools/update_pinned_keys_header.py --write`: do not edit it by hand. A test holds it to the JSON file and refuses any of the
// conformance vectors' throwaway keys.
#pragma once

namespace crescent::update {

struct PinnedKeyText {
  const char* key_id;
  const char* public_key;  // canonical base64 of the 32-byte key
  bool active;    // false: retired
  bool required;  // active, and no update is trusted without its signature
};
inline constexpr PinnedKeyText kPinnedKeyTexts[] = {
    {"crescent-update-key", "kcKj7EzPilA8h6E3zPd1yp3mqJFjVUHgpUrpuxq9Gs8=", true, false},
};

}  // namespace crescent::update
