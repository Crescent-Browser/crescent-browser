"""Right-click menu fixes (#332) that live in Chromium patches and so cannot run here: the numbers the renderer copies
from the capture policy, and the shape of each fix. The live checks are in docs/implementation-status.md."""
import re, sys, unittest
from pathlib import Path

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'tools'))
import patch_stream  # noqa: E402

policy = (root / 'chromium/crescent/page_capture_policy.h').read_text(encoding='utf-8')
main_patch = (root / 'chromium/patches/0004-pinned-stash-lifecycle.patch').read_text(encoding='utf-8')
engine_patch = (root / 'chromium/patches/0009-engine-media-and-network.patch').read_text(encoding='utf-8')
capture = (root / 'chromium/crescent/page_capture.cc').read_text(encoding='utf-8')
quick = (root / 'chromium/crescent/quick_window.cc').read_text(encoding='utf-8')


def added_lines(patch, path):
    """The lines one file's section of a patch adds, without their leading plus."""
    start = patch.index(f'diff --git a/{path} b/{path}')
    end = patch.find('\ndiff --git a/', start + 1)
    section = patch[start:end if end != -1 else len(patch)]
    return '\n'.join(l[1:] for l in section.splitlines() if l.startswith('+') and not l.startswith('+++'))


def after(patch, path):
    """One file's section of a patch as it reads after the patch: context and added lines, hunk headers left out."""
    start = patch.index(f'diff --git a/{path} b/{path}')
    end = patch.find('\ndiff --git a/', start + 1)
    section = patch[start:end if end != -1 else len(patch)]
    return '\n'.join(l[1:] for l in section.splitlines()
                     if (l.startswith('+') and not l.startswith('+++')) or l.startswith(' '))


def function_after(text, signature):
    """The text of one function in `after()` output, from its signature to the next top-level closing brace."""
    start = text.index(signature)
    end = text.find('\n}\n', start)  # a patch shows only the hunks around its edits, so a function may have no closing brace
    return text[start:end if end != -1 else len(text)]


OBSERVER = 'chrome/renderer/chrome_render_frame_observer.cc'
MENU = 'chrome/browser/renderer_context_menu/render_view_context_menu.cc'
BASE = 'components/renderer_context_menu/render_view_context_menu_base.cc'
CONTROLLER = 'third_party/blink/renderer/core/page/context_menu_controller.cc'
WEB_ELEMENT = 'third_party/blink/renderer/core/exported/web_element.cc'
LINK_POLICY_FILES = (
    'third_party/blink/public/common/context_menu_data/context_menu_data.h',
    'third_party/blink/public/common/context_menu_data/untrustworthy_context_menu_params.h',
    'third_party/blink/common/context_menu_data/untrustworthy_context_menu_params.cc',
    'third_party/blink/common/context_menu_data/context_menu_params_builder.cc',
    'third_party/blink/public/common/context_menu_data/context_menu_mojom_traits.h',
    'third_party/blink/common/context_menu_data/context_menu_mojom_traits.cc',
    'third_party/blink/public/mojom/context_menu/context_menu.mojom',
)


