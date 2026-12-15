// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/import_persistence.h"
#include <algorithm>
#include "base/files/file_util.h"
#include "base/json/json_reader.h"
namespace crescent {
bool VerifyImportPreferences(const base::FilePath& file,
                             const base::DictValue& expected) {
  return VerifyPreferencesAndAbsent(file,expected,{});
}
bool VerifyPreferencesAndAbsent(const base::FilePath& file,
                                const base::DictValue& expected,
                                const std::vector<std::string>& absent) {
  std::string bytes;
  if((expected.empty() && absent.empty()) || !base::ReadFileToStringWithMaxSize(file,&bytes,128*1024*1024)) return false;
  const auto parsed=base::JSONReader::Read(bytes,base::JSON_PARSE_RFC);
  if(!parsed || !parsed->is_dict()) return false;
  for(const auto item:expected) {
    const auto* actual=parsed->GetDict().FindByDottedPath(item.first);
    if(!actual || *actual!=item.second) return false;
  }
  for(const auto& path:absent) {
    if(parsed->GetDict().FindByDottedPath(path)) return false;
  }
  return true;
}
bool ScrubLegacyLoginRecords(base::DictValue* record) {
  if(!record) return false;
  int named=0;
  bool changed=false;
  if(const auto* entries=record->FindList("login_keys")) {named+=static_cast<int>(entries->size());changed=true;}
  if(const auto unverified=record->FindInt("logins_unverified")) {named+=std::max(0,*unverified);changed=true;}
  if(record->Find("login_key")) changed=true;
  if(!changed) return false;
  record->Remove("login_keys");
  record->Remove("logins_unverified");
  record->Remove("login_key");
  if(named>0) record->Set(kLoginsAddedField,record->FindInt(kLoginsAddedField).value_or(0)+named);
  return true;
}
bool VerifyProfileNameInLocalState(const base::FilePath& local_state_file,
                                   const std::string& folder,
                                   const std::string& name,
                                   bool is_default) {
  std::string bytes;
  if(!base::ReadFileToStringWithMaxSize(local_state_file,&bytes,128*1024*1024)) return false;
  const auto parsed=base::JSONReader::Read(bytes,base::JSON_PARSE_RFC);
  if(!parsed || !parsed->is_dict()) return false;
  const auto* profile=parsed->GetDict().FindDict("profile");
  const auto* cache=profile?profile->FindDict("info_cache"):nullptr;
  const auto* entry=cache?cache->FindDict(folder):nullptr;
  if(!entry) return false;
  const auto* stored_name=entry->FindString("name");
  const auto stored_default=entry->FindBool("is_using_default_name");
  return stored_name && *stored_name==name && stored_default && *stored_default==is_default;
}
}
