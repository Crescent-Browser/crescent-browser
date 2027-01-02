// Copyright 2026 Crescent Authors. MIT License.
// The `record` verbs (docs/plans/v0.2/page-recording.md): what a request asks for, whose recording a script may touch, and the answers. The browser does the work
// (crescent/page_recording_service.h).
//
// Starting a film needs the capability "page.record", which the person is asked for and which is never given for always. What a script does with a film it was allowed to start
// (pause, name a moment, stop, make the video) needs nobody. A recording the person started is not a script's: it is not listed, read or stopped here.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "native/core/control/protocol.h"

namespace crescent::control {

struct RecordAsk {
  enum class What { kStart, kPause, kResume, kMark, kStop, kCancel, kRestart, kStatus, kList, kFinish };
  What what = What::kStatus;

  // start
  bool window = false;      // what the person sees, instead of the pages a tool works in
  bool sound = false;       // also what the filmed pages play; never a microphone
  int64_t longest_s = 0;    // 0: the usual
  std::string profile_dir;  // the browser's, filled in by the dispatcher, like `live`
  std::string live;         // the tab of the caller's page session (TabFacts::live); empty: the page shown in the Profile's front window

  std::string name;  // of a mark
  std::string id;    // finish: empty is the newest

  // stop and finish: the finished video
  bool raw = false;  // stop: only the plain film
  std::string background;
  std::string margin;
  std::string title;
  bool bar = true;
  bool zoom = true;
  bool captions = true;
};

bool IsRecordVerb(std::string_view verb);
// Why the request makes no sense, before anyone is asked; nothing for another verb.
std::optional<Error> CheckRecordArgs(const Request& request);
// Of a request that passed CheckRecordArgs.
RecordAsk ReadRecordAsk(const Request& request);

// What the recorder answers with when it does not do a thing ("no_recording"), as an error of this channel. `problem` is its own word on it, when it has one.
Error RecordError(std::string_view why, std::string_view problem);

// How long the work may take: a long film is opened, read and drawn again at its end.
inline constexpr int64_t kRecordStartLimitMs = 15000;
inline constexpr int64_t kRecordFinishLimitMs = 20 * 60 * 1000;

}  // namespace crescent::control
