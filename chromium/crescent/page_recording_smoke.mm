// Copyright 2026 Crescent Authors. MIT License.
// Page recordings without a browser: the clock, the limits and the rule for when a press goes on; real films of made-up pictures, one of them copied away in the middle as a crash would leave
// it; and the store with real files. The recorder in a running browser is checked by research tools that drive a test copy through --crescent-page-recorder-orders.
#import <AVFoundation/AVFoundation.h>
#import <CoreVideo/CoreVideo.h>
#import <IOSurface/IOSurface.h>
#import <ImageIO/ImageIO.h>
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

#include "base/apple/bridging.h"
#include "base/apple/foundation_util.h"
#include "base/apple/scoped_cftyperef.h"
#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/compiler_specific.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/run_loop.h"
#include "base/strings/sys_string_conversions.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/threading/platform_thread.h"
#include "crescent/desktop_picture.h"
#include "crescent/page_recording_edit.h"
#include "crescent/page_recording_film.h"
#include "crescent/page_recording_finish.h"
#include "crescent/page_recording_mix.h"
#include "crescent/page_recording_policy.h"
#include "crescent/page_recording_store.h"
#include "third_party/blink/renderer/core/paint/crescent_secret_finder.h"  // nogncheck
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

  RecordingBlockedPages blocked;
  blocked.See(false, At(1));
  Check(!blocked.MayShow(At(0.9)) && !blocked.MayShow(At(1)), "no protected page was there");
  blocked.See(true, At(2));
  Check(blocked.MayShow(At(2)) && blocked.MayShow(At(9)), "one is there");
  blocked.See(false, At(3));
  Check(blocked.MayShow(At(2.99)) && blocked.MayShow(At(3.1)), "a picture from before it left, or from just after, comes when it is gone");
  Check(!blocked.MayShow(At(3.15)), "a later one does not show it");
  blocked.See(false, At(3.2));
  Check(blocked.MayShow(At(3.1)) && !blocked.MayShow(At(3.15)), "and looking again changes nothing");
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

