// Copyright 2026 Crescent Authors. MIT License.
// A sidebar row's page icon: the tab's own icon once it has loaded, else the
// icon stored for its page (imported from the source browser, or from an
// earlier visit), else a globe. Compiled with the browser view.
#pragma once
#include "base/trace_event/trace_event.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "base/functional/bind.h"
#include "base/task/cancelable_task_tracker.h"
#include "chrome/browser/favicon/favicon_service_factory.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "components/favicon/content/content_favicon_driver.h"
#include "components/favicon/core/favicon_service.h"
#include "components/keyed_service/core/service_access_type.h"
#include "components/vector_icons/vector_icons.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/models/image_model.h"
#include "ui/views/controls/button/label_button.h"
#include "url/gurl.h"
#include "crescent/snapshot_policy.h"
#include "ui/color/color_id.h"

namespace crescent {

// `tracker` must be owned by `button` (or outlive it), so a lookup that
// finishes after the row is gone is cancelled.
inline void LoadPageIcon(views::LabelButton* button, Profile* profile, content::WebContents* loaded,
                         const GURL& url, base::CancelableTaskTracker* tracker, bool reset_to_globe = true) {
  TRACE_EVENT0("views", "Crescent.LoadPageIcon");
  // A row that already shows an icon and looks again (its page's address changed) keeps it until the new one is found.
  if (reset_to_globe)
    button->SetImageModel(views::Button::STATE_NORMAL,
                          ui::ImageModel::FromVectorIcon(vector_icons::kGlobeIcon, kColorToolbarButtonIcon, 16));
  button->SetImageLabelSpacing(8);
  // A snapshot tab: the snapshot mark (as TabUIHelper::GetFavicon shows it).
  if (IsSnapshotURL(url) || (loaded && IsSnapshotURL(loaded->GetVisibleURL()))) {
    button->SetImageModel(views::Button::STATE_NORMAL, ui::ImageModel::FromVectorIcon(kPhotoCameraIcon, ui::kColorSysPrimary, 16));
    return;
  }
  if (loaded) {
    auto* driver = favicon::ContentFaviconDriver::FromWebContents(loaded);
    if (driver && driver->FaviconIsValid() && !driver->GetFavicon().IsEmpty()) {
      button->SetImageModel(views::Button::STATE_NORMAL, ui::ImageModel::FromImage(driver->GetFavicon()));
      return;
    }
  }
  if (!profile || !url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) return;
  auto* service = FaviconServiceFactory::GetForProfile(profile, ServiceAccessType::EXPLICIT_ACCESS);
  if (!service) return;
  service->GetFaviconImageForPageURL(
      url,
      base::BindOnce(
          [](views::LabelButton* row, const favicon_base::FaviconImageResult& result) {
            if (!result.image.IsEmpty())
              row->SetImageModel(views::Button::STATE_NORMAL, ui::ImageModel::FromImage(result.image));
          },
          button),
      tracker);
}

// Asks a tab that has not loaded for its page's stored icon, so the tab strip
// (and Favorites) show it without loading the page.
inline void FetchStoredIcon(content::WebContents* contents, const GURL& url) {
  if (!contents || !url.is_valid()) return;
  if (auto* driver = favicon::ContentFaviconDriver::FromWebContents(contents))
    driver->FetchFavicon(url, /*is_same_document=*/false);
}

}  // namespace crescent
