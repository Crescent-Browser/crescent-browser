// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/snapshot_capture.h"
#include "crescent/url_display.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/base64.h"
#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/process/process.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/uuid.h"
#include "chrome/browser/devtools/devtools_availability_checker.h"
#include "chrome/browser/enterprise/data_protection/data_protection_navigation_controller.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/toasts/api/toast_id.h"
#include "chrome/browser/ui/toasts/toast_controller.h"
#include "chrome/common/chrome_isolated_world_ids.h"
#include "chrome/common/pref_names.h"
#include "components/pdf/browser/pdf_document_helper.h"
#include "components/policy/core/common/policy_pref_names.h"
#include "components/prefs/pref_service.h"
#include "components/sessions/core/session_id.h"
#include "components/tabs/public/split_tab_data.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/devtools_agent_host_client.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_process_host.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/service_process_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/common/result_codes.h"
#include "crescent/page_capture_policy.h"
#include "crescent/snapshot_extract_resources.h"
#include "crescent/snapshot_panel.h"
#include "crescent/snapshot_pdf.mojom.h"
#include "crescent/snapshot_policy.h"
#include "crescent/snapshot_store.h"
#include "crescent/space_menu.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_prefs.h"
#include "mojo/public/cpp/base/big_buffer.h"
#include "mojo/public/cpp/bindings/callback_helpers.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "pdf/mojom/pdf.mojom.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "third_party/skia/include/core/SkData.h"
#include "third_party/skia/include/core/SkPixmap.h"
#include "third_party/skia/include/core/SkSamplingOptions.h"
#include "third_party/skia/include/core/SkStream.h"
#include "third_party/skia/include/encode/SkWebpEncoder.h"
#include "ui/base/clipboard/scoped_clipboard_writer.h"
#include "ui/gfx/codec/png_codec.h"
#include "url/gurl.h"

#include <native/core/snapshot/snapshot.h>
#include <native/core/snapshot/webp.h>

