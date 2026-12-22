// Copyright 2026 Crescent Authors. MIT License.
// The lines of mods in the sidebar of a Profile (v0.2 step 7, row 18): the core's ModWidgetSource, and who is told when it changes. One for a regular Profile, none for a
// Private or Guest window, which is shown no line and says nothing of them. chrome.crescent.widgets.set fills it (mod_api_backend.cc), the mods service forgets a mod that
// goes (mod_api_events.cc), the sidebar draws it (sidebar_widgets.cc) and sends a click back (mod_api_events.cc hears it). Memory only: a restart starts empty, and a
// mod's worker that sleeps leaves its last line. UI thread.
#ifndef CRESCENT_MOD_WIDGETS_PROFILE_H_
#define CRESCENT_MOD_WIDGETS_PROFILE_H_

#include <string>
#include <string_view>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/supports_user_data.h"
#include "base/timer/timer.h"
#include <native/core/config/mod_widgets.h>

class Profile;

namespace crescent {

class ProfileWidgets : public base::SupportsUserData::Data {
 public:
  // Made at the first ask, and it goes with the Profile. Null for a Profile that is not a regular one.
  static ProfileWidgets* For(Profile* profile);
  // The one that was made, else null.
  static ProfileWidgets* IfExists(Profile* profile);

  ProfileWidgets();
  ProfileWidgets(const ProfileWidgets&) = delete;
  ProfileWidgets& operator=(const ProfileWidgets&) = delete;
  ~ProfileWidgets() override;

  // widgets.set of `owner` (config::ModWidgetSource::Set): empty, or the error.
  std::string Set(const config::ModWidgetOwner& owner, const std::string& widget_id, config::ModWidgetContent content);
  // A call that never reaches Set, counted (config::ModWidgetSource::Count).
  std::string Count(const std::string& extension_id);
  // The mod is gone: its lines go, and everyone is told in this call.
  void Forget(const std::string& extension_id);
  const config::ModWidgetSource& source() const { return source_; }

  // `callback` runs after the lines changed: at once, then at most every config::kWidgetRedrawGapMs, and at once for a mod that goes.
  base::CallbackListSubscription OnChanged(base::RepeatingClosure callback);
  // A line was clicked whose mod is told of it (on_click "event"): the extension and the widget's id.
  using ClickedCallback = base::RepeatingCallback<void(const std::string&, const std::string&)>;
  base::CallbackListSubscription OnClicked(ClickedCallback callback);
  void Click(const std::string& extension_id, const std::string& widget_id);

 private:
  void Changed();
  void Told();

  config::ModWidgetSource source_;
  bool pending_ = false;  // something changed while the timer ran
  base::OneShotTimer gap_;
  base::RepeatingClosureList changed_;
  base::RepeatingCallbackList<void(const std::string&, const std::string&)> clicked_;
};

}  // namespace crescent

#endif  // CRESCENT_MOD_WIDGETS_PROFILE_H_
