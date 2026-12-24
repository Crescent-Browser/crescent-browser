// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/script_opening.h"

#include <algorithm>
#include <string>

namespace crescent::control {

namespace {

bool Says(const sync::Json& params, const std::string& key, std::string_view value) {
  const sync::Json* const field = params.is_object() ? params.Get(key) : nullptr;
  return field && field->is_string() && field->as_string() == value;
}

bool IsClick(const sync::Json& params) {
  const sync::Json* const clicks = params.Get("clickCount");
  return clicks && clicks->is_int() && clicks->as_int() > 0;
}

}  // namespace

ScriptOpening::ScriptOpening(int64_t lifespan_ms) : lifespan_ms_(lifespan_ms) {}
ScriptOpening::~ScriptOpening() = default;

void ScriptOpening::Add(std::vector<Sent>& sent, Sent one) {
  // Take does not go by these any more. This only keeps the list short for a page that never answers.
  std::erase_if(sent, [&one](const Sent& old) { return one.at_ms - old.at_ms > kScriptInputMs; });
  sent.push_back(one);
}

std::optional<ScriptOpening::Sent> ScriptOpening::Take(std::vector<Sent>& sent, int64_t now_ms) {
  if (sent.empty() || now_ms - sent.back().at_ms > kScriptInputMs) return std::nullopt;
  const Sent last = sent.back();
  sent.pop_back();
  return last;
}

void ScriptOpening::PersonActed(int64_t at_ms) { person_ms_ = std::max(person_ms_.value_or(at_ms), at_ms); }

void ScriptOpening::ScriptSends(std::string_view method, const sync::Json& params, int64_t now_ms) {
  if (method == "Input.insertText") return Add(activation_, {now_ms, false});  // puts text in with no key
  const bool press = method == "Input.dispatchMouseEvent" && Says(params, "type", "mousePressed");
  const bool key = method == "Input.dispatchKeyEvent" && Says(params, "type", "rawKeyDown");
  if (!press && !key) return;
  const Sent one{now_ms, press && !IsClick(params)};
  Add(input_, one);
  // Every press gives a page an activation, whatever its count and place (Blink's EventHandler::HandleMousePressEvent). Escape and a modifier alone give none.
  if (press || (!Says(params, "key", "Escape") && !Says(params, "key", "Shift"))) Add(activation_, one);
}

void ScriptOpening::InputHeard(bool from_protocol, int64_t now_ms) {
  if (!from_protocol || !Take(input_, now_ms)) PersonActed(now_ms);
}

void ScriptOpening::Activated(int64_t now_ms) {
  const std::optional<Sent> from = Take(activation_, now_ms);
  if (!from) return PersonActed(now_ms);
  if (!from->lets_go) given_ms_ = now_ms;
}

void ScriptOpening::NewDocument() {
  input_.clear();
  activation_.clear();
  given_ms_.reset();
}

bool ScriptOpening::OpensForScript(int64_t now_ms) {
  const bool given = given_ms_ && now_ms - *given_ms_ <= lifespan_ms_;
  const bool person = person_ms_ && now_ms - *person_ms_ <= lifespan_ms_;
  given_ms_.reset();
  return given && !person;
}

}  // namespace crescent::control