namespace crescent {
namespace {

constexpr char kWorldName[] = "crescent-snapshot";

const std::string& ExtractorSource() {
  static const base::NoDestructor<std::string> source([] {
    for (const auto& resource : snapshot_extract::kResources) {
      if (resource.path == "extract.js") return std::string(reinterpret_cast<const char*>(resource.data.data()), resource.data.size());
    }
    return std::string();
  }());
  return *source;
}

content::WebContents* ActiveContents(BrowserWindowInterface* browser) {
  TabStripModel* model = browser ? browser->GetTabStripModel() : nullptr;
  return model ? model->GetActiveWebContents() : nullptr;
}

// Pages being taken now: one snapshot of a page at a time.
std::set<content::WebContents*>& Running() {
  static base::NoDestructor<std::set<content::WebContents*>> running;
  return *running;
}

SnapshotPageState StateOf(content::WebContents* contents) {
  SnapshotPageState page;
  Profile* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  page.url = contents->GetLastCommittedURL();
  page.mime_type = contents->GetContentsMimeType();
  page.off_the_record = profile->IsOffTheRecord() || profile->IsGuestSession();
  page.loading = !contents->IsDocumentOnLoadCompletedInPrimaryMainFrame();
  page.error_page = contents->GetPrimaryMainFrame()->IsErrorDocument();
  page.crashed = contents->IsCrashed();
  // As Crescent's captures: the screenshot policy, enterprise screenshot protection on the page, and DevTools policy (a snapshot reads the page
  // through a DevTools session).
  page.screenshots_disabled = profile->GetPrefs()->GetBoolean(policy::policy_prefs::kDisableScreenshots) ||
                              enterprise_data_protection::IsScreenShareBlocked(contents) || !IsInspectionAllowed(profile, contents);
  return page;
}

std::u16string SpaceName(Profile* profile, const std::string& space) {
  const auto* spaces = profile->GetPrefs()->GetDict(kWorkspaceRegistryPref).FindList("spaces");
  if (spaces) {
    for (const auto& value : *spaces) {
      const auto* record = value.GetIfDict();
      const auto* id = record ? record->FindString("id") : nullptr;
      const auto* name = record ? record->FindString("name") : nullptr;
      if (id && *id == space && name) return base::UTF8ToUTF16(*name);
    }
  }
  return u"the Space";
}

void Notice(BrowserWindowInterface* browser, const std::u16string& text, bool with_open = false) {
  auto* toasts = browser ? ToastController::From(browser) : nullptr;
  if (!toasts) return;
  const ToastId id = with_open ? ToastId::kCrescentSnapshot : ToastId::kCrescentCapture;
  if (toasts->UpdateCrescentToast(id, text)) return;
  ToastParams params(id);
  params.body_string_override = text;
  toasts->MaybeShowToast(std::move(params));
}

// The snapshot saved last in each window, for its notice's "Open": the identity of its pin, by the window's session id (a closed window's pointer
// can be reused by a new one).
std::map<SessionID, std::string>& LastSaved() {
  static base::NoDestructor<std::map<SessionID, std::string>> last;
  return *last;
}

// ---- Pictures: decoded off the UI thread, encoded with Skia's libwebp ----

// The writer's encoder on the desktop: Skia's WebP encoder, which is Chromium's libwebp, with the core's settings (native/core/snapshot/webp.h).
class SkiaWebpEncoder : public snapshot::Encoder {
 public:
  bool Encode(const snapshot::Image& image, int width, int quality, bool lossless, snapshot::Encoded* out) override {
    if (image.width <= 0 || image.height <= 0 || width <= 0 || width > image.width) return false;
    const SkImageInfo info = SkImageInfo::Make(image.width, image.height, kRGBA_8888_SkColorType, kUnpremul_SkAlphaType);
    SkPixmap source(info, image.rgba.data(), static_cast<size_t>(image.width) * 4);
    SkBitmap scaled;
    SkPixmap pixmap = source;
    if (width != image.width) {
      const int height = std::max(1, static_cast<int>((static_cast<int64_t>(image.height) * width + image.width / 2) / image.width));
      if (!scaled.tryAllocPixels(info.makeWH(width, height))) return false;
      if (!source.scalePixels(scaled.pixmap(), SkSamplingOptions(SkCubicResampler::Mitchell()))) return false;
      pixmap = scaled.pixmap();
    }
    SkWebpEncoder::Options options;
    options.fCompression = lossless ? SkWebpEncoder::Compression::kLossless : SkWebpEncoder::Compression::kLossy;
    options.fQuality = static_cast<float>(lossless ? snapshot::kLosslessEffort : quality);
    SkDynamicMemoryWStream stream;
    if (!SkWebpEncoder::Encode(&stream, pixmap, options)) return false;
    sk_sp<SkData> data = stream.detachAsData();
    out->bytes.assign(static_cast<const char*>(data->data()), data->size());
    out->mime = "image/webp";
    out->width = pixmap.width();
    out->height = pixmap.height();
    return true;
  }
};

struct Shot {
  std::string id;
  bool graphic = false;
  std::string png_base64;
  bool left_out = false;  // no room for it: no picture, and the copy says pictures were left out
};

struct Written {
  bool ok = false;
  std::string html;
  std::u16string error;
};

// A picture as the writer takes it (straight RGBA).
std::optional<snapshot::Image> ImageOf(std::string id, bool graphic, const SkBitmap& bitmap) {
  if (bitmap.drawsNothing()) return std::nullopt;
  snapshot::Image image;
  image.id = std::move(id);
  image.kind = graphic ? snapshot::ImageKind::kGraphic : snapshot::ImageKind::kPhoto;
  image.width = bitmap.width();
  image.height = bitmap.height();
  image.rgba.resize(static_cast<size_t>(image.width) * image.height * 4);
  const SkImageInfo info = SkImageInfo::Make(image.width, image.height, kRGBA_8888_SkColorType, kUnpremul_SkAlphaType);
  if (!bitmap.readPixels(info, image.rgba.data(), static_cast<size_t>(image.width) * 4, 0, 0)) return std::nullopt;
  return image;
}

Written WriteWith(const std::string& json, const std::vector<snapshot::Image>& images) {
  SkiaWebpEncoder encoder;
  const snapshot::Result result = snapshot::Write(json, images, encoder);
  Written written;
  written.ok = result.ok;
  if (result.ok) written.html = std::move(result.html);
  else written.error = SnapshotWriteErrorText(result.error);
  return written;
}

// The screenshots as the writer's pictures, then the file.
Written WriteSnapshotFile(std::string json, std::vector<Shot> shots) {
  std::vector<snapshot::Image> images;
  SnapshotPictureBudget budget;
  const auto leave_out = [&images](std::string id) {
    snapshot::Image image;
    image.id = std::move(id);
    image.left_out = true;
    images.push_back(std::move(image));
  };
  for (Shot& shot : shots) {
    if (shot.left_out) {
      leave_out(shot.id);
      continue;
    }
    std::string bytes;
    const bool encoded = base::Base64Decode(shot.png_base64, &bytes);
    shot.png_base64 = std::string();  // each is let go of as soon as it is read
    if (!encoded) continue;
    const std::optional<SnapshotPictureSize> size = SnapshotPngSize(bytes);
    if (!size) continue;  // not a picture
    const std::optional<SnapshotPictureSize> held = budget.Take(*size);
    if (!held) {
      leave_out(shot.id);
      continue;
    }
    SkBitmap bitmap = gfx::PNGCodec::Decode(base::as_byte_span(bytes));
    bytes = std::string();
    if (bitmap.drawsNothing()) continue;
    if (held->width != bitmap.width()) {
      SkBitmap scaled;
      if (!scaled.tryAllocPixels(bitmap.info().makeWH(held->width, held->height)) ||
          !bitmap.pixmap().scalePixels(scaled.pixmap(), SkSamplingOptions(SkCubicResampler::Mitchell())))
        continue;
      bitmap = std::move(scaled);
    }
    if (std::optional<snapshot::Image> image = ImageOf(shot.id, shot.graphic, bitmap)) images.push_back(std::move(*image));
  }
  return WriteWith(json, images);
}

// A PDF's pages, as the reader drew them, then the file.
// The PDF reader's pictures (already checked: straight RGBA of the size each says), copied out of the shared buffers here, off the UI thread.
Written WritePdfSnapshotFile(std::string json, std::vector<mojom::SnapshotPdfImagePtr> pictures) {
  std::vector<snapshot::Image> images;
  for (mojom::SnapshotPdfImagePtr& picture : pictures) {
    snapshot::Image image;
    image.id = std::move(picture->id);
    image.kind = picture->graphic ? snapshot::ImageKind::kGraphic : snapshot::ImageKind::kPhoto;
    image.width = static_cast<int>(picture->width);
    image.height = static_cast<int>(picture->height);
    const base::span<const uint8_t> rgba(picture->rgba);
    image.rgba.assign(rgba.begin(), rgba.end());
    picture->rgba = mojo_base::BigBuffer();
    images.push_back(std::move(image));
  }
  return WriteWith(json, images);
}

// The page's process ended mid-snapshot. Closing a tab can end its process first (a fast shutdown), before the page itself goes.
std::u16string PageGoneText(content::WebContents* contents) {
  content::RenderProcessHost* process = contents->GetPrimaryMainFrame()->GetProcess();
  const bool closing = contents->IsBeingDestroyed() || (process && process->FastShutdownStarted());
  return closing ? u"The page closed before the snapshot was saved." : u"The page stopped before the snapshot was saved.";
}

// ---- Placing the snapshot tab ----

std::vector<BrowserWindowInterface*> WindowsOf(Profile* profile) {
  std::vector<BrowserWindowInterface*> windows;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    if (window->GetType() == BrowserWindowInterface::TYPE_NORMAL && !window->IsDeleteScheduled() && window->GetTabStripModel() &&
        window->GetProfile() == profile && CanUseSpaces(window))
      windows.push_back(window);
    return true;
  });
  return windows;
}

int IndexOfIdentity(TabStripModel* model, const std::string& identity) {
  for (int i = 0; i < model->count(); ++i) {
    if (TabArchiveIdentity(model->GetWebContentsAt(i)) == identity) return i;
  }
  return TabStripModel::kNoTab;
}

