// Copyright 2026 Crescent Authors. MIT License.
// Who is making a change in the browser right now: the person, an import, sync, a script. The command layer (native/core/command/command.h) records the actor of every command; the
// browser has no executor for it yet (content_blocking_policy.h), so a change that sync makes to the browser's own models is tagged here instead, and anything that has to tell the
// person's gestures from sync's (feedback sounds, "the window follows its page", Archive records) reads it. It is NOT what stops echo (the record is: phone_sync's RecordTextAfterApply);
// a change that is missed here cannot cause a loop. UI thread only. The names are the protocol's actor types (SPEC 3.2).
#ifndef CRESCENT_CHANGE_ORIGIN_H_
#define CRESCENT_CHANGE_ORIGIN_H_

#include <string>
#include <utility>

namespace crescent {

enum class ChangeActor { kUser, kImport, kSync, kScript, kAgent };

inline const char* ChangeActorName(ChangeActor actor) {
  switch (actor) {
    case ChangeActor::kUser: return "user";
    case ChangeActor::kImport: return "import";
    case ChangeActor::kSync: return "sync";
    case ChangeActor::kScript: return "script";
    case ChangeActor::kAgent: return "agent";
  }
  return "user";
}

struct ChangeOrigin {
  ChangeActor actor = ChangeActor::kUser;
  std::string name;  // the surface: "hub" for what the Hub's tree brought in, "mac-link" for a Profile's first merge
  bool from_sync() const { return actor == ChangeActor::kSync; }
};

// The origin of what is being changed now; a change nobody tagged is the person's. (change_origin.cc: the one copy of the state, whatever library calls it.)
ChangeOrigin& CurrentChangeOrigin();

// "script:cli" or "agent:<name>" while a script or an agent is making the change; empty for anybody else.
inline std::string CurrentScriptActor() {
  const ChangeOrigin& origin = CurrentChangeOrigin();
  if (origin.actor != ChangeActor::kScript && origin.actor != ChangeActor::kAgent) return std::string();
  return std::string(ChangeActorName(origin.actor)) + ":" + origin.name;
}

// Tags every change made while it lives, and puts the earlier origin back (they nest).
class ScopedChangeOrigin {
 public:
  ScopedChangeOrigin(ChangeActor actor, std::string name) : previous_(CurrentChangeOrigin()) { CurrentChangeOrigin() = {actor, std::move(name)}; }
  ScopedChangeOrigin(const ScopedChangeOrigin&) = delete;
  ScopedChangeOrigin& operator=(const ScopedChangeOrigin&) = delete;
  ~ScopedChangeOrigin() { CurrentChangeOrigin() = std::move(previous_); }

 private:
  ChangeOrigin previous_;
};

// Runs `then` as it would have run under `asked`: for a question put while something was being changed, and answered after that had returned.
template <typename Then>
void RunAsAsked(const ChangeOrigin& asked, Then then) {
  const ScopedChangeOrigin origin(asked.actor, asked.name);
  then();
}

}  // namespace crescent

#endif  // CRESCENT_CHANGE_ORIGIN_H_
