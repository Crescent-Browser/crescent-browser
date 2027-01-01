// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/page_capture.h"

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/command_line.h"
#include "build/build_config.h"
#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/memory/read_only_shared_memory_region.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/task/bind_post_task.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#if BUILDFLAG(IS_MAC)
#include "base/mac/mac_util.h"
#endif
#include "chrome/browser/devtools/devtools_availability_checker.h"
#include "chrome/browser/download/download_prefs.h"
#include "chrome/browser/enterprise/data_protection/data_protection_navigation_controller.h"
#include "chrome/browser/image_editor/screenshot_flow.h"
#include "chrome/browser/platform_util.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/select_file_policy/chrome_select_file_policy.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/pref_names.h"
#include "chrome/common/chrome_render_frame.mojom.h"
#include "content/public/browser/weak_document_ptr.h"
#include "mojo/public/cpp/bindings/associated_remote.h"
#include "third_party/blink/public/common/associated_interfaces/associated_interface_provider.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "components/viz/common/frame_sinks/copy_output_result.h"
#include "content/public/browser/browser_context.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/devtools_agent_host_client.h"
#include "content/public/browser/global_routing_id.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "crescent/download_names.h"
#include "crescent/notices.h"
#include "crescent/page_capture_policy.h"
#include "crescent/prism_views.h"
#include "crescent/themes.h"
#include "crescent/user_file_save.h"
#include "crescent/workspace_commands.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "third_party/skia/include/core/SkColorSpace.h"
#include "third_party/skia/include/core/SkImageInfo.h"
#include "third_party/skia/include/core/SkBlurTypes.h"
#include "third_party/skia/include/core/SkCanvas.h"
#include "third_party/skia/include/core/SkImage.h"
#include "third_party/skia/include/core/SkMaskFilter.h"
#include "third_party/skia/include/core/SkPaint.h"
#include "third_party/skia/include/core/SkRRect.h"
#include "third_party/skia/include/core/SkSamplingOptions.h"
#include "third_party/skia/include/effects/SkGradient.h"
#include "ui/shell_dialogs/select_file_dialog.h"
#include "ui/shell_dialogs/selected_file_info.h"
#include "ui/base/clipboard/clipboard_buffer.h"
#include "ui/base/clipboard/scoped_clipboard_writer.h"
#include "ui/gfx/codec/png_codec.h"
#include "ui/gfx/geometry/size.h"

