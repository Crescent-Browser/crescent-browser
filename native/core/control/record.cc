// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/record.h"

#include <algorithm>
#include <array>
#include <span>
#include <utility>

namespace crescent::control {
namespace {

using What = RecordAsk::What;

constexpr int64_t kLongestSeconds = 3600;
constexpr size_t kLongestName = 200;

constexpr auto kWhats = std::to_array<std::pair<std::string_view, What>>({
    {"record.start", What::kStart},
    {"record.pause", What::kPause},
    {"record.resume", What::kResume},
    {"record.mark", What::kMark},
    {"record.stop", What::kStop},
    {"record.cancel", What::kCancel},
    {"record.restart", What::kRestart},
    {"record.status", What::kStatus},
    {"record.list", What::kList},
    {"record.finish", What::kFinish},
});
constexpr auto kBackgrounds = std::to_array<std::string_view>({"none", "dawn", "dusk", "night", "paper"});
constexpr auto kMargins = std::to_array<std::string_view>({"narrow", "medium", "wide"});

std::optional<What> WhatOf(std::string_view verb) {
  for (const auto& [name, what] : kWhats) {
    if (name == verb) return what;
  }
  return std::nullopt;
}

const Json* Arg(const Request& request, const char* key) { return request.args.is_object() ? request.args.Get(key) : nullptr; }
std::string Text(const Request& request, const char* key) {
  const Json* value = Arg(request, key);
  return value && value->is_string() ? value->as_string() : std::string();
}
bool Flag(const Request& request, const char* key) {
  const Json* value = Arg(request, key);
  return value && value->is_bool() && value->as_bool();
}

// The browser's own rule (IsRecordingId): an id becomes the name of a folder.
bool IsId(std::string_view id) {
  return id.size() == 17 && id[0] == 'r' && std::ranges::all_of(id.substr(1), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

Error Bad(std::string message) { return MakeError(ErrorCode::kBadArgs, std::move(message)); }

}  // namespace

bool IsRecordVerb(std::string_view verb) { return WhatOf(verb).has_value(); }

std::optional<Error> CheckRecordArgs(const Request& request) {
  const std::optional<What> what = WhatOf(request.verb);
  if (!what) return std::nullopt;
  if (*what == What::kStart) {
    const Json* longest = Arg(request, "longest");
    if (longest && (!longest->is_int() || longest->as_int() < 1 || longest->as_int() > kLongestSeconds)) return Bad("A recording lasts 1 to 3600 seconds.");
  }
  if (*what == What::kMark) {
    const std::string name = Text(request, "name");
    if (name.find_first_not_of(" \t\r\n") == std::string::npos) return Bad("Say what this moment is called: it is shown in the video.");
    if (name.size() > kLongestName) return Bad("The name of a moment is at most 200 bytes.");
  }
  if (*what == What::kFinish) {
    if (const std::string id = Text(request, "id"); Arg(request, "id") && !IsId(id)) return Bad("That is not the id of a recording. `crescent record list` lists them.");
  }
  if (*what == What::kStop || *what == What::kFinish) {
    const std::string background = Text(request, "background");
    if (Arg(request, "background") && std::ranges::find(kBackgrounds, background) == kBackgrounds.end()) return Bad("A background is none, dawn, dusk, night or paper.");
    if (Text(request, "title").size() > kLongestName) return Bad("A title is at most 200 bytes.");
    const bool framed = !background.empty() && background != "none";
    if (Arg(request, "margin") && std::ranges::find(kMargins, Text(request, "margin")) == kMargins.end()) return Bad("A margin is narrow, medium or wide.");
    if (!framed && Arg(request, "margin")) return Bad("The margin is what is seen of the background: give a --background too.");
    if (!framed && (Arg(request, "title") || Flag(request, "no-bar"))) return Bad("A title bar is part of the frame: give a --background too.");
    if (Flag(request, "no-bar") && Arg(request, "title")) return Bad("The title is in the title bar: give one of the two.");
    if (Flag(request, "raw") && (Arg(request, "background") || Flag(request, "no-zoom") || Flag(request, "no-captions"))) {
      return Bad("--raw gives the plain film, which nothing is drawn in.");
    }
  }
  return std::nullopt;
}

RecordAsk ReadRecordAsk(const Request& request) {
  RecordAsk ask;
  ask.what = WhatOf(request.verb).value_or(What::kStatus);
  ask.window = Flag(request, "window");
  ask.sound = Flag(request, "sound");
  if (const Json* longest = Arg(request, "longest"); longest && longest->is_int()) ask.longest_s = longest->as_int();
  ask.name = Text(request, "name");
  ask.id = Text(request, "id");
  ask.raw = Flag(request, "raw");
  ask.background = Text(request, "background");
  if (ask.background.empty()) ask.background = "none";
  ask.margin = Arg(request, "margin") ? Text(request, "margin") : "medium";
  ask.title = Text(request, "title");
  ask.bar = !Flag(request, "no-bar");
  ask.zoom = !Flag(request, "no-zoom");
  ask.captions = !Flag(request, "no-captions");
  return ask;
}

Error RecordError(std::string_view why, std::string_view problem) {
  struct Known {
    std::string_view why;
    ErrorCode code;
    std::string_view says;
  };
  static constexpr auto kKnown = std::to_array<Known>({
      {"already_recording", ErrorCode::kBusy, "A recording is running already. There is one at a time: stop it first, or wait for it."},
      {"already_finishing", ErrorCode::kBusy, "Another video is being made. Ask again when it is done."},
      {"no_recording", ErrorCode::kNotFound, "No recording of a script's is there for that."},
      {"no_window", ErrorCode::kNoWindow, "There is no page to film. Open a window in Crescent, or a page in the session."},
      {"capture_blocked", ErrorCode::kNotForScripts, "No picture may be taken of this page: a policy or your organisation says so."},
      {"disk_low", ErrorCode::kLimitReached, "The disk is too full for a recording."},
      {"film_failed", ErrorCode::kInternal, "The film does not open. Nothing can be made of it."},
      {"no_picture", ErrorCode::kTimeout, "The page gave no picture in time. Nothing was kept."},
      {"too_many_marks", ErrorCode::kLimitReached, "This recording has as many named moments as it can hold."},
      {"cancelled", ErrorCode::kCommandDisabled, "It was cancelled before it was done."},
      {"unsupported", ErrorCode::kUnsupported, "Crescent records pages on macOS only so far."},
  });
  const auto known = std::ranges::find(kKnown, why, &Known::why);
  std::string says(known == kKnown.end() ? std::string_view("The recording failed.") : known->says);
  if (!problem.empty()) says += " (" + std::string(problem) + ")";
  return MakeError(known == kKnown.end() ? ErrorCode::kInternal : known->code, std::move(says));
}

}  // namespace crescent::control