RecordingFilm::Added AddWhenReady(RecordingFilm& film, const gfx::GpuMemoryBufferHandle& picture, base::TimeDelta at, int& let_go, const gfx::Rect& part = gfx::Rect()) {
  for (int tries = 0; tries < 200; ++tries) {
    const RecordingFilm::Added added = film.Add(picture, part, at, base::BindOnce([](int* count) { ++*count; }, &let_go));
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
  Check(film->Add(Picture(size, 3), gfx::Rect(), base::Seconds(2), base::DoNothing()) == RecordingFilm::Added::kNoRoom, "time does not go back");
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
  for (std::string_view name : {"none", "dawn", "dusk", "night", "paper", "desktop", "picture"}) Check(RecordingBackgroundFrom(name) && RecordingBackgroundName(*RecordingBackgroundFrom(name)) == name, name);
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
    // What stands still at the end is part of it, and so is what was said then.
    const base::TimeDelta all = FinishRecording(again, go_on).length;
    Check((all - base::Seconds(7)).magnitude() < base::Milliseconds(60), "the still end of a film that moved counts: " + std::to_string(all.InSecondsF()));
    RecordingFinishRequest one = again;
    one.film = folder.AppendASCII("one.mp4");
    one.to = folder.AppendASCII("one-made.mp4");
    one.sound = base::FilePath();
    one.list = folder.AppendASCII("nothing.jsonl");
    std::unique_ptr<RecordingFilm> only = RecordingFilm::Open(one.film, gfx::Size(640, 480), problem);
    if (!only) return Check(false, "a film of one picture: " + problem);
    AddWhenReady(*only, Picture(gfx::Size(640, 480), 1), base::TimeDelta(), let_go);
    Check(CloseFilm(*only, base::Seconds(3)), "it closes as well");
    const base::TimeDelta still = FinishRecording(one, go_on).length;
    Check((still - base::Seconds(3)).magnitude() < base::Milliseconds(60), "a page that never changed is shown for as long as it was filmed: " + std::to_string(still.InSecondsF()));
  }
  // A script's waits are left out of its video, but not when its film has sound: that would jump.
  base::WriteFile(request.list, "{\"k\":\"down\",\"t\":2,\"x\":100,\"y\":100}\n{\"k\":\"down\",\"t\":41,\"x\":300,\"y\":100}\n");
  Check(FinishRecording(request, go_on).length > base::Seconds(59), "a script's film with sound keeps its waits");
  request.sound = base::FilePath();
  Check(FinishRecording(request, go_on).length < base::Seconds(30), "and without it does not");
  request.sound = folder.AppendASCII("still.m4a");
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

// The colour of a corner of a video's first picture, as 0xRRGGBB.
// At (x, y) of the first picture, from its upper left corner.
uint32_t Corner(const base::FilePath& video, int x = 10, int y = 10) {
  __block uint32_t colour = 0;
  dispatch_semaphore_t done = dispatch_semaphore_create(0);
  AVAssetImageGenerator* const pictures = [AVAssetImageGenerator assetImageGeneratorWithAsset:[AVURLAsset URLAssetWithURL:base::apple::FilePathToNSURL(video) options:nil]];
  [pictures generateCGImageAsynchronouslyForTime:kCMTimeZero
                               completionHandler:^(CGImageRef image, CMTime, NSError*) {
                                 uint8_t one[4] = {};
                                 base::apple::ScopedCFTypeRef<CGColorSpaceRef> space(CGColorSpaceCreateWithName(kCGColorSpaceSRGB));
                                 base::apple::ScopedCFTypeRef<CGContextRef> canvas(CGBitmapContextCreate(one, 1, 1, 8, 4, space.get(), static_cast<uint32_t>(kCGImageAlphaPremultipliedLast)));
                                 if (image) CGContextDrawImage(canvas.get(), CGRectMake(-x, y + 1.0 - CGImageGetHeight(image), CGImageGetWidth(image), CGImageGetHeight(image)), image);
                                 colour = one[0] << 16 | one[1] << 8 | one[2];
                                 dispatch_semaphore_signal(done);
                               }];
  dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
  return colour;
}
bool Like(uint32_t a, uint32_t b) {
  for (int shift : {0, 8, 16}) {
    if (std::abs(static_cast<int>(a >> shift & 255) - static_cast<int>(b >> shift & 255)) > 12) return false;
  }
  return true;
}

// Only a part of each picture is in the film.
void Parts(const base::FilePath& folder) {
  const gfx::Size area(860, 800);
  Check(RecordingPartInPicture(gfx::Rect(0, 44, 852, 748), area, gfx::Rect(0, 0, 1720, 1600)) == gfx::Rect(0, 88, 1704, 1496), "on a fine screen");
  Check(RecordingPartInPicture(gfx::Rect(3, 45, 851, 747), area, gfx::Rect(area)) == gfx::Rect(4, 46, 850, 746), "even, and not more than the part");
  Check(RecordingPartInPicture(gfx::Rect(0, 44, 852, 748), area, gfx::Rect(0, 100, 430, 400)) == gfx::Rect(0, 122, 426, 374), "in a picture that is smaller and lower");
  Check(RecordingPartInPicture(gfx::Rect(0, 0, 10, 10), gfx::Size(), gfx::Rect(area)).IsEmpty(), "of nothing, nothing");
  Check(RecordingFitIn(gfx::Size(200, 100), gfx::Size(400, 400)) == gfx::RectF(0, 100, 400, 200) && RecordingFitIn(gfx::Size(), area).IsEmpty(), "it fits in the middle");

  // Picture(size, n) has one light bar, eight rows high, at 8 * n.
  const gfx::Size picture(640, 480), size(320, 160);
  const auto film_of = [&](const char* name, const gfx::Rect& part) {
    std::string problem;
    const base::FilePath path = folder.AppendASCII(name);
    std::unique_ptr<RecordingFilm> film = RecordingFilm::Open(path, size, problem);
    int let_go = 0;
    auto passing = std::make_unique<gfx::Rect>(part);  // it may be gone once the call is over
    Check(film && film->Add(Picture(picture, 20), *passing, base::TimeDelta(), base::BindOnce([](int* count) { ++*count; }, &let_go)) == RecordingFilm::Added::kYes, "a part is taken");
    *passing = gfx::Rect(-9, -9, 1, 1);
    passing.reset();
    for (int tries = 0; tries < 200 && let_go == 0; ++tries) {
      base::PlatformThread::Sleep(base::Milliseconds(5));
      base::RunLoop().RunUntilIdle();
    }
    Check(let_go == 1, "its surface is free before the film closes");
    for (int n = 1; n <= 30; ++n) Check(film && AddWhenReady(*film, Picture(picture, 20), n * base::Seconds(1) / 30, let_go, part) == RecordingFilm::Added::kYes, "the next ones are taken");
    Check(film && CloseFilm(*film, base::Seconds(2)), "and the film closes, with the last one in it");
    const std::optional<RecordingFilmFacts> facts = ReadRecordingFilm(path);
    Check(facts && facts->pictures == 31, "all of them are there");
    return path;
  };
  const auto light = [](const base::FilePath& path, int x, int y) { return (Corner(path, x, y) & 255) > 140; };
  // Rows 160 to 167 are light.
  const base::FilePath one = film_of("one part.mp4", gfx::Rect(100, 150, 320, 160));
  Check(!light(one, 160, 4) && light(one, 160, 14) && !light(one, 160, 24) && !light(one, 160, 150), "the right rows of it, the right way up");
  const base::FilePath tall = film_of("tall part.mp4", gfx::Rect(0, 120, 80, 80));
  Check((Corner(tall, 20, 80) & 255) < 10 && (Corner(tall, 300, 80) & 255) < 10 && light(tall, 160, 88) && !light(tall, 160, 60), "one of another shape is in the middle, as large as it fits");
}

// A picture file with one plain colour for light and one for dark, which says so as Apple's do.
void WriteDesktop(const base::FilePath& file, uint32_t light, uint32_t dark) {
  base::apple::ScopedCFTypeRef<CGImageDestinationRef> to(CGImageDestinationCreateWithURL(base::apple::NSToCFPtrCast(base::apple::FilePathToNSURL(file)), CFSTR("public.heic"), 2, nullptr));
  base::apple::ScopedCFTypeRef<CGMutableImageMetadataRef> says(CGImageMetadataCreateMutable());
  CGImageMetadataRegisterNamespaceForPrefix(says.get(), CFSTR("http://ns.apple.com/namespace/1.0/"), CFSTR("apple_desktop"), nullptr);
  NSData* const which = [NSPropertyListSerialization dataWithPropertyList:@{@"l" : @0, @"d" : @1} format:NSPropertyListBinaryFormat_v1_0 options:0 error:nil];
  CGImageMetadataSetValueWithPath(says.get(), nullptr, CFSTR("apple_desktop:apr"), base::apple::NSToCFPtrCast([which base64EncodedStringWithOptions:0]));
  base::apple::ScopedCFTypeRef<CGColorSpaceRef> space(CGColorSpaceCreateWithName(kCGColorSpaceSRGB));
  for (uint32_t colour : {light, dark}) {
    base::apple::ScopedCFTypeRef<CGContextRef> canvas(CGBitmapContextCreate(nullptr, 800, 500, 8, 0, space.get(), static_cast<uint32_t>(kCGImageAlphaPremultipliedLast)));
    CGContextSetRGBFillColor(canvas.get(), (colour >> 16 & 255) / 255.0, (colour >> 8 & 255) / 255.0, (colour & 255) / 255.0, 1);
    CGContextFillRect(canvas.get(), CGRectMake(0, 0, 800, 500));
    base::apple::ScopedCFTypeRef<CGImageRef> image(CGBitmapContextCreateImage(canvas.get()));
    CGImageDestinationAddImageAndMetadata(to.get(), image.get(), colour == light ? says.get() : nullptr, nullptr);
  }
  CHECK(CGImageDestinationFinalize(to.get()));
}

void WritePlist(const base::FilePath& file, id what) {
  CHECK(base::CreateDirectory(file.DirName()));
  CHECK([[NSPropertyListSerialization dataWithPropertyList:what format:NSPropertyListBinaryFormat_v1_0 options:0 error:nil] writeToURL:base::apple::FilePathToNSURL(file) atomically:YES]);
}

void Desktops(const base::FilePath& folder) {
  const base::FilePath support = folder.AppendASCII("Application Support"), store = support.AppendASCII("com.apple.wallpaper"), list = store.AppendASCII("Store").AppendASCII("Index.plist");
  const base::FilePath own = folder.AppendASCII("own.heic");
  WriteDesktop(own, 0xF0C030, 0x2030A0);

  // A file that is named is the one that is shown.
  DesktopPictureAsk ask{.file = own, .display = "11111111-2222-3333-4444-555555555555"};
  Check(FindDesktopPicture(ask, support) == own, "a picture of one's own");
  ask.file = folder.AppendASCII("gone.jpg");
  Check(FindDesktopPicture(ask, support).empty() && FindDesktopPicture({}, support).empty(), "none that is not there");
  ask.file = folder;
  Check(FindDesktopPicture(ask, support).empty(), "nor a folder");

  // The stand-in: what is shown is in the system's own list.
  ask.file = base::FilePath("/System/Library/CoreServices/DefaultDesktop.heic");
  const auto place = [](NSString* kind, NSDictionary* choice) { return @{kind : @{@"Content" : @{@"Choices" : @[ choice ]}}, @"Type" : @"x"}; };
  const auto moving = [](NSString* name) {
    return @{@"Provider" : @"com.apple.wallpaper.choice.aerials", @"Files" : @[], @"Configuration" : [NSPropertyListSerialization dataWithPropertyList:@{@"assetID" : name} format:NSPropertyListBinaryFormat_v1_0 options:0 error:nil]};
  };
  NSDictionary* const nobody = @{@"Provider" : @"default", @"Files" : @[], @"Configuration" : NSData.data};
  Check(FindDesktopPicture(ask, support).empty(), "no list, no picture");
  WritePlist(list, @{@"AllSpacesAndDisplays" : place(@"Linked", nobody)});
  Check(FindDesktopPicture(ask, support) == ask.file || !base::PathExists(ask.file), "nobody chose anything: the system's first one");
  const std::string kAerial = "4207734D-74FE-4F92-B5E1-6EC8DEE24A15";
  const base::FilePath film = store.AppendASCII("aerials").AppendASCII("videos").AppendASCII(kAerial + ".mov");
  WritePlist(list, @{@"AllSpacesAndDisplays" : place(@"Linked", nobody), @"Displays" : @{@"11111111-2222-3333-4444-555555555555" : place(@"Desktop", moving(base::SysUTF8ToNSString(kAerial)))}});
  Check(FindDesktopPicture(ask, support).empty(), "a moving one that was not fetched");
  CHECK(base::CreateDirectory(film.DirName()) && base::CopyFile(folder.AppendASCII("moves.mp4"), film));
  Check(FindDesktopPicture(ask, support) == film, "a moving one, on this screen");
  ask.display = "99999999-2222-3333-4444-555555555555";
  Check(FindDesktopPicture(ask, support) != film, "and not on another");
  ask.display.clear();
  for (NSString* name in @[ @"../../../own", @"", @"/etc/passwd" ]) {
    WritePlist(list, @{@"SystemDefault" : place(@"Linked", moving(name))});
    Check(FindDesktopPicture(ask, support).empty(), "a name that is none: " + base::SysNSStringToUTF8(name));
  }
  WritePlist(list, @{@"AllSpacesAndDisplays" : place(@"Linked", @{@"Provider" : @"com.apple.wallpaper.choice.image", @"Files" : @[ @{@"relative" : base::apple::FilePathToNSURL(own).absoluteString} ]})});
  Check(FindDesktopPicture(ask, support) == own, "a picture the system names only there");
  // What this list may look like one day.
  for (id odd in @[ @{@"AllSpacesAndDisplays" : @"$null"}, @[ @1 ], @{@"AllSpacesAndDisplays" : @{@"Linked" : @{@"Content" : @{@"Choices" : @{}}}}}, @{@"Displays" : @[], @"SystemDefault" : place(@"Linked", @{@"Provider" : @7})},
                    @{@"SystemDefault" : place(@"Linked", @{@"Provider" : @"com.apple.wallpaper.choice.image", @"Files" : @[ @"x" ]})}, @{@"SystemDefault" : place(@"Linked", @{@"Provider" : @"com.apple.wallpaper.choice.image", @"Files" : @[ @{@"relative" : @"https://a.example/x.jpg"} ]})},
                    @{@"SystemDefault" : place(@"Desktop", @{@"Provider" : @"com.apple.wallpaper.choice.color"})} ]) {
    WritePlist(list, odd);
    Check(FindDesktopPicture(ask, support).empty(), "a list nobody knows: " + base::SysNSStringToUTF8([odd description]));
  }
  base::WriteFile(list, "not a list");
  Check(FindDesktopPicture(ask, support).empty(), "nor what is no list");

  // One of Apple's that is fetched when it is chosen.
  ask.file = folder.AppendASCII("Dome.madesktop");
  WritePlist(ask.file, @{@"mobileAssetID" : @"Dome", @"thumbnailPath" : @"/x.heic"});
  Check(FindDesktopPicture(ask, support).empty(), "not fetched");
  const base::FilePath fetched = support.AppendASCII("com.apple.mobileAssetDesktop").AppendASCII("Dome.heic");
  CHECK(base::CreateDirectory(fetched.DirName()) && base::CopyFile(own, fetched));
  Check(FindDesktopPicture(ask, support) == fetched, "fetched");
  WritePlist(ask.file, @{@"mobileAssetID" : @"../../own"});
  Check(FindDesktopPicture(ask, support).empty(), "not out of its folder");

  // And the video on it.
  RecordingFinishRequest request;
  request.film = folder.AppendASCII("moves.mp4");
  request.to = folder.AppendASCII("on a picture.mp4");
  request.look = {.background = RecordingBackground::kPicture, .picture = own};
  const auto go_on = base::BindRepeating([](double) { return true; });
  RecordingFinished made = FinishRecording(request, go_on);
  Check(made.problem.empty() && made.background == RecordingBackground::kPicture && Like(Corner(request.to), 0xF0C030), "on a picture: " + std::to_string(Corner(request.to)));
  request.look.desktop.dark = true;
  made = FinishRecording(request, go_on);
  Check(Like(Corner(request.to), 0x2030A0), "its dark one when it is dark: " + std::to_string(Corner(request.to)));
  request.look.picture = film;
  Check(FinishRecording(request, go_on).background == RecordingBackground::kPicture, "on the first picture of a film");
  for (const base::FilePath& none : {base::FilePath(), folder.AppendASCII("gone.jpg"), list, folder}) {
    request.look.picture = none;
    made = FinishRecording(request, go_on);
    Check(made.problem.empty() && made.background == RecordingBackground::kDusk, "one that cannot be read: on Dusk, and it says so");
  }
  base::WriteFile(folder.AppendASCII("text.mov"), "no film");
  request.look.picture = folder.AppendASCII("text.mov");
  Check(FinishRecording(request, go_on).background == RecordingBackground::kDusk, "nor a film that is none");

  // More is seen around the window with a wider margin.
  for (const auto& [margin, seen] : {std::pair{RecordingMargin::kNarrow, false}, std::pair{RecordingMargin::kMedium, false}, std::pair{RecordingMargin::kWide, true}}) {
    request.look = {.background = RecordingBackground::kPicture, .margin = margin, .picture = own};
    made = FinishRecording(request, go_on);
    Check(made.problem.empty() && Like(Corner(request.to, 960, 90), 0xF0C030) == seen, std::string(RecordingMarginName(margin)) + " in the video: " + std::to_string(Corner(request.to, 960, 90)));
  }

  // The preview, before there is a film, is laid out as the video is.
  const auto is = [](const SkBitmap& picture, int x, int y, uint32_t colour) {
    const SkColor c = picture.getColor(x, y);
    return Like(SkColorGetR(c) << 16 | SkColorGetG(c) << 8 | SkColorGetB(c), colour);
  };
  SkBitmap page;
  page.allocN32Pixels(600, 400);
  page.eraseColor(SkColorSetRGB(0x20, 0xA0, 0x40));
  page.erase(SK_ColorRED, SkIRect::MakeLTRB(0, 0, 600, 200));  // its upper half
  RecordingPreview preview;
  RecordingLook look{.background = RecordingBackground::kPicture, .picture = own};
  const auto top_of = [&](const SkBitmap& shown) {
    int top = 0;
    while (top < shown.height() && !is(shown, 480, top, 0xFF0000)) ++top;
    return top;
  };
  std::vector<int> tops;
  for (std::string_view name : {"narrow", "medium", "wide"}) {
    Check(RecordingMarginFrom(name) && RecordingMarginName(*RecordingMarginFrom(name)) == name, name);
    look.margin = *RecordingMarginFrom(name);
    const SkBitmap shown = preview.Draw(look, page, gfx::Size(2400, 1600), 960);
    Check(shown.width() == 960 && shown.height() == 540 && is(shown, 2, 2, 0xF0C030) && is(shown, 480, 200, 0xFF0000) && is(shown, 480, 420, 0x20A040), "the page on its background, the right way up");
    tops.push_back(top_of(shown));
  }
  Check(!RecordingMarginFrom("64") && tops[0] + 15 < tops[1] && tops[1] + 25 < tops[2],
        "and as far from its edge as it is said: " + std::to_string(tops[0]) + " " + std::to_string(tops[1]) + " " + std::to_string(tops[2]));
  look.bar = false;
  Check(top_of(preview.Draw(look, page, gfx::Size(2400, 1600), 960)) + 5 < tops[2], "it is drawn anew when only the title bar goes");
  const SkBitmap plain = preview.Draw(RecordingLook(), page, gfx::Size(2400, 1600), 300);
  Check(plain.width() == 300 && plain.height() == 200 && is(plain, 0, 0, 0xFF0000) && is(plain, 299, 199, 0x20A040), "without a background it is the page");
  Check(preview.Draw(look, SkBitmap(), gfx::Size(2400, 1600), 300).drawsNothing() && preview.Draw(look, page, gfx::Size(), 300).drawsNothing(), "no page, no preview");
  Check(is(RecordingSwatch(look, gfx::Size(60, 40)), 30, 20, 0xF0C030), "a background alone");
  look.picture = list;
  Check(RecordingSwatch(look, gfx::Size(60, 40)).drawsNothing(), "none of a picture that cannot be read");
}

// What a page shows as plain text and is covered all the same (crescent_secret_finder.h). The keys are made up, and put together here so that nobody takes this file for a leak.
void Secrets() {
  const auto covered = [](std::string text) {
    std::string out = text;
    blink::secret_finder::Find(base::span(text), text.size(), [&](size_t from, size_t to) { std::fill(out.begin() + from, out.begin() + to, '#'); });
    return out;
  };
  const auto hidden = [&](const std::string& before, const std::string& secret, const std::string& after) {
    Check(covered(before + secret + after) == before + std::string(secret.size(), '#') + after, "covered: " + covered(before + secret + after));
  };
  const auto plain = [&](const std::string& text) { Check(covered(text) == text, "left alone: " + covered(text)); };
  const std::string r24 = "4eC39HqLyjWDarjtT1zdp7dc", r36 = "abcdefghij0123456789ABCDEFGHIJ012345", dash = "-----";
  for (const char* begins : {"sk_" "live_", "sk_" "test_", "rk_" "live_", "wh" "sec_"}) hidden("Key: ", begins + r24, ", keep it.");
  for (const char* begins : {"gh" "p_", "github" "_pat_", "np" "m_", "h" "f_", "AI" "za", "py" "pi-", "sk" "-proj-", "sk" "-ant-"}) hidden("(", begins + r36, ")");
  hidden("", std::string("AKI") + "AIOSFODNN7EXAMPLE", "");
  plain(std::string("AKI") + "AIOSFODNN7EXAMPLEX");
  hidden("token=", std::string("ey") + "JhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxMjM0NTY3ODkwIn0.dozjgNryP4J3jVmNHl0w5N_XgL0n3I9PlFUP0THsR8U", ".");
  hidden("Card ", "4242 4242 4242 4242", " 12/28 123");
  hidden("", "4242424242424242", "");
  hidden("", "3782-822463-10005", "");
  hidden("", "3056 930902 5904", "");
  hidden("a\n", dash + "BEGIN OPENSSH PRIVATE KEY" + dash + "\nabc\n" + dash + "END OPENSSH PRIVATE KEY" + dash, "\nafter");
  hidden("", dash + "BEGIN PRIVATE KEY" + dash + "\nthe rest is elsewhere", "");
  // Where a page says that a long word may break, and a private key whose lines are in places of their own.
  const auto hidden_wide = [](const std::u16string& text) {
    size_t from = 1, to = 0;
    blink::secret_finder::Find(base::span(text), text.size(), [&](size_t a, size_t b) { from = a, to = b; });
    Check(from == 0 && to == text.size(), "covered with what is not seen in it: " + std::to_string(from) + "-" + std::to_string(to));
  };
  hidden_wide(u"4242\u00AD4242\u00AD4242\u00AD4242");
  hidden_wide(u"4242\u200B 4242 \u200B4242 4242");
  hidden_wide(u"gh" u"p\u200B_abcdefghi\u200Bj0123456789ABC\u2060DEFGHIJ012345");
  const std::string line = "MIIEvQIBADANBgkqhkiG9w0BAQEFAASCBKcwggSjAgEAAoIBAQC7VJTUt9Us8cKj";
  hidden("", line, "");
  hidden("3  ", line, "");
  plain(line + "x");
  plain("sha384-" + line);
  plain("9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08");
  plain("/Users/Shared/Projects/Orders2027/Sources/Views/Main/OrderRow1.sw");
  for (const char* text : {"4242 4242 4242 4241", "4901234567894", "np" "m_package_config_node_version_20", "sk" "-2024-annual-report-final-v2-for-the-board", "•••• •••• •••• 4242", "sk_live_...p7dc", "sk-button-primary-large-outline-hover", "+1 415 555 2671", "1767312000000", "Order 4000 1234 items 5678 2027", "0.4242424242424242",
                           "424242424242424242424242", "2027-01-02 10:54:55", "550e8400-e29b-41d4-a716-446655440000", "npm_config_registry", "978-3-16-148410-0", "-----BEGIN PUBLIC KEY-----\nabc", "-------------------", "-----BEGIN", "ada@example.com", ""}) {
    plain(text);
  }
  // No page may make the browser slow with a text made for it.
  for (const char* part : {"-", "4", "4242 ", "eyJabcdefgh-", "-----BEGIN PRIVATE KE", "sk-a-sk-", "eyJa.b", "4~", "~", "eyJ~", "4242 ~~~~", "aB3+", "aB3/ "}) {
    std::u16string text;
    // "~" is a place where a word may break.
    while (text.size() < 1'000'000) {
      for (const char* c = part; *c; UNSAFE_TODO(++c)) text += *c == '~' ? u'\u200B' : static_cast<char16_t>(*c);
    }
    const base::TimeTicks began = base::TimeTicks::Now();
    blink::secret_finder::Find(base::span(text), text.size(), [](size_t, size_t) {});
    Check(base::TimeTicks::Now() - began < base::Milliseconds(500), std::string("a long text of ") + part);
  }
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
    crescent::Parts(folder.GetPath());
    crescent::Edits();
    crescent::Finished(folder.GetPath());
    crescent::Mixes();
    crescent::Sounds(folder.GetPath());
    crescent::Desktops(folder.GetPath());
    crescent::Secrets();
    crescent::Store(folder.GetPath(), cut_off);
  }
  std::cout << "page recording: " << crescent::g_checks << " checks, " << crescent::g_failures << " failures" << std::endl;
  return crescent::g_failures == 0 ? 0 : 1;
}