// A pin in every window of the Profile, as pins are kept in step (crescent/window_pins.h): right after the page's own pin when it is pinned in that
// Space (in its folder), otherwise at the end of the Space's pinned items.
std::string PlaceSnapshotTab(Profile* profile, const std::string& space, const std::string& id, const std::string& title, const GURL& live,
                             const std::string& source_identity, const std::string& source_folder) {
  SpaceTabSpec spec;
  spec.identity = base::Uuid::GenerateRandomV4().AsLowercaseString();
  spec.url = SnapshotViewerURL(id, live).spec();
  spec.title = title;
  spec.folder = source_folder;
  spec.pinned = true;
  spec.added_ms = base::Time::Now().InMillisecondsSinceUnixEpoch();
  for (BrowserWindowInterface* window : WindowsOf(profile)) {
    AddUnloadedSpaceTabs(window, {spec}, space);
    if (source_identity.empty()) continue;
    TabStripModel* model = window->GetTabStripModel();
    const int source = IndexOfIdentity(model, source_identity);
    const int added = IndexOfIdentity(model, spec.identity);
    if (source == TabStripModel::kNoTab || added == TabStripModel::kNoTab || !model->IsTabPinned(source)) continue;
    const int to = added > source ? source + 1 : source;
    if (to != added) model->MoveWebContentsAt(added, to, false);
  }
  return spec.identity;
}

// Where a snapshot goes, chosen when it is started.
struct SnapshotPlace {
  base::WeakPtr<BrowserWindowInterface> browser;
  base::WeakPtr<Profile> profile;
  std::string space, mode, title, source_identity, source_folder;
};

// Next to the page's own pin when it is pinned in that Space, in its folder. A pane of a split: after the split's last pane, so the split stays
// together.
void SourceOf(BrowserWindowInterface* browser, content::WebContents* contents, const std::string& space, SnapshotPlace* place) {
  if (tabs::TabInterface* tab = tabs::TabInterface::MaybeGetFromContents(contents); tab && tab->IsPinned() && browser &&
      SpaceForTab(browser, tab) == space) {
    tabs::TabInterface* anchor = tab;
    if (const std::optional<split_tabs::SplitTabId> split = tab->GetSplit(); split && browser->GetTabStripModel()) {
      if (split_tabs::SplitTabData* data = browser->GetTabStripModel()->GetSplitData(*split)) {
        const std::vector<tabs::TabInterface*> panes = data->ListTabs();
        if (!panes.empty() && panes.back()->IsPinned()) anchor = panes.back();
      }
    }
    place->source_identity = TabArchiveIdentity(anchor->GetContents());
    place->source_folder = TabFolder(anchor->GetContents());
  }
}

// Keeps a written file, adds its tab in every window and says so; `done` gets the reason it wasn't kept, or nothing when it was.
void KeepSnapshot(SnapshotPlace place, Written written, base::OnceCallback<void(std::u16string)> done) {
  if (!written.ok) return std::move(done).Run(written.error.empty() ? u"This page couldn't be saved." : written.error);
  if (!place.profile) return std::move(done).Run(u"The snapshot wasn't kept.");
  SnapshotEntry entry;
  entry.id = NewSnapshotId();
  const snapshot::Info info = snapshot::Inspect(written.html);
  entry.url = info.source;
  entry.title = place.title.empty() ? info.title : place.title;
  entry.site = info.site;
  entry.mode = place.mode == "reader" ? "reader" : "page";
  entry.captured_ms = base::Time::Now().InMillisecondsSinceUnixEpoch();
  std::string id = entry.id;
  std::string title = entry.title;
  GURL live(entry.url);
  Profile* profile = place.profile.get();
  SaveSnapshot(profile, std::move(written.html), std::move(entry),
               base::BindOnce(
                   [](SnapshotPlace place, std::string id, std::string title, GURL live, base::OnceCallback<void(std::u16string)> done,
                      SnapshotSaveResult result) {
                     if (result.space != SnapshotSpace::kFits) return std::move(done).Run(SnapshotSpaceText(result.space));
                     if (!result.written || !place.profile) return std::move(done).Run(u"The snapshot couldn't be written to the disk.");
                     const std::string identity =
                         PlaceSnapshotTab(place.profile.get(), place.space, id, title, live, place.source_identity, place.source_folder);
                     if (place.browser) {
                       LastSaved()[place.browser->GetSessionID()] = identity;
                       Notice(place.browser.get(), u"Snapshot saved to " + SpaceName(place.profile.get(), place.space), true);
                     }
                     std::move(done).Run(u"");
                   },
                   std::move(place), std::move(id), std::move(title), std::move(live), std::move(done)));
}

// ---- The job ----

// One snapshot, start to end. The DevTools protocol, in process, as "Copy Full-Page Capture" uses it (crescent/page_capture.cc): an isolated world
// with the extractor, then a clipped screenshot of each picture and part that isn't text, with the page's fixed and sticky layers hidden. Owns itself.
class SnapshotJob : public content::DevToolsAgentHostClient, public content::WebContentsObserver {
 public:
  static void Start(BrowserWindowInterface* browser, content::WebContents* contents, std::string space, std::string mode) {
    if (Running().count(contents)) {
      Notice(browser, u"A snapshot of this page is being saved.");
      return;
    }
    if (content::DevToolsAgentHost::HasFor(contents) && content::DevToolsAgentHost::GetOrCreateFor(contents)->IsAttached()) {
      Notice(browser, u"Close DevTools, or wait for the capture to finish, to take a snapshot.");
      return;
    }
    content::RenderWidgetHostView* view = contents->GetRenderWidgetHostView();
    auto* job = new SnapshotJob(browser, contents, std::move(space), std::move(mode), view ? view->GetDeviceScaleFactor() : 1.f);
    job->Attach();
  }

  SnapshotJob(const SnapshotJob&) = delete;
  SnapshotJob& operator=(const SnapshotJob&) = delete;
  ~SnapshotJob() override = default;

  // content::DevToolsAgentHostClient:
  void DispatchProtocolMessage(content::DevToolsAgentHost*, base::span<const uint8_t> message) override;
  void AgentHostClosed(content::DevToolsAgentHost*) override {
    host_ = nullptr;
    page_gone_ = true;  // nothing can be sent to it any more
    Fail(u"The snapshot was stopped.");
  }

