// Copyright 2026 Crescent Authors. MIT License.
// Whose vault this computer's config folder syncs with (config_link.h; docs/plans/v0.2/sync-phase-1.md sections 4.1, 4.2 and 4.4): every row of the judgement and of the
// adoption, each with empty and set accounts, what refreshes the stored owner, and the vault pin on a command's arguments. Pure: no crypto, no files.
#include <cstdio>
#include <string>

#include "native/core/sync/config_link.h"
#include "native/core/sync/json.h"

using namespace crescent::sync;

namespace {

int g_failures = 0, g_checks = 0;
std::string g_section;
void Section(const std::string& name) { g_section = name; }
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section.c_str(), what.c_str());
  }
}

ConfigOwnerRead Owned(const std::string& account, const std::string& vault) {
  ConfigOwnerRead read;
  read.kind = ConfigOwnerRead::Kind::kPresent;
  read.owner = ConfigOwner{account, vault};
  return read;
}
ConfigOwnerRead Absent() { return ConfigOwnerRead(); }
ConfigOwnerRead Unreadable(bool newer = false) {
  ConfigOwnerRead read;
  read.kind = ConfigOwnerRead::Kind::kUnreadable;
  read.newer = newer;
  return read;
}
ConfigParty Party(const std::string& account, const std::string& vault) { return ConfigParty{account, vault}; }

using S = ConfigLinkState;

void Judgement() {
  Section("judgement: no owner stored");
  Check(JudgeConfigLink(Absent(), Party("a", "v1")) == S::kUnlinked, "absent owner, account set: unlinked");
  Check(JudgeConfigLink(Absent(), Party("", "v1")) == S::kUnlinked, "absent owner, no account: unlinked");

  Section("judgement: the vault did not answer");
  for (const ConfigOwnerRead& owner : {Absent(), Owned("a", "v1"), Owned("", "v1"), Unreadable(), Unreadable(true)}) {
    Check(JudgeConfigLink(owner, Party("a", "")) == S::kNoParty, "no vault, account set: no judgement");
    Check(JudgeConfigLink(owner, Party("", "")) == S::kNoParty, "no vault, no account: no judgement");
    Check(!ConfigLinkRuns(S::kNoParty) && !ConfigLinkPauses(S::kNoParty), "no judgement neither runs nor is a pause to keep");
  }

  Section("judgement: unreadable owner pauses whatever the party is");
  for (const ConfigParty& party : {Party("a", "v1"), Party("", "v1"), Party("b", "v2")}) {
    Check(JudgeConfigLink(Unreadable(), party) == S::kUnknown, "malformed pref");
    Check(JudgeConfigLink(Unreadable(true), party) == S::kUnknown, "pref of a newer build");
  }
  Check(JudgeConfigLink(Owned("a", ""), Party("a", "v1")) == S::kUnknown, "a stored owner with no vault is not one this code writes");

  Section("judgement: same vault");
  Check(JudgeConfigLink(Owned("a", "v1"), Party("a", "v1")) == S::kSame, "same vault, same account");
  Check(JudgeConfigLink(Owned("", "v1"), Party("a", "v1")) == S::kSame, "same vault, owner's account empty");
  Check(JudgeConfigLink(Owned("a", "v1"), Party("", "v1")) == S::kSame, "same vault, party's account empty");
  Check(JudgeConfigLink(Owned("", "v1"), Party("", "v1")) == S::kSame, "same vault, both accounts empty");
  Check(JudgeConfigLink(Owned("a", "v1"), Party("b", "v1")) == S::kOther, "same vault, both accounts set and different: asked, not guessed");

  Section("judgement: another vault");
  Check(JudgeConfigLink(Owned("a", "v1"), Party("a", "v2")) == S::kSameNewVault, "another vault, same account: one person whose Hub was made anew");
  Check(JudgeConfigLink(Owned("a", "v1"), Party("b", "v2")) == S::kOther, "another vault, another account");
  Check(JudgeConfigLink(Owned("a", "v1"), Party("", "v2")) == S::kOther, "another vault, party has no account");
  Check(JudgeConfigLink(Owned("", "v1"), Party("a", "v2")) == S::kOther, "another vault, owner has no account");
  Check(JudgeConfigLink(Owned("", "v1"), Party("", "v2")) == S::kOther, "another vault, neither has an account");

  Section("what runs and what pauses");
  Check(ConfigLinkRuns(S::kSame) && ConfigLinkRuns(S::kSameNewVault), "same and same-new-vault run");
  Check(!ConfigLinkRuns(S::kOther) && !ConfigLinkRuns(S::kUnknown) && !ConfigLinkRuns(S::kUnlinked), "other, unknown and unlinked do not run on their own");
  Check(ConfigLinkPauses(S::kOther) && ConfigLinkPauses(S::kUnknown), "other and unknown pause");
  Check(!ConfigLinkPauses(S::kSame) && !ConfigLinkPauses(S::kSameNewVault) && !ConfigLinkPauses(S::kUnlinked), "the others do not");
}