namespace crescent {
namespace {

content::WebContents* ActiveContents(BrowserWindowInterface* browser) {
  if (!browser) return nullptr;
  TabStripModel* model = browser->GetTabStripModel();
  return model ? model->GetActiveWebContents() : nullptr;
}

// DisableScreenshots, or enterprise screenshot protection on this page (which
// also keeps it out of OS capture): Crescent's captures read the page itself,
// so they check both.
bool CaptureBlocked(content::WebContents* contents) {
  const Profile* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  return profile->GetPrefs()->GetBoolean(prefs::kDisableScreenshots) ||
         enterprise_data_protection::IsScreenShareBlocked(contents);
}

// Where a capture goes, fixed when it starts.
struct CaptureContext {
  base::WeakPtr<BrowserWindowInterface> browser;
  base::WeakPtr<content::WebContents> contents;
  bool off_the_record = false;  // kept on this Mac, out of clipboard history
  std::u16string title;         // the page's, when the capture started (a Save panel suggests it)
};

CaptureContext ContextFor(BrowserWindowInterface* browser, content::WebContents* contents) {
  return {browser->GetWeakPtr(), contents->GetWeakPtr(), contents->GetBrowserContext()->IsOffTheRecord(),
          contents->GetTitle()};
}

void Notify(const base::WeakPtr<BrowserWindowInterface>& browser, const std::u16string& text) {
  if (browser) ShowCaptureNotice(browser.get(), text);
}

// The test folder (kCaptureDirSwitch): creates the first free "<kind>-N.png".
// Creating rather than checking then writing, two saves never share a name.
bool SaveCapture(const base::FilePath& dir, CaptureKind kind, std::vector<uint8_t> png) {
  if (!base::CreateDirectory(dir)) return false;
  for (int number = 1; number < 10000; ++number) {
    base::File file(dir.AppendASCII(CaptureFileName(kind, number)), base::File::FLAG_CREATE | base::File::FLAG_WRITE);
    if (file.IsValid()) return file.WriteAtCurrentPosAndCheck(png);
    if (file.error_details() != base::File::FILE_ERROR_EXISTS) return false;
  }
  return false;
}

// ---- Portrait mode -------------------------------------------------------

// The card's two colours, read from the Space on show when the capture starts.
struct PortraitLook {
  uint32_t top = 0xFF202030u, bottom = 0xFF403060u;
};

PortraitLook PortraitLookFor(BrowserWindowInterface* browser) {
  const ThemeTokens tokens = SpaceThemeTokens(browser->GetProfile(), ActiveSpace(browser));
  const PortraitBackdrop backdrop = PortraitBackdropFor(tokens.sidebar_top, tokens.sidebar_bottom, tokens.accent, ThemeIsColourWash(tokens));
  return {backdrop.top, backdrop.bottom};
}

// The page, scaled to the card's width, on a diagonal gradient with a soft
// shadow under it and its corners rounded (crescent/page_capture_policy.h
// has the sizes). Off the UI thread. `cut` says the card is shorter than the
// page asked for.
struct PortraitCard {
  SkBitmap bitmap;
  bool cut = false;
};
PortraitCard ComposePortrait(const SkBitmap& page, double device_scale, PortraitLook look) {
  const std::optional<PortraitLayout> layout = PortraitLayoutFor(page.width(), page.height(), device_scale);
  if (!layout) return {};
  SkBitmap card;
  if (!card.tryAllocN32Pixels(layout->canvas_width, layout->canvas_height)) return {};
  SkCanvas canvas(card);
  const SkRect canvas_rect = SkRect::MakeWH(layout->canvas_width, layout->canvas_height);
  {
    const SkPoint line[2] = {{0, 0}, {canvas_rect.width(), canvas_rect.height()}};
    const SkColor4f colors[2] = {SkColor4f::FromColor(look.top), SkColor4f::FromColor(look.bottom)};
    SkPaint background;
    background.setShader(SkShaders::LinearGradient(line, SkGradient(SkGradient::Colors(colors, SkTileMode::kClamp), {})));
    canvas.drawRect(canvas_rect, background);
  }
  const SkRect page_rect = SkRect::MakeXYWH(layout->page_x, layout->page_y, layout->page_width, layout->page_height);
  const SkRRect rounded = SkRRect::MakeRectXY(page_rect, layout->radius, layout->radius);
  {
    SkPaint shadow;
    shadow.setAntiAlias(true);
    shadow.setColor(SkColorSetARGB(110, 0, 0, 0));
    shadow.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, layout->shadow_sigma));
    SkRRect dropped = rounded;
    dropped.offset(0, layout->shadow_drop);
    canvas.drawRRect(dropped, shadow);
  }
  sk_sp<SkImage> image = SkImages::RasterFromBitmap(page);
  if (!image) return {};
  canvas.save();
  canvas.clipRRect(rounded, /*doAntiAlias=*/true);
  canvas.drawImageRect(image.get(), SkRect::MakeWH(page.width(), layout->source_height), page_rect,
                       SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear), nullptr,
                       SkCanvas::kStrict_SrcRectConstraint);
  canvas.restore();
  card.setImmutable();
  return {std::move(card), layout->cut};
}

// The confirmed save: the PNG goes to a temporary file beside the chosen one
// and replaces it only once whole, so a file the person agreed to replace
// can't be left half written; Finder tags typed in the panel go on after.
// Shared by portrait, full-page and image captures.
bool WriteCard(base::FilePath path, std::vector<uint8_t> png, std::vector<std::string> tags) {
  // Not the Profile's atomic writer (see user_file_save.h): it would register
  // this folder, chosen by the person, for a cleaner that deletes old *.tmp
  // files there on Windows. The save itself keeps the permissions of a file it
  // replaces (read from the destination, never through a symbolic link, before
  // the replace) and makes a new capture owner-only: a capture from a Private
  // window saved into a shared folder is never made more readable than that.
  if (!SaveToUserPath(path, std::string_view(reinterpret_cast<const char*>(png.data()), png.size()),
                      UserFileMode::kKeepExisting)) {
    return false;
  }
#if BUILDFLAG(IS_MAC)
  if (!tags.empty()) base::mac::SetFileTags(path, tags);
#endif
  return true;
}

