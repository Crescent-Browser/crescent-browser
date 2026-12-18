// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/program_files.h"

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/environment.h"
#include "base/files/file_util.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_POSIX)
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "base/files/file.h"
#include "base/files/scoped_file.h"
#include "base/posix/eintr_wrapper.h"
#endif

#if BUILDFLAG(IS_MAC)
#include <membership.h>
#include <sys/acl.h>
#endif

namespace crescent {

std::string HookPathText(const base::FilePath& path) {
#if BUILDFLAG(IS_POSIX)
  return path.value();
#else
  return path.AsUTF8Unsafe();
#endif
}

std::map<std::string, std::string> InheritedBrowserEnvironment() {
  std::map<std::string, std::string> values;
  std::unique_ptr<base::Environment> environment = base::Environment::Create();
  auto read = [&](const std::string& name) {
    if (auto value = environment->GetVar(name)) values.emplace(name, *value);
  };
  for (const char* name : config::kInheritedHookEnvironment) read(name);
  for (const char* name : config::kInheritedLinuxHookEnvironment) read(name);  // which of them a hook gets is the rules' choice
  return values;
}

#if BUILDFLAG(IS_POSIX)
namespace {

// Whether the access list of `path` (of the link itself when `link`) lets anyone but `owner` change it or what is in it. On Linux a POSIX access list shows in
// the group's permission bits, which are checked anyway.
bool AclLetsOthersWrite(const base::FilePath& path, uint32_t owner, bool link) {
#if BUILDFLAG(IS_MAC)
  acl_t acl = link ? acl_get_link_np(path.value().c_str(), ACL_TYPE_EXTENDED) : acl_get_file(path.value().c_str(), ACL_TYPE_EXTENDED);
  // ENOENT: it has none. Any other failure to read it counts against it.
  if (!acl) return errno != ENOENT && errno != ENOTSUP && errno != EOPNOTSUPP;
  bool open_to_others = false;
  acl_entry_t entry;
  for (int which = ACL_FIRST_ENTRY; !open_to_others && acl_get_entry(acl, which, &entry) == 0; which = ACL_NEXT_ENTRY) {
    acl_tag_t tag;
    acl_flagset_t flags;
    acl_permset_t permissions;
    if (acl_get_tag_type(entry, &tag) != 0 || tag != ACL_EXTENDED_ALLOW) continue;
    // An entry only handed down to what is made inside says nothing about this one.
    if (acl_get_flagset_np(entry, &flags) == 0 && acl_get_flag_np(flags, ACL_ENTRY_ONLY_INHERIT) == 1) continue;
    if (acl_get_permset(entry, &permissions) != 0) {
      open_to_others = true;
      break;
    }
    bool writes = false;
    // The first two are "add a file" and "add a folder" on a folder; the last two would let their holder give themselves the rest.
    for (acl_perm_t permission : {ACL_WRITE_DATA, ACL_APPEND_DATA, ACL_DELETE, ACL_DELETE_CHILD, ACL_WRITE_SECURITY, ACL_CHANGE_OWNER}) {
      writes = writes || acl_get_perm_np(permissions, permission) == 1;
    }
    if (!writes) continue;
    void* who = acl_get_qualifier(entry);
    id_t id = 0;
    int type = 0;
    const bool is_owner = who && mbr_uuid_to_id(static_cast<const unsigned char*>(who), &id, &type) == 0 && type == ID_TYPE_UID && id == owner;
    if (who) acl_free(who);
    open_to_others = !is_owner;
  }
  acl_free(acl);
  return open_to_others;
#else
  return false;
#endif
}

}  // namespace

// `folder` and every folder above it, both as the path names them and as they really are (a link on the way is looked at where it goes).
void AddFolderChain(const base::FilePath& folder, std::vector<config::HookFolderFacts>* chain) {
  auto walk = [chain](base::FilePath path) {
    while (true) {
      config::HookFolderFacts facts;
      facts.path = HookPathText(path);
      base::stat_wrapper_t info;
      if (base::File::Stat(path, &info) == 0) {
        facts.owner = info.st_uid;
        facts.mode = static_cast<uint32_t>(info.st_mode & 07777);
        facts.acl_writable = AclLetsOthersWrite(path, facts.owner, /*link=*/false);
      } else {
        facts.owner = static_cast<uint32_t>(-1);  // what cannot be looked at is nobody's we know
      }
      chain->push_back(std::move(facts));
      const base::FilePath parent = path.DirName();
      if (parent == path) return;
      path = parent;
    }
  };
  walk(folder);
  const base::FilePath real = base::MakeAbsoluteFilePath(folder);
  if (!real.empty() && real != folder) walk(real);
}

config::HookFileFacts GatherFileFacts(const base::FilePath& path, const std::vector<config::HookFolderFacts>& folders) {
  config::HookFileFacts facts;
  facts.folders = folders;
  base::stat_wrapper_t info;
  if (base::File::Lstat(path, &info) != 0) {
    facts.type = config::HookFileType::kUnreadable;
    return facts;
  }
  if (S_ISLNK(info.st_mode)) {
    facts.link = true;
    facts.acl_writable = AclLetsOthersWrite(path, info.st_uid, /*link=*/true);
    if (base::File::Stat(path, &info) != 0) {
      facts.type = config::HookFileType::kBrokenLink;
      return facts;
    }
    const base::FilePath target = base::MakeAbsoluteFilePath(path);
    if (target.empty()) {
      facts.type = config::HookFileType::kUnreadable;
      return facts;
    }
    // Whoever can write a folder above the target can swap the target.
    AddFolderChain(target.DirName(), &facts.folders);
  }
  facts.type = S_ISREG(info.st_mode) ? config::HookFileType::kRegular : S_ISDIR(info.st_mode) ? config::HookFileType::kFolder : config::HookFileType::kOther;
  facts.owner = info.st_uid;
  facts.mode = static_cast<uint32_t>(info.st_mode & 07777);
  if (facts.type == config::HookFileType::kOther) return facts;  // a pipe is never opened: it could wait for ever
  facts.acl_writable = facts.acl_writable || AclLetsOthersWrite(path, facts.owner, /*link=*/false);
  if (facts.type != config::HookFileType::kRegular) return facts;  // a folder has no first bytes; its access list counts (a bundle an `open` path starts)
  base::ScopedFD fd(HANDLE_EINTR(open(path.value().c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC)));
  facts.readable = fd.is_valid();
  char head[4];
  if (fd.is_valid()) {
    const ssize_t got = HANDLE_EINTR(read(fd.get(), head, sizeof(head)));
    if (got > 0) facts.head.assign(head, static_cast<size_t>(got));
  }
  return facts;
}

#else  // !BUILDFLAG(IS_POSIX)

void AddFolderChain(const base::FilePath&, std::vector<config::HookFolderFacts>*) {}

config::HookFileFacts GatherFileFacts(const base::FilePath&, const std::vector<config::HookFolderFacts>& folders) {
  config::HookFileFacts facts;
  facts.folders = folders;
  facts.type = config::HookFileType::kUnreadable;  // programs and hooks do not run here, so nothing is looked at
  return facts;
}

#endif  // BUILDFLAG(IS_POSIX)

config::HookFileFacts GatherFileFactsWithFolders(const base::FilePath& path) {
  std::vector<config::HookFolderFacts> folders;
  AddFolderChain(path.DirName(), &folders);
  return GatherFileFacts(path, folders);
}

}  // namespace crescent
