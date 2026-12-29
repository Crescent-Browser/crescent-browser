// Copyright 2026 Crescent Authors. MIT License.
// Reads Chromium's own download popup model (its row, DownloadBubbleRowViewInfo,
// and its warning page, DownloadBubbleSecurityViewInfo) into what the recent
// downloads list shows and offers (crescent/download_choices.h). Chromium's
// words, icons and colours, but for a file sent without HTTPS, whose words are
// Crescent's; no rule of its own about what a file may do.
// Compiled into //crescent:download_choices.
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "base/functional/function_ref.h"
#include "base/memory/raw_ptr.h"
#include "chrome/browser/download/download_commands.h"
#include "chrome/browser/download/download_ui_model.h"
#include "components/webapps/common/web_app_id.h"
#include "crescent/download_choices.h"
#include "ui/color/color_id.h"
#include "ui/views/input_event_activation_protector.h"

class DownloadBubbleUpdateService;
class Profile;
namespace download {
class DownloadItem;
}
namespace gfx {
struct VectorIcon;
}
namespace ui {
class Event;
}

namespace crescent {

struct DownloadReading {
  DownloadFacts facts;
  std::u16string status;  // The popup row's status line.
  // The warning page: its explanation, a second paragraph (scanning) and a
  // link ("Learn why …") with the part of it that is clickable.
  std::u16string summary, secondary, link;
  size_t link_start = 0, link_length = 0;
  std::optional<DownloadCommands::Command> link_command;
  bool scanning = false;  // The warning page's progress bar.
  // The row's warning icon and its colour, and the colour of its status line;
  // a null icon for the file's own picture.
  raw_ptr<const gfx::VectorIcon> icon = nullptr;
  ui::ColorId icon_color = ui::kColorSecondaryForeground;
  ui::ColorId text_color = ui::kColorSecondaryForeground;
  // What a screen reader hears on the row's button and on a row that opens a
  // warning.
  std::u16string row_button_name, warning_row_name;
};

// Chromium's popup's protection for a surface of choices: a press too soon after
// it appeared or moved, in a burst of clicks or key repeats, or while a floating
// window lies over it, is ignored.
class DownloadChoiceGuard {
 public:
  DownloadChoiceGuard();
  ~DownloadChoiceGuard();
  // The surface appeared, or moved under the pointer: the wait starts again.
  void Restart();
  // A floating window came over the surface, or left it: the wait starts again
  // as it leaves.
  void SetCovered(bool covered);
  bool Ignores(const ui::Event& event);

 private:
  views::InputEventActivationProtector protector_;
  bool covered_ = false;
};

DownloadReading ReadDownload(download::DownloadItem* item);

// Whether a button made for the warning `shown`, pressed now, may still carry
// out `command` on `item`: the download waits for the same thing, and its row or
// warning still offers the command (or the warning still has it as its link).
bool MayPressDownloadChoice(download::DownloadItem* item,
                            const DownloadFacts& shown,
                            DownloadCommands::Command command);

// "Always allow from this site", pressed for the warning `shown`: saves the
// "Insecure content" setting of the site `item` came from as allowed, in its own
// Profile, if the warning still offers that. Later files from there arrive
// without this warning; every other check stays. This file still waits: the
// caller keeps it. False if nothing was saved.
bool AlwaysAllowDownloadSite(download::DownloadItem* item, const DownloadFacts& shown);

// `item`'s entry as read now, `status` being the line under its name (a running
// download's follows its progress, and is left out).
DownloadEntryState EntryStateOf(download::DownloadItem* item,
                                const DownloadReading& reading,
                                const DownloadRowPlan& plan,
                                const std::u16string& status,
                                bool safe_file,
                                bool expanded);

// A download's name as the list shows and speaks it (crescent/download_names.h).
// One stopped before it was given a place (blocked by a policy) has none yet:
// the name it would have had. Empty while one is still being prepared.
std::u16string DownloadRowName(download::DownloadItem* item);

// The download with `guid` among `profile`'s own downloads. A private window
// lists, and acts on, its own.
download::DownloadItem* FindListedDownload(Profile* profile, const std::string& guid);

// Whether one of `profile`'s downloads waits for a choice that only Chromium's
// Downloads page offers now (DownloadRowClick::kShowDownloadsPage).
bool ChoiceOnlyOnDownloadsPage(Profile* profile);

// What Chromium's popup would list now in a window of the web app `web_app`
// (null for a normal window): the short list that opens by itself (`partial`)
// or its full one, as its controller reads them, without marking anything seen.
std::vector<DownloadUIModel::DownloadUIModelPtr> PopupListing(DownloadBubbleUpdateService* service,
                                                              const webapps::AppId* web_app,
                                                              bool partial);

// One of them, for a window listing `window_profile`'s downloads.
PopupDownload ReadPopupDownload(Profile* window_profile, DownloadUIModel* model);

// Whether that window's full list holds `item`. Only then can Chromium open the
// warning page for it there; asked for any other, the popup ends the browser.
bool PopupFullListHolds(DownloadBubbleUpdateService* service,
                        const webapps::AppId* web_app,
                        const download::DownloadItem* item);

// `item`'s warning is in front of the person (a row of the list shows it, or
// Chromium's popup would have opened with it): what Chromium's popup records
// then. An unanswered warning leaves the popup after five minutes, and the
// first time it is shown `schedule_cancel` cancels it after Chromium's hour.
void NoteDownloadWarningShown(download::DownloadItem* item,
                              base::FunctionRef<void(const std::string& guid)> schedule_cancel);

}  // namespace crescent
