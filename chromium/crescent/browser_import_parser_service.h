// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include "crescent/browser_import_parser.mojom.h"
#include "mojo/public/cpp/bindings/receiver.h"
namespace crescent {
class BrowserImportParserService : public mojom::BrowserImportParser {
 public:
  explicit BrowserImportParserService(mojo::PendingReceiver<mojom::BrowserImportParser> receiver);
  ~BrowserImportParserService() override;
  void NormalizeSnapshot(const std::string& snapshot,const std::string& instance,
                         NormalizeSnapshotCallback callback) override;
  void DecodeFavicons(mojo_base::BigBuffer database,const std::vector<std::string>& page_urls,
                      DecodeFaviconsCallback callback) override;
  void DecodePageIconImages(std::vector<mojom::PageIconImagePtr> images,DecodePageIconImagesCallback callback) override;
  void DecodeSyncIcons(std::vector<mojom::SyncIconPngPtr> icons,DecodeSyncIconsCallback callback) override;
  void DecodeLogins(std::vector<mojo_base::BigBuffer> databases,DecodeLoginsCallback callback) override;
 private:
  mojo::Receiver<mojom::BrowserImportParser> receiver_;
};
}
