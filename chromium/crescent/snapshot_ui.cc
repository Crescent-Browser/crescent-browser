// Copyright 2026 Crescent Authors. MIT License.
// Showing a snapshot (docs/page-snapshots.md section 5). chrome://crescent-snapshot-viewer/<id> draws the snapshot bar (snapshot_viewer/) and frames
// chrome-untrusted://crescent-snapshot/<id>, which serves the file with a policy of its own (no script, nothing loaded but its data: pictures, and only
// the viewer may frame it) in a frame the viewer sandboxes, whose only exception is that links open in new tabs.
#include "crescent/snapshot_ui.h"
#include "crescent/url_display.h"

#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/memory/ref_counted_memory.h"
#include "base/memory/weak_ptr.h"
#include "base/values.h"
#include "chrome/browser/profiles/profile.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "content/public/browser/web_ui_controller.h"
#include "content/public/browser/web_ui_data_source.h"
#include "content/public/browser/web_ui_message_handler.h"
#include "content/public/browser/webui_config.h"
#include "content/public/browser/webui_config_map.h"
#include "content/public/common/url_constants.h"
#include "crescent/snapshot_capture.h"
#include "crescent/snapshot_policy.h"
#include "crescent/snapshot_store.h"
#include "crescent/snapshot_viewer_resources.h"
#include "services/network/public/mojom/content_security_policy.mojom.h"
#include "ui/webui/untrusted_web_ui_controller.h"
#include "url/gurl.h"

#include <native/core/snapshot/snapshot.h>

namespace crescent {
namespace {

// ---- chrome-untrusted://crescent-snapshot/<id>: the file ----

bool ShouldServeFile(const std::string& path) { return SnapshotIdOfPath(path).has_value(); }

void ServeFile(base::WeakPtr<Profile> profile, const std::string& path, content::WebUIDataSource::GotDataCallback callback) {
  const std::optional<std::string> id = SnapshotIdOfPath(path);
  if (!profile || !id) {
    std::move(callback).Run(base::MakeRefCounted<base::RefCountedString>(std::string()));
    return;
  }
  ReadSnapshot(profile.get(), *id, base::BindOnce(
                                       [](content::WebUIDataSource::GotDataCallback callback, std::optional<std::string> html) {
                                         // Only a Crescent snapshot this reader knows is served; anything else is an empty page.
                                         if (!html || !snapshot::Inspect(*html).can_show) html = std::string();
                                         std::move(callback).Run(base::MakeRefCounted<base::RefCountedString>(std::move(*html)));
                                       },
                                       std::move(callback)));
}

class SnapshotFileUI : public ui::UntrustedWebUIController {
 public:
  explicit SnapshotFileUI(content::WebUI* web_ui) : ui::UntrustedWebUIController(web_ui) {
    Profile* profile = Profile::FromWebUI(web_ui);
    auto* source = content::WebUIDataSource::CreateAndAdd(profile, kSnapshotFileURL);
    source->SetRequestFilter(base::BindRepeating(&ShouldServeFile), base::BindRepeating(&ServeFile, profile->GetWeakPtr()));
    using network::mojom::CSPDirectiveName;
    source->OverrideContentSecurityPolicy(CSPDirectiveName::DefaultSrc, "default-src 'none';");
    source->OverrideContentSecurityPolicy(CSPDirectiveName::ScriptSrc, "script-src 'none';");
    source->OverrideContentSecurityPolicy(CSPDirectiveName::StyleSrc, "style-src 'unsafe-inline';");
    source->OverrideContentSecurityPolicy(CSPDirectiveName::ImgSrc, "img-src data:;");
    source->OverrideContentSecurityPolicy(CSPDirectiveName::FontSrc, "font-src 'none';");
    source->OverrideContentSecurityPolicy(CSPDirectiveName::ConnectSrc, "connect-src 'none';");
    source->OverrideContentSecurityPolicy(CSPDirectiveName::MediaSrc, "media-src 'none';");
    source->OverrideContentSecurityPolicy(CSPDirectiveName::ObjectSrc, "object-src 'none';");
    source->OverrideContentSecurityPolicy(CSPDirectiveName::ChildSrc, "child-src 'none';");
    source->OverrideContentSecurityPolicy(CSPDirectiveName::FrameSrc, "frame-src 'none';");
    source->OverrideContentSecurityPolicy(CSPDirectiveName::BaseURI, "base-uri 'none';");
    source->OverrideContentSecurityPolicy(CSPDirectiveName::FormAction, "form-action 'none';");
    // The sandbox (an opaque origin; links with target=_blank open as ordinary tabs outside it) is the viewer's iframe attribute: a WebUI data
    // source doesn't send a sandbox directive.
    source->DisableTrustedTypesCSP();
    source->AddFrameAncestor(GURL(kSnapshotViewerURL));
  }
  WEB_UI_CONTROLLER_TYPE_DECL();
};
WEB_UI_CONTROLLER_TYPE_IMPL(SnapshotFileUI)

class SnapshotFileUIConfig : public content::DefaultWebUIConfig<SnapshotFileUI> {
 public:
  SnapshotFileUIConfig() : DefaultWebUIConfig(content::kChromeUIUntrustedScheme, kSnapshotFileHost) {}
};

// ---- chrome://crescent-snapshot-viewer/<id>: the bar and the frame ----

const snapshot_viewer::Resource* FindResource(std::string_view path) {
  path = path.substr(0, path.find_first_of("?#"));
  for (const auto& resource : snapshot_viewer::kResources)
    if (resource.path == path) return &resource;
  return nullptr;
}

// Every address under the host is the viewer (its path names the snapshot) except its own files.
bool ShouldServeViewer(const std::string&) { return true; }

void ServeViewer(const std::string& path, content::WebUIDataSource::GotDataCallback callback) {
  const snapshot_viewer::Resource* resource = FindResource(path);
  if (!resource) resource = FindResource("viewer.html");
  std::move(callback).Run(base::MakeRefCounted<base::RefCountedStaticMemory>(resource->data));
}

class SnapshotViewerHandler : public content::WebUIMessageHandler {
 public:
  SnapshotViewerHandler() = default;

