// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/account_home.h"

#include <pwd.h>

#include <cerrno>
#include <cstddef>
#include <vector>

namespace crescent {

namespace {

constexpr size_t kMaxAccountBytes = 1024u * 1024;  // of one line of the system's list of users

}  // namespace

std::optional<std::string> AccountHome(uid_t user) {
  std::vector<char> buffer(1024);
  passwd entry;
  passwd* found = nullptr;
  int error = getpwuid_r(user, &entry, buffer.data(), buffer.size(), &found);
  while (error == ERANGE && buffer.size() < kMaxAccountBytes) {
    buffer.resize(buffer.size() * 2);
    error = getpwuid_r(user, &entry, buffer.data(), buffer.size(), &found);
  }
  if (error != 0 || !found || !found->pw_dir) return std::nullopt;
  const std::string home = found->pw_dir;
  if (!home.starts_with('/') || home.find_first_not_of('/') == std::string::npos) return std::nullopt;  // "/" is in every path, and says nothing
  return home;
}

}  // namespace crescent