// The Save panel: owns itself until the person answers it and the file is
// written. One at a time (a second panel on one window is refused on
// Windows). The PNG is encoded before the panel shows, off the UI thread.
class CaptureSaver : public ui::SelectFileDialog::Listener {
 public:
  static void Start(const CaptureContext& context, CaptureKind kind, const SkBitmap& card, const std::optional<FullPageClip>& clip) {
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
        base::BindOnce(
            [](SkBitmap card) { return gfx::PNGCodec::EncodeBGRASkBitmap(card, /*discard_transparency=*/false); }, card),
        base::BindOnce(&CaptureSaver::ShowPanel, context, kind, clip));
  }

  CaptureSaver(const CaptureSaver&) = delete;
  CaptureSaver& operator=(const CaptureSaver&) = delete;

  // ui::SelectFileDialog::Listener:
  void FileSelected(const ui::SelectedFileInfo& file, int index) override {
    // The panel can stay open a long while: the page may have gone, or
    // screenshots been turned off for it, since the capture was taken.
    if (!context_.contents || CaptureBlocked(context_.contents.get())) {
      Notify(context_.browser, context_.contents ? CaptureBlockedText() : CaptureFailedText());
      delete this;
      return;
    }
    std::vector<std::string> tags;
#if BUILDFLAG(IS_MAC)
    tags = file.file_tags;
#endif
    // A save the person confirmed finishes even if the browser is quitting.
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_BLOCKING, base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
        base::BindOnce(&WriteCard, file.file_path, std::move(png_), std::move(tags)),
        base::BindOnce(&CaptureSaver::Saved, base::Unretained(this)));
  }
  void FileSelectionCanceled() override { delete this; }

 private:
  CaptureSaver(CaptureContext context, CaptureKind kind, std::optional<FullPageClip> clip, std::vector<uint8_t> png)
      : context_(std::move(context)),
        kind_(kind),
        clip_(std::move(clip)),
        png_(std::move(png)),
        dialog_(ui::SelectFileDialog::Create(this, std::make_unique<ChromeSelectFilePolicy>(context_.contents.get()))) {
    Open() = this;
  }
  ~CaptureSaver() override {
    if (Open() == this) Open() = nullptr;
    dialog_->ListenerDestroyed();
  }

  // The panel on screen, if any.
  static CaptureSaver*& Open() {
    static CaptureSaver* open = nullptr;
    return open;
  }

  static void ShowPanel(CaptureContext context, CaptureKind kind, std::optional<FullPageClip> clip,
                        std::optional<std::vector<uint8_t>> png) {
    if (!context.browser || !context.contents) return;  // the window is gone: nothing to show a panel on
    if (Open()) {
      Notify(context.browser, CaptureBusyText());
      return;
    }
    if (!png || CaptureBlocked(context.contents.get())) {
      Notify(context.browser, png ? CaptureBlockedText() : CaptureFailedText());
      return;
    }
    content::WebContents* contents = context.contents.get();
    const base::FilePath folder =
        DownloadPrefs::FromBrowserContext(contents->GetBrowserContext())->SaveFilePath();
    const base::FilePath suggested =
        kind == CaptureKind::kImage ? folder.AppendASCII("Image capture.png")
                                    : folder.Append(base::FilePath::FromUTF16Unsafe(PortraitFileName(context.title)));
    gfx::NativeWindow parent = context.browser->GetWindow()->GetNativeWindow();
    auto* saver = new CaptureSaver(std::move(context), kind, std::move(clip), std::move(*png));
    ui::SelectFileDialog::FileTypeInfo types;
    types.extensions = {{FILE_PATH_LITERAL("png")}};
    types.include_all_files = false;
    saver->dialog_->SelectFile(ui::SelectFileDialog::SELECT_SAVEAS_FILE, std::u16string(), suggested, &types, 1,
                               FILE_PATH_LITERAL("png"), parent);
  }

  void Saved(bool written) {
    Notify(context_.browser,
           written ? CaptureNoticeText(kind_, true, clip_ ? &*clip_ : nullptr) : CaptureSaveFailedText());
    delete this;
  }

  CaptureContext context_;
  CaptureKind kind_;
  std::optional<FullPageClip> clip_;
  std::vector<uint8_t> png_;
  scoped_refptr<ui::SelectFileDialog> dialog_;
};

// The pixel layout of a capture reply: tightly packed N32 premultiplied pixels
// in sRGB, the same as the renderer converts to (chrome_render_frame_observer.cc
// in 0004-pinned-stash-lifecycle.patch). Explicit, so a wide-gamut image is
// converted rather than reinterpreted, and the PNG is tagged as sRGB.
SkImageInfo CaptureBitmapInfo(int width, int height) {
  return SkImageInfo::Make(width, height, kN32_SkColorType, kPremul_SkAlphaType, SkColorSpace::MakeSRGB());
}

