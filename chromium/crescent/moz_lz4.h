// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <optional>
#include <string>
#include <string_view>
namespace crescent {
// Bounded Mozilla JSONLZ4 block decoder. No source library is loaded and no
// dictionaries/code from the source browser are executed.
std::optional<std::string> DecodeMozLz4(std::string_view bytes);
}
