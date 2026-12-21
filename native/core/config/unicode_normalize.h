// Copyright 2026 Crescent Authors. MIT License.
// Unicode normalization of UTF-8 text (UAX 15: NFC and NFD) and the key that finds two names which differ only by case, for the file names of a code item
// (code_item.h). The tables are normalization_table.h, generated from the Unicode data of the same version as the case folding (case_fold.h).
// Pure, C++20, standard library only, no exceptions.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace crescent::config {

// The canonical combining class of a code point: 0 for a starter.
uint8_t CanonicalCombiningClass(uint32_t code);

// Normalization Form D and Form C. None for text that is not valid UTF-8. The time is that of a sort of the text's combining marks, so a caller with text from
// outside limits its length first.
std::optional<std::string> ToNfd(std::string_view text);
std::optional<std::string> ToNfc(std::string_view text);
// Whether `text` is valid UTF-8 that is already in Form C.
bool IsNfc(std::string_view text);

// Whether the code point has the Default_Ignorable_Code_Point property: soft hyphen, joiners and the other format characters, bidirectional controls, variation
// selectors, fillers and tags, which a reader does not see in a name. (Every Bidi_Control character has it.)
bool IsDefaultIgnorable(uint32_t code);
// The first default ignorable code point of `text`, or none when it has none or is not valid UTF-8.
std::optional<uint32_t> FirstDefaultIgnorable(std::string_view text);

// NFD(full case folding(NFD(text))), Unicode's canonical caseless matching (chapter 3, D145): equal keys are names that differ only by case, or by how an
// accented letter is put together, and so would be one file on a file system that ignores case. None for text that is not valid UTF-8.
std::optional<std::string> CaselessKey(std::string_view text);

}  // namespace crescent::config
