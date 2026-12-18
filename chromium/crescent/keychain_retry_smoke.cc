// Copyright 2026 Crescent Authors. MIT License.
// Asking the Keychain again when the person chooses Try again (keychain_retry_policy.h): when the operating system is asked, how many times, which answer is kept. The block between the
// markers has no Chromium in it and also builds outside Chromium (tools/check-policy-smokes.sh). The part that gives it Chromium's own Encryptor is keychain_retry.cc; the Hub, the sealed
// store and the account session are checked with a refused and then an allowed Keychain in sync_hub_service_smoke.cc, sync_sealed_store_smoke.cc and cloud_account_smoke.cc.
#include <stdio.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "crescent/keychain_retry_policy.h"

namespace {
int g_checks = 0, g_failures = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

// BEGIN keychain-retry-smoke
namespace kr = crescent::keychain_retry;

// What the browser would hand out: a name to tell the answers apart, and whether it holds a key that can seal.
struct Enc {
  std::string name;
  bool seals = false;
};

// The browser and the operating system, held by the check: the Keychain's answer comes when the check lets it, as a person's does.
struct World {
  World(bool seals, bool waits, bool tells_when_gained) : browser_name(seals ? "chromium-ok" : "chromium-refused"), browser_seals(seals), browser_waits(waits) {
    kr::Source<Enc>::Hooks hooks;
    hooks.browser = [this](kr::Source<Enc>::Ready ready) {
      ++browser_asked;
      if (browser_waits) {
        browser_waiting.push_back(std::move(ready));
      } else {
        ready(Enc{browser_name, browser_seals});
      }
    };
    hooks.ask_again = [this](kr::Source<Enc>::Ready ready) { prompts.push_back(std::move(ready)); };
    hooks.can_seal = [](const Enc& encryptor) { return encryptor.seals; };
    if (tells_when_gained) hooks.gained = [this] { ++gained; };
    source = std::make_unique<kr::Source<Enc>>(std::move(hooks));
  }
  World(const World&) = delete;
  World& operator=(const World&) = delete;

  // Someone asks for an Encryptor; `label` shows who got which answer, in order.
  void Want(kr::Ask ask, const std::string& label) {
    source->Get(ask, [this, label](Enc encryptor) { delivered.push_back(label + ":" + encryptor.name); });
  }
  // The browser's own Encryptor arrives for everyone who was waiting for it.
  void BrowserAnswers() {
    std::vector<kr::Source<Enc>::Ready> waiting = std::move(browser_waiting);
    browser_waiting.clear();
    for (auto& ready : waiting) ready(Enc{browser_name, browser_seals});
  }
  // The browser's Encryptor arrives for the one that asked first (they are answered in turn, as the browser's own callbacks are).
  void BrowserAnswersOne() {
    if (browser_waiting.empty()) return;
    kr::Source<Enc>::Ready ready = std::move(browser_waiting.front());
    browser_waiting.erase(browser_waiting.begin());
    ready(Enc{browser_name, browser_seals});
  }
  // The person answers the Keychain's prompt: allowed (a key that can seal) or refused.
  void Person(bool allowed) {
    if (prompts.empty()) {
      ++answers_with_no_prompt;
      return;
    }
    kr::Source<Enc>::Ready ready = std::move(prompts.front());
    prompts.erase(prompts.begin());
    ready(Enc{allowed ? "allowed" : "refused", allowed});
  }
  std::string Delivered() const {
    std::string joined;
    for (const std::string& one : delivered) joined += (joined.empty() ? "" : ",") + one;
    return joined;
  }