// The bitmap in a reply to RequestBitmapForContextNodeWithLimits, or an empty
// one for a reply that is not what was asked for. The renderer is not trusted.
// The pixels arrive as a shared-memory region that is not mapped yet: the size
// and the region's length are checked (CaptureReplyShapeValid) first, so a
// region over the limits is never mapped, then it is mapped read-only, copied
// into a bitmap of its own (the sender could go on changing the region) and
// unmapped when this returns. The bitmap is explicit sRGB, the colour space the
// renderer converted to (CaptureBitmapInfo).
SkBitmap BitmapFromCaptureReply(const chrome::mojom::CrescentCaptureBitmap& reply) {
  if (!reply.pixels.IsValid() || !CaptureReplyShapeValid(reply.width, reply.height, reply.pixels.GetSize())) {
    return SkBitmap();
  }
  const SkImageInfo info = CaptureBitmapInfo(reply.width, reply.height);
  const base::ReadOnlySharedMemoryMapping mapping = reply.pixels.Map();
  if (!mapping.IsValid() || mapping.size() != info.computeMinByteSize()) return SkBitmap();
  SkBitmap bitmap;
  if (!bitmap.tryAllocPixels(info, info.minRowBytes()) || bitmap.computeByteSize() != mapping.size()) {
    return SkBitmap();
  }
  UNSAFE_BUFFERS(base::span(static_cast<uint8_t*>(bitmap.getPixels()), mapping.size()))
      .copy_from(mapping.GetMemoryAsSpan<uint8_t>());
  bitmap.notifyPixelsChanged();
  bitmap.setImmutable();
  return bitmap;
}

// Copies the capture (or saves it, in a test run) and says so.
void Deliver(const CaptureContext& context, CaptureKind kind, std::optional<FullPageClip> clip, const SkBitmap& bitmap) {
  if (bitmap.drawsNothing()) {
    Notify(context.browser, CaptureFailedText());
    return;
  }
  // The page may have changed (or been covered by a rule) while it ran; with
  // the tab gone that can't be checked, so nothing is delivered.
  if (!context.contents) {
    Notify(context.browser, CaptureFailedText());
    return;
  }
  if (CaptureBlocked(context.contents.get())) {
    Notify(context.browser, CaptureBlockedText());
    return;
  }
  const auto* command_line = base::CommandLine::ForCurrentProcess();
  if (command_line->HasSwitch(kCaptureDirSwitch)) {
    std::optional<std::vector<uint8_t>> png =
        gfx::PNGCodec::EncodeBGRASkBitmap(bitmap, /*discard_transparency=*/false);
    if (!png) {
      Notify(context.browser, CaptureFailedText());
      return;
    }
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
        base::BindOnce(&SaveCapture, command_line->GetSwitchValuePath(kCaptureDirSwitch), kind, std::move(*png)),
        base::BindOnce(
            [](base::WeakPtr<BrowserWindowInterface> browser, CaptureKind kind, std::optional<FullPageClip> clip,
               bool saved) {
              Notify(browser, saved ? CaptureNoticeText(kind, true, clip ? &*clip : nullptr) : CaptureFailedText());
            },
            context.browser, kind, clip));
    return;
  }
  if (kind == CaptureKind::kPortrait || kind == CaptureKind::kImage) {
    CaptureSaver::Start(context, kind, bitmap, clip);
    return;
  }
  ui::ScopedClipboardWriter writer(ui::ClipboardBuffer::kCopyPaste);
  if (context.off_the_record) writer.MarkAsOffTheRecord();
  writer.WriteImage(bitmap);
  Notify(context.browser, CaptureNoticeText(kind, false, clip ? &*clip : nullptr));
}

// Per tab: the area capture's overlay and whether a full-page capture runs.
class CaptureState : public content::WebContentsUserData<CaptureState> {
 public:
  CaptureState(const CaptureState&) = delete;
  CaptureState& operator=(const CaptureState&) = delete;
  ~CaptureState() override;

  static CaptureState* For(content::WebContents* contents) {
    CreateForWebContents(contents);
    return FromWebContents(contents);
  }