class ContextMenuFixes(unittest.TestCase):
    # Capture Image… limits (finding: a large image must not be allocated, and image searches must not change)
    def test_the_limits_come_from_the_browser_so_they_exist_once(self):
        self.assertIn('RequestBitmapForContextNodeWithLimits(int32 max_side, int64 max_pixels)',
                      after(main_patch, 'chrome/common/chrome_render_frame.mojom'))
        self.assertRegex(capture, r'RequestBitmapForContextNodeWithLimits\(\s*kMaxCaptureSideDevicePixels,\s*'
                                  r'static_cast<int64_t>\(kMaxCaptureDevicePixels\)')
        self.assertNotIn('kCrescentMaxImage', main_patch)  # no second copy of the numbers in the renderer

    def test_image_searches_keep_chromiums_own_request(self):
        # the patch only adds to chrome_render_frame_observer.cc, so Chromium's RequestBitmapForContextNode is exactly as it was
        start = main_patch.index(f'diff --git a/{OBSERVER} b/{OBSERVER}')
        section = main_patch[start:main_patch.index('\ndiff --git a/', start + 1)]
        removed = [l for l in section.splitlines() if l.startswith('-') and not l.startswith('---')]
        self.assertEqual(removed, [])
        added = added_lines(main_patch, OBSERVER)
        self.assertEqual(added.count('image = web_element.ImageContentsWithLimits(max_side, max_pixels);'), 1)  # only the limited request's
        self.assertNotIn('web_element.ImageContents()', added)
        # the capture is the only caller of the limited request; Lens and Search by Image (core_tab_helper.cc) are untouched
        self.assertNotIn('RequestBitmapForContextNode(', capture)
        patched = {name for name in patch_stream.files_of(sorted((root / 'chromium/patches').glob('*.patch')))}
        self.assertNotIn('chrome/browser/ui/tab_contents/core_tab_helper.cc', patched)

    def test_renderer_asks_blink_to_refuse_before_it_makes_a_bitmap(self):
        body = function_after(after(main_patch, OBSERVER),
                              'void ChromeRenderFrameObserver::RequestBitmapForContextNodeWithLimits(')
        refuse = body.index('web_element.ImageContentsWithLimits(max_side, max_pixels)')
        backstop = body.index('ExceedsCrescentImageLimits(gfx::Size(image.width(), image.height())')
        self.assertLess(refuse, backstop)
        # the CSS box is no longer a guess at the raster: a small box can pass for an SVG that a viewBox stretches
        self.assertNotIn('GetClientSize', body)
        self.assertNotIn('GetImageSize', body)
        self.assertNotIn('web_element.ImageContents()', body)

    def test_blink_checks_the_raster_it_resolved_before_the_bitmap_is_made(self):
        element = after(engine_patch, WEB_ELEMENT)
        self.assertIn('SkBitmap ImageContentsWithLimits(int32_t max_side, int64_t max_pixels);',
                      after(engine_patch, 'third_party/blink/public/web/web_element.h'))
        # ImageContents() is the same code with no limits, so there is one path to keep right
        self.assertIn('return ImageContentsWithLimits(std::numeric_limits<int32_t>::max(),', element)
        body = function_after(element, 'SkBitmap WebElement::ImageContentsWithLimits(')
        # a standalone SVG: the clipboard's own bitmap size, held to the limits (the limited variant)
        self.assertIn('DataTransfer::NodeImageForClipboardWithLimits(', body)
        self.assertNotIn('DataTransfer::NodeImageForClipboard(', body)
        # a canvas: its size, before the snapshot
        self.assertLess(body.index('RasterExceedsLimits(canvas->Size(), max_side, max_pixels)'),
                        body.index('canvas->Snapshot(kBackBuffer)'))
        # an SVG with a size from a viewBox: after ConcreteObjectSize resolved it, before the container is made
        resolved = body.index('SVGImageForContainer::ConcreteObjectSize(')
        check = body.index('RasterExceedsLimits(gfx::ToRoundedSize(image_size), max_side,')
        create = body.index('svg_image_for_container = SVGImageForContainer::Create(')
        self.assertLess(resolved, check)
        self.assertLess(check, create)
        # the CSS client size is not a limit of its own (a wide box must not refuse a viewBox-only image that fits)
        self.assertNotIn('GetClientSize', body.replace('gfx::SizeF(GetClientSize())', ''))
        # a decoded image: its own size and its density corrected size, before the bitmap
        self.assertLess(body.index('image->DensityCorrectedSize()'),
                        body.index('return image->AsSkBitmapForCurrentFrame(kRespectImageOrientation);'))

    def test_a_standalone_svg_is_held_to_the_limits_by_the_clipboard_bitmap_size(self):
        transfer = after(engine_patch, 'third_party/blink/renderer/core/clipboard/data_transfer.cc')
        self.assertIn('image_node.LimitClipboardImage(max_side, max_pixels);', transfer)
        builder = function_after(transfer, 'void LimitClipboardImage(')
        self.assertIn('std::min(max_clipboard_dimension_', builder)  # it tightens, never loosens
        self.assertIn('std::min(max_clipboard_pixels_', builder)
        # the limits Chromium checks on the bitmap's final size are now the members (their defaults are Chromium's own)
        self.assertIn('const double kMaxClipboardPixels = max_clipboard_pixels_;', transfer)
        self.assertIn('const double kMaxClipboardDimension = max_clipboard_dimension_;', transfer)
        self.assertIn('double max_clipboard_dimension_ = 32768;', transfer)
        self.assertIn('double max_clipboard_pixels_ = 32 * 1024 * 1024;', transfer)
        self.assertNotIn('constexpr double kMaxClipboard', transfer)
        self.assertIn('NodeImageForClipboardWithLimits(', after(engine_patch, 'third_party/blink/renderer/core/clipboard/data_transfer.h'))

    # P2 (sixth review): the smoke must compile on Windows
    def test_the_save_smoke_uses_no_posix_only_api_outside_a_posix_guard(self):
        smoke = (root / 'chromium/crescent/sidebar_policy_smoke.cc').read_text(encoding='utf-8')
        guards = []  # the open #if conditions, innermost last
        posix_only = re.compile(r'SHOW_SYM_LINKS|\bumask\(|\bfchmod\(|\blstat\(|\bmode_t\b|\bS_I[A-Z]+|CreateSymbolicLink|\bstat_wrapper_t')
        seen = 0
        for number, line in enumerate(smoke.splitlines(), 1):
            text = line.strip()
            if text.startswith('#if'):
                guards.append(text)
            elif text.startswith('#else') or text.startswith('#elif'):
                # the other side of a POSIX guard is by definition not POSIX
                if guards:
                    guards[-1] = 'NOT ' + guards[-1]
            elif text.startswith('#endif'):
                guards.pop()
            elif posix_only.search(line.split('//')[0]):
                seen += 1
                self.assertTrue(any(g.startswith('#if') and ('IS_POSIX' in g) for g in guards), f'sidebar_policy_smoke.cc:{number} {text}')
        self.assertGreater(seen, 3)
        # the enumerator that counts files names SHOW_SYM_LINKS only where it exists, and counts plain files elsewhere
        self.assertIn('#if BUILDFLAG(IS_POSIX) || BUILDFLAG(IS_FUCHSIA)\n    // SHOW_SYM_LINKS', smoke)
        self.assertIn('constexpr int kKinds = base::FileEnumerator::FILES;', smoke)

    def test_every_implementation_of_the_render_frame_interface_has_the_new_method(self):
        # a pure virtual with no override breaks the build of the test that instantiates the fake: the actor engine's
        # fake and the actor login mock. (The tree has one more implementation, the renderer's own observer.)
        fake = after(main_patch, 'chrome/browser/actor/execution_engine_unittest.cc')
        self.assertRegex(fake, r'void RequestBitmapForContextNodeWithLimits\(\s*int32_t max_side,\s*int64_t max_pixels,\s*'
                               r'RequestBitmapForContextNodeWithLimitsCallback callback\) override \{\}')
        mock = after(main_patch, 'chrome/browser/password_manager/actor_login/internal/actor_login_siwg_controller_unittest.cc')
        self.assertRegex(mock, r'MOCK_METHOD\(void,\s*RequestBitmapForContextNodeWithLimits,\s*'
                               r'\(int32_t, int64_t, RequestBitmapForContextNodeWithLimitsCallback\),\s*\(override\)\);')
        self.assertIn('RequestBitmapForContextNodeWithLimitsCallback callback) override;',
                      after(main_patch, 'chrome/renderer/chrome_render_frame_observer.h').replace('\n      ', ' '))

    def test_browser_keeps_the_check(self):
        # the shape (both sides within the limits, exactly 4 bytes a pixel) is checked on the numbers, before a bitmap exists
        self.assertIn('CaptureReplyShapeValid(reply.width, reply.height, reply.pixels.GetSize())', capture)
        self.assertIn('ImageWithinCaptureLimits(static_cast<int>(width), static_cast<int>(height))', policy)
        self.assertIn('byte_length == static_cast<uint64_t>(width) * static_cast<uint64_t>(height) * kCaptureBytesPerPixel', policy)

    # P2 (fourth review): the reply is not a skia BitmapN32, whose reader allocates the pixels before the browser can check
    def test_the_capture_reply_is_validated_before_any_allocation(self):
        mojom = after(main_patch, 'chrome/common/chrome_render_frame.mojom')
        self.assertRegex(mojom, r'struct CrescentCaptureBitmap \{\s*int32 width;\s*int32 height;\s*mojo_base\.mojom\.ReadOnlySharedMemoryRegion pixels;\s*\};')
        self.assertIn('import "mojo/public/mojom/base/shared_memory.mojom";', mojom)
        # P2 (fifth review): the pixels are an unmapped region, never a BigBuffer, which Mojo copies or maps while it is read
        self.assertNotIn('mojo_base.mojom.BigBuffer', mojom)
        self.assertNotIn('big_buffer', mojom)
        limited = mojom[mojom.index('RequestBitmapForContextNodeWithLimits('):]
        limited = limited[:limited.index(';')]
        self.assertIn('=> (CrescentCaptureBitmap? bitmap)', limited)
        self.assertNotIn('BitmapN32', limited)
        # the stock request (Lens, Search by Image) keeps its skia reply
        self.assertIn('RequestBitmapForContextNode() => (skia.mojom.BitmapN32? bitmap);', mojom)
        # the renderer builds the reply from limits-checked pixels (null for a refusal) ...
        observer = function_after(after(main_patch, OBSERVER),
                                  'void ChromeRenderFrameObserver::RequestBitmapForContextNodeWithLimits(')
        self.assertIn('chrome::mojom::CrescentCaptureBitmap::New()', observer)
        self.assertIn('std::move(callback).Run(nullptr);', observer)
        self.assertNotIn('std::move(callback).Run(image);', observer)
        self.assertLess(observer.index('ExceedsCrescentImageLimits('), observer.index('ReadOnlySharedMemoryRegion::Create('))
        self.assertNotIn('mojo_base::BigBuffer', observer)
        self.assertIn('reply->pixels = std::move(pixels.region);', observer)
        # P2 (fifth review): wide-gamut images are converted to explicit sRGB in the renderer, not sent in their own space
        self.assertIn('SkColorSpace::MakeSRGB()', observer)
        self.assertNotIn('MakeN32Premul', observer)
        self.assertIn('kN32_SkColorType, kPremul_SkAlphaType', observer)
        self.assertLess(observer.index('SkColorSpace::MakeSRGB()'), observer.index('image.readPixels(info,'))
        self.assertIn('#include "base/memory/read_only_shared_memory_region.h"', after(main_patch, OBSERVER))
        self.assertNotIn('mojo/public/cpp/base/big_buffer.h', after(main_patch, OBSERVER))
        # ... and the browser decodes it by hand: shape first, then the allocation, then the copy
        decode = function_after(capture, 'SkBitmap BitmapFromCaptureReply(')
        # P2 (fifth review): the region's length is checked before it is mapped, and it is mapped before the bitmap is made
        self.assertIn('CaptureReplyShapeValid(reply.width, reply.height, reply.pixels.GetSize())', decode)
        self.assertLess(decode.index('CaptureReplyShapeValid('), decode.index('.Map()'))
        self.assertLess(decode.index('.Map()'), decode.index('tryAllocPixels('))
        self.assertLess(decode.index('tryAllocPixels('), decode.index('.copy_from('))
        self.assertIn('mapping.size() != info.computeMinByteSize()', decode)
        self.assertIn('bitmap.computeByteSize() != mapping.size()', decode)
        self.assertNotIn('reply.pixels.size()', decode)  # the BigBuffer API is gone
        self.assertNotIn('MakeN32Premul', capture)
        # the browser's bitmap is the same explicit sRGB the renderer converts to, so the PNG is tagged as sRGB
        info = function_after(capture, 'SkImageInfo CaptureBitmapInfo(')
        self.assertIn('kN32_SkColorType, kPremul_SkAlphaType, SkColorSpace::MakeSRGB()', info)
        self.assertIn('const SkImageInfo info = CaptureBitmapInfo(reply.width, reply.height);', decode)
        self.assertIn('#include "base/memory/read_only_shared_memory_region.h"', capture)
        self.assertIn('#include "third_party/skia/include/core/SkColorSpace.h"', capture)
        self.assertNotIn('BitmapN32', capture)
        self.assertIn('chrome::mojom::CrescentCaptureBitmapPtr reply', capture)
        self.assertIn('SkBitmap bitmap = reply ? BitmapFromCaptureReply(*reply) : SkBitmap();', capture)
        # a mismatch is the existing notice, never a crash
        refusal = capture[capture.index('SkBitmap bitmap = reply ?'):]
        refusal = refusal[:refusal.index('Deliver(context, CaptureKind::kImage')]
        self.assertIn('Notify(context.browser, ImageCaptureFailedText());', refusal)
        self.assertNotIn('CHECK(', decode)
        # the C++ rule is checked in sidebar_policy_smoke
        smoke = (root / 'chromium/crescent/sidebar_policy_smoke.cc').read_text(encoding='utf-8')
        for bad in ('CaptureReplyShapeValid(48, 32, 48 * 32 * 4 - 1)', 'CaptureReplyShapeValid(48, 32, 48 * 32 * 4 + 1)',
                    'CaptureReplyShapeValid(12000, 12000, 12000ull * 12000 * 4)', 'CaptureReplyShapeValid(65536, 65536, 0)'):
            self.assertIn('CHECK(!crescent::' + bad, smoke)
        self.assertIn('CHECK(crescent::CaptureReplyShapeValid(48, 32, 48 * 32 * 4))', smoke)

    def test_every_implementation_of_the_render_frame_interface_still_matches_the_reply_type(self):
        # the doubles name the generated callback alias, which follows the reply type, so they need no other change
        for path in ('chrome/browser/actor/execution_engine_unittest.cc',
                     'chrome/browser/password_manager/actor_login/internal/actor_login_siwg_controller_unittest.cc'):
            self.assertIn('RequestBitmapForContextNodeWithLimitsCallback', added_lines(main_patch, path))

    # P1 (fourth review): a save to a path the person chose must not register its folder with ImportantFileWriterCleaner
    def test_a_save_to_a_chosen_path_never_reaches_important_file_writer(self):
        saver = (root / 'chromium/crescent/user_file_save.h').read_text(encoding='utf-8')
        code = '\n'.join(l for l in saver.splitlines() if not l.lstrip().startswith('//'))
        self.assertNotIn('ImportantFileWriter', code)
        self.assertNotIn('important_file_writer', code)
        # P1 (fifth review): the temporary file is created and opened in one step, and everything is written through that
        # handle: it is never opened again by name (the name could point at a different file by then)
        self.assertIn('base::CreateAndOpenTemporaryFileInDir(path.DirName(), &temp)', code)
        self.assertNotIn('base::CreateTemporaryFileInDir', code)
        self.assertNotIn('FLAG_OPEN', code)
        self.assertNotIn('base::File file(temp', code)
        self.assertNotIn('base::WriteFile(', code)
        self.assertNotIn('SetPosixFilePermissions', code)  # a chmod by name
        self.assertNotIn('chmod(', code.replace('fchmod(', ''))
        self.assertIn('file.WriteAtCurrentPos(part)', code)
        self.assertIn('fchmod(file.GetPlatformFile(), mode)', code)  # on the handle, with the result checked
        self.assertIn('HANDLE_EINTR(fchmod(', code)
        self.assertIn('base::ReplaceFile(temp, path, &error)', code)
        self.assertIn('base::DeleteFile(temp)', code)  # any failure removes the save's own temporary file
        self.assertLess(code.index('file.Flush()'), code.index('base::ReplaceFile('))
        self.assertLess(code.index('fchmod('), code.index('base::ReplaceFile('))
        # the destination's mode is read (lstat, never through a symbolic link) before the temporary file exists, and
        # applied to the handle, not looked up again after the replace
        self.assertIn('base::File::Lstat(path, &info)', code)
        self.assertNotIn('base::File::Stat(', code)
        self.assertIn('S_ISREG(info.st_mode)', code)
        self.assertLess(code.index('ModeFor(path, policy)'), code.index('base::CreateAndOpenTemporaryFileInDir('))
        # P3 (fifth review): writes are chunked at 8 MiB, as ImportantFileWriter does (one write over INT_MAX fails)
        self.assertIn('kUserFileSaveChunkBytes = 8 * 1024 * 1024', code)
        self.assertNotIn('WriteAtCurrentPosAndCheck', code)
        self.assertIn('std::min(chunk, remaining.size())', code)
        # P2 (fifth review): bounded retries on Windows, for the replace and for deleting the save's own file
        self.assertIn('kReplaceRetries = 5', code)
        self.assertIn('kDeleteAttempts = 8', code)
        self.assertIn('base::PlatformThread::Sleep(ReplacePause())', code)
        self.assertIn('base::PlatformThread::Sleep(DeletePause())', code)
        self.assertIn('file.DeleteOnClose(true)', code)
        self.assertLess(code.index('base::ReplaceFile('), code.index('kReplaceRetries;'))  # the loop follows the first try
        self.assertIn('keeps an existing destination\'s access controls', saver)  # why the name-based replace is kept
        # every Save panel in the browser writes through it: the capture, the export and the Recovery Kit. A shared setup file is the core's to write: it replaces nothing that came
        # after the panel closed (native/core/config/bundle_disk.h, SaveBundleFile).
        crescent_dir = root / 'chromium/crescent'
        users = [f for f in sorted(crescent_dir.glob('*.cc')) if 'SELECT_SAVEAS_FILE' in f.read_text(encoding='utf-8')]
        self.assertEqual({f.name for f in users}, {'page_capture.cc', 'settings_view.cc', 'phone_sync.cc', 'crash_note.cc', 'shared_files_dialog.cc'})
        for f in users:
            self.assertIn('SaveBundleFile(' if f.name == 'shared_files_dialog.cc' else 'SaveToUserPath(', f.read_text(encoding='utf-8'), f.name)
        writer = capture[capture.index('bool WriteCard('):capture.index('class CaptureSaver')]
        self.assertIn('SaveToUserPath(path,', writer)
        self.assertIn('UserFileMode::kKeepExisting', writer)  # the capture keeps a replaced file's permissions
        self.assertNotIn('ImportantFileWriter', capture)
        self.assertNotIn('important_file_writer.h', capture)
        settings = (crescent_dir / 'settings_view.cc').read_text(encoding='utf-8')
        self.assertNotIn('ImportantFileWriter', settings)
        export = settings[settings.index('if (export_data_) {'):]
        self.assertIn('crescent::SaveToUserPath(path, data)', export[:export.index('SetDownloadFolder(file.path());')])
        kit = (crescent_dir / 'phone_sync.cc').read_text(encoding='utf-8')
        kit = kit[kit.index('class KitFileSaver'):]
        self.assertIn('crescent::SaveToUserPath(path, kit)', kit[:kit.index('void Finish(KitFileResult result)')])
        self.assertNotIn('ImportantFileWriter', kit[:kit.index('void Finish(KitFileResult result)')])
        # the header is wired into the build and the C++ test
        build = (crescent_dir / 'BUILD.gn').read_text(encoding='utf-8')
        self.assertIn('public = [ "download_names.h", "user_file_save.h" ]', build)
        self.assertIn('"user_file_save.h", "floating_sidebar_policy.h"', build)
        smoke = (crescent_dir / 'sidebar_policy_smoke.cc').read_text(encoding='utf-8')
        self.assertIn('USER_FILE_SAVE_PASS', smoke)
        # the C++ test covers the handle-written file, the mode before the replace, a symbolic link and chunking
        save_test = smoke[smoke.index('void UserFileSave()'):smoke.index('USER_FILE_SAVE_PASS')]
        for case in ('crescent::kUserFileSaveChunkBytes + 1', 'crescent::UserFileMode::kKeepExisting', 'base::CreateSymbolicLink(real, link)',
                     'CHECK(!base::IsLink(link))', 'CHECK_EQ(mode & 0777, 0640)', 'CHECK_EQ(mode & 0777, 0444)',
                     'crescent::UserFileMode::kPrivate, 5)', 'crescent::UserFileMode::kPrivate, 0)', 'CreateSymbolicLink(dir.GetPath().AppendASCII("not-there")'):
            self.assertIn(case, save_test)

    # The anchor's referrer policy (findings: image commands must not use it; <area> must be honoured)
    def test_the_links_policy_has_its_own_field_through_every_layer(self):
        for name in LINK_POLICY_FILES:
            self.assertIn('link_referrer_policy', added_lines(engine_patch, name).replace('LinkReferrerPolicy', 'link_referrer_policy'), name)

    def test_the_anchor_never_writes_the_shared_referrer_policy_except_for_noreferrer(self):
        added = added_lines(engine_patch, CONTROLLER)
        self.assertIn('data.link_referrer_policy = policy;', added)
        self.assertNotIn('data.referrer_policy = policy;', added)  # that would reach Open Image / Save Image
        # the link starts from the page's policy
        self.assertIn('data.link_referrer_policy = data.referrer_policy;', added)
        self.assertIn('ReferrerPolicyFromString(', added)
        self.assertEqual(added.count('kReferrerpolicyAttr,'), 3)  # the HTML, SVG and MathML call sites
        # rel=noreferrer still wins over the attribute (the attribute is read only in the else branch)
        function = function_after(after(engine_patch, CONTROLLER), 'void PopulateAnchorContextMenuData(')
        self.assertLess(function.index('kRelationNoReferrer'), function.index('} else {'))
        self.assertLess(function.index('} else {'), function.index('FastGetAttribute(referrer_policy_attr)'))
        self.assertIn('data.link_referrer_policy = network::mojom::ReferrerPolicy::kNever;', function)

    def test_an_image_map_hotspot_counts_as_a_link(self):
        # <area> is not an HTMLAnchorElement; HTMLAnchorElementBase covers <a> and <area>
        self.assertIn('DynamicTo<HTMLAnchorElementBase>(result.URLElement())', added_lines(engine_patch, CONTROLLER))
        self.assertNotIn('DynamicTo<HTMLAnchorElement>(result.URLElement())', after(engine_patch, CONTROLLER))

    def test_only_commands_that_act_on_the_link_use_its_policy(self):
        added = added_lines(main_patch, MENU)
        # Little Crescent, new tab, new window, private window, the split view's new-tab path and Open link with <handler> use it ...
        self.assertEqual(added.count('/*use_link_referrer_policy=*/true'), 6)
        # ... and Save Link As and the split view's other pane read it through CreateReferrer
        self.assertEqual(added.count('/*for_link=*/true'), 2)
        self.assertIn('launch_params.referrer_policy = params_.link_referrer_policy;', added)
        # ... and so does Open link with <handler> (a mailto: link opened in a registered webmail handler)
        handler = function_after(after(main_patch, MENU), 'UserMetricsAction("RegisterProtocolHandler.ContextMenu_Open")')
        self.assertIn('source_web_contents_->OpenURL(\n      GetOpenURLParamsWithExtraHeaders(', handler)
        self.assertIn('/*use_link_referrer_policy=*/true', handler)
        self.assertNotIn('  OpenURL(handlers', handler)  # the frame's-policy path is gone
        # nothing that opens or saves the image reads it: the image commands are not touched by the patch
        for image_only in ('OPENIMAGENEWTAB', 'params_.src_url', 'ExecSaveAs'):
            self.assertNotIn(image_only, added)
        self.assertIn('bool for_link = false', added)  # the default is the page's policy
        base = added_lines(main_patch, BASE)
        self.assertIn('use_link_referrer_policy', base)
        self.assertIn('? params_.link_referrer_policy', base)
        self.assertIn(': params_.referrer_policy', base)
        self.assertIn('bool use_link_referrer_policy = false', added_lines(main_patch, 'components/renderer_context_menu/render_view_context_menu_base.h'))

    def test_a_window_is_only_made_when_the_profile_allows_one(self):
        self.assertIn('GetBrowserWindowCreationStatusForProfile(*profile) == BrowserWindowInterface::CreationStatus::kOk', quick)
        # OpenQuickWindow (every caller), the link action and the main-window reveal each check it before creating
        body = quick[quick.index('BrowserWindowInterface* OpenQuickWindow(Profile* profile,\n'):]
        self.assertLess(body.index('CanOpenWindowFor(profile)'), body.index('CreateBrowserWindow(std::move(params))'))
        self.assertIn('!main && CanOpenWindowFor(profile)', quick)
        self.assertIn('crescent::CanOpenQuickWindow(GetProfile())', main_patch)

    def test_new_captures_are_never_made_more_readable_than_their_owner(self):
        writer = capture[capture.index('bool WriteCard('):capture.index('class CaptureSaver')]
        self.assertNotIn('READ_BY_GROUP', writer)
        self.assertNotIn('READ_BY_OTHERS', writer)
        # P1 (fifth review): no permission call by name after the replace (it would follow a symbolic link, or a different
        # file that took the name): the save reads the mode before and puts it on the temporary file's handle
        self.assertNotIn('SetPosixFilePermissions', writer)
        self.assertNotIn('GetPosixFilePermissions', writer)
        self.assertNotIn('chmod', writer)

    def test_the_patch_headers_name_the_two_context_menu_files(self):
        patches = sorted((root / 'chromium/patches').glob('*.patch'))
        files = patch_stream.files_of(patches)
        self.assertIn('third_party/blink/renderer/core/page/context_menu_controller.cc', files)
        self.assertIn('chrome/renderer/chrome_render_frame_observer.cc', files)


if __name__ == '__main__':
    unittest.main()
