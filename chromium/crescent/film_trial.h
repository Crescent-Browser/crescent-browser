// Copyright 2027 Crescent Authors. MIT License.
// A trial of the page recorder, macOS only and off unless the browser is started with --crescent-film-trial=<folder>. Not a feature: no command, no permission
// question, no button. It answers three questions before the recorder is built: can one encoder film across tabs, splits and Peeks; can private fields be left
// out as the page draws; can a tool's press wait for the page. Orders are files: write `order` in the folder, read `answer`.
//   start window | start session [target id] | pause | resume | status | stop
// A film is film.mp4 and film.events.jsonl beside it, written as it goes.
#pragma once

namespace crescent {

void StartFilmTrialIfAsked();

}  // namespace crescent