  bool area_active() const { return flow_ && flow_->IsCaptureModeActive(); }
  void StartArea(BrowserWindowInterface* browser);
  void CancelArea() {
    if (area_active()) flow_->CancelCapture();
  }
  bool full_page_running() const { return full_page_running_; }
  void set_full_page_running(bool running) { full_page_running_ = running; }
  base::WeakPtr<CaptureState> GetWeakPtr() { return weak_factory_.GetWeakPtr(); }

 private:
  friend class content::WebContentsUserData<CaptureState>;
  explicit CaptureState(content::WebContents* contents);

  void OnAreaSelected(CaptureContext context, const image_editor::RegionSelectionResult& result);

  // Kept until the next capture: the flow runs its callback from inside
  // itself.
  std::unique_ptr<image_editor::ScreenshotFlow> flow_;
  bool full_page_running_ = false;
  base::WeakPtrFactory<CaptureState> weak_factory_{this};

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

CaptureState::CaptureState(content::WebContents* contents) : content::WebContentsUserData<CaptureState>(*contents) {}

CaptureState::~CaptureState() = default;

// Shift+Cmd+2. Chromium's screenshot flow draws the dimmed overlay and the
// selection, and hands back the area. The pixels come from the page's own
// surface (CopyFromSurface), not a screen grab, so no screen-recording
// permission is needed and nothing over the page is captured.
void CaptureState::StartArea(BrowserWindowInterface* browser) {
  flow_ = std::make_unique<image_editor::ScreenshotFlow>(&GetWebContents());
  flow_->StartForRegionSelection(
      base::BindOnce(&CaptureState::OnAreaSelected, weak_factory_.GetWeakPtr(), ContextFor(browser, &GetWebContents())));
}

void CaptureState::OnAreaSelected(CaptureContext context, const image_editor::RegionSelectionResult& result) {
  if (result.result_code != image_editor::ScreenshotCaptureResultCode::SUCCESS || result.selected_rect.IsEmpty())
    return;
  content::RenderWidgetHostView* view = GetWebContents().GetRenderWidgetHostView();
  if (!view || !view->IsSurfaceAvailableForCopy()) {
    Deliver(context, CaptureKind::kArea, std::nullopt, SkBitmap());
    return;
  }
  view->CopyFromSurface(
      result.selected_rect, gfx::Size(), base::Seconds(5),
      base::BindPostTask(base::SequencedTaskRunner::GetCurrentDefault(),
                         base::BindOnce(
                             [](CaptureContext context, const content::CopyFromSurfaceResult& copy) {
                               Deliver(context, CaptureKind::kArea, std::nullopt,
                                       copy.has_value() ? copy->bitmap : SkBitmap());
                             },
                             std::move(context))));
}

WEB_CONTENTS_USER_DATA_KEY_IMPL(CaptureState);

// The area capture showing anywhere: only one shows at a time. Shift+Cmd+2
// ends it from its own tab, and from another tab, pane or window ends it and
// starts one there.
base::WeakPtr<CaptureState>& ActiveAreaCapture() {
  static base::NoDestructor<base::WeakPtr<CaptureState>> active;
  return *active;
}

// The screenshot's PNG as a bitmap; in portrait mode, as the card (off the UI
// thread, where this runs).
PortraitCard DecodeScreenshot(std::string base64, bool portrait, double device_scale, PortraitLook look) {
  const std::optional<std::vector<uint8_t>> png = DecodeScreenshotData(base64);
  SkBitmap page = png ? gfx::PNGCodec::Decode(*png) : SkBitmap();
  if (!portrait || page.drawsNothing()) return {std::move(page), false};
  // Never changed from here: Skia then shares its pixels with the image the
  // composite draws, rather than copying a page-sized bitmap.
  page.setImmutable();
  return ComposePortrait(page, device_scale, look);
}

// "Copy Full-Page Capture": the DevTools protocol, in process, sizes the page
// (Page.getLayoutMetrics) and captures all of it (Page.captureScreenshot with
// captureBeyondViewport). One per tab at a time. The capture resizes the
// page's view, hides its scrollbars and records the whole document, and
// Chromium puts that back only when it sends the reply, so once the
// screenshot is asked for this waits for the reply. Chromium can drop it (a
// navigation swaps the page, the renderer hangs): then, after a long wait or
// soon after the page changes, this puts the view size and the page settings
// back itself before letting go. Owns itself until it finishes.
class FullPageCapture : public content::DevToolsAgentHostClient, public content::WebContentsObserver {
 public:
  static void Start(BrowserWindowInterface* browser, content::WebContents* contents, CaptureKind kind) {
    // Another client (DevTools, an extension's or a tool's debugger) would
    // lose its device emulation to this session's.
    if (content::DevToolsAgentHost::HasFor(contents) &&
        content::DevToolsAgentHost::GetOrCreateFor(contents)->IsAttached()) {
      ShowCaptureNotice(browser, CaptureDebuggerText());
      return;
    }
    content::RenderWidgetHostView* view = contents->GetRenderWidgetHostView();
    CaptureState* state = CaptureState::For(contents);
    state->CancelArea();  // it would be drawn over the resized page
    state->set_full_page_running(true);
    (new FullPageCapture(ContextFor(browser, contents), contents, view ? view->GetDeviceScaleFactor() : 1.f, kind,
                         kind == CaptureKind::kPortrait ? PortraitLookFor(browser) : PortraitLook()))
        ->Attach(contents);
  }