  // content::WebContentsObserver. Once the page has been read and let go of (writing_), it no longer matters: the snapshot is finished without it.
  void PrimaryPageChanged(content::Page&) override {
    page_gone_ = true;
    Fail(u"The page changed before the snapshot was saved.");
  }
  void PrimaryMainFrameRenderProcessGone(base::TerminationStatus) override {
    page_gone_ = true;
    Fail(PageGoneText(web_contents()));
  }
  void WebContentsDestroyed() override {
    page_gone_ = true;
    ReleasePage();  // nothing may refer to the page past this point
    Fail(u"The page closed before the snapshot was saved.");
  }

 private:
  enum Step { kFrameTree = 1, kWorld, kInject, kRun, kHide, kShow, kShotBase = 100 };

  // The page is closing, or the job is ending: it stops being watched and counted as running.
  void ReleasePage() {
    if (contents_) Running().erase(contents_);
    contents_ = nullptr;
    Observe(nullptr);
  }

  SnapshotJob(BrowserWindowInterface* browser, content::WebContents* contents, std::string space, std::string mode, float scale)
      : content::WebContentsObserver(contents),
        browser_(browser->GetWeakPtr()),
        profile_(Profile::FromBrowserContext(contents->GetBrowserContext())->GetWeakPtr()),
        space_(std::move(space)),
        mode_(std::move(mode)),
        scale_(scale > 0 ? scale : 1.f),
        contents_(contents) {
    Running().insert(contents);
    SnapshotPlace place;
    SourceOf(browser, contents, space_, &place);
    source_identity_ = std::move(place.source_identity);
    source_folder_ = std::move(place.source_folder);
  }
  void Attach() {
    host_ = content::DevToolsAgentHost::GetOrCreateFor(web_contents());
    if (!host_ || !host_->AttachClient(this)) {
      host_ = nullptr;
      Fail(u"This page couldn't be read.");
      return;
    }
    Notice(browser_.get(), u"Taking a snapshot…");
    timeout_.Start(FROM_HERE, base::Seconds(60), base::BindOnce(&SnapshotJob::Fail, base::Unretained(this), u"The snapshot took too long."));
    Send(kFrameTree, "Page.getFrameTree", base::DictValue());
  }

  void Send(int id, const char* method, base::DictValue params) {
    if (!host_) return;
    base::DictValue message;
    message.Set("id", id);
    message.Set("method", method);
    message.Set("params", std::move(params));
    std::string text;
    base::JSONWriter::Write(message, &text);
    host_->DispatchProtocolMessage(this, base::as_byte_span(text));
  }

  void Evaluate(int id, const std::string& expression, bool await) {
    base::DictValue params;
    params.Set("expression", expression);
    params.Set("contextId", context_id_);
    params.Set("returnByValue", true);
    if (await) params.Set("awaitPromise", true);
    Send(id, "Runtime.evaluate", std::move(params));
  }

  void OnExtracted(const std::string& json);
  void NextShot();
  // Never from inside DispatchProtocolMessage: detaching there pulls the session out from under the host's send (crescent/page_capture.cc does
  // the same). These are posted.
  void PostShotsDone();
  void ShotsDone();
  void PostFinish();
  void Finish();
  void OnWritten(Written written);
  void OnKept(std::u16string failure);
  // A failure while the page is being read: its fixed layers come back (when they were hidden and the page is still there), then the job ends.
  void Fail(std::u16string text);
  // A failure after the page was let go of.
  void FailWriting(std::u16string text);

  base::WeakPtr<BrowserWindowInterface> browser_;
  base::WeakPtr<Profile> profile_;
  const std::string space_;
  const std::string mode_;
  const float scale_;
  std::string source_identity_, source_folder_;
  scoped_refptr<content::DevToolsAgentHost> host_;
  base::OneShotTimer timeout_;
  int context_id_ = 0;
  std::string json_;
  std::string title_;
  struct Asset {
    std::string id;
    bool graphic = false;
    double x = 0, y = 0, w = 0, h = 0;
  };
  std::vector<Asset> assets_;
  size_t next_ = 0;
  std::vector<Shot> shots_;
  SnapshotPictureBudget planned_;  // what the captures asked for so far will take once decoded
  size_t captured_bytes_ = 0;      // of shots_, as received
  raw_ptr<content::WebContents> contents_;  // a key into Running(); never dereferenced, and null once the page is gone
  bool hidden_ = false;     // the page's fixed layers are hidden
  bool show_retried_ = false;
  bool stopping_ = false;   // a failure is putting the page back
  bool page_gone_ = false;  // the page closed, changed or crashed: nothing to put back
  bool writing_ = false;    // the page is read and let go of
  bool finished_ = false;
  std::u16string failure_;
  base::WeakPtrFactory<SnapshotJob> weak_{this};
};

void SnapshotJob::DispatchProtocolMessage(content::DevToolsAgentHost*, base::span<const uint8_t> message) {
  if (finished_ || writing_) return;
  std::optional<ProtocolReply> reply = ParseProtocolReply(std::string_view(reinterpret_cast<const char*>(message.data()), message.size()));
  if (!reply || !reply->id) return;  // events
  const int id = *reply->id;
  if (id == kShow) {
    // The layers didn't come back: once more, as the page must be left as it was.
    if ((reply->error || reply->result.Find("exceptionDetails")) && !show_retried_ && host_ && !page_gone_) {
      show_retried_ = true;
      Evaluate(kShow, "__crescentSnapshot.hideFixed(false)", false);
      return;
    }
    hidden_ = false;
    if (stopping_) PostFinish();
    else PostShotsDone();
    return;
  }
  if (stopping_) return;  // a late reply after a failure
  if (id >= kShotBase) {
    // A part that can't be captured is left out of the copy (the writer says so); the others go on.
    const std::string* data = reply->error ? nullptr : reply->result.FindString("data");
    const size_t index = static_cast<size_t>(id - kShotBase);
    if (data && index < assets_.size()) {
      const bool room = data->size() <= kSnapshotCaptureTextBytes - captured_bytes_;
      if (room) captured_bytes_ += data->size();
      shots_.push_back({assets_[index].id, assets_[index].graphic, room ? std::move(*const_cast<std::string*>(data)) : std::string(), !room});
    }
    NextShot();
    return;
  }
  if (reply->error) {
    Fail(u"This page couldn't be read.");
    return;
  }
  switch (id) {
    case kFrameTree: {
      const std::string* frame = reply->result.FindStringByDottedPath("frameTree.frame.id");
      if (!frame) return Fail(u"This page couldn't be read.");
      base::DictValue params;
      params.Set("frameId", *frame);
      params.Set("worldName", kWorldName);
      Send(kWorld, "Page.createIsolatedWorld", std::move(params));
      return;
    }
    case kWorld: {
      const std::optional<int> context = reply->result.FindInt("executionContextId");
      if (!context) return Fail(u"This page couldn't be read.");
      context_id_ = *context;
      if (ExtractorSource().empty()) return Fail(u"This page couldn't be read.");
      Evaluate(kInject, ExtractorSource(), false);
      return;
    }
    case kInject: {
      const std::string* ready = reply->result.FindStringByDottedPath("result.value");
      if (!ready || *ready != "ready") return Fail(u"This page couldn't be read.");
      Evaluate(kRun, std::string("__crescentSnapshot.run({mode: \"") + (mode_ == "reader" ? "reader" : "page") + "\"})", true);
      return;
    }
    case kRun: {
      const std::string* json = reply->result.FindStringByDottedPath("result.value");
      if (!json || reply->result.Find("exceptionDetails")) return Fail(u"This page couldn't be read.");
      OnExtracted(*json);
      return;
    }
    case kHide:
      hidden_ = true;
      NextShot();
      return;
    default:
      return;
  }
}