void Refresh() {
  Section("refreshed owner");
  Check(!RefreshedOwner({"a", "v1"}, Party("a", "v1"), S::kSame), "nothing changes: nothing to store");
  const auto taken = RefreshedOwner({"", "v1"}, Party("a", "v1"), S::kSame);
  Check(taken && taken->account == "a" && taken->vault == "v1", "an empty stored account takes the party's (an account later claims the Hub)");
  Check(!RefreshedOwner({"a", "v1"}, Party("", "v1"), S::kSame), "an empty party account never clears the stored one");
  const auto moved = RefreshedOwner({"a", "v1"}, Party("a", "v2"), S::kSameNewVault);
  Check(moved && moved->account == "a" && moved->vault == "v2", "a new vault of the same account is taken over");
  Check(!RefreshedOwner({"a", "v1"}, Party("b", "v2"), S::kOther), "other: never stored");
  Check(!RefreshedOwner({"a", "v1"}, Party("a", "v1"), S::kUnknown), "unknown: never stored");
  Check(!RefreshedOwner({"a", "v1"}, Party("a", "v1"), S::kUnlinked), "unlinked: adoption does it, not this");
}

void Same() {
  Section("the same party");
  Check(SameParty(Party("a", "v1"), Party("a", "v1")), "the same account and vault");
  Check(!SameParty(Party("a", "v1"), Party("b", "v1")), "another account");
  Check(!SameParty(Party("a", "v1"), Party("a", "v2")), "another vault");
  Check(!SameParty(Party("a", "v1"), Party("", "v1")), "an account that left");
  Check(!SameParty(Party("", "v1"), Party("a", "v1")), "an account that came");
  Check(SameParty(Party("a", "v1"), Party("a", "")), "a vault that cannot be told says nothing against it");
  Check(!SameParty(Party("a", "v1"), Party("b", "")), "but the account does");
  Check(SameParty(Party("", "v1"), Party("", "v1")), "a Hub with no account, the same");
  Check(!SameParty(Party("", "v1"), Party("", "v2")), "and another");
}

MemoryRead Memory(MemoryRead::Kind kind, const std::string& vault = std::string()) {
  MemoryRead read;
  read.kind = kind;
  read.vault = vault;
  return read;
}

void Adopting() {
  using K = MemoryRead::Kind;
  using A = Adoption::Kind;
  Section("adoption: the first account in use becomes the owner");
  for (const std::string& account : {std::string("a"), std::string()}) {
    const ConfigParty party = Party(account, "v1");
    Adoption none = AdoptedOwner(true, party, Memory(K::kAbsent));
    Check(none.kind == A::kOwner && none.owner == ConfigOwner{account, "v1"}, "no memory: the party owns it (account '" + account + "')");
    none = AdoptedOwner(true, party, Memory(K::kPresent));
    Check(none.kind == A::kOwner && none.owner == ConfigOwner{account, "v1"}, "a memory that names no vault: the party owns it");
    none = AdoptedOwner(true, party, Memory(K::kPresent, "v1"));
    Check(none.kind == A::kOwner && none.owner == ConfigOwner{account, "v1"}, "a memory of this vault: the party owns it");
  }

  Section("adoption: a memory of another vault");
  for (const std::string& account : {std::string("a"), std::string()}) {
    const Adoption other = AdoptedOwner(true, Party(account, "v2"), Memory(K::kPresent, "v1"));
    Check(other.kind == A::kOwner && other.owner == ConfigOwner{"", "v1"}, "the owner is the memory's vault with no account");
    Check(JudgeConfigLink(Owned(other.owner.account, other.owner.vault), Party(account, "v2")) == S::kOther, "and the judgement reads it as another party");
  }

  Section("adoption: nothing to adopt");
  Check(AdoptedOwner(false, Party("a", "v1"), Memory(K::kAbsent)).kind == A::kNothing, "the switch is off");
  Check(AdoptedOwner(true, Party("a", ""), Memory(K::kAbsent)).kind == A::kNothing, "no vault answered");
  Check(AdoptedOwner(true, Party("", ""), Memory(K::kError)).kind == A::kNothing, "no vault answered, memory unreadable: nothing either way");
  Check(AdoptedOwner(false, Party("a", "v1"), Memory(K::kError)).kind == A::kNothing, "the switch is off, memory unreadable");

  Section("adoption: the memory cannot be read");
  for (const std::string& account : {std::string("a"), std::string()}) {
    const Adoption error = AdoptedOwner(true, Party(account, "v1"), Memory(K::kError));
    Check(error.kind == A::kUnreadableMemory && error.owner == ConfigOwner(), "nothing is adopted (account '" + account + "')");
  }
}

