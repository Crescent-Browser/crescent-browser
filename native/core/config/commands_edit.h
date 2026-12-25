// Copyright 2026 Crescent Authors. MIT License.
// Changing one entry of commands.jsonc and nothing else: text in, text out. Every byte outside the entry stays as the person wrote it (comments, blank lines, order,
// line ends, a byte order mark, a missing last newline), but for the one comma the change needs. README.md, "One entry of commands.jsonc", has the rules.
//
// The new text is parsed and must equal the old document plus exactly the change. A refusal gives no text; EditResult::reason says which rule it was.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <string_view>
#include <vector>

#include "native/core/config/toml.h"

namespace crescent::config {

// Gives the person's file this entry, an object with an `id` that starts with "user.": the one that has the id is written anew in its place (comments inside it are
// lost), else it goes behind the last one. A file without a list gets one, also in the place of a null. An entry that already reads so is left as it is (changed = false).
//
// The entry is read by ResolveCommands first, beside the entries of the file that its steps name, and one that is refused is not written (kBadValue, with the reader's
// words). A step that names a "user." or "crescent." entry which is not there is no reason to refuse: the entry may come later.
EditResult SetCommandEntry(std::string_view text, const Value& entry);

// Adds several entries behind the last one, in one step: the text that SetCommandEntry gives for one after the other, with the file parsed once and not once for each. Refused as
// a whole when one of their ids is there already (kNameTaken), and when the reader would not use every one of them in the file as it becomes.
EditResult AddCommandEntries(std::string_view text, const std::vector<Value>& entries);

// Removes the entry with this id, with the comment lines directly above it and the comment behind it on its last line. An id that no entry has is not an error
// (changed = false, reason kNotThere).
EditResult RemoveCommandEntry(std::string_view text, std::string_view id);

}  // namespace crescent::config
