// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/script_marks.h"

#include <memory>
#include <string>
#include <utility>

#include "base/no_destructor.h"
#include "base/supports_user_data.h"
#include "content/public/browser/browser_context.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_user_data.h"

namespace crescent {

namespace {

// On the pages a script holds: it goes with the page.
class ScriptPageMark : public content::WebContentsUserData<ScriptPageMark> {
 public:
  ~ScriptPageMark() override = default;

 private:
  friend class content::WebContentsUserData<ScriptPageMark>;
  explicit ScriptPageMark(content::WebContents* page) : content::WebContentsUserData<ScriptPageMark>(*page) {}
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(ScriptPageMark);

// On the contexts of throwaway sessions: it goes with the context.
struct ScriptContextMark : public base::SupportsUserData::Data {
  std::string place;
  bool downloads = false;
};
constexpr int kScriptContextKey = 0;

ScriptContextMark* MarkOf(content::BrowserContext* context) {
  return context ? static_cast<ScriptContextMark*>(context->GetUserData(&kScriptContextKey)) : nullptr;
}

struct Marks {
  size_t sessions = 0;
  base::RepeatingClosureList changed;
  ScriptStops stops;
  ScriptPageTaker taker;
};

Marks& TheMarks() {
  static base::NoDestructor<Marks> marks;
  return *marks;
}

}  // namespace

ScriptStops::ScriptStops() = default;
ScriptStops::ScriptStops(const ScriptStops&) = default;
ScriptStops& ScriptStops::operator=(const ScriptStops&) = default;
ScriptStops::~ScriptStops() = default;

bool IsScriptPage(content::WebContents* page) { return page && ScriptPageMark::FromWebContents(page); }

bool IsAutofillOff(content::WebContents* page) { return page && (IsScriptPage(page) || IsScriptContext(page->GetBrowserContext())); }

bool AreDownloadsOff(content::BrowserContext* context) {
  const ScriptContextMark* const mark = MarkOf(context);
  return mark && !mark->downloads;
}

size_t ScriptSessionCount() { return TheMarks().sessions; }

base::CallbackListSubscription AddScriptMarksChanged(base::RepeatingClosure changed) { return TheMarks().changed.Add(std::move(changed)); }

void StopScriptPage(content::WebContents* page) {
  // A copy: stopping changes what is marked, and may replace these.
  const base::RepeatingCallback<void(content::WebContents*)> stop = TheMarks().stops.page;
  if (stop && page) stop.Run(page);
}

void StopAllScripts() {
  const base::RepeatingClosure stop = TheMarks().stops.all;
  if (stop) stop.Run();
}

bool TakePageForScript(content::WebContents* opener, std::unique_ptr<content::WebContents>& page, const GURL& address) {
  const ScriptPageTaker taker = TheMarks().taker;
  return taker && opener && page && taker.Run(opener, page, address);
}

void SetScriptPage(content::WebContents* page, bool held) {
  if (!page || IsScriptPage(page) == held) return;
  if (held) {
    ScriptPageMark::CreateForWebContents(page);
  } else {
    page->RemoveUserData(ScriptPageMark::UserDataKey());
  }
  TheMarks().changed.Notify();
}

void SetScriptSessionCount(size_t sessions) {
  if (TheMarks().sessions == sessions) return;
  TheMarks().sessions = sessions;
  TheMarks().changed.Notify();
}

bool IsScriptContext(content::BrowserContext* context) { return MarkOf(context) != nullptr; }

void SetScriptContext(content::BrowserContext* context, std::string place) {
  if (!MarkOf(context)) context->SetUserData(&kScriptContextKey, std::make_unique<ScriptContextMark>());
  MarkOf(context)->place = std::move(place);
  MarkOf(context)->downloads = false;
}

void AllowScriptDownloads(content::BrowserContext* context) {
  if (ScriptContextMark* const mark = MarkOf(context)) mark->downloads = true;
}

std::string ScriptContextPlace(content::BrowserContext* context) {
  const ScriptContextMark* const mark = MarkOf(context);
  return mark ? mark->place : std::string();
}

void SetScriptStops(ScriptStops stops) { TheMarks().stops = std::move(stops); }

void SetScriptPageTaker(ScriptPageTaker taker) { TheMarks().taker = std::move(taker); }

}  // namespace crescent
