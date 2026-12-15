// Copyright 2026 Crescent Authors. MIT License.
// The synthetic icon address of site icon sync (SPEC 6.12, docs/plans/sync-favicons.md section 8 item 6), on Chromium's own icon store with a real history database in a temporary
// directory. The host offers a received picture with FaviconService::SetOnDemandFavicons: a picture stored for a page under "crescent-sync-icon://<img>" reads back, still reads back when the
// store is closed and opened again (a restart), and is replaced when the page's own icon is set after a visit that declares a different one. It is never stored over an icon the page has of
// its own: the store decides that in the task that writes, so a visit between the lookup and the offer, a real icon of the address without its fragment, and an icon that is out of date
// are all left as they were. Synthetic addresses and pictures only; no browser, Profile or network.
#include <stdio.h>

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/check.h"
#include "base/command_line.h"
#include "base/containers/flat_set.h"
#include "base/files/scoped_temp_dir.h"
#include "base/run_loop.h"
#include "base/task/cancelable_task_tracker.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "components/favicon/core/favicon_client.h"
#include "components/favicon/core/favicon_service_impl.h"
#include "components/favicon_base/favicon_types.h"
#include "components/history/core/browser/history_service.h"
#include "components/history/core/test/history_service_test_util.h"
#include "crescent/site_icon_sync_policy.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/base/resource/resource_scale_factor.h"
#include "ui/gfx/codec/png_codec.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/image/image.h"
#include "url/gurl.h"

namespace {

int g_checks = 0, g_failures = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

// A history database and the icon store on it, in `dir`; closing it is what a quit does.
class Store {
 public:
  Store(base::test::TaskEnvironment* tasks, const base::FilePath& dir) : tasks_(tasks) {
    history_ = history::CreateHistoryService(dir, /*create_db=*/true);
    CHECK(history_);
    favicons_ = std::make_unique<favicon::FaviconServiceImpl>(/*favicon_client=*/nullptr, history_.get());
  }
  ~Store() {
    favicons_.reset();
    history_->Shutdown();
    history_.reset();
    tasks_->RunUntilIdle();
  }
  favicon::FaviconServiceImpl* icons() { return favicons_.get(); }

  // What the host does with a received picture: offers it to the icon store for a page as an on-demand icon. True when the store wrote it (the page had no icon of its own).
  bool Offer(const GURL& page, const GURL& icon_url, SkColor color) {
    SkBitmap bitmap;
    bitmap.allocN32Pixels(32, 32);
    bitmap.eraseColor(color);
    bool wrote = false;
    base::RunLoop loop;
    favicons_->SetOnDemandFavicons(page, icon_url, favicon_base::IconType::kFavicon, gfx::Image::CreateFrom1xBitmap(bitmap), base::BindLambdaForTesting([&](bool ok) {
                                     wrote = ok;
                                     loop.Quit();
                                   }));
    loop.Run();
    return wrote;
  }

  // What a visit to a page that declares an icon of its own does.
  void Visit(const GURL& page, const GURL& own_icon, SkColor color) {
    SkBitmap bitmap;
    bitmap.allocN32Pixels(32, 32);
    bitmap.eraseColor(color);
    favicons_->SetFavicons({page}, own_icon, favicon_base::IconType::kFavicon, gfx::Image::CreateFrom1xBitmap(bitmap));
  }

  // What the store has for exactly this page (no fallback to the host).
  favicon_base::FaviconRawBitmapResult Read(const GURL& page) {
    favicon_base::FaviconRawBitmapResult out;
    base::RunLoop loop;
    base::CancelableTaskTracker tracker;
    favicons_->GetRawFaviconForPageURL(page, {favicon_base::IconType::kFavicon}, /*desired_size_in_pixel=*/32, /*fallback_to_host=*/false,
                                       base::BindLambdaForTesting([&](const favicon_base::FaviconRawBitmapResult& result) {
                                         out = result;
                                         loop.Quit();
                                       }),
                                       &tracker);
    loop.Run();
    return out;
  }

