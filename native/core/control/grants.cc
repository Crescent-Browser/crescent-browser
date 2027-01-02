// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/grants.h"

#include <algorithm>

#include "native/core/config/command_registry.h"
#include "native/core/fs/fs.h"

namespace crescent::control {

namespace {

// Refusals kept for Settings: far more than a person makes, and a bound for sites.
constexpr size_t kMaxRefusals = 100;
// A program's own words, as long as the dialog shows them.
constexpr size_t kMaxShownClient = 64;
// A tab's title, as long as the dialog shows it.
constexpr size_t kMaxShownTitle = 128;
// A program's path, as long as macOS lets one be: a shorter limit would let a program hide where it is behind a long path that ends as another's does.
constexpr size_t kMaxShownPath = 1024;

// Whether a grant of `held` gives what `asked` names: the same, or control of a site where reading it is asked.
bool Covers(std::string_view held, std::string_view asked) {
  if (held == asked) return true;
  constexpr std::string_view kRead = "page.read:";
  constexpr std::string_view kAct = "page.act:";
  return asked.starts_with(kRead) && held.starts_with(kAct) && held.substr(kAct.size()) == asked.substr(kRead.size());
}

// The profile is part of a grant only for a site.
std::string ProfileOf(const Capability& capability, std::string_view profile) { return capability.site.empty() ? std::string() : std::string(profile); }

// Text that another program chose, made safe to show: nothing that reorders or hides the words around it.
std::string Shown(std::string_view text) { return crescent::fs::ShownName(std::string(text)); }

// "tabs.close" of "Close and archive your tabs": the words for the title, the dialog's sentence and Settings.
struct Words {
  std::string title;
  std::string explains;
  std::string settings;
};
Words WordsFor(const Capability& capability) {
  const std::string site = Shown(capability.site);
  if (capability.name == "tabs.read") {
    return {"Allow a script to read your tabs' addresses and titles?", "It could see the address and title of every tab and pin.",
            "Read the addresses and titles of your tabs and pins"};
  }
  if (capability.name == "tabs.close") {
    return {"Allow a script to close your tabs?", "It could close and archive tabs you have open.", "Close and archive your tabs"};
  }
  if (capability.name == "organize") {
    return {"Allow a script to move and mute your tabs?", "It could move tabs, pins and folders, and mute tabs. A move cannot be undone yet.",
            "Move tabs, pins and folders, and mute tabs"};
  }
  if (capability.name == "commands.all") {
    // What the class holds today (command_classes.cc).
    return {"Allow a script to run commands that ask first?",
            "This covers every command that asks first, not only this one: closing, moving, pinning and reopening tabs and windows; adding bookmarks; copying "
            "the page's address or a quote from it, or putting it in an email; taking a picture or a snapshot of the page, to the clipboard or a file; "
            "opening your downloads; and putting the keyboard on an open pop-up, such as a permission question.",
            "Run the commands that ask first"};
  }
  if (capability.name == "mods.add") {
    return {"Allow a script to add mods for you to review?",
            "It could copy a folder on this computer, or download a git repository, into the place where mods wait for you. Nothing runs until you review it in Settings and turn it on.",
            "Add mods for you to review"};
  }
  if (capability.name == "page.record") {
    return {"Allow a script to film your pages?",
            "It could make a video of the pages you have open and of what is done in them, with the sound they play, for 10 minutes unless it asks for more (60 at most). Your "
            "microphone is not used. What is in password, card and code fields is left out. Crescent shows that it is filming, and you can stop it there.",
            "Film your pages, with the sound they play"};
  }
  if (capability.name == "page.read") {
    return {"A script wants to use pages on " + site, "It could read whatever you can see on " + site + " while you are signed in.", "Read pages on " + site};
  }
  if (capability.name == "page.act") {
    return {"A script wants to use pages on " + site,
            "It could read whatever you can see on " + site + " while you are signed in. It asks to control these pages too: to go back, forward or reload, "
            "and to click, type and submit.",
            "Control pages on " + site};
  }
  if (capability.name == kAdoptCapability) {
    return {"Let a script use this tab?", "It could use the tab until its session ends. Reading or controlling its site is asked for apart.",
            "Use a tab you have open"};
  }
  return {"Allow a script to use " + capability.name + "?", std::string(), capability.name};
}

}  // namespace

// ---- The prompt ----

PromptText::PromptText() = default;
PromptText::PromptText(const PromptText&) = default;
PromptText& PromptText::operator=(const PromptText&) = default;
PromptText::PromptText(PromptText&&) = default;
PromptText& PromptText::operator=(PromptText&&) = default;
PromptText::~PromptText() = default;

std::vector<PromptChoice> PromptChoices(const Capability& capability) {
  std::vector<PromptChoice> choices;
  if (ScopeOffered(capability, GrantScope::kAlways)) choices.push_back(PromptChoice::kAlways);
  if (ScopeOffered(capability, GrantScope::kUntilQuit)) choices.push_back(PromptChoice::kUntilQuit);
  if (ScopeOffered(capability, GrantScope::kThisTime)) choices.push_back(PromptChoice::kOnce);
  choices.push_back(PromptChoice::kNotNow);
  return choices;
}

std::string_view LastsLabel(GrantScope scope, bool saved) {
  if (scope == GrantScope::kThisTime) return "For one script session";
  return scope == GrantScope::kAlways && saved ? "Always" : "Until you quit";
}

std::string_view ChoiceLabel(PromptChoice choice, const Capability& capability, bool session) {
  if (!capability.tab.empty() && choice == PromptChoice::kOnce) return "Let it use this tab";
  if (!capability.site.empty()) {
    if (choice == PromptChoice::kOnce) return session ? "Allow for this script session" : "Allow once";
    if (choice == PromptChoice::kUntilQuit) return "Allow until I quit";
  }
  return ChoiceLabel(choice);
}

std::string_view ChoiceLabel(PromptChoice choice) {
  switch (choice) {
    case PromptChoice::kNotNow:
      return "Not now";
    case PromptChoice::kOnce:
      return "Allow once";
    case PromptChoice::kUntilQuit:
      return "Allow all scripts until I quit";
    case PromptChoice::kAlways:
      return "Always allow";
  }
  return "Not now";
}

bool ChoiceTakesInput(PromptChoice choice, int64_t ms_since_shown) { return choice == PromptChoice::kNotNow || ms_since_shown >= kPromptGuardMs; }

bool PromptGuard::Look(bool in_view, int64_t now_ms) {
  if (in_view == since_ms_.has_value()) return false;
  if (in_view) {
    since_ms_ = now_ms;
  } else {
    since_ms_.reset();
  }
  return true;
}

bool PromptGuard::TakesInput(PromptChoice choice, int64_t at_ms) const {
  if (choice == PromptChoice::kNotNow) return true;
  return since_ms_ && ChoiceTakesInput(choice, at_ms - *since_ms_);
}

std::string StarterByName(std::string_view name) {
  if (name.empty()) return std::string();
  return "a program known only by the name it gives, \"" + std::string(name.substr(0, kMaxShownClient)) + "\"";
}

std::string ShownProgram(std::string_view program) {
  std::string shown = Shown(program);
  if (shown.size() <= kMaxShownPath) return shown;
  // Where it is and what it is called are at the two ends: the middle goes. Neither cut is in the middle of a character.
  const auto inside_a_character = [&shown](size_t at) { return (static_cast<unsigned char>(shown[at]) & 0xc0) == 0x80; };
  size_t head = kMaxShownPath / 2;
  while (head > 0 && inside_a_character(head)) --head;
  size_t tail = shown.size() - kMaxShownPath / 2;
  while (tail < shown.size() && inside_a_character(tail)) ++tail;
  return shown.substr(0, head) + "..." + shown.substr(tail);
}

PromptText DescribePrompt(const PromptFacts& facts) {
  PromptText text;
  const std::optional<Capability> capability = ParseCapability(facts.capability);
  if (!capability) {
    text.title = "Allow a script?";
    return text;
  }
  const Words words = WordsFor(*capability);
  text.title = words.title;
  if (!words.explains.empty()) text.lines.push_back(words.explains);
  if (!capability->site.empty()) text.access = {"Read only: see the page, take pictures of it", "Read and control: also click, type and submit"};
  for (const PromptChoice choice : PromptChoices(*capability)) text.buttons.emplace_back(ChoiceLabel(choice, *capability, facts.session));
  if (!facts.tab_title.empty()) {
    text.lines.push_back("Tab: \"" + Shown(std::string_view(facts.tab_title).substr(0, kMaxShownTitle)) + "\"");
  }
  if (const config::CommandInfo* command = config::FindCommand(facts.command)) {
    text.lines.push_back("It asked to run: " + std::string(command->description) + " (" + std::string(command->id) + ")");
  }
  const std::string client = Shown(std::string_view(facts.client).substr(0, kMaxShownClient));
  text.lines.push_back("Asked by: " + (client.empty() ? std::string("a program with no name") : "\"" + client + "\", as it calls itself"));
  const std::string starter = ShownProgram(facts.starter);
  text.lines.push_back("Started from: " + (starter.empty() || facts.starter_pid <= 0
                                               ? std::string("unknown")
                                               : starter + " (pid " + std::to_string(facts.starter_pid) + "), as the system reports it"));
  text.lines.push_back("Program: " + (facts.exe.empty() ? std::string("unknown") : ShownProgram(facts.exe)));
  text.lines.push_back("Process ID: " + (facts.pid > 0 ? std::to_string(facts.pid) : std::string("unknown")));
  if (!facts.profile.empty()) {
    const std::string profile = Shown(std::string_view(facts.profile).substr(0, kMaxShownClient));
    const std::string window = Shown(std::string_view(facts.window).substr(0, kMaxShownClient));
    text.lines.push_back("Profile: " + profile + (window.empty() ? std::string() : ". It runs in this window (window " + window + ")."));
  }
  if (facts.chat) {
    const std::string_view id = std::string_view(*facts.chat).substr(0, facts.chat->find(':'));
    // Its own claim too: no chat is verified yet.
    text.lines.push_back("Chat it names: " + Shown(id.substr(0, kMaxShownClient)));
  }
  // A grant that is not a site's is for every Profile, whichever one this request is about.
  if (!capability->tab.empty()) {
    text.lines.push_back("This is for this tab alone, and is asked for each tab.");
  } else if (capability->site.empty()) {
    text.lines.push_back("\"Allow once\" is for this one run. The other two allow every script, not this one alone, in every Profile.");
  } else if (facts.session) {
    text.lines.push_back(
        "\"Allow for this script session\" ends when the script closes its session, when you press Stop, after 15 minutes without use or after 4 hours. "
        "\"Allow until I quit\" allows every script on this site, in this Profile.");
  } else {
    text.lines.push_back("\"Allow once\" is for this one run. \"Allow until I quit\" allows every script on this site, in this Profile.");
  }
  return text;
}

std::string CapabilityTitle(std::string_view capability) {
  const std::optional<Capability> parsed = ParseCapability(capability);
  return parsed ? WordsFor(*parsed).settings : Shown(capability);
}

// ---- The gate ----

GrantGate::GrantGate() = default;
GrantGate::~GrantGate() = default;

void GrantGate::SetStored(GrantTable table) { stored_ = std::move(table); }

bool GrantGate::Holds(const Ask& ask) const {
  const std::optional<Capability> capability = ParseCapability(ask.capability);
  if (!capability) return false;
  const CapabilityInfo* info = FindCapability(capability->name);
  if (info && info->fallback == CapabilityDefault::kGranted) return true;
  const std::string profile = ProfileOf(*capability, ask.profile);
  for (const Grant& grant : stored_.grants()) {
    if (grant.actor == ask.actor && grant.cap == ask.capability && grant.profile == profile) return true;
  }
  for (const Held& held : until_quit_) {
    if (held.actor == ask.actor && Covers(held.capability, ask.capability) && held.profile == profile) return true;
  }
  if (!ask.session.empty()) {
    for (const OfSession& held : sessions_) {
      if (held.holder == ask.session && held.actor == ask.actor && Covers(held.capability, ask.capability) && held.profile == profile) return true;
    }
  }
  // A site's "once" is for the session that was asked about, though the same connection may drive another.
  const bool of_session = !capability->site.empty();
  return std::any_of(once_.begin(), once_.end(), [&](const Once& once) {
    return once.connection == ask.connection && once.actor == ask.actor && Covers(once.capability, ask.capability) && once.profile == profile &&
           (!of_session || once.about == ask.about);
  });
}

void GrantGate::Expire(int64_t now_ms) {
  std::erase_if(sessions_,
                [now_ms](const OfSession& held) { return now_ms - held.used_ms >= kSessionGrantIdleMs || now_ms - held.granted_ms >= kSessionGrantMaxMs; });
}

GrantGate::Entry GrantGate::Enter(uint64_t ticket, const Ask& ask, int64_t now_ms) {
  const std::optional<Capability> capability = ParseCapability(ask.capability);
  if (!capability || IsNeverAllowed(capability->name)) return Entry::kNever;
  if (Use(ask, now_ms)) return Entry::kAllowed;
  const std::string profile = ProfileOf(*capability, ask.profile);
  for (const Refusal& refusal : refused_) {
    if (refusal.actor == ask.actor && refusal.capability == ask.capability && refusal.profile == profile && now_ms - refusal.at_ms < kRefusalRestMs) {
      return Entry::kResting;
    }
  }
  if (queue_.size() > kMaxWaitingPrompts) return Entry::kFull;
  Waiting waiting{ticket, ask};
  waiting.ask.profile = profile;
  queue_.push_back(std::move(waiting));
  return Entry::kHeld;
}

bool GrantGate::Use(const Ask& ask, int64_t now_ms) {
  Expire(now_ms);
  if (!Holds(ask)) return false;
  for (OfSession& held : sessions_) {
    if (held.holder == ask.session && held.actor == ask.actor && Covers(held.capability, ask.capability)) held.used_ms = now_ms;
  }
  return true;
}

std::vector<uint64_t> GrantGate::StopAll() {
  std::vector<uint64_t> tickets;
  for (const Waiting& waiting : queue_) tickets.push_back(waiting.ticket);
  queue_.clear();
  once_.clear();
  sessions_.clear();
  return tickets;
}

const GrantGate::Waiting* GrantGate::Front() const { return queue_.empty() ? nullptr : &queue_.front(); }

std::vector<GrantGate::Settled> GrantGate::Answer(const command::Actor& by,
                                                   uint64_t ticket,
                                                   PromptChoice choice,
                                                   int64_t now_ms,
                                                   std::string_view at,
                                                   SiteAccess access) {
  std::vector<Settled> settled;
  if (!MayEditGrants(by) || queue_.empty() || queue_.front().ticket != ticket) return settled;
  const Ask ask = queue_.front().ask;
  const std::optional<Capability> capability = ParseCapability(ask.capability);
  if (!capability) return settled;
  const std::vector<PromptChoice> choices = PromptChoices(*capability);
  if (std::find(choices.begin(), choices.end(), choice) == choices.end()) return settled;

  // "Not now": every ask for the same grant has its answer, and it is not asked again for a while.
  const auto refuse = [&](const std::string& refused) {
    Forget(ask.actor, refused, ask.profile);
    if (refused_.size() >= kMaxRefusals) refused_.erase(refused_.begin());
    refused_.push_back({ask.actor, refused, ask.profile, std::string(at), now_ms});
    std::erase_if(queue_, [&](const Waiting& waiting) {
      if (waiting.ask.actor != ask.actor || waiting.ask.capability != refused || waiting.ask.profile != ask.profile) return false;
      settled.push_back({waiting.ticket, false});
      return true;
    });
  };
  if (choice == PromptChoice::kNotNow) {
    refuse(ask.capability);
    return settled;
  }
  std::string granted = ask.capability;
  if (!capability->site.empty() && access != SiteAccess::kAsAsked) {
    granted = (access == SiteAccess::kAct ? "page.act:" : "page.read:") + capability->site;
  }
  if (choice == PromptChoice::kOnce && !capability->site.empty() && !ask.session.empty()) {
    sessions_.push_back({ask.session, ask.actor, granted, ask.profile, std::string(at), now_ms, now_ms});
  } else if (choice == PromptChoice::kOnce) {
    once_.push_back({ask.connection, ask.actor, granted, ask.profile, ask.about});
  } else if (choice == PromptChoice::kUntilQuit) {
    until_quit_.push_back({ask.actor, granted, ask.profile, std::string(at), GrantScope::kUntilQuit});
  } else if (!stored_.Add(by, {ask.actor, granted, ask.profile, std::string(at)})) {
    return settled;
  }
  Forget(ask.actor, granted, ask.profile);
  Release(&settled);
  // Reading alone was allowed where control was asked for.
  if (!Covers(granted, ask.capability)) refuse(ask.capability);
  return settled;
}

std::vector<uint64_t> GrantGate::EndSession(std::string_view holder) {
  std::vector<uint64_t> tickets;
  if (holder.empty()) return tickets;
  std::erase_if(sessions_, [holder](const OfSession& held) { return held.holder == holder; });
  // And the sites that were allowed once while it was the one asked about.
  std::erase_if(once_, [holder](const Once& once) {
    const std::optional<Capability> capability = ParseCapability(once.capability);
    return once.about == holder && capability && !capability->site.empty();
  });
  // And what waits to be asked about it, whether or not the caller showed its secret: a "Not now" to it would rest for every other session.
  std::erase_if(queue_, [&](const Waiting& waiting) {
    if (waiting.ask.session != holder && waiting.ask.about != holder) return false;
    tickets.push_back(waiting.ticket);
    return true;
  });
  return tickets;
}

void GrantGate::EndSessionSite(std::string_view holder, std::string_view site) {
  const auto of_site = [site](const std::string& held) {
    const std::optional<Capability> capability = ParseCapability(held);
    return capability && capability->site == site;
  };
  std::erase_if(sessions_, [&](const OfSession& held) { return held.holder == holder && of_site(held.capability); });
  std::erase_if(once_, [&](const Once& once) { return once.about == holder && of_site(once.capability); });
}

void GrantGate::Spend(const Ask& ask) {
  std::erase_if(once_, [&](const Once& once) {
    return once.connection == ask.connection && once.actor == ask.actor && once.capability == ask.capability;
  });
}

void GrantGate::Forget(std::string_view actor, std::string_view capability, std::string_view profile) {
  std::erase_if(refused_, [&](const Refusal& refusal) { return refusal.actor == actor && refusal.capability == capability && refusal.profile == profile; });
}

void GrantGate::Release(std::vector<Settled>* settled) {
  std::erase_if(queue_, [&](const Waiting& waiting) {
    if (!Holds(waiting.ask)) return false;
    settled->push_back({waiting.ticket, true});
    return true;
  });
}

void GrantGate::Withdraw(uint64_t ticket) {
  std::erase_if(queue_, [ticket](const Waiting& waiting) { return waiting.ticket == ticket; });
}

std::vector<uint64_t> GrantGate::CloseConnection(std::string_view connection) {
  std::vector<uint64_t> tickets;
  std::erase_if(once_, [connection](const Once& once) { return once.connection == connection; });
  std::erase_if(queue_, [&](const Waiting& waiting) {
    if (waiting.ask.connection != connection) return false;
    tickets.push_back(waiting.ticket);
    return true;
  });
  return tickets;
}

std::vector<uint64_t> GrantGate::CloseAll() {
  std::vector<uint64_t> tickets;
  for (const Waiting& waiting : queue_) tickets.push_back(waiting.ticket);
  queue_.clear();
  once_.clear();
  until_quit_.clear();
  sessions_.clear();
  return tickets;
}

std::vector<GrantGate::Held> GrantGate::Granted() const {
  std::vector<Held> granted;
  for (const Grant& grant : stored_.grants()) granted.push_back({grant.actor, grant.cap, grant.profile, grant.since, GrantScope::kAlways});
  for (const Held& held : until_quit_) {
    const bool stored = std::any_of(granted.begin(), granted.end(), [&held](const Held& other) {
      return other.actor == held.actor && other.capability == held.capability && other.profile == held.profile;
    });
    if (!stored) granted.push_back(held);
  }
  for (const OfSession& held : sessions_) granted.push_back({held.actor, held.capability, held.profile, held.since, GrantScope::kThisTime});
  return granted;
}

bool GrantGate::Remove(const command::Actor& by, std::string_view actor, std::string_view capability, std::string_view profile) {
  if (!MayEditGrants(by)) return false;
  const auto same = [&](const auto& grant) { return grant.actor == actor && grant.capability == capability && grant.profile == profile; };
  const size_t stored = stored_.Remove(by, actor, capability, profile) ? 1 : 0;
  const size_t removed = stored + std::erase_if(until_quit_, same) + std::erase_if(once_, same) + std::erase_if(sessions_, same);
  return removed > 0;
}

std::optional<std::vector<GrantGate::Settled>> GrantGate::AllowRefused(const command::Actor& by, std::string_view actor, std::string_view capability,
                                                                      std::string_view profile, std::string_view at) {
  if (!MayEditGrants(by)) return std::nullopt;
  const std::optional<Capability> parsed = ParseCapability(capability);
  if (!parsed) return std::nullopt;
  const std::string of_profile = ProfileOf(*parsed, profile);
  if (!parsed->tab.empty()) {
    // A tab is not handed over ahead of the request: the refusal is forgotten, and the next request asks.
  } else if (ScopeOffered(*parsed, GrantScope::kAlways)) {
    if (!stored_.Add(by, {std::string(actor), std::string(capability), of_profile, std::string(at)})) return std::nullopt;
  } else {
    until_quit_.push_back({std::string(actor), std::string(capability), of_profile, std::string(at), GrantScope::kUntilQuit});
  }
  Forget(actor, capability, of_profile);
  std::vector<Settled> settled;
  Release(&settled);
  return settled;
}

}  // namespace crescent::control