  std::string browser_name;
  bool browser_seals;
  bool browser_waits;
  std::unique_ptr<kr::Source<Enc>> source;
  std::vector<kr::Source<Enc>::Ready> browser_waiting;
  std::vector<kr::Source<Enc>::Ready> prompts;
  std::vector<std::string> delivered;
  int browser_asked = 0;
  int gained = 0;
  int answers_with_no_prompt = 0;
};

// Chromium's own Encryptor serves everything when it can seal, and nobody is asked anything.
void RetryNothingToAsk() {
  World world(/*browser_seals=*/true, /*browser_waits=*/false, true);
  world.Want(kr::Ask::kQuietly, "launch");
  world.Want(kr::Ask::kAgain, "click");
  Check(world.Delivered() == "launch:chromium-ok,click:chromium-ok", "a browser that can seal serves a launch and a click alike");
  Check(world.source->asked() == 0 && world.prompts.empty() && !world.source->has_usable() && world.gained == 0, "nothing is asked of the operating system while the browser's own key works");
}

// Work nobody is waiting for never asks: a launch, a timer and a step of a move would otherwise put up a prompt again and again.
void RetryQuietNeverAsks() {
  World world(/*browser_seals=*/false, /*browser_waits=*/false, true);
  for (int i = 0; i < 6; ++i) world.Want(kr::Ask::kQuietly, "quiet" + std::to_string(i));
  Check(world.delivered.size() == 6 && world.delivered[0] == "quiet0:chromium-refused" && world.delivered[5] == "quiet5:chromium-refused", "a quiet request gets the browser's answer at once, refused as it is");
  Check(world.source->asked() == 0 && world.prompts.empty(), "a quiet request never asks the operating system");
  Check(!world.source->has_usable() && world.gained == 0, "and nothing is kept, nothing gained");
}

// One click is one prompt; the prompt's answer goes to the person who is waiting.
void RetryAsksOncePerClick() {
  World world(/*browser_seals=*/false, /*browser_waits=*/false, true);
  world.Want(kr::Ask::kAgain, "click");
  Check(world.source->asked() == 1 && world.prompts.size() == 1, "a person waiting, a refused browser: the operating system is asked, once");
  Check(world.delivered.empty(), "the person gets their answer when they have given it, not before");
  world.Person(true);
  Check(world.Delivered() == "click:allowed", "the key the person allowed is what the click gets");
  Check(world.source->has_usable() && world.gained == 1 && world.source->asked() == 1, "it is kept, and what waited for it is told, once");
}

// Everyone who wants an Encryptor while the prompt is up waits for that one prompt.
void RetryJoinsCallers() {
  World world(/*browser_seals=*/false, /*browser_waits=*/false, true);
  world.Want(kr::Ask::kAgain, "hub");
  world.Want(kr::Ask::kAgain, "replica");
  world.Want(kr::Ask::kQuietly, "timer");
  world.Want(kr::Ask::kAgain, "account");
  Check(world.source->asked() == 1 && world.prompts.size() == 1, "four callers while the prompt is up: one prompt");
  Check(world.delivered.empty(), "and all of them wait for it");
  world.Person(true);
  Check(world.Delivered() == "hub:allowed,replica:allowed,timer:allowed,account:allowed", "all four get what was allowed, each once, in the order they asked");
  Check(world.gained == 1 && world.source->asked() == 1, "told once, asked once");
}

// A refusal is delivered and forgotten: the next click asks again, and a click is the only thing that asks.
void RetryFailedAnswerForgotten() {
  World world(/*browser_seals=*/false, /*browser_waits=*/false, true);
  for (int click = 1; click <= 5; ++click) {
    world.Want(kr::Ask::kAgain, "click" + std::to_string(click));
    Check(world.source->asked() == click, "click " + std::to_string(click) + " asks the operating system again");
    world.Person(false);
    Check(!world.source->has_usable() && world.prompts.empty(), "a refusal is not kept");
  }
  Check(world.Delivered() == "click1:refused,click2:refused,click3:refused,click4:refused,click5:refused", "each click gets the refusal it was given, not an earlier one");
  world.Want(kr::Ask::kQuietly, "launch");
  Check(world.source->asked() == 5 && world.prompts.empty() && world.delivered.back() == "launch:chromium-refused", "after five refusals nothing else asks");
  world.Want(kr::Ask::kAgain, "click6");
  world.Person(true);
  Check(world.delivered.back() == "click6:allowed" && world.source->asked() == 6 && world.gained == 1, "the sixth click is allowed, and the work that was kept unsaved is told once");
  Check(world.answers_with_no_prompt == 0, "no answer was ever given to a prompt that was not up");
}

// What the person allowed serves everything after it, with no further prompt.
void RetryKeepsWhatWasAllowed() {
  World world(/*browser_seals=*/false, /*browser_waits=*/false, true);
  world.Want(kr::Ask::kAgain, "click");
  world.Person(true);
  world.Want(kr::Ask::kQuietly, "timer");
  world.Want(kr::Ask::kAgain, "second-click");
  world.Want(kr::Ask::kAgain, "sign-in");
  Check(world.Delivered() == "click:allowed,timer:allowed,second-click:allowed,sign-in:allowed", "the key that was allowed serves later requests, quiet or not");
  Check(world.source->asked() == 1 && world.prompts.empty() && world.gained == 1, "no second prompt and no second notice");
}

// A source built with no one to tell is fine.
void RetryNobodyToTell() {
  World world(/*browser_seals=*/false, /*browser_waits=*/false, /*tells_when_gained=*/false);
  world.Want(kr::Ask::kAgain, "click");
  world.Person(true);
  Check(world.Delivered() == "click:allowed" && world.gained == 0, "a missing notice is not called");
}

// The browser's own Encryptor may be late: it is awaited first, and the operating system is asked only if it turns out it cannot seal.
void RetryBrowserLate() {
  {
    World world(/*browser_seals=*/true, /*browser_waits=*/true, true);
    world.Want(kr::Ask::kAgain, "click");
    Check(world.source->asked() == 0 && world.delivered.empty() && world.browser_asked == 1, "the click waits for the browser's own answer first");
    world.BrowserAnswers();
    Check(world.Delivered() == "click:chromium-ok" && world.source->asked() == 0, "it could seal, so the operating system was never asked");
  }
  {
    World world(/*browser_seals=*/false, /*browser_waits=*/true, true);
    world.Want(kr::Ask::kAgain, "click1");
    world.Want(kr::Ask::kAgain, "click2");
    world.Want(kr::Ask::kQuietly, "launch");
    Check(world.source->asked() == 0 && world.prompts.empty(), "nothing is asked before the browser has answered");
    world.BrowserAnswers();
    Check(world.source->asked() == 1 && world.prompts.size() == 1, "the browser's answer cannot seal: one prompt for two clicks");
    Check(world.Delivered() == "launch:chromium-refused", "the quiet one is not made to wait for a person: it has the browser's answer");
    world.Person(true);
    Check(world.Delivered() == "launch:chromium-refused,click1:allowed,click2:allowed", "both clicks get what was allowed");
  }
  {
    // A request that was waiting for the browser while someone else's prompt was answered gets the key that was allowed.
    World world(/*browser_seals=*/false, /*browser_waits=*/true, true);
    world.Want(kr::Ask::kAgain, "first");
    world.Want(kr::Ask::kQuietly, "late");
    world.BrowserAnswersOne();
    world.Person(true);
    Check(world.Delivered() == "first:allowed", "the first click has its answer");
    world.BrowserAnswersOne();
    Check(world.Delivered() == "first:allowed,late:allowed" && world.source->asked() == 1, "and a request still waiting for the browser gets the key that was allowed, with no prompt of its own");
  }
}

// A request made from inside an answer is a new request: it asks again if it has to, and cannot make the answer loop.
void RetryFromInsideAnAnswer() {
  World world(/*browser_seals=*/false, /*browser_waits=*/false, true);
  int answers = 0;
  std::function<void(Enc)> again;
  again = [&](Enc encryptor) {
    ++answers;
    world.delivered.push_back("retry:" + encryptor.name);
    if (!encryptor.seals && answers < 3) world.source->Get(kr::Ask::kAgain, again);  // a caller that tries once more after a refusal, as Try again does
  };
  world.source->Get(kr::Ask::kAgain, again);
  Check(world.source->asked() == 1 && world.prompts.size() == 1, "one request, one prompt");
  world.Person(false);
  Check(answers == 1 && world.source->asked() == 2 && world.prompts.size() == 1, "a refusal that is tried again from inside the answer is a second request: one new prompt, up for the person");
  world.Person(false);
  Check(answers == 2 && world.source->asked() == 3 && world.prompts.size() == 1, "and a third; each waits for the person");
  world.Person(true);
  Check(answers == 3 && world.Delivered() == "retry:refused,retry:refused,retry:allowed" && world.source->has_usable() && world.gained == 1, "the one that is allowed ends it");

  // What is told when a key is first gained may ask for an Encryptor itself (the account tries to save its session again).
  std::vector<kr::Source<Enc>::Ready> prompts;
  std::unique_ptr<kr::Source<Enc>> source;
  int told = 0;
  std::vector<std::string> got;
  kr::Source<Enc>::Hooks hooks;
  hooks.browser = [](kr::Source<Enc>::Ready ready) { ready(Enc{"chromium-refused", false}); };
  hooks.ask_again = [&prompts](kr::Source<Enc>::Ready ready) { prompts.push_back(std::move(ready)); };
  hooks.can_seal = [](const Enc& encryptor) { return encryptor.seals; };
  hooks.gained = [&] {
    ++told;
    source->Get(kr::Ask::kQuietly, [&](Enc encryptor) { got.push_back("saved-with:" + encryptor.name); });
  };
  source = std::make_unique<kr::Source<Enc>>(std::move(hooks));
  source->Get(kr::Ask::kAgain, [&](Enc encryptor) { got.push_back("click:" + encryptor.name); });
  Check(prompts.size() == 1 && got.empty(), "the prompt is up and the click waits");
  kr::Source<Enc>::Ready ready = std::move(prompts.front());
  prompts.clear();
  ready(Enc{"allowed", true});
  Check(told == 1 && got.size() == 2 && got[0] == "click:allowed" && got[1] == "saved-with:allowed" && source->asked() == 1 && prompts.empty(), "a request made from the notice gets the key that was just allowed, with no prompt");
}

// Which providers the browser registered, so that a key asked for again is made the same way, or nothing is asked.
void RetryLayouts() {
  Check(kr::LayoutFor(false, true, true) == kr::Layout::kNone && kr::LayoutFor(false, false, false) == kr::Layout::kNone && kr::LayoutFor(false, true, false) == kr::Layout::kNone && kr::LayoutFor(false, false, true) == kr::Layout::kNone,
        "with the Keychain provider off there is nothing to ask again");
  Check(kr::LayoutFor(true, true, true) == kr::Layout::kDefaultDirectory, "the default user-data directory uses the shared key");
  Check(kr::LayoutFor(true, true, false) == kr::Layout::kOtherDirectory, "another directory, with the separate keys on, uses its own");
  Check(kr::LayoutFor(true, false, false) == kr::Layout::kDefaultDirectory && kr::LayoutFor(true, false, true) == kr::Layout::kDefaultDirectory, "with the separate keys off every directory uses the shared key");
  static_assert(kr::LayoutFor(true, true, false) == kr::Layout::kOtherDirectory, "the layout is decided at compile time too");
}
// END keychain-retry-smoke
}  // namespace

int main() {
  RetryNothingToAsk();
  RetryQuietNeverAsks();
  RetryAsksOncePerClick();
  RetryJoinsCallers();
  RetryFailedAnswerForgotten();
  RetryKeepsWhatWasAllowed();
  RetryNobodyToTell();
  RetryBrowserLate();
  RetryFromInsideAnAnswer();
  RetryLayouts();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