  void RegisterMessages() override {
    web_ui()->RegisterMessageCallback("info", base::BindRepeating(&SnapshotViewerHandler::Info, base::Unretained(this)));
    web_ui()->RegisterMessageCallback("openLive", base::BindRepeating(&SnapshotViewerHandler::OpenLive, base::Unretained(this)));
  }
  void OnJavascriptDisallowed() override { weak_.InvalidateWeakPtrs(); }

 private:
  // {state: ok | missing | newer | damaged, frame, source, title, site, captured, mode}, from the file's head.
  void Info(const base::ListValue& args) {
    if (args.size() < 2 || !args[0].is_string() || !args[1].is_string()) return;
    AllowJavascript();
    const std::string callback_id = args[0].GetString();
    const std::string id = args[1].GetString();
    Profile* profile = Profile::FromWebUI(web_ui());
    if (!IsSnapshotId(id)) {
      base::DictValue info;
      info.Set("state", "missing");
      ResolveJavascriptCallback(base::Value(callback_id), info);
      return;
    }
    ReadSnapshot(profile, id, base::BindOnce(&SnapshotViewerHandler::InfoRead, weak_.GetWeakPtr(), callback_id, id));
  }
  void InfoRead(std::string callback_id, std::string id, std::optional<std::string> html) {
    if (!IsJavascriptAllowed()) return;
    base::DictValue info;
    if (!html) {
      info.Set("state", "missing");
      ListSnapshots(Profile::FromWebUI(web_ui()), base::BindOnce(&SnapshotViewerHandler::MissingListed, weak_.GetWeakPtr(), callback_id, id));
      return;
    }
    const snapshot::Info head = snapshot::Inspect(*html);
    info.Set("state", !head.ok ? "damaged" : head.can_show ? "ok" : "newer");
    info.Set("frame", SnapshotFileURL(id).spec());
    if (GURL(head.source).SchemeIsHTTPOrHTTPS()) info.Set("source", head.source);
    info.Set("title", head.title);
    info.Set("site", head.site);
    info.Set("captured", head.captured);
    info.Set("mode", head.mode);
    ResolveJavascriptCallback(base::Value(callback_id), info);
  }
  // A file that is gone may still be in the index; the tab's address carries its live page anyway.
  void MissingListed(std::string callback_id, std::string id, SnapshotListing listing) {
    if (!IsJavascriptAllowed()) return;
    base::DictValue info;
    info.Set("state", "missing");
    if (const GURL carried = SnapshotLiveURLOf(web_ui()->GetWebContents()->GetLastCommittedURL()); carried.is_valid()) info.Set("source", DisplaySpec(carried));
    for (const auto& e : listing.entries) {
      if (e.id != id) continue;
      if (GURL(e.url).SchemeIsHTTPOrHTTPS()) info.Set("source", e.url);
      info.Set("title", e.title);
      info.Set("site", e.site);
    }
    ResolveJavascriptCallback(base::Value(callback_id), info);
  }
  void OpenLive(const base::ListValue& args) {
    if (args.empty() || !args[0].is_string() || !IsSnapshotId(args[0].GetString())) return;
    content::WebContents* contents = web_ui()->GetWebContents();
    // The file's own source; when the file is gone, the live page the tab's address carries.
    const GURL carried = SnapshotLiveURLOf(contents->GetLastCommittedURL());
    ReadSnapshot(Profile::FromWebUI(web_ui()), args[0].GetString(),
                 base::BindOnce(
                     [](base::WeakPtr<content::WebContents> contents, GURL carried, std::optional<std::string> html) {
                       if (!contents) return;
                       const GURL url = html ? GURL(snapshot::Inspect(*html).source) : carried;
                       if (url.SchemeIsHTTPOrHTTPS()) OpenBeside(contents.get(), url);
                     },
                     contents->GetWeakPtr(), carried));
  }

