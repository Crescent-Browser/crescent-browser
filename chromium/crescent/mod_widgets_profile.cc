// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mod_widgets_profile.h"

#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "base/time/time.h"
#include "chrome/browser/profiles/profile.h"

namespace crescent {

namespace {
const char kWidgetsKey[] = "crescent-mod-widgets";

int64_t NowMs() { return (base::TimeTicks::Now() - base::TimeTicks()).InMilliseconds(); }
}  // namespace

// static
ProfileWidgets* ProfileWidgets::IfExists(Profile* profile) {
  return profile ? static_cast<ProfileWidgets*>(profile->GetUserData(kWidgetsKey)) : nullptr;
}

// static
ProfileWidgets* ProfileWidgets::For(Profile* profile) {
  if (!profile || !profile->IsRegularProfile()) return nullptr;
  if (ProfileWidgets* widgets = IfExists(profile)) return widgets;
  auto owned = std::make_unique<ProfileWidgets>();
  ProfileWidgets* widgets = owned.get();
  profile->SetUserData(kWidgetsKey, std::move(owned));
  return widgets;
}

ProfileWidgets::ProfileWidgets() = default;
ProfileWidgets::~ProfileWidgets() = default;

std::string ProfileWidgets::Set(const config::ModWidgetOwner& owner, const std::string& widget_id, config::ModWidgetContent content) {
  bool changed = false;
  std::string error = source_.Set(owner, widget_id, std::move(content), NowMs(), &changed);
  if (changed) Changed();
  return error;
}

std::string ProfileWidgets::Count(const std::string& extension_id) { return source_.Count(extension_id, NowMs()); }

void ProfileWidgets::Forget(const std::string& extension_id) {
  if (!source_.Forget(extension_id)) return;
  changed_.Notify();
}

base::CallbackListSubscription ProfileWidgets::OnChanged(base::RepeatingClosure callback) { return changed_.Add(std::move(callback)); }

base::CallbackListSubscription ProfileWidgets::OnClicked(ClickedCallback callback) { return clicked_.Add(std::move(callback)); }

void ProfileWidgets::Click(const std::string& extension_id, const std::string& widget_id) { clicked_.Notify(extension_id, widget_id); }

void ProfileWidgets::Changed() {
  if (gap_.IsRunning()) {
    pending_ = true;
    return;
  }
  Told();
}

void ProfileWidgets::Told() {
  pending_ = false;
  gap_.Start(FROM_HERE, base::Milliseconds(config::kWidgetRedrawGapMs), base::BindOnce(
                                                                            [](ProfileWidgets* self) {
                                                                              if (self->pending_) self->Told();
                                                                            },
                                                                            base::Unretained(this)));
  changed_.Notify();
}

}  // namespace crescent
