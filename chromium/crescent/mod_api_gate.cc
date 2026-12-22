// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mod_api_gate.h"

#include <algorithm>
#include <utility>

#include "base/time/time.h"
#include "build/build_config.h"
#include "chrome/browser/profiles/profile.h"
#include "crescent/history_source.h"
#include "crescent/history_source_browser.h"
#include "crescent/mod_api_backend.h"
#include "crescent/mod_api_caller.h"
#include "crescent/mod_manifest_handler.h"
#if !BUILDFLAG(IS_WIN)
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "crescent/mod_api_events.h"
#include "crescent/mod_history_prompt.h"
#include "crescent/mods_engine.h"
#include "crescent/mods_service.h"
#endif
#include "content/public/browser/web_contents.h"
#include "extensions/browser/extension_function.h"
#include "extensions/common/extension.h"

namespace crescent {

namespace {

Profile* ProfileOf(const ::ExtensionFunction* function) {
  return function->browser_context() ? Profile::FromBrowserContext(function->browser_context()) : nullptr;
}

// The log of refusals of the Profile the call is in, kept for the status file: the mods service of the Profile owns it, so it goes with the Profile. Null where there is no service.
config::ModRefusalLog* RefusalsOf([[maybe_unused]] Profile* profile) {
#if !BUILDFLAG(IS_WIN)
  ModsService* service = profile ? ModsService::Get(profile->GetOriginalProfile()) : nullptr;
  return service ? service->refusals() : nullptr;
#else
  return nullptr;
#endif
}

const ModsEngine* EngineOf([[maybe_unused]] Profile* profile) {
#if !BUILDFLAG(IS_WIN)
  // The engine of the original Profile: a call from a Private window is in the off-the-record one, which has no service (and is refused for it).
  ModsService* service = profile ? ModsService::Get(profile->GetOriginalProfile()) : nullptr;
  return service ? service->engine() : nullptr;
#else
  return nullptr;
#endif
}

// Who a change the call makes is recorded as made by: a mod's id (the folder's name, not the extension's id), and "superboost" for the component.
std::string ActorOf(const ::ExtensionFunction* function, const config::ModApiCaller& caller) {
  if (caller.kind == config::ModCallerKind::kSuperBoost) return "superboost";
  const extensions::ModManifestInfo* info = function->extension() ? extensions::ModManifestInfo::Get(function->extension()) : nullptr;
  return info ? info->mod_id : std::string();
}

// How often the mods of the Profile have acted; null where there is no service, and then nothing may be changed.
config::ModActionLimit* ActionLimitOf([[maybe_unused]] Profile* profile) {
#if !BUILDFLAG(IS_WIN)
  ModsService* service = profile ? ModsService::Get(profile->GetOriginalProfile()) : nullptr;
  return service ? service->action_limit() : nullptr;
#else
  return nullptr;
#endif
}

// Notes the look theme.get() gave, for theme.onChanged to be told against.
void NoteTheme([[maybe_unused]] ::ExtensionFunction* function, [[maybe_unused]] std::string_view method, [[maybe_unused]] const ModApiResult& result) {
#if !BUILDFLAG(IS_WIN)
  if (method != "theme.get" || !function->extension() || result.values.empty() || !result.values[0].is_dict()) return;
  Profile* profile = ProfileOf(function);
  ModsService* service = profile ? ModsService::Get(profile->GetOriginalProfile()) : nullptr;
  if (service && service->api_events()) service->api_events()->NoteTheme(function->extension()->id(), function->GetSenderWebContents(), result.values[0].GetDict());
#endif
}

#if !BUILDFLAG(IS_WIN)
// Puts the question in the window of the page that called (`sender`, null for the service worker), else in the window of the Profile used last. True when it is up now.
bool AskAboutHistory(Profile* profile, content::WebContents* sender, const extensions::Extension* extension, const extensions::ModManifestInfo& info) {
  ModsService* service = profile ? ModsService::Get(profile->GetOriginalProfile()) : nullptr;
  ModsEngine* engine = service ? service->engine() : nullptr;
  if (!engine) return false;
  const std::pair<std::string, uint64_t> turn_on(info.mod_id, engine->GenerationOf(info.mod_id));
  if (service->history_asked().contains(turn_on)) return false;
  BrowserWindowInterface* window = sender ? BrowserModApiBackend::WindowOf(sender) : nullptr;
  if (window && !BrowserModApiBackend::IsListedWindow(window, profile)) window = nullptr;
  if (!window) {
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
      if (!BrowserModApiBackend::IsListedWindow(browser, profile)) return true;
      window = browser;
      return false;
    });
  }
  if (!AskForModHistory(window, info.mod_id, extension->path().BaseName().AsUTF8Unsafe(), turn_on.second, extension->name(), info.optional_permissions, info.history_hosts)) return false;
  service->history_asked().insert(turn_on);
  return true;
}
#endif

}  // namespace

// static
config::ModApiCaller ModApiGate::CallerOf(const ::ExtensionFunction* function) {
  Profile* profile = ProfileOf(function);
  return ClassifyExtension(profile, function->extension(), EngineOf(profile));
}

