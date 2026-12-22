// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/superboost_scripts.h"

#include <native/core/config/migrations.h>

#include <optional>
#include <utility>

#include "extensions/common/mojom/execution_world.mojom.h"
#include "extensions/common/mojom/host_id.mojom.h"
#include "extensions/common/mojom/match_origin_as_fallback.mojom.h"
#include "extensions/common/mojom/run_location.mojom.h"
#include "extensions/common/url_pattern.h"
#include "url/gurl.h"

namespace crescent {
namespace {

std::unique_ptr<extensions::UserScript> NewScript(std::string id,
                                                  const std::vector<std::string>& patterns,
                                                  bool all_frames,
                                                  extensions::mojom::RunLocation run_at,
                                                  std::vector<std::string>* refused) {
  auto script = std::make_unique<extensions::UserScript>();
  script->set_id(std::move(id));
  script->set_host_id(extensions::mojom::HostID(extensions::mojom::HostID::HostType::kExtensions, kSuperBoostExtensionId));
  script->set_match_all_frames(all_frames);
  // The page's own address decides; an about:blank frame is never matched by its parent's.
  script->set_match_origin_as_fallback(extensions::mojom::MatchOriginAsFallbackBehavior::kNever);
  script->set_run_location(run_at);
  // A boost never applies in a private or Guest window.
  script->set_incognito_enabled(false);
  for (const std::string& text : patterns) {
    // http and https only, whatever else the core might one day give.
    URLPattern pattern(URLPattern::SCHEME_HTTP | URLPattern::SCHEME_HTTPS);
    if (pattern.Parse(text) != URLPattern::ParseResult::kSuccess) {
      if (refused) refused->push_back(text);
      continue;
    }
    script->add_url_pattern(pattern);
  }
  // A script with no pattern is taken by Chromium for one that is for every page: never hand one over.
  if (script->url_patterns().is_empty()) return nullptr;
  // The Chrome Web Store is refused whatever the sites say. Chromium's own restricted-URL check does not hold a component extension back, so the script says it itself.
  for (const std::string& text : config::BoostRefusedMatchPatterns()) {
    URLPattern pattern(URLPattern::SCHEME_HTTP | URLPattern::SCHEME_HTTPS);
    if (pattern.Parse(text) == URLPattern::ParseResult::kSuccess) script->add_exclude_url_pattern(pattern);
  }
  // A script that cannot say what it refuses is not handed over either.
  if (script->exclude_url_patterns().is_empty()) return nullptr;
  return script;
}

}  // namespace

extensions::mojom::RunLocation SuperBoostRunLocation(config::BoostRunAt run_at) {
  if (run_at == config::BoostRunAt::kStart) return extensions::mojom::RunLocation::kDocumentStart;
  if (run_at == config::BoostRunAt::kEnd) return extensions::mojom::RunLocation::kDocumentEnd;
  return extensions::mojom::RunLocation::kDocumentIdle;
}

std::string SuperBoostCssFullId(std::string_view plan_id) {
  return std::string(extensions::UserScript::kDynamicContentScriptPrefix) + std::string(plan_id);
}

std::string SuperBoostUserFullId(std::string_view plan_id) {
  return std::string(extensions::UserScript::kDynamicUserScriptPrefix) + std::string(plan_id);
}

std::string SuperBoostCssKey(const std::string& url) { return GURL(url).spec(); }

std::unique_ptr<extensions::UserScript> BuildSuperBoostCssScript(const SuperBoostRegistration& registration, std::vector<std::string>* refused) {
  std::unique_ptr<extensions::UserScript> script = NewScript(SuperBoostCssFullId(registration.script_id), registration.patterns, registration.all_frames,
                                                             extensions::mojom::RunLocation::kDocumentStart, refused);
  if (!script) return nullptr;
  for (const SuperBoostCss& css : registration.css) {
    // Inline code, given as the content: no file is read for it, and the address only has to be unique.
    std::unique_ptr<extensions::UserScript::Content> content = extensions::UserScript::Content::CreateInlineCode(GURL(css.url));
    content->set_content(css.css);
    script->css_scripts().push_back(std::move(content));
  }
  return script;
}

std::string SuperBoostScriptUrl(const std::string& script_id, bool shim, const std::string& text) {
  // No id holds a "/", so no boost's shim can be another boost's script.
  return std::string(kSuperBoostCssUrlBase) + script_id + (shim ? "/shim-" : "/code-") + config::Sha256Hex(text) + ".js";
}

std::unique_ptr<extensions::UserScript> BuildSuperBoostUserScript(const SuperBoostUserScript& plan, const std::string& shim, const std::string& code,
                                                                  std::vector<std::string>* refused) {
  std::unique_ptr<extensions::UserScript> script = NewScript(SuperBoostUserFullId(plan.script_id), plan.patterns, plan.all_frames, SuperBoostRunLocation(plan.run_at), refused);
  if (!script) return nullptr;
  script->set_execution_world(plan.main_world ? extensions::mojom::ExecutionWorld::kMain : extensions::mojom::ExecutionWorld::kUserScript);
  if (!plan.main_world) script->set_world_id(plan.world_id);
  // Inline code needs an address of its own, which is only its name: Chromium reads no file for it.
  const auto add = [&script](const std::string& url, const std::string& text) {
    std::unique_ptr<extensions::UserScript::Content> content = extensions::UserScript::Content::CreateInlineCode(GURL(url));
    content->set_content(text);
    script->js_scripts().push_back(std::move(content));
  };
  if (!shim.empty()) add(SuperBoostScriptUrl(plan.script_id, true, shim), shim);
  add(SuperBoostScriptUrl(plan.script_id, false, code), code);
  return script;
}

}  // namespace crescent
