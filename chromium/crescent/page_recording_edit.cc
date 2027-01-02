// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/page_recording_edit.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

#include "base/json/json_reader.h"
#include "base/strings/string_split.h"
#include "base/values.h"

namespace crescent {
namespace {

using Kind = RecordingEvent::Kind;

// What is left around something that is done, in the film's time.
constexpr double kBefore = 0.9;
constexpr double kAfter = 1.4;
// A held press: the ring starts before the page answers it.
constexpr double kPressHeld = 0.2;
constexpr double kQuickDrag = 0.45;
constexpr double kQuickDragShown = 0.7;
constexpr double kLargestZoom = 1.7;
// A caption goes after this, or when the next one comes.
constexpr double kCaptionLongest = 7;
constexpr double kEndsWide = 1.6;

double Far(const gfx::PointF& a, const gfx::PointF& b) {
  return std::hypot(a.x() - b.x(), a.y() - b.y());
}

gfx::PointF Between(const gfx::PointF& a, const gfx::PointF& b, double part) {
  return gfx::PointF(static_cast<float>(a.x() + (b.x() - a.x()) * part), static_cast<float>(a.y() + (b.y() - a.y()) * part));
}

double AreaOf(const gfx::RectF& box) { return double{box.width()} * box.height(); }

}  // namespace

double RecordingEase(double x) {
  const double u = std::clamp(x, 0.0, 1.0);
  return u * u * u * (u * (u * 6 - 15) + 10);
}

std::vector<RecordingEvent> ReadRecordingEvents(std::string_view lines) {
  std::vector<RecordingEvent> events;
  for (std::string_view line : base::SplitStringPiece(lines, "\n", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    const std::optional<base::DictValue> read = base::JSONReader::ReadDict(line, base::JSON_PARSE_RFC);
    const std::string* const kind = read ? read->FindString("k") : nullptr;
    const std::optional<double> t = read ? read->FindDouble("t") : std::nullopt;
    if (!kind || !t || !(*t >= 0)) continue;
    RecordingEvent event;
    event.t = *t;
    if (*kind == "down") event.kind = Kind::kDown;
    else if (*kind == "up") event.kind = Kind::kUp;
    else if (*kind == "move") event.kind = Kind::kMove;
    else if (*kind == "wheel") event.kind = Kind::kWheel;
    else if (*kind == "press") event.kind = Kind::kPress;
    else if (*kind == "key") event.kind = Kind::kKey;
    else if (*kind == "mark") event.kind = Kind::kMark;
    else continue;
    event.at = gfx::PointF(static_cast<float>(read->FindDouble("x").value_or(-1)), static_cast<float>(read->FindDouble("y").value_or(-1)));
    if (const base::ListValue* box = read->FindList("r"); box && box->size() == 4 && std::ranges::all_of(*box, [](const base::Value& side) { return side.is_double() || side.is_int(); }))
      event.box = gfx::RectF(static_cast<float>((*box)[0].GetDouble()), static_cast<float>((*box)[1].GetDouble()), static_cast<float>((*box)[2].GetDouble()), static_cast<float>((*box)[3].GetDouble()));
    if (const std::string* name = read->FindString("name")) event.name = *name;
    const std::string* const via = read->FindString("via");
    event.person = via && *via == "person";
    events.push_back(std::move(event));
  }
  // Written as it went, but an action may have waited for its picture.
  std::ranges::stable_sort(events, {}, &RecordingEvent::t);
  return events;
}

struct RecordingEdit::Act {
  enum class What { kPress, kDrag, kTyping, kScroll, kHover };
  What what;
  double t, end;
  gfx::PointF at;
  gfx::RectF box;
  std::vector<std::pair<double, gfx::PointF>> way;  // of a drag
  double out = -1;
  bool solid() const { return what == What::kPress || what == What::kDrag; }
};

RecordingEdit::RecordingEdit(std::vector<RecordingEvent> events, const gfx::SizeF& size, double length, const RecordingEditOptions& options)
    : events_(std::move(events)), size_(size), length_(std::max(length, 0.1)), options_(options), big_(std::max(1.0, size.width() / 1250.0)) {
  // Who pressed and typed says whose film it is. Where nobody did, who moved the pointer or scrolled: there are so many of those that they would outvote a tool's few presses, or a person's when
  // a program of theirs passes the wheel on.
  int deeds = 0, moves = 0;
  for (const RecordingEvent& event : events_) {
    const int who = event.person ? 1 : -1;
    if (event.kind == Kind::kDown || event.kind == Kind::kPress || event.kind == Kind::kKey) deeds += who;
    if (event.kind == Kind::kMove || event.kind == Kind::kWheel) moves += who;
  }
  by_hand_ = deeds != 0 ? deeds > 0 : moves > 0;
  FindActs();
}

RecordingEdit::~RecordingEdit() = default;

void RecordingEdit::FindActs() {
  using What = Act::What;
  const gfx::RectF all(size_);
  auto inside = [&](const RecordingEvent& event) { return event.at.x() >= 0 && event.at.y() >= 0 && all.InclusiveContains(event.at); };
  auto box_of = [](const RecordingEvent& event) { return event.box.value_or(gfx::RectF(event.at, gfx::SizeF(1, 1))); };
  double last_down = -10;
  std::optional<gfx::PointF> pressed;
  for (size_t i = 0; i < events_.size(); ++i) {
    const RecordingEvent& event = events_[i];
    if (event.t > length_ + 0.5) break;
    if (event.kind == Kind::kDown && inside(event)) {
      last_down = event.t;
      pressed = event.at;
      Act act{What::kPress, event.t, event.t, event.at, box_of(event), {}};
      std::vector<std::pair<double, gfx::PointF>> way = {{event.t, event.at}};
      for (size_t j = i + 1; j < events_.size() && events_[j].kind != Kind::kDown && events_[j].t < event.t + 20; ++j) {
        if (!inside(events_[j])) continue;
        if (events_[j].kind == Kind::kMove) way.emplace_back(events_[j].t, events_[j].at);
        if (events_[j].kind != Kind::kUp) continue;
        way.emplace_back(events_[j].t, events_[j].at);
        if (Far(events_[j].at, event.at) > 12) {
          act.what = What::kDrag;
          act.end = events_[j].t;
          act.way = std::move(way);
        }
        break;
      }
      acts_.push_back(std::move(act));
    } else if (event.kind == Kind::kPress && inside(event)) {
      // The same press may come both ways.
      if (event.t - last_down < 1.5 && event.t >= last_down && pressed && box_of(event).InclusiveContains(*pressed)) continue;
      pressed = event.at;
      acts_.push_back({What::kPress, event.t, event.t, event.at, box_of(event), {}});
    } else if (event.kind == Kind::kKey && pressed) {
      if (!acts_.empty() && (acts_.back().what == What::kPress || acts_.back().what == What::kTyping) && event.t - acts_.back().end < 2.5) {
        acts_.back().end = event.t;
      } else {
        acts_.push_back({What::kTyping, event.t, event.t, *pressed, gfx::RectF(*pressed, gfx::SizeF(1, 1)), {}});
      }
    } else if (event.kind == Kind::kWheel) {
      if (!acts_.empty() && acts_.back().what == What::kScroll && event.t - acts_.back().end < 1.2) {
        acts_.back().end = event.t;
      } else {
        acts_.push_back({What::kScroll, event.t, event.t, inside(event) ? event.at : gfx::PointF(-1, -1), box_of(event), {}});
      }
    }
  }
  if (by_hand_) {
    for (const RecordingEvent& event : events_) {
      if (event.kind != Kind::kMark && event.kind != Kind::kKey && event.kind != Kind::kPress && inside(event)) hand_.emplace_back(event.t, event.at);
    }
    return;
  }
  // A pointer a tool leaves somewhere without pressing is there to hover.
  std::vector<Act> hovers;
  const RecordingEvent* waiting = nullptr;
  auto hover = [&](double next) {
    if (!waiting || next - waiting->t <= 0.25) return;
    const double t = waiting->t;
    if (std::ranges::any_of(acts_, [&](const Act& act) {
          return (act.what != What::kTyping && act.t >= t - 0.02 && act.t - t < 0.9) || (act.what == What::kDrag && t >= act.t && t <= act.end);
        })) {
      return;
    }
    hovers.push_back({What::kHover, t, t, waiting->at, box_of(*waiting), {}});
  };
  for (const RecordingEvent& event : events_) {
    // A person's pointer that rests while a tool works means nothing.
    if (event.kind != Kind::kMove || event.person || !inside(event) || event.t > length_) continue;
    hover(event.t);
    waiting = &event;
  }
  hover(length_ + 10);
  acts_.insert(acts_.end(), std::make_move_iterator(hovers.begin()), std::make_move_iterator(hovers.end()));
  std::ranges::stable_sort(acts_, {}, &Act::t);
}

std::vector<double> RecordingEdit::MomentsToCompare() const {
  std::vector<double> moments;
  if (!options_.zoom) return moments;
  for (const Act& act : acts_) {
    if (act.what == Act::What::kScroll) continue;
    for (double t : {act.t - 0.02, act.t + 0.4, act.t - 0.05, act.end - 0.02, act.end + 0.4, act.end + 0.05}) moments.push_back(t);
  }
  for (const RecordingEvent& event : events_) {
    if (event.kind == Kind::kKey) moments.insert(moments.end(), {event.t - 0.02, event.t + 0.15});
  }
  return moments;
}

void RecordingEdit::Plan(const Changed& changed) {
  PlanTime();
  if (options_.zoom) PlanShots(changed);
  PlanViews();
  if (options_.captions) {
    for (const RecordingEvent& event : events_) {
      if (event.kind != Kind::kMark || event.name.empty() || event.t > length_) continue;
      const double at = OutOf(event.t);
      if (!captions_.empty()) captions_.back().to = std::min(captions_.back().to, at);
      captions_.push_back({at, std::min(length_out_, at + kCaptionLongest), event.name});
    }
  }
  if (!options_.clicks) return;
  for (const Act& act : acts_) {
    if (act.solid() && act.out >= 0) presses_.push_back({act.out, act.at});
  }
}

void RecordingEdit::PlanTime() {
  // What stays.
  std::vector<std::pair<double, double>> stays;
  if (!options_.cut_waits.value_or(!by_hand_)) {
    stays.emplace_back(0, length_);
  } else {
    std::vector<std::pair<double, double>> parts = {{0, std::min(length_, 0.9)}};
    auto add = [&](double from, double to) {
      from = std::max(0.0, from);
      to = std::min(length_, to);
      if (to > from) parts.emplace_back(from, to);
    };
    for (const Act& act : acts_) add(act.t - kBefore, act.end + kAfter);
    for (const auto& [t, at] : hand_) add(t - 0.3, t + 0.6);
    for (const RecordingEvent& event : events_) {
      if (event.kind == Kind::kMark) add(event.t - 0.3, event.t + 2.4);
    }
    // Nothing was done at all: then the whole film is what there is to see.
    if (parts.size() == 1) parts = {{0, length_}};
    std::ranges::sort(parts);
    for (const auto& part : parts) {
      if (!stays.empty() && part.first <= stays.back().second + 0.35) {
        stays.back().second = std::max(stays.back().second, part.second);
      } else {
        stays.push_back(part);
      }
    }
  }
  double out = 0, free = 0;
  gfx::PointF cursor(size_.width() * 0.62f, size_.height() * 0.78f);
  size_t next = 0;
  auto play = [&](double from, double to) {
    if (to <= from) return;
    pieces_.push_back({from, to - from, out, false});
    out += to - from;
  };
  auto hold = [&](double at, double length, int drag = -1) {
    pieces_.push_back({at, length, out, true, drag});
    out += length;
  };
  for (const auto& [from, to] : stays) {
    double at = from;
    for (; next < acts_.size() && acts_[next].t <= to; ++next) {
      Act& act = acts_[next];
      if (by_hand_) continue;
      if (act.at.x() < 0) act.at = cursor;  // scrolled by a key or a script: the pointer had no part in it
      const double lead = std::min(to, std::max(at, act.what == Act::What::kPress ? act.t + 0.002 : act.what == Act::What::kDrag ? act.t : act.t - 0.03));
      play(at, lead);
      at = lead;
      const double far = Far(act.at, cursor);
      const double way = far < 3 ? 0 : std::clamp(0.3 + far / 1300, 0.34, 0.9);
      const double rest = act.what == Act::What::kScroll ? 0 : 0.13;
      if (options_.cursor && free + way + rest > out) hold(at, free + way + rest - out);
      act.out = out + std::max(0.0, act.t - at);
      const double hit = act.out;
      // Tools press for a millisecond: the picture from before the press stays while the ring starts.
      const bool held = act.solid() && (options_.cursor || options_.clicks);
      if (held) hold(at, kPressHeld);
      const bool quick = options_.cursor && act.what == Act::What::kDrag && act.end - act.t < kQuickDrag;
      if (quick) {
        hold(at, kQuickDragShown, static_cast<int>(next));
        at = std::min(to, std::max(at, act.end + 0.02));
      }
      if (far >= 3) {
        hops_.push_back({std::max(free, hit - rest - way), hit - rest, cursor, act.at});
        cursor = act.at;
      }
      free = hit + 0.12;
      if (act.what == Act::What::kDrag) {
        cursor = act.way.back().second;
        drags_.emplace_back(hit, static_cast<int>(next));
        free = quick ? out : hit + (held ? kPressHeld : 0) + (act.end - act.t) + 0.12;
      }
    }
    play(at, to);
  }
  close_until_ = out;
  if (options_.ends_wide) hold(stays.back().second, kEndsWide);
  length_out_ = std::min(out, kRecordingFinishedLongest);
  if (!by_hand_) return;
  for (Act& act : acts_) act.out = OutOf(act.t);
}

const RecordingEdit::Piece& RecordingEdit::PieceAt(double at) const {
  auto after = std::ranges::upper_bound(pieces_, at + 1e-9, {}, &Piece::out);
  return after == pieces_.begin() ? pieces_.front() : *(after - 1);
}

double RecordingEdit::FilmTime(double at) const {
  const Piece& piece = PieceAt(at);
  return piece.hold ? piece.from : piece.from + std::clamp(at - piece.out, 0.0, piece.length);
}

std::vector<RecordingEdit::Stretch> RecordingEdit::Stretches() const {
  std::vector<Stretch> all;
  for (const Piece& piece : pieces_) {
    if (piece.hold || piece.length <= 0) continue;
    // Pieces that go on where the last one ended, in the film and in the video, are one: a seam may be heard.
    if (!all.empty() && std::abs(all.back().from + all.back().length - piece.from) < 1e-6 && std::abs(all.back().out + all.back().length - piece.out) < 1e-6) {
      all.back().length += piece.length;
    } else {
      all.push_back({piece.from, piece.length, piece.out});
    }
  }
  return all;
}

double RecordingEdit::OutOf(double t) const {
  double at = 0;
  for (const Piece& piece : pieces_) {
    if (piece.from > t) break;
    if (!piece.hold) at = piece.out + std::min(t - piece.from, piece.length);
  }
  return at;
}

std::optional<gfx::PointF> RecordingEdit::CursorAt(double at) const {
  if (!options_.cursor) return std::nullopt;
  const Piece& piece = PieceAt(at);
  const double film = FilmTime(at);
  if (by_hand_) {
    auto after = std::ranges::upper_bound(hand_, film, {}, &std::pair<double, gfx::PointF>::first);
    if (after == hand_.begin()) return std::nullopt;  // nobody knows where it was
    const auto& before = *(after - 1);
    if (after == hand_.end() || after->first - before.first > 0.1) return before.second;
    return Between(before.second, after->second, (film - before.first) / std::max(after->first - before.first, 0.001));
  }
  if (piece.drag >= 0) {
    const Act& act = acts_[piece.drag];
    return Between(act.at, act.way.back().second, RecordingEase((at - piece.out) / piece.length));
  }
  // No cursor before the first thing is done.
  if (hops_.empty() || at < hops_.front().from - 0.2) return std::nullopt;
  const auto drag = std::ranges::upper_bound(drags_, at, {}, &std::pair<double, int>::first);
  const Act* const last_drag = drag == drags_.begin() ? nullptr : &acts_[(drag - 1)->second];
  auto hop = std::ranges::upper_bound(hops_, at, {}, &Hop::from);
  if (hop == hops_.begin()) return hops_.front().a;
  --hop;
  // After a drag the cursor is where that ended, until it leaves.
  if (last_drag && at >= last_drag->out && hop->from <= last_drag->out) {
    const auto& way = last_drag->way;
    if (film >= way.back().first) return way.back().second;
    auto step = std::ranges::upper_bound(way, film, {}, &std::pair<double, gfx::PointF>::first);
    if (step == way.begin()) return way.front().second;
    return Between((step - 1)->second, step->second, (film - (step - 1)->first) / std::max(step->first - (step - 1)->first, 0.001));
  }
  const double u = RecordingEase((at - hop->from) / std::max(hop->to - hop->from, 0.001));
  const double dx = hop->b.x() - hop->a.x(), dy = hop->b.y() - hop->a.y(), far = std::hypot(dx, dy);
  const double bow = std::min(far * 0.12, 46.0) * std::sin(std::numbers::pi * u) / std::max(far, 1.0);
  return gfx::PointF(static_cast<float>(hop->a.x() + dx * u - dy * bow), static_cast<float>(hop->a.y() + dy * u + dx * bow));
}

std::optional<RecordingEdit::Carried> RecordingEdit::CarriedAt(double at) const {
  const Piece& piece = PieceAt(at);
  // Without its box nobody knows what is carried.
  if (piece.drag < 0 || acts_[piece.drag].box.width() <= 2) return std::nullopt;
  const Act& act = acts_[piece.drag];
  return Carried{act.box, Between(act.at, act.way.back().second, RecordingEase((at - piece.out) / piece.length)) - act.at};
}

gfx::RectF RecordingEdit::Around(const gfx::RectF& box) const {
  const float scale = static_cast<float>(std::min({kLargestZoom, double{size_.width()} / box.width(), double{size_.height()} / box.height()}));
  const float w = size_.width() / scale, h = size_.height() / scale;
  return gfx::RectF(std::clamp(box.CenterPoint().x() - w / 2, 0.0f, size_.width() - w), std::clamp(box.CenterPoint().y() - h / 2, 0.0f, size_.height() - h), w, h);
}

void RecordingEdit::PlanShots(const Changed& changed) {
  using What = Act::What;
  const double w = size_.width(), h = size_.height();
  for (Act& act : acts_) {
    // Where typing changed the picture is where it can be read; the list only knows where the field was pressed.
    if (act.end > act.t + 0.05 && (act.what == What::kPress || act.what == What::kTyping)) {
      auto key = std::ranges::lower_bound(events_, act.t, {}, &RecordingEvent::t);
      for (; key != events_.end() && key->t <= act.end; ++key) {
        if (key->kind != Kind::kKey) continue;
        const gfx::RectF text = changed.Run(key->t - 0.02, key->t + 0.15);
        if (!text.IsEmpty() && text.width() < w * 0.5 && text.height() < h * 0.2) act.box.Union(text);
      }
    }
    // What a hover brought up belongs in the picture with it.
    if (act.what == What::kHover) {
      if (const gfx::RectF shown = changed.Run(act.t - 0.02, act.t + 0.4); !shown.IsEmpty()) act.box.Union(shown);
    }
  }
  auto cut_short = [&](double at) {
    if (!shots_.empty()) shots_.back().to = std::min(shots_.back().to, at);
  };
  for (const Act& act : acts_) {
    if (act.out < 0 || act.what == What::kScroll) continue;
    gfx::RectF box = act.box;
    box.Intersect(gfx::RectF(size_));
    box.Outset(static_cast<float>(40 * big_));
    for (const auto& [t, at] : act.way) box.Union(gfx::RectF(at.x() - 50, at.y() - 40, 100, 80));
    const double took = act.end - act.t;
    const double to = act.out + (act.what == What::kDrag ? std::max(took, 0.9) : took) + 1.6;
    if (act.box.IsEmpty() || box.width() > w * 0.72 || box.height() > h * 0.72) {
      cut_short(act.out - 0.3);
      continue;
    }
    if (!shots_.empty()) {
      Shot& shot = shots_.back();
      gfx::RectF both = shot.box;
      both.Union(box);
      // Another page came between: a new shot.
      const bool other = AreaOf(changed.Run(shot.last - 0.02, std::max(shot.last + 0.05, act.t - 0.05))) > 0.5 * w * h;
      if (!other && act.out - 0.7 - shot.to < 1.2 && both.width() < w * 0.62 && both.height() < h * 0.62) {
        shot.to = to;
        shot.box = both;
        shot.last = act.end;
        continue;
      }
    }
    cut_short(act.out - 0.7);
    shots_.push_back({act.out - 0.7, to, box, act.end});
  }
  // A zoom ends when most of what the action brought is outside it.
  for (Shot& shot : shots_) {
    const gfx::RectF news = changed.Run(shot.last - 0.02, shot.last + 0.4);
    if (news.IsEmpty()) continue;
    if (AreaOf(gfx::IntersectRects(news, Around(shot.box))) < 0.7 * AreaOf(news)) shot.to = std::min(shot.to, OutOf(shot.last) + 0.3);
  }
  cut_short(close_until_);
  std::erase_if(shots_, [](const Shot& shot) { return shot.to - shot.from <= 0.5; });
}

void RecordingEdit::PlanViews() {
  const double dt = 1 / kRecordingFinishedRate, pull = 6.5;
  struct Side {
    double now, speed, to;
    void Step(double dt, double pull) {
      speed += (pull * pull * (to - now) - 2 * pull * speed) * dt;
      now += speed * dt;
    }
    bool AtRest() const { return std::abs(to - now) < 0.05 && std::abs(speed) < 0.5; }
    void Rest() {
      now = to;
      speed = 0;
    }
  };
  Side x{0, 0, 0}, y{0, 0, 0}, width{size_.width(), 0, 0}, height{size_.height(), 0, 0};
  const int count = std::max(1, static_cast<int>(length_out_ * kRecordingFinishedRate));
  views_.reserve(count);
  size_t shot = 0;
  for (int i = 0; i < count; ++i) {
    const double at = i * dt;
    while (shot < shots_.size() && shots_[shot].to < at) ++shot;
    const gfx::RectF want = shot < shots_.size() && shots_[shot].from <= at ? Around(shots_[shot].box) : gfx::RectF(size_);
    x.to = want.x();
    y.to = want.y();
    width.to = want.width();
    height.to = want.height();
    for (Side* side : {&x, &y, &width, &height}) side->Step(dt, pull);
    // Comes to rest, so that a still picture is still.
    if (x.AtRest() && y.AtRest() && width.AtRest() && height.AtRest()) {
      for (Side* side : {&x, &y, &width, &height}) side->Rest();
    }
    const float w = static_cast<float>(std::min<double>(width.now, size_.width())), h = static_cast<float>(std::min<double>(height.now, size_.height()));
    views_.emplace_back(std::clamp(static_cast<float>(x.now), 0.0f, size_.width() - w), std::clamp(static_cast<float>(y.now), 0.0f, size_.height() - h), w, h);
  }
}

}  // namespace crescent