  base::WeakPtrFactory<SnapshotViewerHandler> weak_{this};
};

class SnapshotViewerUI : public content::WebUIController {
 public:
  explicit SnapshotViewerUI(content::WebUI* web_ui) : content::WebUIController(web_ui) {
    Profile* profile = Profile::FromWebUI(web_ui);
    auto* source = content::WebUIDataSource::CreateAndAdd(profile, kSnapshotViewerHost);
    source->SetRequestFilter(base::BindRepeating(&ShouldServeViewer), base::BindRepeating(&ServeViewer));
    using network::mojom::CSPDirectiveName;
    source->OverrideContentSecurityPolicy(CSPDirectiveName::FrameSrc, std::string("frame-src ") + kSnapshotFileURL + ";");
    source->OverrideContentSecurityPolicy(CSPDirectiveName::ChildSrc, std::string("child-src ") + kSnapshotFileURL + ";");
    source->OverrideContentSecurityPolicy(CSPDirectiveName::ImgSrc, "img-src 'self';");
    source->OverrideContentSecurityPolicy(CSPDirectiveName::ConnectSrc, "connect-src 'none';");
    // A page a snapshot's link opens (it escapes the frame's sandbox, to work as an ordinary tab) has no opener to reach the viewer through, even when
    // a file asks for one with rel=opener: popups of this page go to a group of their own.
    source->OverrideCrossOriginOpenerPolicy("same-origin");
    web_ui->AddRequestableScheme(content::kChromeUIUntrustedScheme);
    web_ui->AddMessageHandler(std::make_unique<SnapshotViewerHandler>());
  }
  WEB_UI_CONTROLLER_TYPE_DECL();
};
WEB_UI_CONTROLLER_TYPE_IMPL(SnapshotViewerUI)

class SnapshotViewerUIConfig : public content::DefaultWebUIConfig<SnapshotViewerUI> {
 public:
  SnapshotViewerUIConfig() : DefaultWebUIConfig(content::kChromeUIScheme, kSnapshotViewerHost) {}
};

}  // namespace

void RegisterSnapshotWebUIConfigs(content::WebUIConfigMap& map) {
  map.AddWebUIConfig(std::make_unique<SnapshotViewerUIConfig>());
  map.AddUntrustedWebUIConfig(std::make_unique<SnapshotFileUIConfig>());
}

}  // namespace crescent
