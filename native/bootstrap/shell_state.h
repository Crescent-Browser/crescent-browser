#pragma once
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

namespace crescent {
// A failed load makes this session read-only. Recovery is an explicit, offline
// operation followed by a restart; neither the original nor its backup rotates.
class ShellState {
 public:
  template <class Parse>
  bool Load(const std::filesystem::path& directory, Parse parse) {
    writable_ = false;
    const auto path = directory / "state.json";
    if (!std::filesystem::exists(path)) {
      writable_ = true;
      return true;
    }
    std::ifstream input(path, std::ios::binary);
    if (!input)
      return false;
    std::string text((std::istreambuf_iterator<char>(input)), {});
    if (input.bad() || !parse(text))
      return false;
    writable_ = true;
    return true;
  }

  bool writable() const { return writable_; }

  bool Save(const std::filesystem::path& directory, const std::string& json) {
    if (!writable_)
      return false;
    const auto temp = directory / "state.json.tmp";
    const auto dest = directory / "state.json";
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out << json;
    out.flush();
    if (!out)
      throw std::runtime_error("write failed");
    out.close();
    if (!out)
      throw std::runtime_error("close failed");
    if (std::filesystem::exists(dest))
      std::filesystem::copy_file(dest, directory / "state.json.backup",
                                 std::filesystem::copy_options::overwrite_existing);
    std::filesystem::rename(temp, dest);
    return true;
  }

 private:
  bool writable_ = false;
};
}  // namespace crescent