  FullPageCapture(const FullPageCapture&) = delete;
  FullPageCapture& operator=(const FullPageCapture&) = delete;

  // content::DevToolsAgentHostClient:
  void DispatchProtocolMessage(content::DevToolsAgentHost* host, base::span<const uint8_t> message) override;
  void AgentHostClosed(content::DevToolsAgentHost* host) override;

  // content::WebContentsObserver: the page changing while the screenshot is
  // pending means its reply may never come.
  void PrimaryPageChanged(content::Page& page) override { ExpectLostReply(); }
  void RenderFrameHostChanged(content::RenderFrameHost* old_host, content::RenderFrameHost* new_host) override {
    if (old_host && old_host->GetGlobalId() == frame_id_) ExpectLostReply();
  }
  void PrimaryMainFrameRenderProcessGone(base::TerminationStatus status) override { ExpectLostReply(); }

 private:
  static constexpr int kLayoutId = 1;
  static constexpr int kScreenshotId = 2;

  FullPageCapture(CaptureContext context, content::WebContents* contents, float device_scale, CaptureKind kind,
                  PortraitLook look);
  ~FullPageCapture() override;

  void Attach(content::WebContents* contents);
  void Send(const std::string& message);
  void RequestScreenshot();
  void ExpectLostReply();
  // No reply: what Chromium would have restored with it, then give up.
  void RestoreAndGiveUp();
  // Replies arrive while the host dispatches to this client: detaching (and
  // deleting) then would pull the session out from under it, so finishing is
  // always posted.
  void FinishSoon(SkBitmap bitmap);
  void Finish(PortraitCard capture);

  CaptureContext context_;
  const float device_scale_;
  const CaptureKind kind_;  // kFullPage: to the clipboard; kPortrait: on a card, through a Save panel
  const PortraitLook look_;
  scoped_refptr<content::DevToolsAgentHost> host_;
  // Before the screenshot is asked for: 20 s. After: a minute, or 5 s once
  // the page has changed.
  base::OneShotTimer timeout_;
  std::optional<FullPageClip> clip_;
  bool screenshot_requested_ = false;
  // The main frame, and its view's size, when the screenshot was asked for.
  content::GlobalRenderFrameHostId frame_id_;
  gfx::Size original_view_size_;
  bool finishing_ = false;
  base::WeakPtrFactory<FullPageCapture> weak_factory_{this};
};

FullPageCapture::FullPageCapture(CaptureContext context, content::WebContents* contents, float device_scale,
                                 CaptureKind kind, PortraitLook look)
    : content::WebContentsObserver(contents),
      context_(std::move(context)),
      device_scale_(device_scale),
      kind_(kind),
      look_(look) {}

FullPageCapture::~FullPageCapture() = default;

void FullPageCapture::Attach(content::WebContents* contents) {
  host_ = content::DevToolsAgentHost::GetOrCreateFor(contents);
  if (!host_ || !host_->AttachClient(this)) {
    host_ = nullptr;
    FinishSoon(SkBitmap());
    return;
  }
  timeout_.Start(FROM_HERE, base::Seconds(20),
                 base::BindOnce(&FullPageCapture::FinishSoon, base::Unretained(this), SkBitmap()));
  Send(LayoutMetricsRequest(kLayoutId));
}

void FullPageCapture::Send(const std::string& message) {
  if (host_ && !message.empty()) host_->DispatchProtocolMessage(this, base::as_byte_span(message));
}

void FullPageCapture::DispatchProtocolMessage(content::DevToolsAgentHost*, base::span<const uint8_t> message) {
  if (finishing_) return;
  std::optional<ProtocolReply> reply =
      ParseProtocolReply(std::string_view(reinterpret_cast<const char*>(message.data()), message.size()));
  // Unreadable: the reply can't be told from it. (A screenshot reply is sent
  // after the page is restored, so letting go is safe.)
  if (!reply) {
    FinishSoon(SkBitmap());
    return;
  }
  if (!reply->id) return;  // an event
  if (reply->error) {
    FinishSoon(SkBitmap());
    return;
  }
  if (*reply->id == kLayoutId) {
    const auto size = ContentSizeOf(reply->result);
    clip_ = size ? FullPageClipFor(size->first, size->second, device_scale_) : std::nullopt;
    if (!clip_) {
      FinishSoon(SkBitmap());
      return;
    }
    RequestScreenshot();
  } else if (*reply->id == kScreenshotId) {
    // The page is restored (Chromium did it before replying). Decoding a
    // page-sized PNG takes a while: off the UI thread.
    finishing_ = true;
    timeout_.Stop();
    std::string* data = reply->result.FindString("data");
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
        base::BindOnce(&DecodeScreenshot, data ? std::move(*data) : std::string(), kind_ == CaptureKind::kPortrait,
                       static_cast<double>(device_scale_), look_),
        base::BindOnce(&FullPageCapture::Finish, weak_factory_.GetWeakPtr()));
  }
}