void Moving() {
  using K = MoveCheck::Kind;
  Section("the Move: the party the dialog named");
  const ConfigParty named = Party("b", "v2");
  const ConfigOwnerRead first = Owned("a", "v1");  // the themes sync with another account's Hub: the judgement against `named` is kOther
  const MoveCheck ok = CheckMove(named, first, named, Party("b", "v2"));
  Check(ok.kind == K::kWrite && ok.owner == ConfigOwner{"b", "v2"}, "still the party named, still paused: the owner is the party");
  Check(CheckMove(named, Unreadable(), named, Party("b", "v2")).kind == K::kWrite, "a link that cannot be read is moved the same way");
  // Finding 4 of the third review: the vault open now must be KNOWN and be the one named. B/V1 named, B's Hub retired and B/V2 started, the browser can say only "B" (no vault
  // at once): the old rule let that match, the Move wrote B/V1, and a same-account refresh then authorised V2.
  Check(CheckMove(named, first, named, Party("b", "")).kind == K::kPartyChanged, "a party whose vault is not known is not the one named");
  Check(CheckMove(named, Unreadable(), named, Party("b", "")).kind == K::kPartyChanged, "not for a link that cannot be read either");
  Check(CheckMove(named, first, named, Party("b", "")).owner == ConfigOwner(), "and no owner is named");
  const MoveCheck hub = CheckMove(Party("", "v3"), Owned("", "v1"), Party("", "v3"), Party("", "v3"));
  Check(hub.kind == K::kWrite && hub.owner == ConfigOwner{"", "v3"}, "a Hub with no account is moved to by its vault");

  Section("the Move: a party that changed under the dialog writes nothing");
  Check(CheckMove(named, first, named, Party("c", "v2")).kind == K::kPartyChanged, "another account is open now");
  Check(CheckMove(named, first, named, Party("b", "v9")).kind == K::kPartyChanged, "another vault is open now");
  Check(CheckMove(named, first, named, Party("", "v2")).kind == K::kPartyChanged, "the account left");
  Check(CheckMove(named, first, Party("c", "v2"), Party("b", "v2")).kind == K::kPartyChanged, "the host judged another party since the dialog was drawn");
  Check(CheckMove(named, first, Party("b", "v9"), Party("b", "v2")).kind == K::kPartyChanged, "the host's party has another vault");

  Section("the Move: nothing to move when nothing is paused");
  const ConfigOwnerRead running[] = {Owned("b", "v2"), Owned("b", "v1"), Owned("", "v2"), Absent()};  // same, same account new vault, empty account, no link
  for (const ConfigOwnerRead& stored : running) {
    Check(CheckMove(named, stored, named, named).kind == K::kPartyChanged, "not paused: no question to answer");
  }
  Check(CheckMove(Party("b", ""), first, Party("b", ""), Party("b", "v2")).kind == K::kPartyChanged, "a party with no vault cannot own a link");
  Check(CheckMove(named, first, named, named).owner == ConfigOwner{"b", "v2"} && CheckMove(named, Owned("b", "v2"), named, named).owner == ConfigOwner(),
        "a refused Move names no owner");

  // Finding 6 of the second review: a link that a later Crescent wrote while the dialog was open. The card was drawn from a malformed link (a button), the stored value
  // is now `v: 2`; the fresh read keeps "newer" and the Move writes nothing. A malformed link, with no "newer", is moved as before.
  Section("the Move: a link written by a newer Crescent is never written over");
  Check(CheckMove(named, Unreadable(/*newer=*/true), named, named).kind == K::kPartyChanged, "newer: nothing is written, whatever else is right");
  Check(CheckMove(named, Unreadable(/*newer=*/true), named, named).owner == ConfigOwner(), "and no owner is named");
  Check(CheckMove(named, Unreadable(/*newer=*/false), named, named).kind == K::kWrite, "a malformed one, in the same position, is moved");
  for (const ConfigParty& open : {Party("b", "v2"), Party("b", ""), Party("c", "v7")}) {
    Check(CheckMove(named, Unreadable(true), named, open).kind == K::kPartyChanged, "newer: no party makes it writable");
  }
}

void Pin() {
  Section("the vault pin");
  const std::string pinned = PinToVault("{\"command\":{\"ops\":[]}}", "v1");
  const Json parsed = ParseJson(pinned);
  const Json* vault = parsed.Get("vault");
  Check(vault && vault->is_string() && vault->as_string() == "v1", "the vault is added");
  Check(parsed.Get("command") && parsed.Get("command")->is_object(), "the command is kept");
  Check(PinToVault("{}", "v1") == "{\"vault\":\"v1\"}", "the records question is just the vault");
  Check(PinToVault("", "v1") == "{\"vault\":\"v1\"}", "an empty argument text is an empty object");
  Check(PinToVault("{\"vault\":\"other\",\"x\":1}", "v1") == "{\"vault\":\"v1\",\"x\":1}", "a vault already in the arguments is replaced, not trusted");
  Check(PinToVault("[1]", "v1").empty(), "arguments that are not an object");
  Check(PinToVault("not json", "v1").empty(), "arguments that are not JSON");
  Check(PinToVault("{}", "").empty(), "no vault to pin to");
}

}  // namespace

int main() {
  Judgement();
  Refresh();
  Same();
  Adopting();
  Moving();
  Pin();
  if (g_failures) {
    std::fprintf(stderr, "%d of %d checks failed\n", g_failures, g_checks);
    return 1;
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return 0;
}