void SnapshotJob::OnExtracted(const std::string& json) {
  std::optional<base::DictValue> result = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!result) return Fail(u"This page couldn't be read.");
  if (const base::DictValue* refused = result->FindDict("refused")) {
    const std::string* code = refused->FindString("code");
    return Fail(SnapshotRefusalText(code ? *code : ""));
  }
  json_ = json;
  if (const std::string* title = result->FindString("title")) title_ = *title;
  if (const base::ListValue* assets = result->FindList("assets")) {
    for (const auto& value : *assets) {
      const base::DictValue* a = value.GetIfDict();
      const std::string* id = a ? a->FindString("id") : nullptr;
      const base::ListValue* rect = a ? a->FindList("rect") : nullptr;
      if (!id || !rect || rect->size() != 4) continue;
      Asset asset;
      asset.id = *id;
      const std::string* kind = a->FindString("kind");
      asset.graphic = kind && *kind == "graphic";
      asset.x = (*rect)[0].GetIfDouble().value_or((*rect)[0].GetIfInt().value_or(0));
      asset.y = (*rect)[1].GetIfDouble().value_or((*rect)[1].GetIfInt().value_or(0));
      asset.w = (*rect)[2].GetIfDouble().value_or((*rect)[2].GetIfInt().value_or(0));
      asset.h = (*rect)[3].GetIfDouble().value_or((*rect)[3].GetIfInt().value_or(0));
      if (asset.w >= 1 && asset.h >= 1) assets_.push_back(std::move(asset));
    }
  }
  if (assets_.empty()) return PostShotsDone();
  Evaluate(kHide, "__crescentSnapshot.hideFixed(true)", false);
}

void SnapshotJob::NextShot() {
  if (finished_ || stopping_) return;
  // At the screen's resolution, but no wider than twice the writer's width.
  const auto scale_of = [this](const Asset& a) { return std::max(0.1, std::min<double>(scale_, 2000.0 / a.w)); };
  // A picture that wouldn't be kept in memory isn't taken at all.
  const auto pixels = [](double side) { return static_cast<int>(std::min(std::round(side), 1e9)); };
  while (next_ < assets_.size() &&
         !planned_.Take({pixels(assets_[next_].w * scale_of(assets_[next_])), pixels(assets_[next_].h * scale_of(assets_[next_]))})) {
    shots_.push_back({assets_[next_].id, assets_[next_].graphic, std::string(), true});
    ++next_;
  }
  if (next_ >= assets_.size()) {
    // the page's layers back, then the file
    Evaluate(kShow, "__crescentSnapshot.hideFixed(false)", false);
    return;
  }
  const size_t index = next_++;
  const Asset& asset = assets_[index];
  const double scale = scale_of(asset);
  base::DictValue clip;
  clip.Set("x", asset.x);
  clip.Set("y", asset.y);
  clip.Set("width", asset.w);
  clip.Set("height", asset.h);
  clip.Set("scale", scale);
  base::DictValue params;
  params.Set("format", "png");
  params.Set("clip", std::move(clip));
  params.Set("captureBeyondViewport", true);
  params.Set("fromSurface", true);
  Send(kShotBase + static_cast<int>(index), "Page.captureScreenshot", std::move(params));
}

void SnapshotJob::PostShotsDone() {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&SnapshotJob::ShotsDone, weak_.GetWeakPtr()));
}

void SnapshotJob::ShotsDone() {
  if (finished_ || stopping_ || writing_) return;
  // Done with the page: let go of it, then write off the UI thread. From here the page closing or changing doesn't matter.
  writing_ = true;
  timeout_.Stop();
  if (host_) {
    host_->DetachClient(this);
    host_ = nullptr;
  }
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce(&WriteSnapshotFile, std::move(json_), std::move(shots_)), base::BindOnce(&SnapshotJob::OnWritten, weak_.GetWeakPtr()));
}

void SnapshotJob::OnWritten(Written written) {
  if (finished_) return;
  KeepSnapshot({browser_, profile_, space_, mode_, title_, source_identity_, source_folder_}, std::move(written),
               base::BindOnce(&SnapshotJob::OnKept, weak_.GetWeakPtr()));
}

void SnapshotJob::OnKept(std::u16string failure) {
  if (finished_) return;
  if (!failure.empty()) return FailWriting(std::move(failure));
  Finish();
}

void SnapshotJob::Fail(std::u16string text) {
  if (finished_ || stopping_ || writing_) return;
  stopping_ = true;
  failure_ = text.empty() ? u"This page couldn't be saved." : std::move(text);
  // The page's own layers come back first when they were hidden and the page is still there: Finish follows the reply, or 3 s.
  if (hidden_ && host_ && !page_gone_) {
    Evaluate(kShow, "__crescentSnapshot.hideFixed(false)", false);
    timeout_.Start(FROM_HERE, base::Seconds(3), base::BindOnce(&SnapshotJob::Finish, base::Unretained(this)));
    return;
  }
  timeout_.Stop();
  PostFinish();
}