void FullPageCapture::RequestScreenshot() {
  content::WebContents* contents = web_contents();
  content::RenderWidgetHostView* view = contents ? contents->GetRenderWidgetHostView() : nullptr;
  if (!view) {
    FinishSoon(SkBitmap());
    return;
  }
  frame_id_ = contents->GetPrimaryMainFrame()->GetGlobalId();
  original_view_size_ = view->GetViewBounds().size();
  screenshot_requested_ = true;
  timeout_.Start(FROM_HERE, base::Minutes(1),
                 base::BindOnce(&FullPageCapture::RestoreAndGiveUp, base::Unretained(this)));
  Send(FullPageScreenshotRequest(kScreenshotId, *clip_));
}

void FullPageCapture::ExpectLostReply() {
  if (!screenshot_requested_ || finishing_) return;
  timeout_.Start(FROM_HERE, base::Seconds(5),
                 base::BindOnce(&FullPageCapture::RestoreAndGiveUp, base::Unretained(this)));
}

void FullPageCapture::RestoreAndGiveUp() {
  // The view the capture resized (still alive in the back/forward cache, or
  // as the current page), and the page settings recomputed without the
  // capture's. Detaching then turns off its device emulation.
  if (content::RenderFrameHost* frame = content::RenderFrameHost::FromID(frame_id_)) {
    if (content::RenderWidgetHostView* view = frame->GetView()) view->SetSize(original_view_size_);
  }
  if (content::WebContents* contents = web_contents()) contents->NotifyPreferencesChanged();
  FinishSoon(SkBitmap());
}

void FullPageCapture::AgentHostClosed(content::DevToolsAgentHost*) {
  host_ = nullptr;  // already detached
  FinishSoon(SkBitmap());
}

void FullPageCapture::FinishSoon(SkBitmap bitmap) {
  if (finishing_) return;
  finishing_ = true;
  timeout_.Stop();
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(&FullPageCapture::Finish, weak_factory_.GetWeakPtr(), PortraitCard{std::move(bitmap), false}));
}

void FullPageCapture::Finish(PortraitCard capture) {
  if (host_) {
    host_->DetachClient(this);
    host_ = nullptr;
  }
  if (context_.contents) {
    if (auto* state = CaptureState::FromWebContents(context_.contents.get())) state->set_full_page_running(false);
  }
  // The notice names the size a cut capture was saved at: for the card, the
  // card's.
  std::optional<FullPageClip> shown = clip_;
  if (kind_ == CaptureKind::kPortrait && !capture.bitmap.drawsNothing()) {
    shown = FullPageClip{capture.bitmap.width(), capture.bitmap.height(), capture.cut || (clip_ && clip_->cut)};
  }
  Deliver(context_, kind_, shown, capture.bitmap);
  delete this;
}

}  // namespace

bool IsCaptureBlocked(content::WebContents* contents) { return contents && CaptureBlocked(contents); }

