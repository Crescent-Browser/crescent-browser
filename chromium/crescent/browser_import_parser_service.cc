// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/browser_import_parser_service.h"
#include "crescent/browser_import.h"
#include "crescent/favicon_import.h"
#include "crescent/login_import.h"
namespace crescent {
BrowserImportParserService::BrowserImportParserService(mojo::PendingReceiver<mojom::BrowserImportParser> receiver)
    :receiver_(this,std::move(receiver)) {}
BrowserImportParserService::~BrowserImportParserService()=default;
void BrowserImportParserService::NormalizeSnapshot(const std::string& snapshot,const std::string& instance,
    NormalizeSnapshotCallback callback) {
  if(instance.empty() || instance.size()>256) {std::move(callback).Run(base::DictValue(),"Invalid source instance");return;}
  auto decoded=DecodeBrowserImportSnapshotBytes(snapshot);
  if(!decoded.has_value()) {std::move(callback).Run(base::DictValue(),decoded.error());return;}
  auto result=NormalizeBrowserImport(decoded->GetDict(),instance);
  std::move(callback).Run(std::move(result.document),std::move(result.error));
}
void BrowserImportParserService::DecodeFavicons(mojo_base::BigBuffer database,
    const std::vector<std::string>& page_urls,DecodeFaviconsCallback callback) {
  std::vector<mojom::ImportedFaviconPtr> out;
  for(auto& icon:ReadFaviconDatabase(base::span<const uint8_t>(database),page_urls))
    out.push_back(mojom::ImportedFavicon::New(std::move(icon.page_url),std::move(icon.icon_url),std::move(icon.bitmap)));
  std::move(callback).Run(std::move(out));
}
void BrowserImportParserService::DecodePageIconImages(std::vector<mojom::PageIconImagePtr> images,DecodePageIconImagesCallback callback) {
  std::vector<mojom::PageIconBitmapPtr> out;
  size_t bytes=0;
  for(const auto& image:images) {
    bytes+=image->png.size();
    if(out.size()>=kMaxImportedFavicons || bytes>kMaxPageIconImagesBytes) break;
    auto bitmap=DecodePageIconImage(image->png);
    if(!bitmap.isNull()) out.push_back(mojom::PageIconBitmap::New(image->id,std::move(bitmap)));
  }
  std::move(callback).Run(std::move(out));
}
void BrowserImportParserService::DecodeSyncIcons(std::vector<mojom::SyncIconPngPtr> icons,DecodeSyncIconsCallback callback) {
  std::vector<SyncIconPng> input;
  for(auto& icon:icons) {
    if(input.size()>=kMaxSyncIconsPerCall) break;
    if(icon->png.size()>kMaxSyncIconPngBytes) continue;  // (checked again, before anything is copied)
    input.push_back({std::move(icon->img),std::move(icon->png)});
  }
  std::vector<mojom::SyncIconPtr> out;
  for(auto& decoded:crescent::DecodeSyncIcons(input)) out.push_back(mojom::SyncIcon::New(std::move(decoded.img),std::move(decoded.bitmap)));
  std::move(callback).Run(std::move(out));
}
void BrowserImportParserService::DecodeLogins(std::vector<mojo_base::BigBuffer> databases,
    DecodeLoginsCallback callback) {
  std::vector<base::span<const uint8_t>> spans;
  for(const auto& database:databases) spans.emplace_back(base::span<const uint8_t>(database));
  std::vector<mojom::ImportedLoginPtr> out;
  for(auto& login:ReadLoginDatabases(spans)) {
    out.push_back(mojom::ImportedLogin::New(std::move(login.signon_realm),std::move(login.url),std::move(login.action),
        std::move(login.username_element),std::move(login.username_value),std::move(login.password_element),
        std::vector<uint8_t>(login.encrypted_password.begin(),login.encrypted_password.end()),login.scheme,
        login.blocked_by_user,login.date_created,login.date_last_used,login.date_password_modified,login.times_used));
  }
  std::move(callback).Run(std::move(out));
}
}