 private:
  raw_ptr<base::test::TaskEnvironment> tasks_;
  std::unique_ptr<history::HistoryService> history_;
  std::unique_ptr<favicon::FaviconServiceImpl> favicons_;
};

void SyntheticAddress(base::test::TaskEnvironment* tasks, const base::FilePath& dir) {
  const GURL page("https://example.com/docs/page");
  const GURL own_icon("https://example.com/own-icon.png");
  const GURL synthetic(crescent::site_icons::SyncedIconUrl("0123456789abcdef0123456789abcdef"));
  Check(synthetic.is_valid() && synthetic.scheme() == "crescent-sync-icon", "the synthetic address is a valid address of its own scheme");
  {
    Store store(tasks, dir);
    Check(!store.Read(page).is_valid(), "a page the store knows nothing of has no icon");
    // The host offers what it received, for the page and for the page with a fragment.
    Check(store.Offer(page, synthetic, SK_ColorGREEN), "a page with no icon is given the picture");
    const GURL fragment("https://example.com/docs/page#section");
    Check(store.Offer(fragment, synthetic, SK_ColorGREEN), "and the same picture under the same synthetic address for the page with a fragment");
    favicon_base::FaviconRawBitmapResult got = store.Read(page);
    Check(got.is_valid() && got.icon_url == synthetic && got.pixel_size == gfx::Size(32, 32) && !got.fetched_because_of_page_visit, "the synthetic icon reads back for the page, as an icon fetched without a visit");
    got = store.Read(fragment);
    Check(got.is_valid() && got.icon_url == synthetic, "and for the page with its fragment");
    Check(!store.Read(GURL("https://example.com/docs/other")).is_valid(), "not for another page");
  }
  {
    Store reopened(tasks, dir);  // a restart
    const favicon_base::FaviconRawBitmapResult got = reopened.Read(page);
    Check(got.is_valid() && got.icon_url == synthetic && got.pixel_size == gfx::Size(32, 32), "the synthetic icon reads back after the store is closed and opened again");
    // A visit to the page, which declares an icon of its own, sets it: the synthetic one is gone for that page.
    reopened.Visit(page, own_icon, SK_ColorBLUE);
    const favicon_base::FaviconRawBitmapResult replaced = reopened.Read(page);
    Check(replaced.is_valid() && replaced.icon_url == own_icon, "a visit to a page that declares a different icon replaces the synthetic one");
    // The page with a fragment was not visited: its synthetic icon stays until it is.
    const favicon_base::FaviconRawBitmapResult other = reopened.Read(GURL("https://example.com/docs/page#section"));
    Check(other.is_valid() && other.icon_url == synthetic, "the other address keeps its synthetic icon until its own visit");
  }
  {
    Store again(tasks, dir);
    const favicon_base::FaviconRawBitmapResult got = again.Read(page);
    Check(got.is_valid() && got.icon_url == own_icon, "the replacement is kept across a restart too");
  }
}

// A real icon is never overwritten (SPEC 6.12): the store answers the offer with no write, whatever happened between the host's lookup and its offer.
void RealIconIsNotOverwritten(base::test::TaskEnvironment* tasks, const base::FilePath& dir) {
  const GURL synthetic(crescent::site_icons::SyncedIconUrl("fedcba9876543210fedcba9876543210"));
  const GURL own_icon("https://example.com/real-icon.png");
  Store store(tasks, dir);

  // A page that has an icon of its own when the offer comes keeps it.
  const GURL real("https://example.com/real");
  store.Visit(real, own_icon, SK_ColorRED);
  Check(!store.Offer(real, synthetic, SK_ColorGREEN), "a page with a real icon is not given the picture");
  favicon_base::FaviconRawBitmapResult got = store.Read(real);
  Check(got.is_valid() && got.icon_url == own_icon && got.fetched_because_of_page_visit, "and still shows its own");

  // A visit between the host's lookup (no icon) and its offer: the offer finds the icon the visit stored.
  const GURL visited("https://example.com/visited");
  Check(!store.Read(visited).is_valid(), "the lookup finds no icon");
  store.Visit(visited, own_icon, SK_ColorRED);
  Check(!store.Offer(visited, synthetic, SK_ColorGREEN), "an icon that arrived after the lookup is not overwritten either");
  got = store.Read(visited);
  Check(got.is_valid() && got.icon_url == own_icon, "the visit's icon is kept");

  // The address without its fragment has a real icon, the one with a fragment has none: the second is given the picture, the first is left as it is.
  const GURL stripped("https://example.com/section-page");
  const GURL with_fragment("https://example.com/section-page#part");
  store.Visit(stripped, own_icon, SK_ColorRED);
  Check(store.Offer(with_fragment, synthetic, SK_ColorGREEN), "an address with a fragment that has no icon is given the picture");
  Check(!store.Offer(stripped, synthetic, SK_ColorGREEN), "the address without it, which has a real icon, is not");
  got = store.Read(stripped);
  Check(got.is_valid() && got.icon_url == own_icon, "and keeps its own");
  got = store.Read(with_fragment);
  Check(got.is_valid() && got.icon_url == synthetic, "while the fragment's address shows the picture");

  // A real icon that is out of date is still the page's own until the page is visited again.
  const GURL old_page("https://example.com/old");
  store.Visit(old_page, own_icon, SK_ColorRED);
  store.icons()->SetFaviconOutOfDateForPage(old_page);
  Check(!store.Offer(old_page, synthetic, SK_ColorGREEN), "an out of date real icon is not overwritten");
  got = store.Read(old_page);
  Check(got.is_valid() && got.icon_url == own_icon, "and is still shown");

  // The same picture offered again, for another page, is stored once and mapped: its address is known to the store already.
  const GURL second("https://example.com/second");
  Check(store.Offer(second, synthetic, SK_ColorGREEN), "a second page is given a picture the store holds already");
  got = store.Read(second);
  Check(got.is_valid() && got.icon_url == synthetic, "and shows it");
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  base::test::TaskEnvironment tasks;
  // The icon store asks which scales the screens offer (FaviconService); a browser sets them at start, so the test sets the two a Mac can have.
  ui::SetSupportedResourceScaleFactors({ui::k100Percent, ui::k200Percent});
  base::ScopedTempDir temp;
  CHECK(temp.CreateUniqueTempDir());
  SyntheticAddress(&tasks, temp.GetPath());
  base::ScopedTempDir second;
  CHECK(second.CreateUniqueTempDir());
  RealIconIsNotOverwritten(&tasks, second.GetPath());
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