bool CanCaptureContents(content::WebContents* contents) {
  if (!contents || contents->IsCrashed() || !contents->GetRenderWidgetHostView() || CaptureBlocked(contents))
    return false;
  // Not while a full-page capture has the page resized.
  const CaptureState* state = CaptureState::FromWebContents(contents);
  return !state || !state->full_page_running();
}

bool CanCapturePage(BrowserWindowInterface* browser) {
  return CanCaptureContents(ActiveContents(browser));
}

bool CanCaptureContextImage(BrowserWindowInterface* browser, content::RenderFrameHost* frame) {
  if (!browser || !frame || !frame->IsActive()) return false;
  auto* contents = content::WebContents::FromRenderFrameHost(frame);
  auto* model = browser->GetTabStripModel();
  if (!model || !contents) return false;
  const int index = model->GetIndexOfWebContents(contents);
  // Both sides of a split are visible. The selected image belongs to the
  // clicked document even if the other pane owns keyboard focus.
  return index != TabStripModel::kNoTab && model->GetTabAtIndex(index)->IsVisible() &&
         CanCaptureContents(contents);
}

void CaptureContextImage(BrowserWindowInterface* browser, content::RenderFrameHost* frame) {
  if (!CanCaptureContextImage(browser, frame)) return;
  auto* contents = content::WebContents::FromRenderFrameHost(frame);
  mojo::AssociatedRemote<chrome::mojom::ChromeRenderFrame> remote;
  frame->GetRemoteAssociatedInterfaces()->GetInterface(&remote);
  auto* renderer = remote.get();
  // Capture Image… has its own request, which refuses an image over the limits
  // in the renderer, before it makes a bitmap. Search by Image and Lens use
  // RequestBitmapForContextNode, which does not refuse and sizes the thumbnail itself.
  renderer->RequestBitmapForContextNodeWithLimits(
      kMaxCaptureSideDevicePixels, static_cast<int64_t>(kMaxCaptureDevicePixels), base::BindOnce(
      [](mojo::AssociatedRemote<chrome::mojom::ChromeRenderFrame>, content::WeakDocumentPtr document,
         CaptureContext context, chrome::mojom::CrescentCaptureBitmapPtr reply) {
        auto* source = document.AsRenderFrameHostIfValid();
        if (!CanCaptureContextImage(context.browser.get(), source)) return;
        // The renderer already refuses an image outside these limits (and
        // replies null); this keeps the rule if a compromised one sends a
        // bitmap that is too large, or numbers that do not match the pixels.
        // Nothing is allocated before the numbers have been checked.
        SkBitmap bitmap = reply ? BitmapFromCaptureReply(*reply) : SkBitmap();
        if (bitmap.drawsNothing()) {
          Notify(context.browser, ImageCaptureFailedText());
          return;
        }
        Deliver(context, CaptureKind::kImage, std::nullopt, bitmap);
      }, std::move(remote), frame->GetWeakDocumentPtr(), ContextFor(browser, contents)));
}

bool CanCopyFullPageCapture(BrowserWindowInterface* browser) {
  if (!CanCapturePage(browser)) return false;
  content::WebContents* contents = ActiveContents(browser);
  // The DevTools protocol is how it captures, so DevTools policy applies.
  return IsInspectionAllowed(Profile::FromBrowserContext(contents->GetBrowserContext()), contents);
}

void StartAreaCapture(BrowserWindowInterface* browser) {
  content::WebContents* contents = ActiveContents(browser);
  base::WeakPtr<CaptureState>& active = ActiveAreaCapture();
  if (active && active->area_active()) {
    const bool here = &active->GetWebContents() == contents;
    active->CancelArea();
    if (here) return;
  }
  if (!contents || !CanCapturePage(browser)) return;
  CaptureState* state = CaptureState::For(contents);
  state->StartArea(browser);
  active = state->GetWeakPtr();
}

void CopyFullPageCapture(BrowserWindowInterface* browser) {
  if (!CanCopyFullPageCapture(browser)) return;
  FullPageCapture::Start(browser, ActiveContents(browser), CaptureKind::kFullPage);
}

bool CanCapturePortrait(BrowserWindowInterface* browser) {
  return CanCopyFullPageCapture(browser);
}

void CapturePortrait(BrowserWindowInterface* browser) {
  if (!CanCapturePortrait(browser)) return;
  FullPageCapture::Start(browser, ActiveContents(browser), CaptureKind::kPortrait);
}

}  // namespace crescent
