// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/boost_write.h"

#include <utility>

#include "native/core/config/migrations.h"  // Sha256Hex

namespace crescent::config {

std::string NewBoostFileHeader() {
  return "# boost.toml\n"
         "# Crescent made this file because you switched this SuperBoost on or off. It holds only what you changed.\n"
         "# Without a \"sites\" line, the folder's name is the site. You can edit this file by hand; Crescent keeps your comments and layout.\n"
         "\n";
}

std::string BoostFileSeen(const std::optional<std::string>& text) { return text.has_value() ? Sha256Hex(*text) : std::string("none"); }

PreparedWrite PrepareBoostWrite(std::string_view id, const std::optional<std::string>& existing, std::string_view seen, const Path& path, const Value& value, Os os,
                                BoostSuffixCheck is_public_suffix) {
  const std::string label = "superboosts/" + std::string(id) + "/" + kBoostFileName;
  auto refuse = [](WriteStatus status, std::string message) {
    PreparedWrite out;
    out.status = status;
    out.message = std::move(message);
    return out;
  };
  if (!IsBoostId(id)) return refuse(WriteStatus::kEditRefused, "That is not a SuperBoost's folder name");
  if (existing.has_value() && existing->size() > kMaxBoostFileBytes) return refuse(WriteStatus::kRefusedTooLarge, label + " is larger than 64 KiB");

  // The switch is for the file it was shown from. A boost.toml that a sync tool has taken away for a moment must not be made anew with the defaults, which are wider.
  if (BoostFileSeen(existing) != seen) return refuse(WriteStatus::kFileChanged, label + " changed since it was shown; try again");

  const std::string base = existing.has_value() ? *existing : NewBoostFileHeader();
  PreparedWrite out = PrepareWrite(kBoostFileName, base, path, value);
  if (out.status != WriteStatus::kOk) {
    // PrepareWrite names the file alone; the person has more than one boost.
    if (!out.message.empty()) out.message = label + ": " + out.message;
    return out;
  }

  // The result must read as a clean boost.toml. A file with a mistake that keeps it from every page (an "enabled" in a table of its own, an unknown key) is left as it
  // is: the switch would change nothing, and the person is told why.
  const BoostFile before = ReadBoostFile(id, existing.has_value() ? std::optional<std::string_view>(*existing) : std::nullopt, os, is_public_suffix);
  const BoostFile after = ReadBoostFile(id, std::string_view(out.text), os, is_public_suffix);
  if (!after.ok) return refuse(WriteStatus::kEditRefused, label + ": " + after.error);
  if (after.sites.empty()) {
    return refuse(WriteStatus::kEditRefused, label + " would be for no page" + (after.warnings.empty() ? std::string() : ": " + after.warnings.front()));
  }
  if (after.warnings.size() + after.more_warnings > before.warnings.size() + before.more_warnings) {
    return refuse(WriteStatus::kEditRefused, label + " would no longer read cleanly: " + after.warnings.front());
  }
  return out;
}

}  // namespace crescent::config