// static
config::ModApiVerdict ModApiGate::Check(const ::ExtensionFunction* function, std::string_view method) {
  return config::CheckModApiCall(CallerOf(function), method);
}

// static
ModApiResult ModApiGate::Run(::ExtensionFunction* function, std::string_view method, const base::ListValue& args) {
  const config::ModApiCaller caller = CallerOf(function);
  const config::ModApiVerdict verdict = config::CheckModApiCall(caller, method);
  if (!verdict.allowed) {
    // Only a mod has a place in config-status.json to be listed under; any other extension is told and nothing is kept.
    if (caller.kind == config::ModCallerKind::kMod && function->extension()) {
      if (config::ModRefusalLog* log = RefusalsOf(ProfileOf(function))) log->Record(function->extension()->id(), method, verdict, base::Time::Now().InMillisecondsSinceUnixEpoch());
    }
    ModApiResult refused;
    refused.error = verdict.message;
    return refused;
  }
  // A caller the gate allows has an extension.
  BrowserModApiBackend backend(ProfileOf(function), function->GetSenderWebContents(), ActorOf(function, caller), function->extension()->id(), ActionLimitOf(ProfileOf(function)));
  ModApiResult result = RunModApi(method, args, caller, &backend);
  if (result.ok) NoteTheme(function, method, result);
  // A call the gate allowed that failed all the same (a window that is gone, wrong arguments) is kept as well, under the code and the permission its text names.
  if (!result.ok && caller.kind == config::ModCallerKind::kMod && function->extension()) {
    if (config::ModRefusalLog* log = RefusalsOf(ProfileOf(function))) log->RecordFailure(function->extension()->id(), method, result.error, base::Time::Now().InMillisecondsSinceUnixEpoch());
  }
  return result;
}

// static
ModApiResult ModApiGate::RunForBoost(::ExtensionFunction* function, std::optional<std::vector<std::string>> permissions, content::WebContents* page,
                                     std::string_view method, const base::ListValue& args) {
  config::ModApiCaller caller = CallerOf(function);
  if (caller.kind != config::ModCallerKind::kSuperBoost) {
    ModApiResult refused;
    refused.error = "NOT_AVAILABLE: crescentBoosts is for the SuperBoost component";
    return refused;
  }
  caller.boost_verified = permissions.has_value() && page != nullptr;
  caller.permissions = caller.boost_verified ? std::move(*permissions) : std::vector<std::string>();
  const config::ModApiVerdict verdict = config::CheckModApiCall(caller, method);
  if (!verdict.allowed) {
    ModApiResult refused;
    refused.error = verdict.message;
    return refused;
  }
  // A boost acts as the mods do, under the component's one limit.
  BrowserModApiBackend backend(ProfileOf(function), page, ActorOf(function, caller), function->extension()->id(), ActionLimitOf(ProfileOf(function)));
  return RunModApi(method, args, caller, &backend);
}

// static
std::vector<config::ModRefusalRecord> ModApiGate::RecentRefusals(Profile* profile, const std::string& extension_id) {
  config::ModRefusalLog* log = RefusalsOf(profile);
  return log ? log->Recent(extension_id) : std::vector<config::ModRefusalRecord>();
}

// static
std::unique_ptr<HistorySource> ModApiGate::HistoryOf(const ::ExtensionFunction* function) { return MakeHistorySource(ProfileOf(function)); }

// static
config::ModActionLimit* ModApiGate::HistoryLimitOf([[maybe_unused]] const ::ExtensionFunction* function) {
#if !BUILDFLAG(IS_WIN)
  Profile* profile = ProfileOf(function);
  ModsService* service = profile ? ModsService::Get(profile->GetOriginalProfile()) : nullptr;
  return service ? service->history_limit() : nullptr;
#else
  return nullptr;
#endif
}

// static
std::string ModApiGate::HistoryRefused(::ExtensionFunction* function, std::string_view method, std::string error) {
  const config::ModApiCaller caller = CallerOf(function);
  if (caller.kind != config::ModCallerKind::kMod || !function->extension()) return error;
#if !BUILDFLAG(IS_WIN)
  // A mod that is on and lacks only the person's Allow: ask, once.
  const config::ModApiVerdict verdict = config::CheckModApiCall(caller, method);
  const extensions::ModManifestInfo* info = extensions::ModManifestInfo::Get(function->extension());
  if (verdict.refusal == config::ModApiRefusal::kPermission && info && info->valid && std::ranges::find(info->optional_permissions, method) != info->optional_permissions.end() &&
      AskAboutHistory(ProfileOf(function), function->GetSenderWebContents(), function->extension(), *info)) {
    error = "PERMISSION(" + std::string(method) + "): this mod has not been allowed to read history. Crescent is asking the person in its window; call again after they answer";
  }
#endif
  if (config::ModRefusalLog* log = RefusalsOf(ProfileOf(function))) log->RecordFailure(function->extension()->id(), method, error, base::Time::Now().InMillisecondsSinceUnixEpoch());
  return error;
}

}  // namespace crescent
