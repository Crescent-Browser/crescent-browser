// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/browser_import.h"
#include "crescent/chromium_session_import.h"
#include "crescent/moz_lz4.h"
#include "base/base64.h"
#include "base/json/json_reader.h"
namespace crescent {
base::expected<base::Value,std::string> DecodeBrowserImportSnapshotBytes(std::string_view bytes) {
  if(bytes.size()>kImportSnapshotTransportLimit) return base::unexpected("Source snapshot exceeds parser budget");
  auto decoded=base::JSONReader::Read(bytes,base::JSON_PARSE_RFC);
  if(!decoded || !decoded->is_dict()) return base::unexpected("Malformed source JSON. Nothing imported.");
  // A Crescent export (one file the person chose) travels encoded; read it
  // here, in the sandbox, like the session files below.
  if(const auto* encoded=decoded->GetDict().FindString("crescent_export_bytes")) {
    std::string text;
    if(!base::Base64Decode(*encoded,&text) || text.size()>64*1024*1024) return base::unexpected("Invalid encoded Crescent export");
    auto data=base::JSONReader::Read(text,base::JSON_PARSE_RFC);
    if(!data || !data->is_dict()) return base::unexpected("That file isn't a Crescent export. Nothing imported.");
    decoded->GetDict().Remove("crescent_export_bytes");
    decoded->GetDict().Set("crescent_export",std::move(data->GetDict()));
  }
  auto* profiles=decoded->GetDict().FindList("profiles");
  if(!profiles || profiles->size()>256) return base::unexpected("Invalid source Profile inventory");
  for(auto& value:*profiles) {
    auto* profile=value.GetIfDict();if(!profile) return base::unexpected("Invalid source Profile");
    if(const auto* encoded=profile->FindString("chromium_session_bytes")) {
      std::string session;
      if(!base::Base64Decode(*encoded,&session) || session.size()>64*1024*1024) return base::unexpected("Invalid encoded source session");
      auto decoded_session=DecodeChromiumSession(session);
      // An encrypted session that ended early was rewritten, up to that
      // point, as a complete plain file, so the decoder can't tell.
      if(profile->FindBool("chromium_session_truncated").value_or(false)) decoded_session.Set("truncated_tail",true);
      profile->Set("chromium_session",std::move(decoded_session));
      profile->Remove("chromium_session_bytes");profile->Remove("chromium_session_truncated");
    }
    if(const auto* encoded=profile->FindString("gecko_session_bytes")) {
      std::string compressed;
      if(!base::Base64Decode(*encoded,&compressed) || compressed.size()>64*1024*1024) return base::unexpected("Invalid encoded Mozilla session");
      const auto session=DecodeMozLz4(compressed);
      if(!session) return base::unexpected("Unsupported or damaged Mozilla session compression");
      auto json=base::JSONReader::Read(*session,base::JSON_PARSE_RFC);
      if(!json || !json->is_dict()) return base::unexpected("Malformed Mozilla session JSON");
      profile->Set("session",std::move(json->GetDict()));profile->Remove("gecko_session_bytes");
    }
  }
  return std::move(*decoded);
}
}
