// Copyright 2026 Crescent Authors. MIT License.
// Whose click opened a page (docs/plans/v0.2/cli-and-agents.md, section 4.7). A page may open a tab only while it has what Chromium calls a user activation: a
// click or a key gives it one, it lasts a few seconds, and an opening takes it. This class is told what a script sends to one page and what the page hears, and
// says whether the activation an opening takes was given by the script. It does not guess: with anything of the person's in that time, or anything it
// cannot place, the opening is the person's.
//
// C++20, standard library only. Nothing here throws. No clock: the caller passes the time, in milliseconds, which only goes forward.
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "native/core/sync/json.h"

namespace crescent::control {

// How long what a script sent may take to be heard and to give the page its activation, each press and key by its own time. What comes later is not taken for
// the script's.
inline constexpr int64_t kScriptInputMs = 2000;

class ScriptOpening {
 public:
  // `lifespan_ms` is how long an activation lasts.
  explicit ScriptOpening(int64_t lifespan_ms);
  ScriptOpening(const ScriptOpening&) = delete;
  ScriptOpening& operator=(const ScriptOpening&) = delete;
  ~ScriptOpening();

  // The person did something in the page at this time, or a button of theirs is held.
  void PersonActed(int64_t at_ms);
  // The script sends this protocol message to the page. A press that only lets a button go (clickCount 0, PageReader::LetGoAll) gives the page an activation as
  // any press does, but nobody clicked: it is neither the script's nor the person's. What opens with that one alone is not the script's. A click the script made
  // before it still counts, for as long as its own activation would have lasted, and so does the next one.
  void ScriptSends(std::string_view method, const sync::Json& params, int64_t now_ms);
  // The page's widget got a press of a button, a key or a finger. `from_protocol`: some client of the DevTools protocol made it, this one or another.
  void InputHeard(bool from_protocol, int64_t now_ms);
  // The page got an activation, from whatever it was.
  void Activated(int64_t now_ms);
  // The tab has another document, which has no activation and hears nothing of what was sent to the last one.
  void NewDocument();
  // The page opens a tab with its activation. True when the script gave it that. It is spent either way.
  bool OpensForScript(int64_t now_ms);

 private:
  // What the script sent and has not been matched to what the page got from it, the newest last. The newest is matched first: an act waits for the page before it
  // sends more, and with the oldest first a press that nothing came of would take the place of each key after it and never grow old.
  struct Sent {
    int64_t at_ms;
    bool lets_go;  // see ScriptSends
  };
  static void Add(std::vector<Sent>& sent, Sent one);
  static std::optional<Sent> Take(std::vector<Sent>& sent, int64_t now_ms);

  const int64_t lifespan_ms_;
  std::vector<Sent> input_;       // to be heard
  std::vector<Sent> activation_;  // to give the page an activation
  std::optional<int64_t> given_ms_;   // when the script gave the page the activation it has
  std::optional<int64_t> person_ms_;  // when the person last did something
};

}  // namespace crescent::control