void SnapshotJob::FailWriting(std::u16string text) {
  if (finished_) return;
  failure_ = text.empty() ? u"This page couldn't be saved." : std::move(text);
  Finish();
}

void SnapshotJob::PostFinish() {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&SnapshotJob::Finish, weak_.GetWeakPtr()));
}

void SnapshotJob::Finish() {
  if (finished_) return;
  finished_ = true;
  timeout_.Stop();
  if (host_) {
    host_->DetachClient(this);
    host_ = nullptr;
  }
  ReleasePage();
  if (!failure_.empty() && browser_) Notice(browser_.get(), failure_);
  base::SequencedTaskRunner::GetCurrentDefault()->DeleteSoon(FROM_HERE, this);
}

// ---- PDFs ----

bool IsPdf(content::WebContents* contents) { return contents && contents->GetContentsMimeType() == "application/pdf"; }

// One snapshot of a PDF (docs/page-snapshots.md, section 3.4): the bytes the viewer opened, read in the sandboxed reader (crescent/snapshot_pdf.mojom),
// then written and kept as a page's are. Owns itself; once the bytes are copied the page no longer matters.
class PdfSnapshotJob : public content::WebContentsObserver {
 public:
  static void Start(BrowserWindowInterface* browser, content::WebContents* contents, std::string space) {
    if (Running().count(contents)) {
      Notice(browser, u"A snapshot of this page is being saved.");
      return;
    }
    if (!pdf::PDFDocumentHelper::MaybeGetForFullPagePdf(*contents)) {
      Notice(browser, u"Wait for the PDF to finish loading.");
      return;
    }
    auto* job = new PdfSnapshotJob(browser, contents, std::move(space));
    job->Begin();
  }

  PdfSnapshotJob(const PdfSnapshotJob&) = delete;
  PdfSnapshotJob& operator=(const PdfSnapshotJob&) = delete;
  ~PdfSnapshotJob() override = default;

  // content::WebContentsObserver: until its bytes are copied, the PDF must stay.
  void PrimaryPageChanged(content::Page&) override { Fail(u"The page changed before the snapshot was saved."); }
  void PrimaryMainFrameRenderProcessGone(base::TerminationStatus) override { Fail(PageGoneText(web_contents())); }
  void WebContentsDestroyed() override {
    Running().erase(contents_);
    contents_ = nullptr;
    Fail(u"The page closed before the snapshot was saved.");
  }

 private:
  PdfSnapshotJob(BrowserWindowInterface* browser, content::WebContents* contents, std::string space)
      : content::WebContentsObserver(contents),
        contents_(contents),
        url_(contents->GetLastCommittedURL()),
        tab_title_(base::UTF16ToUTF8(contents->GetTitle())) {
    place_.browser = browser->GetWeakPtr();
    place_.profile = Profile::FromBrowserContext(contents->GetBrowserContext())->GetWeakPtr();
    place_.space = std::move(space);
    place_.mode = "page";
    SourceOf(browser, contents, place_.space, &place_);
    Running().insert(contents);
  }

  void Begin() {
    Notice(place_.browser.get(), u"Taking a snapshot\u2026");
    timeout_.Start(FROM_HERE, base::Seconds(60), base::BindOnce(&PdfSnapshotJob::TimedOut, base::Unretained(this)));
    // Now when the PDF has loaded, else when it does (a PDF that fails to load never calls: the timeout ends the job).
    pdf::PDFDocumentHelper::MaybeGetForFullPagePdf(*web_contents())->RegisterForDocumentLoadComplete(base::BindOnce(&PdfSnapshotJob::OnLoaded, weak_.GetWeakPtr()));
  }

  void OnLoaded() {
    if (finished_ || copied_) return;
    pdf::PDFDocumentHelper* helper = web_contents() ? pdf::PDFDocumentHelper::MaybeGetForFullPagePdf(*web_contents()) : nullptr;
    if (!helper) return Fail(u"This PDF couldn't be read.");
    // A reply that never comes (the viewer's process ended, or its copy was too large to send) fails now, not at the timeout.
    helper->GetPdfBytes(static_cast<uint32_t>(kSnapshotPdfLimitBytes),
                        mojo::WrapCallbackWithDefaultInvokeIfNotRun(base::BindOnce(&PdfSnapshotJob::OnBytes, weak_.GetWeakPtr()),
                                                                    pdf::mojom::PdfListener::GetPdfBytesStatus::kFailed, std::vector<uint8_t>(), 0u));
  }

  void OnBytes(pdf::mojom::PdfListener::GetPdfBytesStatus status, const std::vector<uint8_t>& bytes, uint32_t page_count) {
    if (finished_ || copied_) return;
    // The viewer checks the size of the file it loaded, but gives out a saved copy, which can be larger: its size is checked here too.
    if (status == pdf::mojom::PdfListener::GetPdfBytesStatus::kSizeLimitExceeded || page_count > kSnapshotPdfLimitPages ||
        bytes.size() > kSnapshotPdfLimitBytes)
      return Fail(SnapshotRefusalText("pdf-large"));
    if (status != pdf::mojom::PdfListener::GetPdfBytesStatus::kSuccess || bytes.empty()) return Fail(u"This PDF couldn't be read.");
    // The page is let go of: the rest works on this copy.
    copied_ = true;
    Running().erase(contents_);
    contents_ = nullptr;
    Observe(nullptr);
    content::ServiceProcessHost::Launch(reader_.BindNewPipeAndPassReceiver(),
                                        content::ServiceProcessHost::Options()
                                            .WithDisplayName("Crescent snapshot PDF reader")
                                            .WithProcessCallback(base::BindOnce(&PdfSnapshotJob::OnReaderProcess, weak_.GetWeakPtr()))
                                            .Pass());
    reader_.set_disconnect_handler(base::BindOnce(&PdfSnapshotJob::Fail, base::Unretained(this), u"This PDF couldn't be read."));
    reader_->Read(mojo_base::BigBuffer(bytes), url_.spec(), tab_title_, base::Time::Now().InMillisecondsSinceUnixEpoch(),
                  base::BindOnce(&PdfSnapshotJob::OnRead, weak_.GetWeakPtr()));
  }

