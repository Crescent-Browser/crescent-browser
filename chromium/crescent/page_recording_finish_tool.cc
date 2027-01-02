// Copyright 2026 Crescent Authors. MIT License.
// For trying the finished look on a recording that is there, without a browser.
#include <iostream>
#include <string_view>

#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/strings/string_util.h"
#include "base/time/time.h"
#include "crescent/page_recording_finish.h"

int main(int argc, char** argv) {
  base::CommandLine::Init(argc, argv);
  const base::CommandLine::StringVector words = base::CommandLine::ForCurrentProcess()->GetArgs();
  if (words.size() < 2) return 2;
  crescent::RecordingFinishRequest request;
  request.film = base::FilePath(words[0]).AppendASCII("film.mp4");
  request.list = base::FilePath(words[0]).AppendASCII("events.jsonl");
  request.to = base::FilePath(words[1]);
  request.sound = base::FilePath(words[0]).AppendASCII("sound.m4a");  // there may be none
  for (size_t i = 2; i < words.size(); ++i) {
    const std::string_view word = words[i];
    if (word.starts_with("background=")) request.look.background = crescent::RecordingBackgroundFrom(word.substr(11)).value_or(crescent::RecordingBackground::kNone);
    if (word.starts_with("margin=")) request.look.margin = crescent::RecordingMarginFrom(word.substr(7)).value_or(crescent::RecordingMargin::kMedium);
    if (word.starts_with("picture=")) {
      request.look.background = crescent::RecordingBackground::kPicture;
      request.look.picture = base::FilePath(word.substr(8));
    }
    if (word == "dark") request.look.desktop.dark = true;
    if (word.starts_with("title=")) request.look.title = std::string(word.substr(6));
    if (word == "nobar") request.look.bar = false;
    if (word == "nozoom") request.edit.zoom = false;
    if (word == "nocursor") request.edit.cursor = false;
    if (word == "nocuts") request.edit.cut_waits = false;
  }
  if (request.look.background == crescent::RecordingBackground::kDesktop) request.look.desktop = crescent::AskForDesktopPicture(gfx::NativeWindow());
  const base::TimeTicks began = base::TimeTicks::Now();
  const crescent::RecordingFinished made = crescent::FinishRecording(request, base::BindRepeating([](double) { return true; }));
  std::cout << (made.problem.empty() ? "made" : made.problem) << " " << made.length.InSecondsF() << " s, " << made.bytes / 1024 << " KB, " << made.size.ToString() << ", zooms " << made.zooms << ", presses "
            << made.presses << ", captions " << made.captions << ", background " << crescent::RecordingBackgroundName(made.background) << ", in " << (base::TimeTicks::Now() - began).InSecondsF() << " s\n";
  return made.problem.empty() ? 0 : 1;
}
