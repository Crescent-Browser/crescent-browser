// Copyright 2026 Crescent Authors. MIT License.
// Standard base64 with padding (RFC 4648, section 4). Pure, C++20, standard library only, no exceptions.
#pragma once

#include <string>
#include <string_view>

namespace crescent::config {

std::string EncodeBase64(std::string_view bytes);
// As base::Base64Decode reads it: no white space, no missing padding, at least one group. False for anything else. The unused bits of the last character are not looked
// at, so two texts can give the same bytes; a reader that takes one spelling only compares EncodeBase64 of the bytes with the text.
bool DecodeBase64(std::string_view text, std::string* out);

}  // namespace crescent::config