  void OnRead(mojom::SnapshotPdfResultPtr result) {
    reader_.reset();
    if (finished_) return;
    // The reader's process parses an untrusted file: what it sends back arrives as bytes, and their sizes are checked before anything is parsed,
    // allocated or copied for them.
    if (!result || result->json.size() > kSnapshotPdfReplyJsonBytes || result->images.size() > kSnapshotPdfReplyImages)
      return Fail(u"This PDF couldn't be read.");
    for (const mojom::SnapshotPdfImagePtr& image : result->images) {
      if (!image || image->width > 1000 || image->height > 2400 ||
          !SnapshotPdfReplyImageFits(image->id, static_cast<int>(image->width), static_cast<int>(image->height)) ||
          image->rgba.size() != static_cast<size_t>(image->width) * image->height * 4)
        return Fail(u"This PDF couldn't be read.");
    }
    const base::span<const uint8_t> json_bytes(result->json);
    const std::string text(json_bytes.begin(), json_bytes.end());
    result->json = mojo_base::BigBuffer();
    std::optional<base::DictValue> json = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
    if (!json) return Fail(u"This PDF couldn't be read.");
    if (const base::DictValue* refused = json->FindDict("refused")) {
      const std::string* code = refused->FindString("code");
      return Fail(SnapshotRefusalText(code ? *code : ""));
    }
    if (const std::string* title = json->FindString("title")) place_.title = *title;
    timeout_.Stop();
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
        base::BindOnce(&WritePdfSnapshotFile, std::move(text), std::move(result->images)), base::BindOnce(&PdfSnapshotJob::OnWritten, weak_.GetWeakPtr()));
  }

  void OnWritten(Written written) {
    if (finished_) return;
    KeepSnapshot(place_, std::move(written), base::BindOnce(&PdfSnapshotJob::OnKept, weak_.GetWeakPtr()));
  }
  void OnKept(std::u16string failure) {
    failure_ = std::move(failure);
    Finish();
  }

  void Fail(std::u16string text) {
    if (finished_) return;
    failure_ = text.empty() ? u"This PDF couldn't be read." : std::move(text);
    Finish();
  }
  void OnReaderProcess(const base::Process& process) { reader_process_ = process.Duplicate(); }
  // The browser stops waiting. A reader still busy with the file (one PDFium call can outlast its own 40 s limit) is ended: dropping the pipe
  // alone leaves it running until that call returns.
  void TimedOut() {
    if (!finished_ && reader_ && reader_process_.IsValid()) reader_process_.Terminate(content::RESULT_CODE_KILLED_BAD_MESSAGE, /*wait=*/false);
    Fail(u"The snapshot took too long.");
  }
  // Ends the job, from a callback or an observer: the object goes later.
  void Finish() {
    if (finished_) return;
    finished_ = true;
    timeout_.Stop();
    reader_.reset();
    if (contents_) Running().erase(contents_);
    contents_ = nullptr;
    Observe(nullptr);
    if (!failure_.empty() && place_.browser) Notice(place_.browser.get(), failure_);
    base::SequencedTaskRunner::GetCurrentDefault()->DeleteSoon(FROM_HERE, this);
  }

  SnapshotPlace place_;
  base::Process reader_process_;
  raw_ptr<content::WebContents> contents_;  // a key into Running() until the bytes are copied; never dereferenced
  const GURL url_;
  const std::string tab_title_;
  mojo::Remote<mojom::SnapshotPdfReader> reader_;
  base::OneShotTimer timeout_;
  bool copied_ = false;
  bool finished_ = false;
  std::u16string failure_;
  base::WeakPtrFactory<PdfSnapshotJob> weak_{this};
};

content::WebContents* ContentsOf(tabs::TabInterface* tab) { return tab ? tab->GetContents() : nullptr; }

std::optional<std::string> SnapshotIdOfTab(const tabs::TabInterface* tab) {
  content::WebContents* contents = tab ? const_cast<tabs::TabInterface*>(tab)->GetContents() : nullptr;
  if (!contents) return std::nullopt;
  if (auto id = SnapshotIdOf(contents->GetLastCommittedURL())) return id;
  if (auto id = SnapshotIdOf(contents->GetVisibleURL())) return id;
  return SnapshotIdOf(SavedURL(contents));
}

// The live page of a snapshot: from the tab's own address (it carries it), else from the index.
void WithLiveURL(Profile* profile, const std::string& id, base::OnceCallback<void(GURL)> done) {
  ListSnapshots(profile, base::BindOnce(
                             [](std::string id, base::OnceCallback<void(GURL)> done, SnapshotListing listing) {
                               for (const auto& e : listing.entries) {
                                 if (e.id == id) {
                                   std::move(done).Run(GURL(e.url));
                                   return;
                                 }
                               }
                               std::move(done).Run(GURL());
                             },
                             id, std::move(done)));
}

}  // namespace

std::u16string SnapshotDisabledReason(BrowserWindowInterface* browser) { return SnapshotPageReason(ActiveContents(browser)); }

std::u16string SnapshotPageReason(content::WebContents* contents) {
  if (!contents) return u"There's no page to save.";
  std::u16string reason = SnapshotRefusal(StateOf(contents));
  if (!reason.empty()) return reason;
  if (Running().count(contents)) return u"A snapshot of this page is being saved.";
  return u"";
}

bool CanTakeSnapshot(BrowserWindowInterface* browser) {
  content::WebContents* contents = ActiveContents(browser);
  if (!contents) return false;
  // Private windows don't offer it at all; other reasons show on the command.
  Profile* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  return !profile->IsOffTheRecord() && !profile->IsGuestSession() && CanUseSpaces(browser);
}

void TakeSnapshotCommand(BrowserWindowInterface* browser) {
  if (!CanTakeSnapshot(browser)) return;
  const std::u16string reason = SnapshotDisabledReason(browser);
  if (!reason.empty()) {
    Notice(browser, reason);
    return;
  }
  ShowSnapshotPanel(browser, ActiveContents(browser));
}

