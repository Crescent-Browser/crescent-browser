// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/browser_import_files.h"
#include "crescent/browser_import.h"
#include "crescent/import_sources.h"
#include "crescent/moz_lz4.h"
#include "crescent/chromium_session_import.h"
#include "crescent/source_safe_storage.h"
#include "crescent/login_import.h"
#include "base/json/json_writer.h"
#include "base/base64.h"
#include <algorithm>
#include <array>
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/json/string_escape.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "crypto/hash.h"
#include "third_party/boringssl/src/include/openssl/md5.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "base/containers/span.h"
#if BUILDFLAG(IS_POSIX)
#include "base/files/scoped_file.h"
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#endif
namespace crescent {
namespace {
constexpr size_t kFileLimit=64*1024*1024, kSnapshotLimit=kImportSnapshotTransportLimit;
// The key of a Profile kept in the data folder itself.
constexpr char kRootProfileKey[]="Default";
base::File OpenNoLinks(const base::FilePath& path) {
#if BUILDFLAG(IS_POSIX)
  // Anchor every component by descriptor; checking IsLink and then reopening
  // a pathname alone leaves a directory-swap/symlink race.
  base::ScopedFD directory(open("/",O_RDONLY|O_DIRECTORY|O_CLOEXEC));
  const auto components=path.GetComponents();
  for(size_t i=1;i<components.size();++i) {
    if(!directory.is_valid() || components[i]=="..") return base::File();
    base::ScopedFD next(openat(directory.get(),components[i].c_str(),
        O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK|(i+1<components.size()?O_DIRECTORY:0)));
    directory=std::move(next);
  }
  return base::File(directory.release());
#else
  return base::File(path,base::File::FLAG_OPEN|base::File::FLAG_READ);
#endif
}
bool Linked(const base::FilePath& path) {
  for(auto p=path; p!=p.DirName(); p=p.DirName()) if(base::IsLink(p)) return true;
  return false;
}
bool Locked(const base::FilePath& path) {
  for(const char* name:{"SingletonLock","SingletonCookie","parent.lock"}) {
    const auto p=path.AppendASCII(name);
    if(base::PathExists(p) || base::IsLink(p)) return true;
  }
  // A regular LevelDB LOCK file persists after exit (case-insensitive macOS
  // also resolves "lock" to "LOCK"). Only Gecko’s symlink form is a process lock.
  if(base::IsLink(path.AppendASCII("lock"))) return true;
  const auto parent=path.AppendASCII(".parentlock");
  if(base::PathExists(parent) || base::IsLink(parent)) {
#if BUILDFLAG(IS_POSIX)
    auto file=OpenNoLinks(parent);
    if(!file.IsValid()) return true;
    struct flock probe={}; probe.l_type=F_WRLCK; probe.l_whence=SEEK_SET;
    // Query only: never create/truncate/acquire a lock on source data.
    if(fcntl(file.GetPlatformFile(),F_GETLK,&probe)==-1 || probe.l_type!=F_UNLCK) return true;
#else
    return true;  // Platform-specific Gecko lock probe not implemented yet.
#endif
  }
  return false;
}
std::string Quote(const std::string& s) { return base::GetQuotedJSONString(s); }

// Chromium's encrypted copies of a Profile's bookmarks and session files.
constexpr char kEncryptedBookmarks[]="EncryptedBookmarks2";
constexpr char kEncryptedAccountBookmarks[]="EncryptedAccountBookmarks2";
constexpr char kEncryptedSessions[]="Sessions_Encrypted";
// While a browser writes both copies they change within moments of each
// other; a plain copy this far behind is left over from before it stopped.
constexpr base::TimeDelta kStalePlainCopy=base::Minutes(1);

base::Time Modified(const base::FilePath& path) {
  base::File::Info info;
  return base::GetFileInfo(path,&info) ? info.last_modified : base::Time();
}
base::FilePath LatestSession(const base::FilePath& folder) {
  if(Linked(folder) || !base::DirectoryExists(folder)) return base::FilePath();
  std::vector<base::FilePath> sessions;
  base::FileEnumerator files(folder,false,base::FileEnumerator::FILES,FILE_PATH_LITERAL("Session_*"));
  for(auto f=files.Next();!f.empty();f=files.Next()) sessions.push_back(f);
  std::sort(sessions.begin(),sessions.end());
  return sessions.empty() ? base::FilePath() : sessions.back();
}
// One of a Profile's files: the plain copy when there is one, and the
// encrypted copy when it should be read first (the browser keeps only that,
// or the plain copy is stale). The plain copy stays the fallback when the
// encrypted one can't be decrypted.
struct PlainOrEncrypted {
  base::FilePath plain, encrypted;
};
// A linked file counts as there, so that reading it refuses the import.
bool Present(const base::FilePath& path) {
  return !path.empty() && (base::PathExists(path) || base::IsLink(path));
}
PlainOrEncrypted Pick(const base::FilePath& plain,const base::FilePath& encrypted,bool can_decrypt) {
  PlainOrEncrypted out;
  if(Present(plain)) out.plain=plain;
  if(can_decrypt && Present(encrypted) &&
      (out.plain.empty() || Modified(encrypted)>Modified(out.plain)+kStalePlainCopy))
    out.encrypted=encrypted;
  return out;
}
// The files to read for a Chromium Profile. Existence and times only;
// nothing is opened. Sessions only for the Chromium family: Arc's tabs come
// from its sidebar file.
struct ProfileFiles {
  PlainOrEncrypted bookmarks, account_bookmarks, session;
  bool NeedsKey() const {
    return !bookmarks.encrypted.empty() || !account_bookmarks.encrypted.empty() || !session.encrypted.empty();
  }
};
ProfileFiles PickProfileFiles(const base::FilePath& profile,bool can_decrypt,bool sessions) {
  ProfileFiles files;
  files.bookmarks=Pick(profile.AppendASCII("Bookmarks"),profile.AppendASCII(kEncryptedBookmarks),can_decrypt);
  // Chrome keeps bookmarks saved to the person's account apart.
  files.account_bookmarks=Pick(profile.AppendASCII("AccountBookmarks"),
                               profile.AppendASCII(kEncryptedAccountBookmarks),can_decrypt);
  if(sessions)
    files.session=Pick(LatestSession(profile.AppendASCII("Sessions")),
                       LatestSession(profile.AppendASCII(kEncryptedSessions)),can_decrypt);
  return files;
}
// Decrypted bookmarks are embedded in the snapshot as JSON, so a wrong key's
// garbage must not get through: an object of valid UTF-8, or nothing.
bool LooksLikeJsonObject(std::string_view text) {
  const auto trimmed=base::TrimWhitespaceASCII(text,base::TRIM_ALL);
  return trimmed.size()>=2 && trimmed.front()=='{' && trimmed.back()=='}' && base::IsStringUTF8(trimmed);
}
// The data folder holding a source's Profiles.
base::FilePath ProfilesRoot(const base::FilePath& selected,const ImportSourceInfo& source) {
  auto root=selected;
  if(source.family==ImportFamily::kGecko && base::DirectoryExists(root.AppendASCII("Profiles"))) root=root.AppendASCII("Profiles");
  if(source.family==ImportFamily::kArc && base::DirectoryExists(root.AppendASCII("User Data"))) root=root.AppendASCII("User Data");
  return root;
}
// Opera's older layout keeps its only Profile in the data folder itself; a
// "Default" Profile, when there is one, is the current one.
bool RootIsProfile(const base::FilePath& root,const ImportSourceInfo& source) {
  return source.profile_in_root && base::PathExists(root.AppendASCII("Preferences")) &&
         !base::PathExists(root.AppendASCII(kRootProfileKey).AppendASCII("Preferences"));
}
// The folders that may hold a source's Profiles, as (Profile key, folder),
// sorted: Guest, System and hidden folders are left out. The caller checks
// each for links and for its Preferences file.
std::vector<std::pair<std::string,base::FilePath>> ProfileCandidates(const base::FilePath& root,
                                                                    const ImportSourceInfo& source) {
  std::vector<std::pair<std::string,base::FilePath>> candidates;
  if(source.family==ImportFamily::kGecko && base::PathExists(root.AppendASCII("prefs.js"))) {
    candidates.emplace_back(root.BaseName().AsUTF8Unsafe(),root);
    return candidates;
  }
  base::FileEnumerator dirs(root,false,base::FileEnumerator::DIRECTORIES);
  for(auto path=dirs.Next();!path.empty();path=dirs.Next()) {
    const auto key=path.BaseName().AsUTF8Unsafe();
    if(key.starts_with(".") || key=="Guest Profile" || key=="System Profile") continue;
    candidates.emplace_back(key,path);
  }
  if(RootIsProfile(root,source)) candidates.emplace_back(kRootProfileKey,root);
  std::sort(candidates.begin(),candidates.end());
  return candidates;
}
}
bool SourceNeedsKey(const base::FilePath& selected,const std::string& browser) {
  const auto* source=FindImportSource(browser);
  if(!source || source->safe_storage.empty() || !selected.IsAbsolute() || selected.ReferencesParent() ||
      Linked(selected)) return false;
  const auto root=ProfilesRoot(selected,*source);
  if(Linked(root)) return false;
  // The Profiles the read would read, in its order and up to its limit.
  size_t profiles=0;
  for(const auto& [key,profile]:ProfileCandidates(root,*source)) {
    if(Linked(profile) || !base::PathExists(profile.AppendASCII("Preferences"))) continue;
    if(++profiles>256) break;
    if(PickProfileFiles(profile,true,source->family==ImportFamily::kChromium).NeedsKey()) return true;
  }
  return false;
}
ImportSnapshotBytes ReadBrowserImportSnapshot(const base::FilePath& selected,
                                              const std::string& browser,
                                              scoped_refptr<SourceSafeStorage> shared_key) {
  ImportSnapshotBytes out;
  const auto* source=FindImportSource(browser);
  if(!source) {out.error="Crescent can't import from that browser.";return out;}
  if(source->file) {
    if(!selected.IsAbsolute() || selected.ReferencesParent() || Linked(selected) || base::DirectoryExists(selected) ||
        !base::PathExists(selected)) {
      out.error="Choose the file Export Crescent Data wrote; linked files and folders are not supported."; return out;
    }
  } else if(!selected.IsAbsolute() || selected.ReferencesParent() || Linked(selected) || !base::DirectoryExists(selected)) {
    out.error="Choose a real browser data folder; linked folders are not supported."; return out;
  }
  const bool gecko=source->family==ImportFamily::kGecko;
  const bool arc=source->family==ImportFamily::kArc;
  if((gecko && Linked(selected.AppendASCII("Profiles"))) ||
      (arc && Linked(selected.AppendASCII("User Data")))) {
    out.error="Linked browser data roots are not supported.";return out;
  }
  const auto root=ProfilesRoot(selected,*source);
  if(Linked(root)) {out.error="Linked browser data roots are not supported.";return out;}
  // A running source is fine: Arc/Chromium/Gecko replace their JSON files
  // atomically and append to session files; import only reads. Locks are
  // reported in the preview, never removed.
  out.source_running=Locked(selected) || Locked(root);
  out.instance=ImportUUID(selected.AsUTF8Unsafe()+"/"+browser);
  // Asks the Keychain only if a Profile's files are encrypted-only.
  if(!shared_key || shared_key->account()!=source->safe_storage)
    shared_key=base::MakeRefCounted<SourceSafeStorage>(source->safe_storage);
  SourceSafeStorage& safe_storage=*shared_key;
  size_t bytes=0;
  auto read=[&](const base::FilePath& path)->std::string {
    if(Linked(path)) {out.error="Linked source files are not supported. Nothing imported.";return "null";}
    if(!base::PathExists(path)) return "null";
    base::File::Info before,after;
    std::string text;
    auto file=OpenNoLinks(path);
#if BUILDFLAG(IS_POSIX)
    struct stat status={};
    if(!file.IsValid() || fstat(file.GetPlatformFile(),&status)!=0 || !S_ISREG(status.st_mode)) {
      out.error="Source input must be a regular file. Nothing imported.";return "null";
    }
#endif
    if(Linked(path) || !file.IsValid() || !file.GetInfo(&before) || before.is_directory ||
        before.size<0 || before.size>static_cast<int64_t>(kFileLimit)) {
      out.error="A source file is linked, unreadable or larger than 64 MB. Nothing has been imported.";
      return "null";
    }
    // A running source may replace or append while we read: retry a few
    // times for a consistent copy, then keep the last complete read.
    for(int attempt=0;attempt<3;++attempt) {
      if(attempt>0) {
        file=OpenNoLinks(path);
        if(!file.IsValid() || !file.GetInfo(&before) || before.size<0 ||
            before.size>static_cast<int64_t>(kFileLimit)) break;
      }
      text.resize(static_cast<size_t>(before.size));
      if(!file.ReadAtCurrentPosAndCheck(base::as_writable_byte_span(text)) || !file.GetInfo(&after)) {
        text.clear(); continue;
      }
      if(before.size==after.size && before.last_modified==after.last_modified) break;
    }
    if(text.size()!=static_cast<size_t>(before.size) || bytes+text.size()>kSnapshotLimit) {
      out.error="A source file could not be read consistently or exceeds the capture budget. Nothing has been imported.";
      return "null";
    }
    bytes+=text.size();
    return text.empty() ? "null" : text;
  };
  if(source->file) {
    // One file the person chose (a Crescent export). It travels encoded, so
    // its text can't add to the snapshot around it; the sandboxed parser
    // decodes and reads it, and it names the Profile itself.
    const auto text=read(selected);
    if(out.error.empty() && text=="null") out.error="That file is empty. Choose the file Export Crescent Data wrote.";
    if(!out.error.empty()) return out;
    std::string json="{\"browser\":"+Quote(browser)+",\"crescent_export_bytes\":"+Quote(base::Base64Encode(text))+
        ",\"profiles\":[{\"key\":\"export\"}]}";
    if(json.size()>kImportSnapshotTransportLimit)
      out.error="This file is larger than one import can carry (128 MB). Nothing has been imported.";
    else out.json=std::move(json);
    return out;
  }
  std::string json="{\"browser\":"+Quote(browser)+",\"local_state\":"+read(root.AppendASCII("Local State"));
  if(arc) json+=",\"arc\":"+read(selected.AppendASCII("StorableSidebar.json"));
  json+=",\"profiles\":[";
  bool first=true; size_t profiles=0;
  for(const auto& [key,path]:ProfileCandidates(root,*source)) {
    if(Linked(path)) {
      if(base::PathExists(path.AppendASCII(gecko?"prefs.js":"Preferences"))) out.error="A source Profile is linked outside its data folder. Nothing imported.";
      continue;
    }
    if(!base::PathExists(path.AppendASCII(gecko?"prefs.js":"Preferences"))) continue;
    if(++profiles>256) {out.error="More than 256 source Profiles; choose a smaller explicit source snapshot.";break;}
    if(!first) json+=",";
    first=false;
    std::string encoded_session;
    if(gecko) {
      for(const char* filename:{"zen-sessions.jsonlz4","sessionstore.jsonlz4"}) {
        if(!base::PathExists(path.AppendASCII(filename)) && !Linked(path.AppendASCII(filename))) continue;
        encoded_session=base::Base64Encode(read(path.AppendASCII(filename)));
        break;
      }
    }
    std::string encoded_chromium;
    bool session_truncated=false;
    std::string bookmarks="null",account_bookmarks="null";
    bool bookmarks_locked=false;
    std::vector<std::string> older_copies;
    if(!gecko) {
      if(Linked(path.AppendASCII("Sessions")) || Linked(path.AppendASCII(kEncryptedSessions))) {
        out.error="Linked session folders are not supported. Nothing imported.";break;
      }
      const auto files=PickProfileFiles(path,!source->safe_storage.empty(),source->family==ImportFamily::kChromium);
      // A file read from its encrypted copy when that decrypts, else from its
      // plain copy (perhaps older), else not at all.
      auto bookmarks_from=[&](const PlainOrEncrypted& file,const char* name)->std::string {
        if(!file.encrypted.empty()) {
          const auto bytes=read(file.encrypted);
          if(!out.error.empty()) return "null";
          auto plain=bytes=="null"?std::nullopt:safe_storage.Decrypt(base::as_byte_span(bytes));
          if(plain && LooksLikeJsonObject(*plain)) return std::move(*plain);
          if(file.plain.empty()) {bookmarks_locked=true;return "null";}
          older_copies.push_back(name);
        }
        return file.plain.empty() ? "null" : read(file.plain);
      };
      bookmarks=bookmarks_from(files.bookmarks,"bookmarks");
      account_bookmarks=bookmarks_from(files.account_bookmarks,"account_bookmarks");
      std::string session;
      if(!files.session.encrypted.empty()) {
        session=read(files.session.encrypted);
        if(session!="null") {
          if(auto decrypted=DecryptChromiumSession(session,safe_storage)) {
            session=std::move(decrypted->plain);
            session_truncated=decrypted->truncated;
          } else if(!files.session.plain.empty()) {
            older_copies.push_back("session");
            session=read(files.session.plain);
          }
          // Otherwise left encrypted: the parser reports it.
        }
      } else if(!files.session.plain.empty()) {
        session=read(files.session.plain);
      }
      if(!session.empty() && session!="null") encoded_chromium=base::Base64Encode(session);
    } else {
      bookmarks=read(path.AppendASCII("Bookmarks"));
    }
    const bool opaque_store=!source->opaque_tab_store.empty() &&
        base::PathExists(path.AppendASCII(source->opaque_tab_store));
    json+="{\"key\":"+Quote(key)+",\"opaque_tab_store\":"+(opaque_store?"true":"false");
    if(!encoded_session.empty()) json+=",\"gecko_session_bytes\":"+Quote(encoded_session);
    if(!encoded_chromium.empty()) json+=",\"chromium_session_bytes\":"+Quote(encoded_chromium);
    if(session_truncated) json+=",\"chromium_session_truncated\":true";
    if(bookmarks_locked) json+=",\"bookmarks_locked\":true";
    if(!older_copies.empty()) {
      json+=",\"older_copies\":[";
      for(size_t i=0;i<older_copies.size();++i) json+=(i?",":"")+Quote(older_copies[i]);
      json+="]";
    }
    if(account_bookmarks!="null") json+=",\"account_bookmarks\":"+account_bookmarks;
    json+=",\"bookmarks\":"+bookmarks+
        ",\"preferences\":"+read(path.AppendASCII("Preferences"))+
        ",\"secure_preferences\":"+read(path.AppendASCII("Secure Preferences"))+"}";
  }
  json+="]}";
  if(profiles==0 && !base::PathExists(root.AppendASCII("Local State")) && out.error.empty()) {
    // Usually the wrong folder, or another browser's: say which one is expected.
    out.error="No "+std::string(source->name)+" Profiles in that folder. Choose "+std::string(source->name)+
        "'s data folder, usually ~/Library/Application Support/"+std::string(source->folder)+".";
  }
  // Raw reads are budgeted above; encoded session files grow by a third, so
  // check what is actually sent.
  if(out.error.empty() && json.size()>kImportSnapshotTransportLimit)
    out.error="This source is larger than one import can carry (128 MB). Nothing has been imported.";
  if(out.error.empty()) out.json=std::move(json);
  return out;
}
namespace {
// A source Profile's folder for a by-name file read (Favicons, Login Data), or
// empty when the request is not one Crescent makes.
base::FilePath SourceProfileFolder(const base::FilePath& selected,const ImportSourceInfo& source,
                                   const std::string& profile_key) {
  if(!selected.IsAbsolute() || selected.ReferencesParent() || Linked(selected) || profile_key.empty() ||
      profile_key.find('/')!=std::string::npos || profile_key.starts_with(".")) return base::FilePath();
  const auto root=ProfilesRoot(selected,source);
  // The older single-Profile layout (see RootIsProfile).
  if(profile_key==kRootProfileKey && RootIsProfile(root,source)) return root;
  return root.AppendASCII(profile_key);
}
// A source's SQLite database file (Favicons, Login Data): regular, unlinked,
// at most `limit` bytes, read whole without opening it as a database. A
// browser that is running may be writing it: Chromium commits through a
// "-journal" file (TRUNCATE mode), which is empty between writes, so a copy
// is taken only while that is empty and the file didn't change during the
// read. After a few tries the file is left out and `busy` set. Empty when
// missing, linked, over-large or busy.
std::string ReadDatabaseFile(const base::FilePath& path,size_t limit,bool* busy) {
  if(Linked(path) || !base::PathExists(path)) return std::string();
  const base::FilePath journal(path.value()+FILE_PATH_LITERAL("-journal"));
  auto writing=[&] {
    const auto size=base::GetFileSize(journal);
    return Linked(journal) || (size && *size>0);
  };
  for(int attempt=0;attempt<4;++attempt) {
    if(attempt>0) base::PlatformThread::Sleep(base::Milliseconds(250));
    if(writing()) continue;
    auto file=OpenNoLinks(path);
    base::File::Info before,after;
    if(!file.IsValid() || !file.GetInfo(&before) || before.is_directory || before.size<=0 ||
        before.size>static_cast<int64_t>(limit)) return std::string();
#if BUILDFLAG(IS_POSIX)
    struct stat status={};
    if(fstat(file.GetPlatformFile(),&status)!=0 || !S_ISREG(status.st_mode)) return std::string();
#endif
    std::string bytes(static_cast<size_t>(before.size),'\0');
    if(!file.ReadAtCurrentPosAndCheck(base::as_writable_byte_span(bytes)) || !file.GetInfo(&after)) return std::string();
    if(before.size==after.size && before.last_modified==after.last_modified && !writing()) return bytes;
  }
  if(busy) *busy=true;
  return std::string();
}
}  // namespace
LoginDataFiles::LoginDataFiles()=default;
LoginDataFiles::LoginDataFiles(LoginDataFiles&&)=default;
LoginDataFiles& LoginDataFiles::operator=(LoginDataFiles&&)=default;
LoginDataFiles::~LoginDataFiles()=default;
LoginDataFiles ReadSourceLoginData(const base::FilePath& selected,const std::string& browser,
                                   const std::string& profile_key) {
  LoginDataFiles out;
  const auto* source=FindImportSource(browser);
  if(!source || source->family==ImportFamily::kGecko || source->safe_storage.empty()) return out;
  const auto profile=SourceProfileFolder(selected,*source,profile_key);
  if(profile.empty()) return out;
  for(const char* name:{"Login Data","Login Data For Account"}) {
    auto bytes=ReadDatabaseFile(profile.AppendASCII(name),kMaxLoginDatabaseBytes,&out.busy);
    if(!bytes.empty()) out.databases.push_back(std::move(bytes));
  }
  return out;
}
std::string ReadSourceFavicons(const base::FilePath& selected, const std::string& browser,
                               const std::string& profile_key) {
  const auto* source=FindImportSource(browser);
  if(!source || !source->favicons) return std::string();
  const auto profile=SourceProfileFolder(selected,*source,profile_key);
  if(profile.empty()) return std::string();
  return ReadDatabaseFile(profile.AppendASCII("Favicons"),96*1024*1024,nullptr);
}
SourcePageIcons::SourcePageIcons()=default;
SourcePageIcons::SourcePageIcons(SourcePageIcons&&)=default;
SourcePageIcons& SourcePageIcons::operator=(SourcePageIcons&&)=default;
SourcePageIcons::~SourcePageIcons()=default;
SourcePageIcons ReadSourcePageIcons(const base::FilePath& selected,const std::string& browser,const std::string& profile_key,
                                    const std::vector<std::pair<std::string,std::string>>& pages) {
  // What the parser looks at (favicon_import.h); a picture is a few kilobytes.
  constexpr int64_t kMaxPicture=256*1024;
  constexpr size_t kMaxPictures=4096,kMaxPictureBytes=32u*1024*1024;
  SourcePageIcons out;
  const auto* source=FindImportSource(browser);
  if(source && source->family==ImportFamily::kArc && selected.IsAbsolute() && !selected.ReferencesParent() && !Linked(selected)) {
    const auto folder=selected.AppendASCII("SidebarItemsFaviconCache");
    size_t bytes=0;
    if(!Linked(folder) && base::DirectoryExists(folder)) for(const auto& [item,page]:pages) {
      if(item.empty() || page.empty() || out.picture_of.contains(page)) continue;
      std::array<uint8_t,MD5_DIGEST_LENGTH> name;
      MD5(reinterpret_cast<const uint8_t*>(item.data()),item.size(),name.data());
      auto file=OpenNoLinks(folder.AppendASCII(base::ToLowerASCII(base::HexEncode(name))));
      base::File::Info info;
      if(!file.IsValid() || !file.GetInfo(&info) || info.is_directory || info.size<=0 || info.size>kMaxPicture) continue;
#if BUILDFLAG(IS_POSIX)
      struct stat status={};
      if(fstat(file.GetPlatformFile(),&status)!=0 || !S_ISREG(status.st_mode)) continue;
#endif
      std::string picture(static_cast<size_t>(info.size),'\0');
      if(!file.ReadAtCurrentPosAndCheck(base::as_writable_byte_span(picture))) continue;
      const std::string id=base::ToLowerASCII(base::HexEncode(crypto::hash::Sha256(picture)));
      if(!out.pictures.contains(id)) {
        if(out.pictures.size()>=kMaxPictures || bytes+picture.size()>kMaxPictureBytes) break;
        bytes+=picture.size();
        out.pictures.emplace(id,std::move(picture));
      }
      out.picture_of.emplace(page,id);
    }
  }
  out.database=ReadSourceFavicons(selected,browser,profile_key);
  return out;
}
}
