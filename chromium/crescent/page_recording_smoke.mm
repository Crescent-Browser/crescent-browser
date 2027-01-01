// Copyright 2026 Crescent Authors. MIT License.
// Page recordings without a browser: the clock, the limits and the rule for when a press goes on; real films of made-up pictures, one of them copied away in the middle as a crash would leave
// it; and the store with real files. The recorder in a running browser is checked by research tools that drive a test copy through --crescent-page-recorder-orders.
#import <AVFoundation/AVFoundation.h>
#import <CoreVideo/CoreVideo.h>
#import <IOSurface/IOSurface.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "base/apple/scoped_cftyperef.h"
#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/compiler_specific.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/run_loop.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/threading/platform_thread.h"
#include "crescent/page_recording_edit.h"
#include "crescent/page_recording_film.h"
#include "crescent/page_recording_finish.h"
#include "crescent/page_recording_mix.h"
#include "crescent/page_recording_policy.h"
#include "crescent/page_recording_store.h"
#include "ui/gfx/gpu_memory_buffer_handle.h"

namespace crescent {
namespace {

int g_checks = 0, g_failures = 0;
void Check(bool good, std::string_view what) {
  ++g_checks;
  if (good) return;
  ++g_failures;
  std::cerr << "FAIL " << what << std::endl;
}

base::TimeTicks At(double seconds) {
  return base::TimeTicks() + base::Hours(1) + base::Seconds(seconds);
}

void Clock() {
  RecordingClock clock;
  Check(clock.At(At(5)).is_zero(), "a clock that was not started stands at zero");
  clock.Pause(At(1));
  Check(!clock.paused(), "nor does it pause");
  clock.Start(At(10));
  Check(clock.At(At(12.5)) == base::Seconds(2.5), "time runs from the start");
  Check(clock.At(At(9)).is_zero(), "what was before the start is at zero");
  clock.Pause(At(13));
  Check(clock.At(At(20)) == base::Seconds(3), "it stands while paused");
  Check(clock.At(At(12)) == base::Seconds(2), "what was before the pause keeps its time, also when it is asked later");
  clock.Pause(At(15));
  Check(clock.Paused(At(20)) == base::Seconds(7) && clock.ThisPause(At(20)) == base::Seconds(7), "pausing twice is one pause");
  clock.Resume(At(23));
  clock.Resume(At(25));
  Check(clock.At(At(24)) == base::Seconds(4), "a pause leaves no gap");
  Check(clock.At(At(14)) <= base::Seconds(3), "a late picture from the pause does not run ahead");
  clock.Pause(At(30));
  Check(clock.Paused(At(31)) == base::Seconds(11) && clock.ThisPause(At(31)) == base::Seconds(1), "two pauses add up");
}

void Rules() {
  Check(RecordingLongestFor(base::TimeDelta()) == base::Minutes(10), "ten minutes when nothing was asked");
  Check(RecordingLongestFor(base::Seconds(-5)) == base::Minutes(10), "nor for less than nothing");
  Check(RecordingLongestFor(base::Hours(5)) == base::Minutes(60), "never longer than an hour");
  Check(RecordingLongestFor(base::Milliseconds(3)) == base::Seconds(1), "nor shorter than a second");
  Check(!RecordingPictureShows(At(1), base::TimeTicks(), false), "a page that has not drawn is in no picture");
  Check(!RecordingPictureShows(At(1), At(1.001), false), "a picture from before it drew does not show it");
  Check(RecordingPictureShows(At(1), At(1), false), "a new picture from then does");
  Check(!RecordingPictureShows(At(1.010), At(1), true), "the last picture sent again right after is the one from before");
  Check(RecordingPictureShows(At(1.020), At(1), true), "sent again a turn of the screen later, nothing had changed");
  Check(IsRecordingId("r0123456789abcdef"), "an id");
  for (const char* bad : {"", "r", "r0123456789abcde", "r0123456789abcdef0", "r0123456789ABCDEF", "x0123456789abcdef", "r../../../../../..", "r0123456789abcde/"})
    Check(!IsRecordingId(bad), std::string("no id: ") + bad);
}

// A picture of one grey, with a bar that moves with `n`, as the capturer makes them.
gfx::GpuMemoryBufferHandle Picture(const gfx::Size& size, int n) {
  NSDictionary* wanted = @{
    (id)kIOSurfaceWidth : @(size.width()),
    (id)kIOSurfaceHeight : @(size.height()),
    (id)kIOSurfacePixelFormat : @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
    (id)kIOSurfacePlaneInfo : @[
      @{(id)kIOSurfacePlaneWidth : @(size.width()), (id)kIOSurfacePlaneHeight : @(size.height()), (id)kIOSurfacePlaneBytesPerElement : @1},
      @{(id)kIOSurfacePlaneWidth : @(size.width() / 2), (id)kIOSurfacePlaneHeight : @(size.height() / 2), (id)kIOSurfacePlaneBytesPerElement : @2},
    ],
  };
  gfx::ScopedIOSurface surface(IOSurfaceCreate((__bridge CFDictionaryRef)wanted));
  CHECK(surface);
  IOSurfaceLock(surface.get(), 0, nullptr);
  for (size_t plane = 0; plane < 2; ++plane) {
    const size_t row = IOSurfaceGetBytesPerRowOfPlane(surface.get(), plane), rows = IOSurfaceGetHeightOfPlane(surface.get(), plane);
    auto* bytes = static_cast<uint8_t*>(IOSurfaceGetBaseAddressOfPlane(surface.get(), plane));
    for (size_t y = 0; y < rows; ++y) UNSAFE_TODO(memset(bytes + y * row, plane ? 128 : (static_cast<int>(y) / 8 == n % (size.height() / 8) ? 200 : 60), row));
  }
  IOSurfaceUnlock(surface.get(), 0, nullptr);
  return gfx::GpuMemoryBufferHandle(std::move(surface));
}

RecordingFilm::Added AddWhenReady(RecordingFilm& film, const gfx::GpuMemoryBufferHandle& picture, base::TimeDelta at, int& let_go) {
  for (int tries = 0; tries < 200; ++tries) {
    const RecordingFilm::Added added = film.Add(picture, at, base::BindOnce([](int* count) { ++*count; }, &let_go));
    if (added != RecordingFilm::Added::kNoRoom) return added;
    base::PlatformThread::Sleep(base::Milliseconds(5));
    base::RunLoop().RunUntilIdle();
  }
  return RecordingFilm::Added::kNoRoom;
}

bool CloseFilm(RecordingFilm& film, base::TimeDelta end) {
  base::RunLoop loop;
  bool good = false;
  film.Close(end, base::BindOnce(
                      [](bool* result, base::OnceClosure quit, bool closed) {
                        *result = closed;
                        std::move(quit).Run();
                      },
                      &good, loop.QuitClosure()));
  loop.Run();
  return good;
}

void Films(const base::FilePath& folder, base::FilePath& cut_off) {
  const gfx::Size size(640, 480);
  std::string problem;
  const base::FilePath path = folder.AppendASCII("a.mp4");
  std::unique_ptr<RecordingFilm> film = RecordingFilm::Open(path, size, problem);
  Check(!!film, "a film opens: " + problem);
  if (!film) return;
  int let_go = 0, added = 0;
  for (int n = 0; n < 240; ++n) added += AddWhenReady(*film, Picture(size, n), n * base::Seconds(1) / 30, let_go) == RecordingFilm::Added::kYes;
  Check(added == 240, "every picture is taken");
  Check(film->Add(Picture(size, 3), base::Seconds(2), base::DoNothing()) == RecordingFilm::Added::kNoRoom, "time does not go back");
  // As a crash leaves it: what is on the disk while the film still runs.
  base::PlatformThread::Sleep(base::Milliseconds(500));
  cut_off = folder.AppendASCII("cut.mp4");
  Check(base::CopyFile(path, cut_off), "the running film is copied away");
  Check(AddWhenReady(*film, Picture(size, 1), base::Seconds(20), let_go) == RecordingFilm::Added::kYes, "a picture after a long still moment");
  Check(CloseFilm(*film, base::Seconds(25)), "the film closes");
  film.reset();
  base::RunLoop().RunUntilIdle();
  Check(let_go >= 241, "every surface was let go");

  const std::optional<RecordingFilmFacts> whole = ReadRecordingFilm(path);
  Check(whole && whole->pictures == 241, "all pictures are in the file: " + std::to_string(whole ? whole->pictures : -1));
  Check(whole && whole->size == size && whole->bytes > 0, "and its size");
  Check(whole && (whole->length - base::Seconds(25)).magnitude() < base::Milliseconds(50), "still time counts to the very end: " + std::to_string(whole ? whole->length.InSecondsF() : -1));

  const std::optional<RecordingFilmFacts> part = ReadRecordingFilm(cut_off);
  Check(part && part->length >= base::Seconds(5) && part->length <= base::Seconds(8.1), "a film that was cut off after eight seconds plays, and lost little: " + std::to_string(part ? part->length.InSecondsF() : -1));

  Check(!RecordingFilm::Open(path, size, problem) && !problem.empty(), "a film is not written over another");
  Check(!ReadRecordingFilm(folder.AppendASCII("none.mp4")), "no file, no film");
  base::WriteFile(folder.AppendASCII("text.mp4"), "not a film at all");
  Check(!ReadRecordingFilm(folder.AppendASCII("text.mp4")), "nor in a file of something else");
  Check(!RecordingFilm::Open(folder.AppendASCII("no/such/folder.mp4"), size, problem), "a folder that is not there");
}

// A tool that presses twice at once, far apart, waits for long, and then drags faster than an eye follows.
constexpr char kToolList[] =
    "{\"k\":\"start\",\"t\":0}\n"
    "{\"k\":\"mark\",\"t\":0.5,\"name\":\"First\"}\n"
    "{\"k\":\"down\",\"t\":1,\"x\":60,\"y\":50,\"r\":[40,40,40,20],\"via\":\"debugging protocol\"}\n"
    "{\"k\":\"up\",\"t\":1.001,\"x\":60,\"y\":50,\"via\":\"debugging protocol\"}\n"
    "{\"k\":\"down\",\"t\":1.05,\"x\":600,\"y\":440,\"r\":[580,430,40,20],\"via\":\"debugging protocol\"}\n"
    "{\"k\":\"up\",\"t\":1.051,\"x\":600,\"y\":440,\"via\":\"debugging protocol\"}\n"
    "not a line\n{\"k\":\"down\"}\n{\"k\":\"down\",\"t\":-4,\"x\":1,\"y\":1}\n"
    "{\"k\":\"down\",\"t\":18,\"x\":100,\"y\":100,\"r\":[80,80,40,40],\"via\":\"debugging protocol\"}\n"
    "{\"k\":\"move\",\"t\":18.01,\"x\":200,\"y\":180,\"via\":\"debugging protocol\"}\n"
    "{\"k\":\"up\",\"t\":18.02,\"x\":300,\"y\":260,\"via\":\"debugging protocol\"}\n"
    "{\"k\":\"down\",\"t\":90,\"x\":1,\"y\":1,\"via\":\"debugging protocol\"}\n";

void Edits() {
  const gfx::SizeF size(640, 480);
  const auto nothing = base::BindRepeating([](double, double) { return gfx::RectF(); });
  const std::vector<RecordingEvent> events = ReadRecordingEvents(kToolList);
  Check(events.size() == 9, "what does not read is left out: " + std::to_string(events.size()));
  {
    RecordingEdit edit(events, size, 20, {});
    edit.Plan(nothing);
    Check(edit.presses().size() == 3, "three presses, and none after the end: " + std::to_string(edit.presses().size()));
    Check(edit.length() < 12, "the wait is cut: " + std::to_string(edit.length()));
    Check(edit.pictures() == static_cast<int>(edit.length() * kRecordingFinishedRate), "pictures for all of it");
    Check(edit.captions().size() == 1 && edit.captions()[0].text == "First" && edit.captions()[0].to > edit.captions()[0].from, "the mark is a caption");
    Check(edit.zooms() >= 2, "it zooms: " + std::to_string(edit.zooms()));
    const std::vector<gfx::PointF> pressed = {{60, 50}, {600, 440}, {100, 100}};
    double before = -1;
    for (size_t i = 0; i < edit.presses().size() && i < pressed.size(); ++i) {
      const double at = edit.presses()[i].at;
      const std::optional<gfx::PointF> cursor = edit.CursorAt(at);
      Check(edit.presses()[i].where == pressed[i], "a press knows where it was");
      Check(cursor && (*cursor - pressed[i]).Length() < 2, "the cursor is there when it presses: " + std::to_string(i));
      Check(edit.View(static_cast<int>(at * kRecordingFinishedRate)).InclusiveContains(pressed[i]), "and in the picture");
      Check(i == 0 || at - before > 0.5, "far apart takes its time");
      before = at;
    }
    Check(edit.presses().size() == 3 && edit.CarriedAt(edit.presses()[2].at + 0.5) && !edit.CarriedAt(edit.presses()[1].at), "a quick drag is drawn");
    double film = 0;
    gfx::PointF last = edit.CursorAt(edit.presses()[0].at).value_or(gfx::PointF());
    for (int i = 0; i < edit.pictures(); ++i) {
      const double now = edit.FilmTime(i / kRecordingFinishedRate);
      if (now < film - 1e-6) Check(false, "the film goes back at " + std::to_string(i));
      film = now;
      if (!gfx::RectF(size).Contains(edit.View(i))) Check(false, "the view leaves the film at " + std::to_string(i));
      const double at = i / kRecordingFinishedRate;
      if (at < edit.presses()[0].at) continue;
      const gfx::PointF cursor = edit.CursorAt(at).value_or(gfx::PointF());
      if ((cursor - last).Length() > 60) Check(false, "the cursor jumps at " + std::to_string(at));
      last = cursor;
    }
    Check(film > 18 && film <= 20, "and comes to the end: " + std::to_string(film));
  }
  {
    // The camera is back before the end, and only the last picture is longer.
    std::vector<RecordingEvent> late = events;
    late.push_back({.kind = RecordingEvent::Kind::kDown, .t = 19.5, .at = gfx::PointF(60, 50), .box = gfx::RectF(40, 40, 40, 20)});
    RecordingEdit edit(late, size, 20, {}), wide(late, size, 20, {.ends_wide = true});
    edit.Plan(nothing);
    wide.Plan(nothing);
    Check(edit.View(edit.pictures() - 1).width() < 600 && wide.View(wide.pictures() - 1).width() > 639 && wide.length() - edit.length() > 1 && wide.length() - edit.length() < 2, "it ends with all of it in sight");
    Check(wide.Stretches().size() == edit.Stretches().size() && std::abs(wide.Stretches().back().length - edit.Stretches().back().length) < 1e-6, "with no more sound");
  }
  {
    RecordingEdit edit(events, size, 20, {.cursor = false, .clicks = false, .zoom = false, .captions = false, .cut_waits = false});
    edit.Plan(nothing);
    Check(edit.presses().empty() && edit.captions().empty() && edit.zooms() == 0 && !edit.CursorAt(2) && std::abs(edit.length() - 20) < 0.05, "what is switched off is not there");
  }
  {
    std::vector<RecordingEvent> hand;
    for (int i = 0; i < 40; ++i) hand.push_back({.kind = RecordingEvent::Kind::kMove, .t = 1 + i * 0.02, .at = gfx::PointF(100 + i * 5, 100), .person = true});
    hand.push_back({.kind = RecordingEvent::Kind::kDown, .t = 1.9, .at = gfx::PointF(295, 100), .person = true});
    hand.push_back({.kind = RecordingEvent::Kind::kUp, .t = 2, .at = gfx::PointF(295, 100), .person = true});
    RecordingEdit edit(hand, size, 15, {});
    edit.Plan(nothing);
    Check(edit.length() == 15, "a person's pauses stay, and nothing is held");
    // Only points at things, while a tool names moments.
    hand.resize(40);
    hand.push_back({.kind = RecordingEvent::Kind::kMark, .t = 3, .name = "Here"});
    RecordingEdit points(hand, size, 15, {});
    points.Plan(nothing);
    Check(points.length() == 15 && points.CursorAt(1.41) && std::abs(points.CursorAt(1.41)->x() - 202.5) < 3, "who only moves the pointer is a person too");
    // And moves it while a tool works: that is the tool's film.
    std::vector<RecordingEvent> both = events;
    both.push_back({.kind = RecordingEvent::Kind::kMove, .t = 9, .at = gfx::PointF(20, 400), .person = true});
    std::ranges::stable_sort(both, {}, &RecordingEvent::t);
    RecordingEdit works(both, size, 20, {}), alone(events, size, 20, {});
    works.Plan(nothing);
    alone.Plan(nothing);
    Check(works.length() == alone.length() && works.zooms() == alone.zooms(), "a hand that moves beside a tool is not shown");
    Check(!edit.CursorAt(0.5), "no cursor before anybody knows where it is");
    const std::optional<gfx::PointF> at = edit.CursorAt(1.41);
    Check(at && std::abs(at->x() - 202.5) < 3, "the cursor goes the way the hand went");
  }
  for (double length : {0.0, 0.01, 3.0}) {
    RecordingEdit edit({}, size, length, {});
    edit.Plan(nothing);
    Check(edit.pictures() >= 1 && !edit.CursorAt(0), "a film in which nothing was done");
  }
}

void Finished(const base::FilePath& folder) {
  const gfx::Size size(640, 480);
  std::string problem;
  RecordingFinishRequest request;
  request.film = folder.AppendASCII("plain.mp4");
  request.list = folder.AppendASCII("plain.jsonl");
  request.to = folder.AppendASCII("done.mp4");
  std::unique_ptr<RecordingFilm> film = RecordingFilm::Open(request.film, size, problem);
  Check(!!film, "a film to finish: " + problem);
  if (!film) return;
  int let_go = 0;
  for (int n = 0; n < 60; ++n) AddWhenReady(*film, Picture(size, n), n * base::Seconds(1) / 3, let_go);
  Check(CloseFilm(*film, base::Seconds(20)), "it closes");
  film.reset();
  Check(base::WriteFile(request.list, kToolList), "its list");
  double part = 0;
  const auto go_on = base::BindRepeating(
      [](double* last, double now) {
        if (now < *last - 1e-9) Check(false, "the work goes back");
        *last = now;
        return true;
      },
      &part);
  const RecordingFinished made = FinishRecording(request, go_on);
  Check(made.problem.empty() && made.presses == 3 && made.zooms >= 2 && made.captions == 1 && part == 1, "a finished video: " + made.problem);
  Check(made.size == gfx::Size(960, 720), "a little larger than the film: " + made.size.ToString());
  const std::optional<RecordingFilmFacts> facts = ReadRecordingFilm(request.to);
  Check(facts && facts->size == made.size && (facts->length - made.length).magnitude() < base::Milliseconds(40) && facts->bytes == made.bytes, "it plays, as long as it says");

  request.look = {.background = RecordingBackground::kDusk, .title = "A name\nin two lines"};
  const RecordingFinished framed = FinishRecording(request, base::BindRepeating([](double) { return true; }));
  Check(framed.problem.empty() && framed.size == gfx::Size(1920, 1080) && framed.length > made.length + base::Seconds(1) && framed.length < made.length + base::Seconds(2), "the same in a window on a background, which it shows again at the end: " + framed.problem);
  const std::optional<RecordingFilmFacts> again = ReadRecordingFilm(request.to);
  Check(again && again->size == framed.size, "it takes the place of the one before");

  Check(FinishRecording(request, base::BindRepeating([](double now) { return now < 0.5; })).problem == "cancelled", "it ends when asked");
  const std::optional<RecordingFilmFacts> kept = ReadRecordingFilm(request.to);
  Check(kept && kept->bytes == again->bytes && !base::PathExists(request.to.AddExtensionASCII("making.mp4")), "and leaves the earlier video, and nothing else");
  request.list = folder.AppendASCII("no.jsonl");
  Check(FinishRecording(request, base::BindRepeating([](double) { return true; })).problem.empty(), "without a list it is only the film");
  request.film = folder.AppendASCII("text.mp4");
  base::WriteFile(request.film, "not a film at all");
  Check(!FinishRecording(request, base::BindRepeating([](double) { return true; })).problem.empty(), "what is no film is not finished");
  for (std::string_view name : {"none", "dawn", "dusk", "night", "paper"}) Check(RecordingBackgroundFrom(name) && RecordingBackgroundName(*RecordingBackgroundFrom(name)) == name, name);
  Check(!RecordingBackgroundFrom("/etc/passwd"), "no other background");
}

std::vector<float> Steady(float loud, base::TimeDelta lasts) { return std::vector<float>(static_cast<size_t>(lasts.InMilliseconds()) * kRecordingSoundRate / 1000 * kRecordingSoundChannels, loud); }
// The loudest in the 10 ms after `ms`.
float Loudest(const std::vector<float>& sound, int ms) {
  float most = 0;
  for (size_t i = static_cast<size_t>(ms) * 96; i < static_cast<size_t>(ms + 10) * 96 && i < sound.size(); ++i) most = std::max(most, std::abs(sound[i]));
  return most;
}
bool Near(float a, float b) { return std::abs(a - b) < 0.001f; }

void Mixes() {
  auto mix = base::MakeRefCounted<RecordingMix>(At(0));
  mix->Add(1, At(0.5), Steady(0.1f, base::Milliseconds(1000)));
  Check(mix->Take(At(1)).empty(), "nothing before the film begins");
  mix->Begin(At(1));
  mix->Add(2, At(1.2), Steady(0.2f, base::Milliseconds(100)));
  const std::vector<float> first = mix->Take(At(2));
  Check(first.size() == 96000, "a second is a second: " + std::to_string(first.size()));
  Check(Near(Loudest(first, 0), 0.1f) && Near(Loudest(first, 250), 0.3f) && Near(Loudest(first, 400), 0.1f) && Loudest(first, 510) == 0, "each sounds when it was heard, together where both do, and then it is still");
  // A card whose clock is a little off: no seam, no step.
  auto drift = base::MakeRefCounted<RecordingMix>(At(0));
  drift->Begin(At(0));
  for (int n = 0; n < 100; ++n) drift->Add(1, At(n * 0.0101), Steady(0.1f, base::Milliseconds(10)));
  const std::vector<float> even = drift->Take(At(1));
  Check(std::ranges::all_of(base::span(even).first(even.size() / 2), [](float one) { return Near(one, 0.1f); }), "pieces that nearly meet do meet");
  drift->Add(1, At(3), Steady(0.1f, base::Milliseconds(10)));
  const std::vector<float> later = drift->Take(At(3.1));
  Check(Loudest(later, 1000) == 0 && Near(Loudest(later, 2000), 0.1f), "after a break it is where it was heard");
  // Ten minutes of cards that run a little slow and a little fast: never a gap, never a cut, and still in time.
  for (double off : {1.0002, 0.9998}) {
    auto hour = base::MakeRefCounted<RecordingMix>(At(0));
    hour->Begin(At(0));
    double ramp = 0;
    std::vector<float> all;
    for (int n = 0; n < 60000; ++n) {
      std::vector<float> piece(960);
      for (size_t i = 0; i < 480; ++i) {
        piece[i * 2] = piece[i * 2 + 1] = static_cast<float>(0.5 * std::sin(ramp));
        ramp += 0.02;
      }
      hour->Add(1, At(n * 0.01 * off), piece);
      if (n % 25 == 24) {
        const std::vector<float> part = hour->Take(At(n * 0.01 * off - 0.4));
        all.insert(all.end(), part.begin(), part.end());
      }
    }
    float step = 0;
    for (size_t i = 2; i < all.size(); i += 2) step = std::max(step, std::abs(all[i] - all[i - 2]));
    Check(all.size() > 56000000 && step < 0.025f, "a drifting card has no gap and no cut: " + std::to_string(all.size()) + ", " + std::to_string(step));
  }
  // A pause.
  mix->Pause(At(2.5));
  mix->Pause(At(2.7));
  mix->Add(1, At(2), Steady(0.1f, base::Milliseconds(500)));
  mix->Add(1, At(2.5), Steady(0.7f, base::Milliseconds(1000)));
  const std::vector<float> before = mix->Take(At(3));
  Check(before.size() == 48000 && Near(Loudest(before, 480), 0.1f) && mix->Take(At(3.2)).empty(), "a pause ends it: " + std::to_string(before.size()));
  mix->Resume(At(3.5));
  mix->Add(1, At(3.5), Steady(0.05f, base::Milliseconds(500)));
  const std::vector<float> after = mix->Take(At(4));
  Check(after.size() == 48000 && Near(Loudest(after, 0), 0.05f) && Near(Loudest(after, 480), 0.05f), "what was said meanwhile is not in it");
  // Too much at once.
  mix->Add(1, At(4), Steady(0.9f, base::Milliseconds(100)));
  mix->Add(2, At(4), Steady(0.9f, base::Milliseconds(100)));
  const float both = Loudest(mix->Take(At(4.1)), 50);
  Check(both > 0.9f && both <= 1, "two loud ones are not cut: " + std::to_string(both));
  mix->Forget(1);
  mix->Add(3, At(4.1), Steady(0.1f, base::Seconds(20)));
  Check(mix->Take(At(4.2)).size() == 9600, "what nobody took in time is let go");
}

// A tone of one second from each of `from`, in a film of sound.
void WriteTones(const base::FilePath& file, const std::vector<int>& from, int seconds) {
  std::vector<float> sound(static_cast<size_t>(seconds) * 96000, 0.f);
  for (int second : from) {
    for (size_t i = 0; i < 48000; ++i) sound[(static_cast<size_t>(second) * 48000 + i) * 2] = sound[(static_cast<size_t>(second) * 48000 + i) * 2 + 1] = 0.5f * static_cast<float>(std::sin(i * 0.0576));
  }
  std::unique_ptr<RecordingSoundFile> out = RecordingSoundFile::Open(file);
  Check(!!out, "a file of sound");
  if (!out) return;
  bool good = true;
  for (size_t at = 0; at < sound.size(); at += 24000) good = out->Add(base::span(sound).subspan(at, std::min<size_t>(24000, sound.size() - at))) && good;
  Check(good && out->Close(), "it is written");
}

// What a video sounds like, 10 ms by 10 ms; empty without sound.
std::vector<float> Hear(const base::FilePath& video) {
  AVURLAsset* asset = [AVURLAsset URLAssetWithURL:[NSURL fileURLWithPath:@(video.value().c_str())] options:nil];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
  AVAssetTrack* track = [asset tracksWithMediaType:AVMediaTypeAudio].firstObject;
#pragma clang diagnostic pop
  std::vector<float> all;
  if (!track) return all;
  AVAssetReader* reader = [AVAssetReader assetReaderWithAsset:asset error:nil];
  AVAssetReaderAudioMixOutput* output = [AVAssetReaderAudioMixOutput
      assetReaderAudioMixOutputWithAudioTracks:@[ track ]
                                 audioSettings:@{AVFormatIDKey : @(kAudioFormatLinearPCM), AVSampleRateKey : @48000, AVNumberOfChannelsKey : @2, AVLinearPCMBitDepthKey : @32, AVLinearPCMIsFloatKey : @YES, AVLinearPCMIsBigEndianKey : @NO, AVLinearPCMIsNonInterleaved : @NO}];
  [reader addOutput:output];
  [reader startReading];
  while (true) {
    base::apple::ScopedCFTypeRef<CMSampleBufferRef> next([output copyNextSampleBuffer]);
    if (!next) break;
    const size_t at = static_cast<size_t>(std::llround(CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(next.get())) * 48000)) * 2;
    CMBlockBufferRef block = CMSampleBufferGetDataBuffer(next.get());
    const size_t bytes = CMBlockBufferGetDataLength(block);
    if (all.size() < at + bytes / 4) all.resize(at + bytes / 4, 0.f);
    CMBlockBufferCopyDataBytes(block, 0, bytes, base::span(all).subspan(at).data());
  }
  return all;
}

void Sounds(const base::FilePath& folder) {
  // A still film of 60 seconds with three pictures: the sound may not wait for more of them.
  RecordingFinishRequest request;
  request.film = folder.AppendASCII("still.mp4");
  request.list = folder.AppendASCII("still.jsonl");
  request.sound = folder.AppendASCII("still.m4a");
  request.to = folder.AppendASCII("heard.mp4");
  std::string problem;
  std::unique_ptr<RecordingFilm> film = RecordingFilm::Open(request.film, gfx::Size(640, 480), problem);
  if (!film) return Check(false, "a still film: " + problem);
  int let_go = 0;
  for (int n = 0; n < 3; ++n) AddWhenReady(*film, Picture(gfx::Size(640, 480), n), n * base::Seconds(25), let_go);
  Check(CloseFilm(*film, base::Seconds(60)), "it closes");
  base::WriteFile(request.list, "{\"k\":\"down\",\"t\":2,\"x\":100,\"y\":100,\"via\":\"person\"}\n{\"k\":\"down\",\"t\":41,\"x\":300,\"y\":100,\"via\":\"person\"}\n");
  WriteTones(request.sound, {2, 40, 58}, 60);
  const auto go_on = base::BindRepeating([](double) { return true; });
  const RecordingFinished made = FinishRecording(request, go_on);
  Check(made.problem.empty() && made.sound, "a video with sound: " + made.problem);
  Check((made.length - base::Seconds(60)).magnitude() < base::Milliseconds(40), "a last picture does not last longer than the film: " + std::to_string(made.length.InSecondsF()));
  const std::vector<float> heard = Hear(request.to);
  for (int second : {2, 40, 58}) {
    Check(Loudest(heard, second * 1000 - 60) < 0.02f && Loudest(heard, second * 1000 + 40) > 0.4f && Loudest(heard, second * 1000 + 960) > 0.4f && Loudest(heard, second * 1000 + 1060) < 0.02f,
          "a tone is where it was in the film: " + std::to_string(second));
  }
  {
    // The writer takes pictures and sound by turns, and may not be left waiting for the one while it is offered the other. That hung about once in twenty.
    RecordingFinishRequest again = request;
    again.film = folder.AppendASCII("moves.mp4");
    again.to = folder.AppendASCII("again.mp4");
    std::unique_ptr<RecordingFilm> moves = RecordingFilm::Open(again.film, gfx::Size(640, 480), problem);
    if (!moves) return Check(false, "a film that moves late: " + problem);
    for (int n = 0; n < 50; ++n) AddWhenReady(*moves, Picture(gfx::Size(640, 480), n), n == 0 ? base::TimeDelta() : base::Seconds(4) + n * base::Milliseconds(40), let_go);
    Check(CloseFilm(*moves, base::Seconds(7)), "it closes too");
    int good = 0;
    for (int n = 0; n < 60; ++n) good += FinishRecording(again, go_on).sound;
    Check(good == 60, "its video is made every time: " + std::to_string(good));
  }
  // Waits left out take the sound with them.
  request.edit.cut_waits = true;
  const RecordingFinished shorter = FinishRecording(request, go_on);
  Check(shorter.problem.empty() && shorter.sound && shorter.length < base::Seconds(30), "a shorter one: " + std::to_string(shorter.length.InSecondsF()));
  const std::vector<float> less = Hear(request.to);
  // What is said at the second press is still heard there, and the silence between is gone.
  Check(std::ranges::any_of(less, [](float one) { return one > 0.4f; }), "what was heard at the presses is in it");
  Check(static_cast<double>(less.size()) / 96000 < shorter.length.InSecondsF() + 0.1, "its sound is no longer than it");
  request.sound = folder.AppendASCII("none.m4a");
  Check(!FinishRecording(request, go_on).sound && Hear(request.to).empty(), "without a file there is none");
  base::WriteFile(request.sound, "no sound at all");
  const RecordingFinished odd = FinishRecording(request, go_on);
  Check(odd.problem.empty() && !odd.sound, "one that does not open is left out, and the video is made");
}

void Store(const base::FilePath& root, const base::FilePath& playable) {
  const base::FilePath folder = root.AppendASCII("Page Recordings");
  const base::Time now = base::Time::Now();
  int looks = 0;
  const auto look = base::BindRepeating(
      [](int* count, const base::FilePath& path) {
        ++*count;
        return LookAtRecordingFilm(path);
      },
      &looks);
  PageRecordingStore store(folder);
  Check(store.List().empty() && store.Recover(now, look).empty() && !base::PathExists(folder), "nothing is made before the first recording");
  Check(store.FreeBytes() > 0, "the disk is known before the folder is there");

  const char* const kOne = "r0000000000000001";
  const char* const kTwo = "r0000000000000002";
  const char* const kThree = "r0000000000000003";
  const char* const kOld = "r0000000000000004";
  const base::FilePath one = store.Make(kOne, now - base::Minutes(3));
  Check(!one.empty() && base::DirectoryExists(one), "a folder for a recording");
  int mode = 0;
  Check(base::GetPosixFilePermissions(one, &mode) && mode == 0700 && base::GetPosixFilePermissions(folder, &mode) && mode == 0700, "for this person only");
  Check(store.Make(kOne, now).empty(), "an id is used once");
  Check(store.Make("../../elsewhere", now).empty() && !store.Remove("../../elsewhere") && !store.Remove("") && base::DirectoryExists(folder), "a path is no id");
  Check(store.AddEvents(kOne, "{\"k\":\"start\"}\n") && store.AddEvents(kOne, "{\"k\":\"stop\"}\n"), "lines are added");
  std::string lines;
  Check(base::ReadFileToString(one.AppendASCII("events.jsonl"), &lines) && lines == "{\"k\":\"start\"}\n{\"k\":\"stop\"}\n", "in order");
  Check(store.List().size() == 1 && store.List()[0].state == "recording", "it is listed while it runs");
  Check(store.Finish(kOne, now - base::Minutes(3), now, base::DictValue().Set("durationMs", 42.0)), "it is finished");
  std::vector<StoredRecording> all = store.List();
  Check(all.size() == 1 && all[0].state == "done" && all[0].receipt.FindDouble("durationMs") == 42.0 && all[0].folder == one, "with its receipt");
  Check(store.NoteFinished(kOne, base::DictValue().Set("width", 7)) && store.Find("")->receipt.FindDict("finished")->FindInt("width") == 7 && store.Find(kOne)->receipt.FindDouble("durationMs") == 42.0,
        "its finished video is noted, and the rest stays");
  Check(store.Note(kOne, base::DictValue().Set("saved", true)) && store.Find(kOne)->receipt.FindBool("saved") == true && store.Find(kOne)->receipt.FindDict("finished")->FindInt("width") == 7 && !store.Note(kTwo, base::DictValue()),
        "more can be noted");
  Check(!store.Find("../x") && !store.Find(kTwo) && !store.NoteFinished(kTwo, base::DictValue()) && !store.NoteFinished("", base::DictValue()), "but only on one that is there");
  {
    PageRecordingStore owners(folder.DirName().AppendASCII("owners"));
    constexpr char kScripts[] = "r00000000000000a1", kPersons[] = "r00000000000000a2", kCut[] = "r00000000000000a3";
    owners.Make(kScripts, now - base::Minutes(9), "script");
    owners.Finish(kScripts, now - base::Minutes(9), now, base::DictValue().Set("by", "script"));
    owners.Make(kPersons, now - base::Minutes(5), "person");
    owners.Finish(kPersons, now - base::Minutes(5), now, base::DictValue().Set("by", "person"));
    Check(owners.Find("")->id == kPersons && owners.Find("", "script")->id == kScripts && !owners.Find(kPersons, "script") && owners.Find(kPersons, "person") && owners.Find(kPersons),
          "one owner is not given another's recording, by its id or as the newest");
    base::WriteFile(owners.Make(kCut, now, "script").AppendASCII("film.mp4"), "x");
    owners.Recover(now, base::BindRepeating(&LookAtRecordingFilm));
    Check(owners.Find(kCut, "script").has_value(), "one that was cut off keeps its owner");
  }
  Check(!store.Finish("r00000000000000ff", now, now, base::DictValue()), "what was never made is not finished");

  // Crescent stopped in the middle of two: one film plays, the other has nothing in it. A third stopped before anything was filmed, and a fourth was done long ago.
  const base::FilePath two = store.Make(kTwo, now - base::Days(30));
  Check(base::CopyFile(playable, two.AppendASCII("film.mp4")), "a film that was cut off");
  base::WriteFile(store.Make(kThree, now).AppendASCII("film.mp4"), "");
  base::CreateDirectory(folder.AppendASCII("r00000000000000aa"));
  store.Make(kOld, now - base::Days(9));
  store.Finish(kOld, now - base::Days(9), now - base::Days(8), base::DictValue());
  // Nothing of ours: stays.
  base::CreateDirectory(folder.AppendASCII("My films"));
  const base::FilePath theirs = root.AppendASCII("theirs");
  base::CreateDirectory(theirs);
  base::WriteFile(theirs.AppendASCII("keep.txt"), "x");
  base::CreateSymbolicLink(theirs, folder.AppendASCII("r00000000000000bb"));

  const base::FilePath old_part = one.AppendASCII("finished.mp4.making.mp4"), new_part = two.AppendASCII("finished.mp4.making.mp4");
  base::WriteFile(old_part, "x");
  base::WriteFile(new_part, "x");
  base::TouchFile(old_part, now - base::Hours(2), now - base::Hours(2));
  looks = 0;
  const std::vector<std::string> kept = PageRecordingStore(folder).Recover(now, look);
  Check(!base::PathExists(old_part) && base::PathExists(new_part), "what is left of a video that was never done goes, and one that is being made does not");
  Check(kept == std::vector<std::string>{kTwo}, "the one that plays is kept, however long ago it was cut off");
  Check(looks == 1, "finished ones are not opened again, nor is an empty file");
  all = store.List();
  Check(all.size() == 2 && all[0].id == kOne && all[1].id == kTwo && all[1].state == "unfinished", "the newest first, and the old one is gone");
  const std::string* why = all.size() == 2 ? all[1].receipt.FindString("reason") : nullptr;
  Check(why && *why == "crescent_stopped" && all[1].receipt.FindDouble("durationMs").value_or(0) > 4000, "it says why, and how long it is");
  Check(all.size() == 2 && all[1].receipt.FindBool("verified") == true, "and that it plays");
  Check(!base::PathExists(folder.AppendASCII(kThree)) && !base::PathExists(folder.AppendASCII("r00000000000000aa")) && !base::PathExists(folder.AppendASCII(kOld)), "what has nothing in it is gone");
  Check(base::PathExists(folder.AppendASCII("My films")) && base::PathExists(theirs.AppendASCII("keep.txt")) && base::IsLink(folder.AppendASCII("r00000000000000bb")), "what is not ours is left alone, also behind a link");
  Check(store.Recover(now + base::Days(6), look).empty() && store.List().size() == 2, "six days later both are there");
  Check(store.Recover(now - base::Days(400), look).empty() && store.List().size() == 2, "and when the clock was set back");
  store.Recover(now + base::Days(8), look);
  Check(store.List().empty(), "after a week nobody came for them");

  // Cut off in the middle of writing: kept, whatever there is of it. One that runs now is left alone.
  std::string whole;
  Check(base::ReadFileToString(playable, &whole) && whole.size() > 2000, "the film's bytes");
  int plays = 0;
  const std::vector<size_t> cuts = {whole.size() - 1, whole.size() - 700, whole.size() * 3 / 4, whole.size() / 2, whole.size() / 3, 900};
  for (size_t n = 0; n < cuts.size(); ++n) {
    const std::string id = "r00000000000001" + std::string(1, '0') + std::string(1, static_cast<char>('0' + n));
    base::WriteFile(store.Make(id, now).AppendASCII("film.mp4"), std::string_view(whole).substr(0, cuts[n]));
  }
  store.Make("r0000000000000200", now);
  Check(store.Recover(now, look, "r0000000000000200").size() == cuts.size(), "every cut film is kept");
  for (const StoredRecording& kept_one : store.List()) {
    if (kept_one.id == "r0000000000000200") {
      Check(kept_one.state == "recording", "the running one still runs");
    } else {
      Check(kept_one.state == "unfinished", "unfinished: " + kept_one.id);
      plays += kept_one.receipt.FindBool("verified").value_or(false);
    }
  }
  Check(plays >= 3, "most of them play: " + std::to_string(plays));
  for (const StoredRecording& kept_one : store.List()) store.Remove(kept_one.id);
  store.Make(kOne, now);
  Check(store.Finish(kOne, now, now, base::DictValue().Set("state", "failed")) && store.List()[0].state == "failed", "a film that did not open is not called done");
  store.Remove(kOne);

  // A state file that somebody broke: not listed, not deleted.
  const base::FilePath broken = store.Make(kOne, now);
  base::WriteFile(broken.AppendASCII("film.mp4"), "x");
  base::WriteFile(broken.AppendASCII("recording.json"), "{\"v\":1,\"id\":\"r0000000000000002\",\"state\":\"done\"}");
  store.Recover(now, look);
  Check(store.List().empty() && base::PathExists(broken), "a state that is another's is not believed, and nothing is deleted for it");
  Check(store.Remove(kOne) && !base::PathExists(broken), "a recording is removed");
}

}  // namespace
}  // namespace crescent

int main(int argc, char** argv) {
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(120));
    std::cerr << "FAIL the smoke did not finish in 120 seconds (a hang)" << std::endl;
    _exit(3);
  }).detach();
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  base::test::TaskEnvironment task_environment;
  base::ScopedTempDir folder;
  CHECK(folder.CreateUniqueTempDir());
  @autoreleasepool {
    crescent::Clock();
    crescent::Rules();
    base::FilePath cut_off;
    crescent::Films(folder.GetPath(), cut_off);
    crescent::Edits();
    crescent::Finished(folder.GetPath());
    crescent::Mixes();
    crescent::Sounds(folder.GetPath());
    crescent::Store(folder.GetPath(), cut_off);
  }
  std::cout << "page recording: " << crescent::g_checks << " checks, " << crescent::g_failures << " failures" << std::endl;
  return crescent::g_failures == 0 ? 0 : 1;
}