void PrecheckSnapshot(content::WebContents* contents, base::OnceCallback<void(SnapshotPrecheck)> done) {
  if (IsPdf(contents)) {  // the reader decides when it opens the file; a PDF has no Reader of its own
    SnapshotPrecheck precheck;
    precheck.pdf = true;
    std::move(done).Run(precheck);
    return;
  }
  const bool picture = contents && base::StartsWith(contents->GetContentsMimeType(), "image/");
  content::RenderFrameHost* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (!frame || !frame->IsRenderFrameLive() || ExtractorSource().empty()) {
    SnapshotPrecheck precheck;
    precheck.picture = picture;
    std::move(done).Run(precheck);
    return;
  }
  frame->ExecuteJavaScriptInIsolatedWorld(
      base::UTF8ToUTF16(ExtractorSource() + "\n;__crescentSnapshot.precheck()"),
      base::BindOnce(
          [](bool picture, base::OnceCallback<void(SnapshotPrecheck)> done, base::Value value) {
            SnapshotPrecheck precheck;
            precheck.picture = picture;
            const std::string* text = value.GetIfString();
            std::optional<base::DictValue> dict = text ? base::JSONReader::ReadDict(*text, base::JSON_PARSE_RFC) : std::nullopt;
            if (dict) {
              precheck.ok = dict->FindBool("ok").value_or(true);
              const std::string* code = dict->FindString("code");
              if (!precheck.ok) precheck.reason = SnapshotRefusalText(code ? *code : "");
              precheck.reader = dict->FindBool("readerAvailable").value_or(false);
            }
            std::move(done).Run(precheck);
          },
          picture, std::move(done)),
      ISOLATED_WORLD_ID_CHROME_INTERNAL);
}

void TakeSnapshot(BrowserWindowInterface* browser, content::WebContents* contents, const std::string& space, const std::string& mode) {
  if (!browser || !contents) return;
  const std::u16string reason = SnapshotRefusal(StateOf(contents));
  if (!reason.empty()) {
    Notice(browser, reason);
    return;
  }
  if (IsPdf(contents)) {
    PdfSnapshotJob::Start(browser, contents, space);
    return;
  }
  browser->GetProfile()->GetPrefs()->SetString(kSnapshotModePref, mode == "reader" ? "reader" : "page");
  SnapshotJob::Start(browser, contents, space, mode);
}

bool IsSnapshotTab(const tabs::TabInterface* tab) { return SnapshotIdOfTab(tab).has_value(); }

GURL LiveURLOfTab(tabs::TabInterface* tab) {
  content::WebContents* contents = ContentsOf(tab);
  if (!contents) return GURL();
  for (const GURL& url : {contents->GetLastCommittedURL(), contents->GetVisibleURL(), SavedURL(contents)}) {
    const GURL live = SnapshotLiveURLOf(url);
    if (live.is_valid()) return live;
  }
  return GURL();
}

void OpenLivePage(BrowserWindowInterface* browser, tabs::TabInterface* tab) {
  const std::optional<std::string> id = SnapshotIdOfTab(tab);
  content::WebContents* contents = ContentsOf(tab);
  if (!id || !contents) return;
  if (const GURL live = LiveURLOfTab(tab); live.is_valid()) {
    OpenBeside(contents, live);
    return;
  }
  WithLiveURL(Profile::FromBrowserContext(contents->GetBrowserContext()), *id,
              base::BindOnce(
                  [](base::WeakPtr<content::WebContents> contents, GURL url) {
                    if (contents && url.SchemeIsHTTPOrHTTPS()) OpenBeside(contents.get(), url);
                  },
                  contents->GetWeakPtr()));
}

void CopyLivePageLink(tabs::TabInterface* tab) {
  const std::optional<std::string> id = SnapshotIdOfTab(tab);
  content::WebContents* contents = ContentsOf(tab);
  if (!id || !contents) return;
  if (const GURL live = LiveURLOfTab(tab); live.is_valid()) {
    ui::ScopedClipboardWriter writer(ui::ClipboardBuffer::kCopyPaste);
    writer.WriteText(base::UTF8ToUTF16(DisplaySpec(live)));
    return;
  }
  WithLiveURL(Profile::FromBrowserContext(contents->GetBrowserContext()), *id, base::BindOnce([](GURL url) {
                if (!url.SchemeIsHTTPOrHTTPS()) return;
                ui::ScopedClipboardWriter writer(ui::ClipboardBuffer::kCopyPaste);
                writer.WriteText(base::UTF8ToUTF16(DisplaySpec(url)));
              }));
}

bool CanOpenLivePage(BrowserWindowInterface* browser) {
  TabStripModel* model = browser ? browser->GetTabStripModel() : nullptr;
  tabs::TabInterface* tab = model ? model->GetActiveTab() : nullptr;
  return tab && IsSnapshotTab(tab);
}

void OpenActiveLivePage(BrowserWindowInterface* browser) {
  if (!CanOpenLivePage(browser)) return;
  OpenLivePage(browser, browser->GetTabStripModel()->GetActiveTab());
}

void ShowSnapshotNotice(BrowserWindowInterface* browser, const std::u16string& text) {
  if (!text.empty()) Notice(browser, text);
}

void OpenLastSnapshot(BrowserWindowInterface* browser) {
  if (!browser) return;
  auto it = LastSaved().find(browser->GetSessionID());
  if (it == LastSaved().end() || !browser->GetTabStripModel()) return;
  TabStripModel* model = browser->GetTabStripModel();
  const int index = IndexOfIdentity(model, it->second);
  if (index != TabStripModel::kNoTab) model->ActivateTabAt(index);
}

void OpenBeside(content::WebContents* contents, const GURL& url) {
  tabs::TabInterface* tab = tabs::TabInterface::MaybeGetFromContents(contents);
  BrowserWindowInterface* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
  if (!window || !url.SchemeIsHTTPOrHTTPS()) return;
  const ScopedNewTabSpace space(window, tab);  // (its Space need not be the one the window shows: a card of the Spaces page)
  NavigateParams params(window, url, ui::PAGE_TRANSITION_LINK);
  params.disposition = WindowOpenDisposition::kNewForegroundTab;
  // A new page is a tab, and tabs can't sit among the pins: beside a pinned snapshot, it goes to the top of Today (as crescent/peek_policy.h does).
  TabStripModel* model = window->GetTabStripModel();
  params.tabstrip_index = tab->IsPinned() ? model->IndexOfFirstNonPinnedTab() : model->GetIndexOfWebContents(contents) + 1;
  Navigate(&params);
}

}  // namespace crescent
