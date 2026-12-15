// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include "base/files/file_path.h"
namespace crescent {
std::optional<size_t> ParseProfileSpaceCount(std::string_view preferences);
std::optional<size_t> ReadProfileSpaceCount(const base::FilePath& profile_path);
// "Not used" with something to show: the id of the Space whose deletion left the Profile with none (its Archive still lists that Space's pages under it), or "" when the Profile has Spaces, is unreadable, or never had one deleted.
std::string ParseRemovedSpaceOfEmptyProfile(std::string_view preferences);
std::string ReadRemovedSpaceOfEmptyProfile(const base::FilePath& profile_path);
}  // namespace crescent
