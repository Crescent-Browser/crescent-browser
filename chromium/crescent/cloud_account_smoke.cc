// Copyright 2026 Crescent Authors. MIT License.
// Crescent Cloud device sign-in: the polling state machine, response parsing,
// the accounts-origin override and token storage. Runs without a browser.
#include <algorithm>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "base/check.h"
#include "base/check_op.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/time/time.h"
#include "base/values.h"
#include "build/build_config.h"
#include "components/os_crypt/async/browser/test_utils.h"
#include "crescent/cloud_account_policy.h"
#include "crescent/cloud_endpoints.h"
#include "crescent/cloud_session_store.h"
#include "crescent/cloud_social_auth_page.h"
#include "crescent/keychain_test_encryptors.h"
#include "crescent/mac_sync_policy.h"
#include "crescent/replica_slots.h"
#include "url/gurl.h"

#if BUILDFLAG(IS_POSIX)
#include <unistd.h>
#endif

namespace {

using crescent::cloud::DeviceFlow;
using crescent::cloud::Failure;
using crescent::cloud::PollOutcome;
using State = DeviceFlow::State;

const base::TimeTicks kStart = base::TimeTicks() + base::Hours(1);

// A flow that has its code: 600 s to live, polling every 5 s.
DeviceFlow Waiting(base::TimeDelta interval = base::Seconds(5)) {
  DeviceFlow flow;
  flow.BeginRequest();
  CHECK(flow.state() == State::kRequestingCode);
  flow.CodeReceived(kStart, base::Seconds(600), interval);
  CHECK(flow.state() == State::kWaiting);
  return flow;
}

void Classification() {
  using crescent::cloud::ClassifyTokenResponse;
  CHECK(ClassifyTokenResponse(400, "authorization_pending", false) == PollOutcome::kPending);
  CHECK(ClassifyTokenResponse(400, "slow_down", false) == PollOutcome::kSlowDown);
  CHECK(ClassifyTokenResponse(400, "access_denied", false) == PollOutcome::kDenied);
  CHECK(ClassifyTokenResponse(400, "expired_token", false) == PollOutcome::kExpired);
  CHECK(ClassifyTokenResponse(400, "invalid_grant", false) == PollOutcome::kInvalidGrant);
  CHECK(ClassifyTokenResponse(400, "invalid_client", false) == PollOutcome::kInvalidGrant);
  CHECK(ClassifyTokenResponse(429, "", false) == PollOutcome::kRateLimited);
  CHECK(ClassifyTokenResponse(0, "", false) == PollOutcome::kOffline);
  CHECK(ClassifyTokenResponse(503, "", false) == PollOutcome::kServerError);
  CHECK(ClassifyTokenResponse(400, "something_new", false) == PollOutcome::kServerError);
  CHECK(ClassifyTokenResponse(200, "", true) == PollOutcome::kApproved);
  // A 200 without a usable token is not approval.
  CHECK(ClassifyTokenResponse(200, "", false) == PollOutcome::kServerError);
  std::cout << "TOKEN_RESPONSE_CLASSIFICATION_PASS\n";
}

// The page the loopback returns after the provider redirects back.
void NativeSocialCompletionPage() {
  using crescent::cloud::SocialAuthPageBody;
  using crescent::cloud::SocialAuthPageContentSecurityPolicy;
  using crescent::cloud::SocialAuthPageKind;
  using crescent::cloud::SocialAuthPageKindFor;
  using crescent::cloud::kSocialAuthPageScript;
  using crescent::cloud::kSocialAuthPageStyle;

  // The same strings ParseNativeLoopbackRequest produces pick the variant.
  CHECK(SocialAuthPageKindFor("") == SocialAuthPageKind::kSignedIn);
  CHECK(SocialAuthPageKindFor("cancelled") == SocialAuthPageKind::kCancelled);
  CHECK(SocialAuthPageKindFor("unverified") == SocialAuthPageKind::kUnverified);
  CHECK(SocialAuthPageKindFor("failed") == SocialAuthPageKind::kFailed);
  CHECK(SocialAuthPageKindFor("anything else") == SocialAuthPageKind::kFailed);

  // The policy allows exactly the page's one style and one script, nothing else.
  const std::string csp = SocialAuthPageContentSecurityPolicy();
  CHECK(csp.starts_with("default-src 'none'; frame-ancestors 'none'; style-src 'sha256-"));
  CHECK(csp.find("unsafe-") == std::string::npos);
  CHECK(csp.find("http") == std::string::npos);
  CHECK(csp.find("script-src 'sha256-") != std::string::npos);
  // Four quoted sources in all: 'none' twice (default-src, frame-ancestors) and the two hashes.
  CHECK_EQ(std::count(csp.begin(), csp.end(), '\''), 8);
  CHECK_EQ(std::count(csp.begin(), csp.end(), ';'), 3);

  const std::string text = std::string(R"(You can close this window now and return to Crescent Browser.)");
  for (auto kind : {SocialAuthPageKind::kSignedIn, SocialAuthPageKind::kCancelled,
                    SocialAuthPageKind::kUnverified, SocialAuthPageKind::kFailed}) {
    const std::string page = SocialAuthPageBody(kind);
    // The hashed text is in the page exactly once, between its tags.
    CHECK(page.find("<style>" + std::string(kSocialAuthPageStyle) + "</style>") != std::string::npos);
    CHECK(page.find("<script>" + std::string(kSocialAuthPageScript) + "</script>") != std::string::npos);
    // No inline script besides the hashed one, no handlers, and nothing that fetches.
    CHECK_EQ(page.find("<script", page.find("</script>")), std::string::npos);
    for (std::string_view banned : {"src=", "href=", "onload", "onclick", "@import", "url(", "http", "<link", "<img", "<iframe", "<form"}) {
      CHECK(page.find(banned) == std::string::npos);
    }
    CHECK(page.find("<title>Crescent Browser</title>") != std::string::npos);
    CHECK(page.size() < 16 * 1024);
  }
  const std::string ok = SocialAuthPageBody(SocialAuthPageKind::kSignedIn);
  CHECK(ok.find(text) != std::string::npos);
  CHECK(ok.find("signed in") != std::string::npos);
  CHECK(ok.find("class=\"warn\"") == std::string::npos);
  // A failure never claims the sign-in worked and never says "signed in" as a fact.
  for (auto kind : {SocialAuthPageKind::kCancelled, SocialAuthPageKind::kUnverified,
                    SocialAuthPageKind::kFailed}) {
    const std::string page = SocialAuthPageBody(kind);
    CHECK(page.find("class=\"warn\"") != std::string::npos);
    CHECK(page.find("You\xE2\x80\x99re signed in") == std::string::npos);
    CHECK(page.find("close this window") != std::string::npos);
  }
  // Reduced motion removes every animation but the short fade.
  CHECK(kSocialAuthPageStyle.find("prefers-reduced-motion:reduce") != std::string_view::npos);
  std::cout << "NATIVE_SOCIAL_COMPLETION_PAGE_PASS\n";
}

// When this Mac's saved client replica is judged stale, whose it is, and the reasons shown for a refused claim.
void StaleReplicaRules() {
  using crescent::cloud::ClassifySetupConflict;
  using crescent::cloud::ConflictFacts;
  using crescent::cloud::MustRetireOldHubToJoin;
  using crescent::cloud::ReplicaIsStale;
  using crescent::cloud::ReplicaMakesThisAccountAClient;
  using crescent::cloud::ReplicaOwner;
  using crescent::cloud::SetupConflict;
  using crescent::cloud::SetupConflictName;
  const std::string mine = "11111111-1111-4111-8111-111111111111";
  const std::string other = "22222222-2222-4222-8222-222222222222";
  const ReplicaOwner me = ReplicaOwner::kThisAccount;
  // The account no longer has a Hub, or a different one, and THIS account saved the replica: it is dead.
  CHECK(ReplicaIsStale("none", "", mine, 1, me));
  CHECK(ReplicaIsStale("client", other, mine, 1, me));
  CHECK(ReplicaIsStale("host", other, mine, 1, me));
  // The registered Hub is the one this Mac joined: live, finished or not.
  CHECK(!ReplicaIsStale("client", mine, mine, 1, me));
  // Nothing saved, nothing to forget.
  CHECK(!ReplicaIsStale("none", "", "", 1, ReplicaOwner::kNone));
  CHECK(!ReplicaIsStale("client", other, "", 1, me));
  // No relationship in the answer is not evidence of a different one.
  CHECK(!ReplicaIsStale("client", "", mine, 1, me));
  CHECK(!ReplicaIsStale("host", "", mine, 1, me));
  // The replica is browser-wide: with several Profiles signed in, another account may own it.
  CHECK(!ReplicaIsStale("none", "", mine, 2, me));
  CHECK(!ReplicaIsStale("client", other, mine, 2, me));
  CHECK(!ReplicaIsStale("none", "", mine, 0, me));
  // ACCOUNT SWITCH: a replica another account saved, or one nobody can be shown to own, is never judged by this account's answer, whatever it says.
  for (const ReplicaOwner not_mine : {ReplicaOwner::kAnotherAccount, ReplicaOwner::kUnknown}) {
    CHECK(!ReplicaIsStale("none", "", mine, 1, not_mine));
    CHECK(!ReplicaIsStale("client", other, mine, 1, not_mine));
    CHECK(!ReplicaIsStale("host", other, mine, 1, not_mine));
  }

  // Another account's pairing, or one nobody can name, does not make this account a joining Mac; only its own does. (How each is found: ReplicaSlotRules.)
  CHECK(ReplicaMakesThisAccountAClient(me));
  CHECK(!ReplicaMakesThisAccountAClient(ReplicaOwner::kUnknown));
  CHECK(!ReplicaMakesThisAccountAClient(ReplicaOwner::kAnotherAccount));
  CHECK(!ReplicaMakesThisAccountAClient(ReplicaOwner::kNone));

  // A Mac that hosts the account's Hub, whose Hub is not running, restarts it by itself only when setup is finished and onboarding is still open.
  using crescent::cloud::ShouldResumeFinishedHub;
  CHECK(ShouldResumeFinishedHub(/*hub_off=*/true, /*server_ready=*/true, /*server_initialized=*/false, /*onboarding_completed=*/false));
  CHECK(ShouldResumeFinishedHub(true, false, true, false));
  CHECK(!ShouldResumeFinishedHub(true, false, false, false));  // the kit was never confirmed: "Start my Personal Hub" stays an explicit choice (with Undo)
  CHECK(!ShouldResumeFinishedHub(false, true, true, false));   // already starting, running or failed: nothing to start (a failed start waits for Try again)
  CHECK(!ShouldResumeFinishedHub(true, true, true, true));      // after onboarding the person's own Phone sync switch decides

  const auto classify = [](int signed_in, bool saved, std::string_view phase = "", bool leftover = false, bool other_pairing = false, bool other_hub = false) {
    ConflictFacts facts;
    facts.signed_in_count = signed_in;
    facts.replica_saved = saved;
    facts.other_pairing_here = other_pairing;
    facts.hub_of_another_account = other_hub;
    facts.join_phase = phase;
    facts.leftover_client_data = leftover;
    return ClassifySetupConflict(facts);
  };
  CHECK(classify(2, false) == SetupConflict::kProfiles);
  CHECK(classify(2, true, "", false, true, true) == SetupConflict::kProfiles);
  CHECK(classify(1, true) == SetupConflict::kRelationship);
  CHECK(classify(1, true, "relationshipMismatch") == SetupConflict::kRelationship);
  CHECK(classify(1, true, "revoked") == SetupConflict::kRevoked);
  for (const char* phase : {"paused", "blocked", "unavailable"}) CHECK(classify(1, true, phase) == SetupConflict::kConnection);
  // Another account's pairing on this Mac refuses a claim to host (a Mac is a Hub or a joining Mac), with its own reason; this account's own saved pairing comes first.
  CHECK(classify(1, false, "", false, true) == SetupConflict::kOtherAccount);
  CHECK(classify(1, true, "", false, true) == SetupConflict::kRelationship);
  // The Hub on this Mac is another account's: joining is refused with its own reason, ahead of another pairing's.
  CHECK(classify(1, false, "", false, true, true) == SetupConflict::kOtherHub);
  CHECK(classify(1, false, "", false, false, true) == SetupConflict::kOtherHub);
  CHECK(classify(1, false, "", true) == SetupConflict::kLeftover);
  CHECK(classify(1, false) == SetupConflict::kOther);
  CHECK_EQ(SetupConflictName(SetupConflict::kProfiles), "profiles");
  CHECK_EQ(SetupConflictName(SetupConflict::kOtherAccount), "otherAccount");
  CHECK_EQ(SetupConflictName(SetupConflict::kOtherHub), "otherHub");
  CHECK_EQ(SetupConflictName(SetupConflict::kRelationship), "relationship");
  CHECK_EQ(SetupConflictName(SetupConflict::kRevoked), "revoked");
  CHECK_EQ(SetupConflictName(SetupConflict::kConnection), "connection");
  CHECK_EQ(SetupConflictName(SetupConflict::kLeftover), "leftover");
  CHECK_EQ(SetupConflictName(SetupConflict::kOther), "other");

  // A Hub of this Mac's own from before blocks joining the account's Hub elsewhere until the person retires it; never for the account's own host, and a saved connection is a different refusal.
  CHECK(MustRetireOldHubToJoin(true, false, false));
  CHECK(!MustRetireOldHubToJoin(true, false, false, /*hub_of_another_account=*/true));  // never offered to retire another account's Hub
  CHECK(!MustRetireOldHubToJoin(false, false, false));
  CHECK(!MustRetireOldHubToJoin(true, true, false));
  CHECK(!MustRetireOldHubToJoin(true, false, true));
  std::cout << "STALE_REPLICA_RULES_PASS\n";
}

// One pairing per account: where each is kept, which one an account sees, how the pairing from before slots moves, and what a Hub of another account blocks.
void ReplicaSlotRules() {
  using namespace crescent::cloud;
  const std::string hub_a = "11111111-1111-4111-8111-111111111111";
  const std::string hub_b = "22222222-2222-4222-8222-222222222222";
  const std::string hub_c = "33333333-3333-4333-8333-333333333333";
  // The slot key is the account's id, written so that no id can name another folder.
  CHECK_EQ(ReplicaSlotKey("acct-a_1"), "acct-a_1");
  CHECK_EQ(ReplicaSlotKey(""), "");
  CHECK_EQ(ReplicaSlotKey("../x"), "~2E~2E~2Fx");
  CHECK_EQ(ReplicaSlotKey("a b"), "a~20b");
  CHECK_EQ(ReplicaSlotKey("a/b").find('/'), std::string::npos);
  CHECK_NE(ReplicaSlotKey("a~b"), ReplicaSlotKey("a_b"));  // injective: "~" is never written as itself
  CHECK_EQ(ReplicaSlotKey(std::string(80, '.')), "");       // too long once encoded: it names no folder
  // And back: what a saved slot says of whose it is (synced_accounts.h).
  for (const std::string_view id : {"acct-a_1", "../x", "a b", "a~b", "user@example|7"}) CHECK_EQ(AccountOfSlotKey(ReplicaSlotKey(id)), id);
  CHECK(AccountOfSlotKey("").empty() && AccountOfSlotKey("~").empty() && AccountOfSlotKey("~2").empty() && AccountOfSlotKey("~zz").empty() && AccountOfSlotKey("a b").empty() && AccountOfSlotKey("~61").empty());
  CHECK_EQ(ReplicaSlotFolder("acct-a"), "Crescent Sync Client acct-a");
  CHECK_EQ(ReplicaSlotFolder(""), "");
  CHECK(IsClientFolderName("Crescent Sync Client") && IsClientFolderName("Crescent Sync Client acct-a"));
  CHECK(!IsClientFolderName("Crescent Sync") && !IsClientFolderName("Crescent Sync Client ") && !IsClientFolderName("Crescent Sync Clients") && !IsClientFolderName("Crescent Retired Hub x"));
  CHECK_NE(ReplicaSlotFolder(ReplicaSlotKey("acct-a")), ReplicaSlotFolder(ReplicaSlotKey("acct-b")));
  // A pairing the Hub ended is set aside under a name that is no client folder's: it must never count as a pairing here (BlocksHosting) or block the join that follows.
  CHECK(!IsClientFolderName(RetiredClientFolder("20261206-120000")) && !IsClientFolderName(RetiredClientFolder("20261206-120000") + "-2"));
  CHECK_EQ(RetiredClientFolder("20261206-120000"), "Crescent Retired Client 20261206-120000");

  // Records: written whole, read back, one account's never reads as another's.
  base::DictValue slots;
  ReplicaSlot a{.key = "acct-a", .folder = ReplicaSlotFolder("acct-a"), .relationship = hub_a, .joined = hub_a, .reached = 1700000000};
  ReplicaSlot b{.key = "acct-b", .folder = ReplicaSlotFolder("acct-b"), .relationship = hub_b};
  slots = WriteSlot(std::move(slots), a);
  slots = WriteSlot(std::move(slots), b);
  const auto read_a = ReadSlot(slots, "acct-a");
  CHECK(read_a && read_a->relationship == hub_a && read_a->joined == hub_a && read_a->folder == a.folder && read_a->reached == 1700000000);
  CHECK(SlotJoined(*read_a));
  const auto read_b = ReadSlot(slots, "acct-b");
  CHECK(read_b && read_b->relationship == hub_b && read_b->joined.empty() && !SlotJoined(*read_b));
  CHECK(!ReadSlot(slots, "acct-c") && !ReadSlot(slots, ""));
  // A record whose folder is not a client folder is not a slot (it could name any folder of the user data folder).
  base::DictValue hostile = WriteSlot({}, ReplicaSlot{.key = "x", .folder = "../Default", .relationship = hub_a});
  CHECK(!ReadSlot(hostile, "x"));
  hostile = WriteSlot({}, ReplicaSlot{.key = "x", .folder = "Crescent Sync", .relationship = hub_a});
  CHECK(!ReadSlot(hostile, "x"));
  // Another account's slot is untouched by dropping this one.
  const base::DictValue without_a = DropSlot(slots.Clone(), "acct-a");
  CHECK(!ReadSlot(without_a, "acct-a") && ReadSlot(without_a, "acct-b"));

  // Which pairing an account sees. Its own slot first; another account's is never its own.
  const LegacyReplica none;
  CHECK(FindAccountSlot(slots, none, "acct-a", "").kind == SlotKind::kOwn);
  CHECK(FindAccountSlot(slots, none, "acct-a", "").slot.relationship == hub_a);
  CHECK(FindAccountSlot(slots, none, "acct-b", "").slot.relationship == hub_b);
  CHECK(FindAccountSlot(slots, none, "acct-c", "").kind == SlotKind::kNone);
  CHECK(FindAccountSlot(slots, none, "", "").kind == SlotKind::kNone);
  // The pairing from before slots: recorded as an account's -> theirs; another's -> foreign; nobody's -> theirs only when their own answers show its Hub.
  const LegacyReplica owned_by_a{hub_c, "acct-a", hub_c};
  CHECK(FindAccountSlot({}, owned_by_a, "acct-a", "").kind == SlotKind::kLegacyOwn);
  CHECK(FindAccountSlot({}, owned_by_a, "acct-a", "").slot.folder == "Crescent Sync Client");  // it is not moved: only its record is
  CHECK(FindAccountSlot({}, owned_by_a, "acct-a", "").slot.key == "acct-a" && SlotJoined(FindAccountSlot({}, owned_by_a, "acct-a", "").slot));
  CHECK(FindAccountSlot({}, owned_by_a, "acct-b", hub_c).kind == SlotKind::kLegacyForeign);  // another account's answer, even naming that Hub, is not proof it is theirs
  CHECK(FindAccountSlot({}, owned_by_a, "", "").kind == SlotKind::kLegacyForeign);
  const LegacyReplica nobodys{hub_c, "", ""};
  CHECK(FindAccountSlot({}, nobodys, "acct-a", "").kind == SlotKind::kLegacyUnproven);
  CHECK(FindAccountSlot({}, nobodys, "acct-a", hub_b).kind == SlotKind::kLegacyUnproven);
  CHECK(FindAccountSlot({}, nobodys, "acct-a", hub_c).kind == SlotKind::kLegacyAdoptable);            // the account's registered Hub is that pairing's Hub
  CHECK(FindAccountSlot({}, nobodys, "acct-a", hub_b, hub_c).kind == SlotKind::kLegacyAdoptable);     // ... or the Hub this session saved
  CHECK(FindAccountSlot({}, nobodys, "", hub_c).kind == SlotKind::kLegacyUnproven);                    // no account id yet: shown to be nobody's
  // Its own slot wins over the legacy record (a move that did not finish clearing the old prefs).
  CHECK(FindAccountSlot(slots, owned_by_a, "acct-a", "").kind == SlotKind::kOwn);
  CHECK(IsMine(SlotKind::kOwn) && IsMine(SlotKind::kLegacyOwn) && IsMine(SlotKind::kLegacyAdoptable));
  CHECK(!IsMine(SlotKind::kNone) && !IsMine(SlotKind::kLegacyForeign) && !IsMine(SlotKind::kLegacyUnproven));
  CHECK(OwnerOfSlot(SlotKind::kOwn) == ReplicaOwner::kThisAccount && OwnerOfSlot(SlotKind::kLegacyAdoptable) == ReplicaOwner::kThisAccount);
  CHECK(OwnerOfSlot(SlotKind::kLegacyForeign) == ReplicaOwner::kAnotherAccount && OwnerOfSlot(SlotKind::kLegacyUnproven) == ReplicaOwner::kUnknown && OwnerOfSlot(SlotKind::kNone) == ReplicaOwner::kNone);

  // Moving the legacy pairing into its owner's slot keeps its folder, its Hub and its joined mark, and never touches another slot.
  CHECK(FindAccountSlot(slots, nobodys, "acct-c", hub_b).kind == SlotKind::kLegacyUnproven);  // another Hub's answer shows nothing: nothing moves
  const ReplicaSlot adopted = FindAccountSlot({}, LegacyReplica{hub_c, "", hub_c}, "acct-c", hub_c).slot;
  CHECK(adopted.key == "acct-c" && adopted.folder == "Crescent Sync Client" && adopted.relationship == hub_c && SlotJoined(adopted));
  const base::DictValue after_move = MoveLegacyIntoSlot(slots.Clone(), adopted);
  CHECK(ReadSlot(after_move, "acct-c") && ReadSlot(after_move, "acct-a") && ReadSlot(after_move, "acct-b"));
  CHECK(ReadSlot(after_move, "acct-a")->relationship == hub_a && ReadSlot(after_move, "acct-b")->relationship == hub_b);
  CHECK(MoveLegacyIntoSlot(slots.Clone(), ReplicaSlot{}).size() == slots.size());  // a slot without a key is never written
  // After the move the account finds it as its own slot, and the old record no longer matters to it.
  CHECK(FindAccountSlot(after_move, LegacyReplica{hub_c, "", hub_c}, "acct-c", "").kind == SlotKind::kOwn);

  // Another account's pairing on this Mac (a client folder of someone else's) means this account cannot host a Hub here.
  CHECK(OtherPairingHere(slots, none, "acct-c", ""));                       // a and b are paired here
  CHECK(OtherPairingHere(slots, none, "acct-a", ""));                       // b is paired here
  CHECK(!OtherPairingHere(DropSlot(slots.Clone(), "acct-b"), none, "acct-a", ""));  // only a's own: nobody else's
  CHECK(!OtherPairingHere({}, none, "acct-a", ""));
  CHECK(OtherPairingHere({}, owned_by_a, "acct-b", ""));                    // the legacy pairing is a's
  CHECK(!OtherPairingHere({}, owned_by_a, "acct-a", ""));
  CHECK(OtherPairingHere({}, nobodys, "acct-a", hub_b));                    // nobody can say whose it is: hosting waits (never deleted on a guess)
  CHECK(!OtherPairingHere({}, nobodys, "acct-a", hub_c));                   // it is shown to be this account's own

  // Another account's pairing does not keep this account from its own library on Crescent Cloud; it does keep it from making one out of what is here, until its own pairing has joined.
  CHECK(!crescent::cloud::OtherPairingRefusesCloud(true, false, false));
  CHECK(crescent::cloud::OtherPairingRefusesCloud(true, true, false));
  CHECK(!crescent::cloud::OtherPairingRefusesCloud(true, true, true));
  CHECK(!crescent::cloud::OtherPairingRefusesCloud(false, true, false));

  // A Hub of another account: only an owner that is recorded and differs counts; an old Hub with no recorded owner is treated as before.
  CHECK(HubOwnerIsAnotherAccount("acct-a", "acct-b"));
  CHECK(!HubOwnerIsAnotherAccount("acct-a", "acct-a"));
  CHECK(!HubOwnerIsAnotherAccount("", "acct-b"));
  CHECK(!HubOwnerIsAnotherAccount("acct-a", ""));

  // The last time the Hub answered is written at most once a minute.
  CHECK(ShouldWriteReached(0, 1700000000));
  CHECK(!ShouldWriteReached(1700000000, 1700000030));
  CHECK(ShouldWriteReached(1700000000, 1700000060));
  CHECK(!ShouldWriteReached(0, 0));
  std::cout << "REPLICA_SLOT_RULES_PASS\n";
}

// "This Mac has joined its Hub": the first full pull is done, and a saved mark names the saved replica.
void JoinedRules() {
  using crescent::cloud::ReplicaFirstPullDone;
  using crescent::cloud::ReplicaJoined;
  const std::string mine = "11111111-1111-4111-8111-111111111111";
  const std::string other = "22222222-2222-4222-8222-222222222222";
  // Out of the first bootstrap, with the vault: joined. Pairing, the bootstrap itself, no vault, an idle or blocked replica: not.
  for (const char* phase : {"selectProfile", "projectProfile", "profileMissing", "ready"}) CHECK(ReplicaFirstPullDone(phase, true));
  for (const char* phase : {"pairing", "bootstrap", "idle", "blocked", "revoked", "hostData", ""}) CHECK(!ReplicaFirstPullDone(phase, true));
  CHECK(!ReplicaFirstPullDone("ready", false));
  // The mark is for one relationship: it never says an unmarked, cleared or different replica has joined.
  CHECK(ReplicaJoined(mine, mine));
  CHECK(!ReplicaJoined(mine, ""));
  CHECK(!ReplicaJoined(mine, other));
  CHECK(!ReplicaJoined("", mine));
  CHECK(!ReplicaJoined("", ""));
  // The mark is written for the replica this run joins for, once, when the first pull is done.
  using crescent::cloud::ShouldRecordJoined;
  CHECK(ShouldRecordJoined(mine, mine, "", "ready", true));
  CHECK(ShouldRecordJoined(mine, mine, other, "selectProfile", true));  // a mark for another relationship is replaced
  CHECK(!ShouldRecordJoined(mine, mine, mine, "ready", true));  // already written
  CHECK(!ShouldRecordJoined(mine, mine, "", "bootstrap", true));
  CHECK(!ShouldRecordJoined(mine, mine, "", "pairing", true));
  CHECK(!ShouldRecordJoined(mine, mine, "", "ready", false));
  CHECK(!ShouldRecordJoined(mine, other, "", "ready", true));  // this run is not for the saved replica
  CHECK(!ShouldRecordJoined(mine, "", "", "ready", true));
  CHECK(!ShouldRecordJoined("", "", "", "ready", true));
  std::cout << "REPLICA_JOINED_RULES_PASS\n";
}

void NativeSocialSignIn() {
  using crescent::cloud::ParseNativeAuthorizationURL;
  using crescent::cloud::ParseNativeLoopbackRequest;
  using crescent::cloud::ParseNativeSocialProviders;
  using crescent::cloud::SocialAuthBrowserForBundle;
  using crescent::cloud::SocialAuthBrowserTarget;

  for (auto id : {"com.crescentbrowser.macos", "com.crescentbrowser.macos.dev",
                  "com.crescentbrowser.macos.qa", "com.crescentbrowser.macos.qa.run1"}) {
    CHECK(SocialAuthBrowserForBundle(id) == SocialAuthBrowserTarget::kCrescent);
  }
  CHECK(SocialAuthBrowserForBundle("company.thebrowser.Browser") == SocialAuthBrowserTarget::kArc);
  for (auto id : {"", "com.apple.Safari", "com.google.Chrome", "company.thebrowser.dia",
                  "com.crescentbrowser.ios", "com.crescentbrowser.macos.qanon"}) {
    CHECK(SocialAuthBrowserForBundle(id) == SocialAuthBrowserTarget::kSystem);
  }

  CHECK(ParseNativeSocialProviders(R"({"providers":["google"]})").empty());
  CHECK(ParseNativeSocialProviders(R"({"nativeOAuth":true,"providers":["google"]})").empty());
  CHECK(ParseNativeSocialProviders(R"({"nativeOAuthLoopback":"true","providers":["google"]})").empty());
  const auto providers = ParseNativeSocialProviders(
      R"({"nativeOAuthLoopback":true,"providers":["apple","Apple","google",12,"google","microsoft","other"]})");
  CHECK(providers == (std::vector<std::string>{"apple", "google", "microsoft"}));

  // Settings > Account shows the same sign-in options as Welcome (2026-12-06): only the providers the service offers, always Apple, Google, Microsoft in that order.
  using crescent::cloud::OrderedSocialProviders;
  using crescent::cloud::SocialAuthBrowserLaunch;
  using crescent::cloud::SocialButtonText;
  using crescent::cloud::SocialProgressText;
  using crescent::cloud::SocialResultText;
  using crescent::cloud::SocialWaitingText;
  CHECK((OrderedSocialProviders({"microsoft", "google", "apple"}) == std::vector<std::string>{"apple", "google", "microsoft"}));
  CHECK((OrderedSocialProviders({"microsoft", "google"}) == std::vector<std::string>{"google", "microsoft"}));
  CHECK((OrderedSocialProviders({"google", "google", "github", "Apple"}) == std::vector<std::string>{"google"}));
  CHECK(OrderedSocialProviders({}).empty());
  CHECK_EQ(SocialButtonText("apple"), "Continue with Apple");
  CHECK_EQ(SocialButtonText("google"), "Continue with Google");
  CHECK_EQ(SocialButtonText("microsoft"), "Continue with Microsoft");
  CHECK_EQ(SocialWaitingText("google"), "Finish signing in with Google in the window that opens.");
  CHECK_EQ(SocialProgressText("google", SocialAuthBrowserLaunch::kLittleCrescent), "Finish signing in with Google in Little Crescent.");
  CHECK_EQ(SocialProgressText("apple", SocialAuthBrowserLaunch::kDefaultBrowser), "Finish signing in with Apple in your default browser.");
  CHECK_EQ(SocialProgressText("microsoft", SocialAuthBrowserLaunch::kArcDefault), "Finish signing in with Microsoft in Arc.");
  CHECK_EQ(SocialProgressText("google", SocialAuthBrowserLaunch::kArcUnconfirmed),
           "Check Arc for the Google sign-in window. If it didn’t open, cancel and try again.");
  CHECK_EQ(SocialProgressText("google", SocialAuthBrowserLaunch::kFailed), SocialWaitingText("google"));
  CHECK(SocialResultText("signedIn").empty());
  CHECK_EQ(SocialResultText("cancelled"), "Sign-in cancelled.");
  CHECK_EQ(SocialResultText("expired"), "The sign-in window expired. Start sign-in again.");
  CHECK_EQ(SocialResultText("failed"), SocialResultText("something the service never says"));
  for (auto key : {"cancelled", "unverified", "expired", "unavailable", "browserOpenFailed", "busy", "offline", "rateLimited", "failed"}) {
    CHECK(!SocialResultText(key).empty());
    CHECK(SocialResultText(key).find("DEVICE_REVOKED") == std::string_view::npos);  // never a raw code
  }

  const GURL origin("https://accounts.crescentbrowser.com/");
  const std::string authorize = "api/auth/native/authorize?request=ZYXWVUTSRQPONMLKJIHGFEDCBA";
  const auto authorization = [&](std::string url) {
    return ParseNativeAuthorizationURL("{\"authorization_url\":\"" + url + "\"}", origin);
  };
  CHECK_EQ(authorization(origin.spec() + authorize), origin.Resolve(authorize));
  CHECK(!authorization("https://accounts-dev.crescentbrowser.com/" + authorize).is_valid());
  CHECK(!authorization("https://someone@accounts.crescentbrowser.com/" + authorize).is_valid());
  CHECK(!authorization(origin.spec() + authorize + "&redirect_uri=https://example.com").is_valid());

  const std::string state = "ABCDEFGabcdefghijklmnopqrstu-12345678";
  const std::string code = "ZYXWVUTSRQPONMLKJIHGFEDCBA";
  const auto parse_callback = [&](std::string_view target, std::string_view method = "GET",
                                  std::string_view host = "127.0.0.1:32145") {
    return ParseNativeLoopbackRequest(method, host, target, 32145, state);
  };
  const std::string query = "?code=" + code + "&state=" + state;
  const std::string callback = "/oauth/callback" + query;
  const auto success = parse_callback(callback);
  CHECK(success);
  CHECK_EQ(success->code, code);
  CHECK(success->error.empty());
  const auto denied = parse_callback("/oauth/callback?state=" + state + "&error=access_denied");
  CHECK(denied && denied->error == "cancelled");
  const auto pending = parse_callback("/oauth/callback?error=email_not_verified&state=" + state);
  CHECK(pending && pending->error == "unverified");
  const auto failed = parse_callback("/oauth/callback?error=authentication_failed&state=" + state);
  CHECK(failed && failed->error == "failed");
  CHECK(!parse_callback("/oauth/callback?code=" + code + "&state=wrong"));
  CHECK(!parse_callback(callback + "&state=" + state));
  CHECK(!parse_callback(callback + "#fragment"));
  CHECK(!parse_callback("http://127.0.0.1:32145/oauth/callback" + query));
  CHECK(!parse_callback("/oauth/other" + query));
  CHECK(!parse_callback(callback, "POST"));
  CHECK(!parse_callback(callback, "GET", "localhost:32145"));
  CHECK(!parse_callback(callback, "GET", "127.0.0.1:32146"));

  using crescent::cloud::ParseNativeSession;
  const std::string token = "BearerToken0123456789._-";
  const auto session = ParseNativeSession(token,
      R"({"session":{},"user":{"email":"test@example.com","emailVerified":true}})");
  CHECK(session);
  CHECK_EQ(session->token, token);
  CHECK_EQ(session->email, "test@example.com");
  CHECK(!ParseNativeSession(token,
      R"({"session":{},"user":{"email":"test@example.com"}})"));
  CHECK(!ParseNativeSession(token,
      R"({"session":{},"user":{"email":"test@example.com","emailVerified":false}})"));
  CHECK(!ParseNativeSession(token,
      R"({"user":{"email":"test@example.com","emailVerified":true}})"));
  CHECK(!ParseNativeSession("bad\r\n" + token,
      R"({"session":{},"user":{"email":"test@example.com","emailVerified":true}})"));
  std::cout << "NATIVE_SOCIAL_SIGN_IN_PASS\n";
}

void PollingStateMachine() {
  {
    // authorization_pending: keep polling at the interval.
    DeviceFlow flow = Waiting();
    CHECK_EQ(*flow.NextPollDelay(kStart), base::Seconds(5));
    flow.PollResult(PollOutcome::kPending);
    CHECK(flow.state() == State::kWaiting);
    CHECK_EQ(*flow.NextPollDelay(kStart + base::Seconds(5)), base::Seconds(5));
  }
  {
    // slow_down adds 5 s each time and keeps it, capped at 60 s.
    DeviceFlow flow = Waiting();
    flow.PollResult(PollOutcome::kSlowDown);
    CHECK_EQ(flow.interval(), base::Seconds(10));
    flow.PollResult(PollOutcome::kPending);
    CHECK_EQ(*flow.NextPollDelay(kStart), base::Seconds(10));
    flow.PollResult(PollOutcome::kSlowDown);
    CHECK_EQ(*flow.NextPollDelay(kStart), base::Seconds(15));
    for (int i = 0; i < 20; ++i) flow.PollResult(PollOutcome::kSlowDown);
    CHECK_EQ(flow.interval(), DeviceFlow::kMaxInterval);
  }
  {
    // The server's interval is respected, never polled faster than 5 s.
    CHECK_EQ(Waiting(base::Seconds(1)).interval(), base::Seconds(5));
    CHECK_EQ(Waiting(base::Seconds(8)).interval(), base::Seconds(8));
    CHECK_EQ(Waiting(base::Seconds(600)).interval(), base::Seconds(60));
  }
  {
    // Final answers stop polling.
    for (const auto& [outcome, state] :
         std::vector<std::pair<PollOutcome, State>>{{PollOutcome::kDenied, State::kDenied},
                                                    {PollOutcome::kExpired, State::kExpired},
                                                    {PollOutcome::kInvalidGrant, State::kExpired},
                                                    {PollOutcome::kApproved, State::kApproved}}) {
      DeviceFlow flow = Waiting();
      flow.PollResult(outcome);
      CHECK(flow.state() == state);
      CHECK(!flow.NextPollDelay(kStart));
      // Late answers change nothing.
      flow.PollResult(PollOutcome::kPending);
      CHECK(flow.state() == state);
    }
  }
  {
    // Offline and server errors back off (doubling, capped at 60 s) and
    // recover on the next answer.
    DeviceFlow flow = Waiting();
    flow.PollResult(PollOutcome::kOffline);
    CHECK(flow.retrying());
    CHECK_EQ(*flow.NextPollDelay(kStart), base::Seconds(10));
    flow.PollResult(PollOutcome::kServerError);
    CHECK_EQ(*flow.NextPollDelay(kStart), base::Seconds(20));
    flow.PollResult(PollOutcome::kOffline);
    CHECK_EQ(*flow.NextPollDelay(kStart), base::Seconds(40));
    flow.PollResult(PollOutcome::kOffline);
    CHECK_EQ(*flow.NextPollDelay(kStart), base::Seconds(60));
    flow.PollResult(PollOutcome::kOffline);
    CHECK_EQ(*flow.NextPollDelay(kStart), base::Seconds(60));
    flow.PollResult(PollOutcome::kPending);
    CHECK(!flow.retrying());
    CHECK_EQ(*flow.NextPollDelay(kStart), base::Seconds(5));
  }
  {
    // HTTP 429 slows down; three in a row stop with "too many attempts".
    DeviceFlow flow = Waiting();
    flow.PollResult(PollOutcome::kRateLimited);
    flow.PollResult(PollOutcome::kRateLimited);
    CHECK(flow.state() == State::kWaiting);
    CHECK_EQ(flow.interval(), base::Seconds(15));
    flow.PollResult(PollOutcome::kRateLimited);
    CHECK(flow.state() == State::kFailed);
    CHECK(flow.failure() == Failure::kRateLimited);
    CHECK(!flow.NextPollDelay(kStart));
    // An answer in between resets the count.
    DeviceFlow other = Waiting();
    other.PollResult(PollOutcome::kRateLimited);
    other.PollResult(PollOutcome::kRateLimited);
    other.PollResult(PollOutcome::kPending);
    other.PollResult(PollOutcome::kRateLimited);
    CHECK(other.state() == State::kWaiting);
  }
  {
    // No poll after the code expires.
    DeviceFlow flow = Waiting();
    CHECK(flow.NextPollDelay(kStart + base::Seconds(594)));
    CHECK(!flow.NextPollDelay(kStart + base::Seconds(596)));
    CHECK(flow.state() == State::kExpired);
  }
  {
    // Cancel stops polling, while requesting the code or waiting.
    DeviceFlow flow = Waiting();
    flow.Cancel();
    CHECK(flow.state() == State::kCancelled);
    CHECK(!flow.NextPollDelay(kStart));
    flow.PollResult(PollOutcome::kApproved);
    CHECK(flow.state() == State::kCancelled);
    DeviceFlow early;
    early.BeginRequest();
    early.Cancel();
    early.CodeReceived(kStart, base::Seconds(600), base::Seconds(5));
    CHECK(early.state() == State::kCancelled);
    // Cancelling a finished flow changes nothing.
    DeviceFlow done = Waiting();
    done.PollResult(PollOutcome::kDenied);
    done.Cancel();
    CHECK(done.state() == State::kDenied);
  }
  {
    // Starting can fail offline, rate-limited or on the server.
    for (const auto& [status, failure] : std::vector<std::pair<int, Failure>>{
             {0, Failure::kOffline}, {429, Failure::kRateLimited}, {500, Failure::kServer},
             {400, Failure::kServer}}) {
      DeviceFlow flow;
      flow.BeginRequest();
      flow.CodeFailed(crescent::cloud::ClassifyStartFailure(status));
      CHECK(flow.state() == State::kFailed);
      CHECK(flow.failure() == failure);
      CHECK(!crescent::cloud::FlowMessage(flow).empty());
    }
  }
  {
    DeviceFlow flow = Waiting();
    flow.PollResult(PollOutcome::kDenied);
    CHECK(crescent::cloud::FlowMessage(flow) == u"Sign-in was cancelled.");
  }
  std::cout << "DEVICE_FLOW_STATE_MACHINE_PASS\n";
}

void Parsing() {
  using namespace crescent::cloud;
  const GURL origin("https://accounts.crescentbrowser.com/");
  auto code = ParseCodeResponse(
      R"({"device_code":"dc-secret","user_code":"EZA8CNQY",
          "verification_uri":"https://accounts.crescentbrowser.com/device",
          "verification_uri_complete":"https://accounts.crescentbrowser.com/device?user_code=EZA8CNQY",
          "expires_in":600,"interval":5})",
      origin);
  CHECK(code);
  CHECK_EQ(code->device_code, "dc-secret");
  CHECK_EQ(code->page.spec(), "https://accounts.crescentbrowser.com/device?user_code=EZA8CNQY");
  CHECK_EQ(code->expires_in, base::Seconds(600));
  CHECK(DisplayUserCode(code->user_code) == u"EZA8-CNQY");
  // A verification page on another origin is never opened.
  code = ParseCodeResponse(
      R"({"device_code":"d","user_code":"ABCD1234","verification_uri_complete":"https://evil.example/device","expires_in":600})",
      origin);
  CHECK(code);
  CHECK_EQ(code->page.spec(), "https://accounts.crescentbrowser.com/device?user_code=ABCD1234");
  CHECK_EQ(code->interval, base::Seconds(5));
  // Missing or odd fields.
  for (const char* bad : {"", "null", "[]", R"({"user_code":"ABCD1234","expires_in":600})",
                          R"({"device_code":"d","user_code":"AB&C=D","expires_in":600})",
                          R"({"device_code":"d","user_code":"ABCD1234","expires_in":0})"}) {
    CHECK(!ParseCodeResponse(bad, origin));
  }
  CHECK_EQ(ErrorCode(R"({"error":"slow_down"})"), "slow_down");
  CHECK(ErrorCode("not json").empty());
  CHECK_EQ(*ParseAccessToken(R"({"access_token":"tok","token_type":"Bearer","expires_in":2592000})"), "tok");
  CHECK(!ParseAccessToken(R"({"access_token":"tok","token_type":"mac"})"));
  CHECK(!ParseAccessToken(R"({"access_token":"","token_type":"Bearer"})"));
  AccountInfo info;
  CHECK(ParseSession(200, R"({"session":{"id":"s"},"user":{"id":"u","name":"Ada","email":"ada@example.com"}})", &info) ==
        SessionCheck::kSignedIn);
  CHECK_EQ(info.name, "Ada");
  CHECK_EQ(info.email, "ada@example.com");
  CHECK_EQ(info.id, "u");  // the service's account id, what a saved replica's owner is
  // An id that cannot be trusted as an identifier is not kept (the answer still counts as signed in).
  for (const char* bad : {R"("")", R"("has space")", R"("tab\there")"}) {
    AccountInfo odd;
    CHECK(ParseSession(200, std::string(R"({"session":{"id":"s"},"user":{"id":)") + bad + R"(,"name":"A","email":"a@example.com"}})", &odd) == SessionCheck::kSignedIn);
    CHECK(odd.id.empty());
  }
  CHECK(ParseSession(200, "null", &info) == SessionCheck::kSignedOut);
  CHECK(ParseSession(503, "", &info) == SessionCheck::kUnknown);
  CHECK(ParseSession(0, "", &info) == SessionCheck::kUnknown);
  // A refused session ends it; a service that is away, busy or failing does not.
  CHECK(SessionRejected(401));
  CHECK(ParseSession(401, R"({"error":"unauthorized"})", &info) == SessionCheck::kSignedOut);
  for (const int status : {0, 403, 404, 429, 500, 502, 503}) CHECK(!SessionRejected(status));
  CHECK(ParseSession(200, "{}", &info) == SessionCheck::kUnknown);
  // Request bodies carry the client and grant, nothing else.
  CHECK_EQ(CodeRequestBody(), R"({"client_id":"crescent-desktop"})");
  CHECK_EQ(TokenRequestBody("dc"),
           R"({"client_id":"crescent-desktop","device_code":"dc","grant_type":"urn:ietf:params:oauth:grant-type:device_code"})");
  std::cout << "DEVICE_FLOW_PARSING_PASS\n";
}

void Origins() {
  using namespace crescent::cloud;
  CHECK_EQ(AccountsOrigin(std::nullopt).spec(), "https://accounts.crescentbrowser.com/");
  CHECK_EQ(AccountsOrigin("http://localhost:8790").spec(), "http://localhost:8790/");
  CHECK_EQ(AccountsOrigin("https://accounts-dev.crescentbrowser.com").spec(),
           "https://accounts-dev.crescentbrowser.com/");
  // Anything that isn't an accounts endpoint falls back to production.
  for (const char* bad : {"https://evil.example", "http://accounts.crescentbrowser.com",
                          "https://accounts.crescentbrowser.com/path", "http://localhost:8790/?x=1",
                          "https://user:pw@accounts.crescentbrowser.com", "not a url",
                          "file:///etc"}) {
    CHECK(!ParseAccountsOrigin(bad));
    CHECK_EQ(AccountsOrigin(bad).spec(), "https://accounts.crescentbrowser.com/");
  }
  CHECK_EQ(AccountsEndpoint(GURL("http://localhost:8790/"), "device/token").spec(),
           "http://localhost:8790/api/auth/device/token");
  CHECK(IsAccountsEndpoint(GURL("https://accounts.crescentbrowser.com/api/auth/get-session")));
  CHECK(!IsAccountsEndpoint(GURL("https://crescentbrowser.com/")));
  std::cout << "ACCOUNTS_ORIGIN_PASS\n";
}

void Storage() {
  using namespace crescent::cloud;
  const auto email_session = ParseEmailSession(R"({"token":"sessionToken123456","user":{"email":"a@example.test","emailVerified":true,"name":"Alex"}})");
  CHECK(email_session);
  CHECK_EQ(email_session->email, "a@example.test");
  CHECK_EQ(email_session->name, "Alex");
  CHECK(email_session->account_id.empty());
  const auto with_id = ParseEmailSession(R"({"token":"sessionToken123456","user":{"id":"acct-a1","email":"a@example.test","emailVerified":true,"name":"Alex"}})");
  CHECK(with_id);
  CHECK_EQ(with_id->account_id, "acct-a1");
  CHECK(!crescent::cloud::IsValidAccountId(""));
  CHECK(!crescent::cloud::IsValidAccountId("a b"));
  CHECK(!crescent::cloud::IsValidAccountId(std::string(129, 'x')));
  CHECK(crescent::cloud::IsValidAccountId("acct_A-1.x"));
  CHECK(!ParseEmailSession(R"({"token":"sessionToken123456","user":{"email":"a@example.test","emailVerified":false}})"));
  CHECK(!ParseEmailSession(R"({"user":{"email":"a@example.test","emailVerified":true}})"));
  CHECK(!ParseEmailSession(R"({"token":"invalid token with spaces","user":{"email":"a@example.test","emailVerified":true}})"));
  auto encryptor = os_crypt_async::GetTestEncryptorForTesting();
  StoredSession session{"tok-very-secret-123", "Ada", "ada@example.com", "existing-account-replica"};
  session.account_id = "acct-a1";
  auto sealed = SealSession(*encryptor, session);
  CHECK(sealed);
  const std::string bytes(sealed->begin(), sealed->end());
  CHECK(bytes.find("tok-very-secret-123") == std::string::npos);
  CHECK(bytes.find("ada@example.com") == std::string::npos);
  auto opened = OpenSession(*encryptor, *sealed);
  CHECK(opened);
  CHECK_EQ(opened->token, session.token);
  CHECK_EQ(opened->email, session.email);
  CHECK_EQ(opened->relationship, session.relationship);
  CHECK_EQ(opened->account_id, "acct-a1");  // survives sealing, for the account whose pairing this Mac keeps
  // Another key, tampered bytes or no keys at all: nothing comes back.
  CHECK(!OpenSession(*os_crypt_async::GetTestEncryptorForTesting(), *sealed));
  auto tampered = *sealed;
  tampered.back() ^= 0x5a;
  CHECK(!OpenSession(*encryptor, tampered));
  CHECK(!SealSession(*os_crypt_async::GetTestEncryptorWithoutKeysForTesting(), session));
  CHECK(!SealSession(*encryptor, StoredSession{}));
  {
    // A Keychain that refused (Chromium keeps its provider in the key ring with no key, which is not an empty ring) cannot seal a session, so it is kept in memory and the person is
    // told; the same sign-in saved at a later try, once the Keychain allows, is opened by the next launch's own ask of that Keychain. Nothing is ever written in the clear.
    using crescent::keychain_testing::AllowedEncryptor;
    using crescent::keychain_testing::RefusedEncryptor;
    const auto refused = RefusedEncryptor();
    CHECK(!SealSession(*refused, session));
    CHECK(!SealSession(*refused, session));  // and again: a refusal is not remembered as anything else
    const auto saved = SealSession(*AllowedEncryptor(), session);
    CHECK(saved);
    CHECK(OpenSession(*AllowedEncryptor(), *saved));
    CHECK_EQ(OpenSession(*AllowedEncryptor(), *saved)->token, session.token);
    CHECK(!OpenSession(*refused, *saved));  // a launch whose prompt was refused cannot open it, and does not lose it
    CHECK(!OpenSession(*AllowedEncryptor("another"), *saved));
  }
  // A token goes only to the service that issued it. One saved before the issuer was kept is the production service's in a released build, so nobody is signed out by the update; a build
  // somebody made may have saved it from the development service or a local one, into the same file: it goes nowhere.
  const GURL production(kProductionAccountsOrigin), development(kDevelopmentAccountsOrigin), local("http://127.0.0.1:8790"), other("http://127.0.0.1:8791");
  CHECK(opened->origin.empty());
  CHECK(SessionBelongsTo(*opened, production, /*released_build=*/true) && !SessionBelongsTo(*opened, local, true) && !SessionBelongsTo(*opened, development, true));
  CHECK(!SessionBelongsTo(*opened, production, /*released_build=*/false) && !SessionBelongsTo(*opened, development, false) && !SessionBelongsTo(*opened, local, false));
  StoredSession issued = session;
  issued.origin = local.spec();
  const auto issued_sealed = SealSession(*encryptor, issued);
  CHECK(issued_sealed);
  const auto reopened = OpenSession(*encryptor, *issued_sealed);
  CHECK(reopened && reopened->origin == local.spec());
  CHECK(SessionBelongsTo(*reopened, local) && !SessionBelongsTo(*reopened, production) && !SessionBelongsTo(*reopened, other));
  // On disk: its own file, user-only, atomic, removable.
  base::ScopedTempDir dir;
  CHECK(dir.CreateUniqueTempDir());
  const base::FilePath path = SessionFilePath(dir.GetPath(), production);
  CHECK(path.BaseName().value() == FILE_PATH_LITERAL("session"));
  // A service on this computer has a session file and a signed-out mark of its own: neither sees or ends the other's.
  const base::FilePath run = SessionFilePath(dir.GetPath(), local);
  CHECK(run != path && run.DirName() == path.DirName());
  CHECK(WriteSessionFile(path, *sealed) && WriteSessionFile(run, *issued_sealed));
  CHECK(EndSessionFile(run));
  CHECK(!HasSavedSession(run) && HasSavedSession(path) && ReadSessionFile(path));
  CHECK(WriteSessionFile(run, *issued_sealed) && EndSessionFile(path));
  CHECK(HasSavedSession(run) && ReadSessionFile(run));
  CHECK(EndSessionFile(run));
  CHECK(path.DirName().BaseName().value() == FILE_PATH_LITERAL("Crescent Cloud"));
  CHECK(WriteSessionFile(path, *sealed));
#if BUILDFLAG(IS_POSIX)
  int mode = 0;
  CHECK(base::GetPosixFilePermissions(path, &mode));
  CHECK_EQ(mode & 0777, 0600);
#endif
  auto read = ReadSessionFile(path);
  CHECK(read);
  CHECK(*read == *sealed);
  CHECK_EQ(OpenSession(*encryptor, *read)->token, session.token);
  CHECK(HasSavedSession(path));
  CHECK(EndSessionFile(path));
  CHECK(!base::PathExists(path));
  CHECK(!ReadSessionFile(path));
  CHECK(!HasSavedSession(path));
  // Ending what isn't there is done.
  CHECK(EndSessionFile(path));
  std::cout << "SESSION_STORAGE_PASS\n";
}

// Signing out holds across a restart even when the saved session can't be deleted.
void SigningOut() {
  using namespace crescent::cloud;
  CHECK(SignOutDone(true, true) && SignOutDone(true, false) && SignOutDone(false, true) && !SignOutDone(false, false));
  CHECK(SignOutMessage(true, true).empty());
  CHECK(SignOutMessage(false, true).starts_with(u"Signed out on this device."));
  CHECK(SignOutMessage(true, false).starts_with(u"Signed out."));
  CHECK(SignOutMessage(false, false).starts_with(u"Not signed out"));
#if BUILDFLAG(IS_POSIX)
  if (geteuid() == 0) return;  // root changes anything
  auto encryptor = os_crypt_async::GetTestEncryptorForTesting();
  const auto sealed = SealSession(*encryptor, StoredSession{"tok-1", "Ada", "ada@example.com"});
  CHECK(sealed);
  base::ScopedTempDir dir;
  CHECK(dir.CreateUniqueTempDir());
  const base::FilePath profile = dir.GetPath().AppendASCII("Profile");
  const base::FilePath path = SessionFilePath(profile, GURL(kProductionAccountsOrigin));
  const base::FilePath folder = path.DirName();
  // The folder can't be changed: the file can't be deleted, so it is emptied.
  CHECK(WriteSessionFile(path, *sealed));
  CHECK(base::SetPosixFilePermissions(folder, 0500));
  CHECK(EndSessionFile(path));
  CHECK(base::PathExists(path));
  CHECK(!ReadSessionFile(path) && !HasSavedSession(path));
  CHECK(base::SetPosixFilePermissions(folder, 0700));
  // Nor can the file: it is marked as signed out, and stays unused.
  CHECK(WriteSessionFile(path, *sealed));
  CHECK(base::SetPosixFilePermissions(path, 0400));
  CHECK(base::SetPosixFilePermissions(folder, 0500));
  CHECK(EndSessionFile(path));
  CHECK(!ReadSessionFile(path) && !HasSavedSession(path));
  std::string left;
  CHECK(base::ReadFileToString(path, &left) && !left.empty());
  // Once it can be removed, the next read removes it.
  CHECK(base::SetPosixFilePermissions(folder, 0700));
  CHECK(!ReadSessionFile(path));
  CHECK(!base::PathExists(path));
  // A new sign-in is used again.
  CHECK(WriteSessionFile(path, *sealed));
  CHECK(ReadSessionFile(path) && HasSavedSession(path));
  // Nothing at all can be changed: the sign-out says it did not hold.
  CHECK(base::SetPosixFilePermissions(path, 0400));
  CHECK(base::SetPosixFilePermissions(folder, 0500));
  CHECK(base::SetPosixFilePermissions(profile, 0500));
  CHECK(!EndSessionFile(path));
  CHECK(ReadSessionFile(path));
  CHECK(base::SetPosixFilePermissions(profile, 0700));
  CHECK(base::SetPosixFilePermissions(folder, 0700));
#endif
  std::cout << "SIGN_OUT_PASS\n";
}

// Two Profiles signed in to the same account on the Hub computer (2026-12-12): which one links phones, and when a code is made.
void TwoProfilesLinking() {
  using crescent::cloud::LinkProfile;
  using crescent::cloud::MayMintLinkCode;
  using crescent::cloud::ProfileThatLinksPhones;
  CHECK_EQ(ProfileThatLinksPhones({}), -1);
  CHECK_EQ(ProfileThatLinksPhones({{"Default", false}}), 0);
  // Both host nothing known: the first by folder name, whatever the order they are listed in.
  CHECK_EQ(ProfileThatLinksPhones({{"Default", false}, {"Profile 1", false}}), 0);
  CHECK_EQ(ProfileThatLinksPhones({{"Profile 1", false}, {"Default", false}}), 1);
  // The Profile that owns the Hub links, even when it is the later folder.
  CHECK_EQ(ProfileThatLinksPhones({{"Default", false}, {"Profile 1", true}}), 1);
  CHECK_EQ(ProfileThatLinksPhones({{"Profile 1", true}, {"Default", false}}), 0);
  // Both own it (the account service answered for both): the first by folder name decides.
  CHECK_EQ(ProfileThatLinksPhones({{"Profile 2", true}, {"Profile 1", true}}), 1);
  // One signs out: the list is of those left, and the remaining one links.
  CHECK_EQ(ProfileThatLinksPhones({{"Profile 1", false}}), 0);
  // A code is made only by the one that links, and only when every signed-in Profile is known to be of this account.
  CHECK(MayMintLinkCode(1, 1, true));
  CHECK(MayMintLinkCode(2, 2, true));
  CHECK(!MayMintLinkCode(2, 2, false));
  CHECK(!MayMintLinkCode(2, 1, true));  // a Profile that is not known (another account, or not read yet): the person is told
  CHECK(!MayMintLinkCode(0, 0, true));
  CHECK(!MayMintLinkCode(1, 0, true));
  // Two windows ask with the same list: exactly one of them is told it links.
  const std::vector<LinkProfile> both = {{"Default", false}, {"Profile 1", false}};
  int minting = 0;
  for (int own = 0; own < 2; ++own) minting += MayMintLinkCode(2, 2, ProfileThatLinksPhones(both) == own) ? 1 : 0;
  CHECK_EQ(minting, 1);
}

// Findings of the review of PR #366 (2026-12-12): a closed Profile of the same account still counts, and a Profile whose sign-out failed is not "the other Profile".
void ClosedProfilesAndFailedSignOut() {
  using crescent::cloud::CountSameAccountSessions;
  using crescent::cloud::KeepsTheAccount;
  using crescent::cloud::MayMintLinkCode;
  base::DictValue recorded;
  recorded.Set("Profile 1", "acct-a");
  recorded.Set("Profile 2", "acct-b");
  recorded.Set("Profile 3", "");
  // Default is loaded and signed in to acct-a; Profile 1 (also acct-a) was closed and is not loaded: it counts, from the id recorded for its folder, and a code can be made.
  const std::vector<std::string> sessions = {"Default", "Profile 1"};
  const int known = CountSameAccountSessions(sessions, {"Default"}, recorded, "acct-a");
  CHECK_EQ(known, 2);
  CHECK(MayMintLinkCode(static_cast<int>(sessions.size()), known, true));
  // A closed Profile of another account is not the same account: the person is still told.
  const std::vector<std::string> other = {"Default", "Profile 2"};
  CHECK_EQ(CountSameAccountSessions(other, {"Default"}, recorded, "acct-a"), 1);
  CHECK(!MayMintLinkCode(2, 1, true));
  // A closed Profile with no recorded id (signed in before the id was kept), or with an empty one, is unknown, never guessed to be the same account.
  CHECK_EQ(CountSameAccountSessions({"Default", "Profile 9"}, {"Default"}, recorded, "acct-a"), 1);
  CHECK_EQ(CountSameAccountSessions({"Default", "Profile 3"}, {"Default"}, recorded, "acct-a"), 1);
  // This Profile's own account id is empty (an old session): nothing recorded can match it.
  CHECK_EQ(CountSameAccountSessions({"Profile 3"}, {}, recorded, ""), 0);
  CHECK_EQ(CountSameAccountSessions({}, {}, recorded, "acct-a"), 0);
  // A loaded same-account Profile counts without a recorded id (its file or the record may not be written yet).
  CHECK_EQ(CountSameAccountSessions({"Default", "Profile 5"}, {"Default", "Profile 5"}, base::DictValue(), "acct-a"), 2);

  // Profile A may sign out when B keeps the account; not when B's own sign-out failed (B links nothing, so A would leave the Hub with no Profile that works).
  const bool b_fine = KeepsTheAccount(true, false, true);
  const bool b_failed = KeepsTheAccount(true, true, true);
  CHECK(b_fine && !b_failed);
  CHECK(!KeepsTheAccount(false, false, true));   // signing out or signed out
  CHECK(!KeepsTheAccount(true, false, false));   // another account
  // A is the Hub computer's Profile: with B fine there are two (A and B) and A may sign out; with B failed only A counts and it is held.
  CHECK(crescent::mac_sync::MaySignOut(true, 1 + (b_fine ? 1 : 0)));
  CHECK(!crescent::mac_sync::MaySignOut(true, 1 + (b_failed ? 1 : 0)));
  // "Try again" on the start page: the Hub computer's, and the computer whose Hub could not be given to the account yet because its old vault would not move.
  using crescent::cloud::MayRetryStart;
  CHECK(MayRetryStart(true, false) && !MayRetryStart(false, false));
  CHECK(MayRetryStart(false, true));
}

// Linking a phone through the account (/api/link): what is accepted from the service, what is sent back, and how often.
void Linking() {
  using crescent::cloud::IsLinkId;
  using crescent::cloud::LinkCodeBody;
  using crescent::cloud::LinkEndpoint;
  using crescent::cloud::LinkPollDelay;
  using crescent::cloud::ParseLinkRequests;
  CHECK(IsLinkId("abcdefgh-ijkl_mnop"));
  for (const char* bad : {"short", "has a space here!", "../../auth/get-session", "abcdefghijklmnop/code", ""}) CHECK(!IsLinkId(bad));

  const auto ok = ParseLinkRequests(200, R"({"requests":[{"id":"link-0123456789abcdef","name":"Ana's iPhone","platform":"ios","createdAt":"x"}]})");
  CHECK_EQ(ok.size(), 1u);
  CHECK_EQ(ok[0].id, "link-0123456789abcdef");
  CHECK_EQ(ok[0].name, "Ana's iPhone");
  CHECK_EQ(ok[0].platform, "ios");
  CHECK(ParseLinkRequests(401, R"({"requests":[{"id":"link-0123456789abcdef","name":"x","platform":"ios"}]})").empty());
  CHECK(ParseLinkRequests(200, "null").empty());
  CHECK(ParseLinkRequests(200, std::string(70 * 1024, ' ')).empty());
  // Malformed entries are skipped one by one, the rest kept.
  const auto mixed = ParseLinkRequests(200, std::string(R"({"requests":[)") +
      R"({"id":"bad id","name":"x","platform":"ios"},)" +
      R"({"id":"link-0123456789abcdef","name":"","platform":"ios"},)" +
      R"({"id":"link-0123456789abcdef","name":"Mac","platform":"macos"},)" +
      R"({"id":"link-0123456789abcdef","name":"bell\u0007","platform":"ios"},)" +
      R"({"id":"link-0123456789abcdef","name":")" + std::string(65, 'x') + R"(","platform":"ios"},)" +
      R"({"id":"link-fedcba9876543210","name":"Pixel","platform":"android"}]})");
  CHECK_EQ(mixed.size(), 2u);
  CHECK_EQ(mixed[0].name, "Mac");
  CHECK_EQ(mixed[1].name, "Pixel");
  std::string many = R"({"requests":[)";
  for (int i = 0; i < 9; ++i) many += std::string(i ? "," : "") + R"({"id":"link-0123456789abcde)" + std::to_string(i) + R"(","name":"P","platform":"ios"})";
  CHECK_EQ(ParseLinkRequests(200, many + "]}").size(), 5u);

  const GURL origin("https://accounts.crescentbrowser.com/");
  CHECK_EQ(LinkEndpoint(origin).spec(), "https://accounts.crescentbrowser.com/api/link");
  CHECK_EQ(LinkEndpoint(origin, "link-0123456789abcdef").spec(), "https://accounts.crescentbrowser.com/api/link/link-0123456789abcdef/code");

  CHECK_EQ(LinkCodeBody("crescent-pair://v2?d=eyJ2IjoyfQ-_x").value(), R"({"code":"crescent-pair://v2?d=eyJ2IjoyfQ-_x"})");
  for (const char* bad : {"https://evil.example", "crescent-pair://v2?d=a b", "crescent-pair://v3?d=abc", "crescent-pair://v2?d=\"},\"x\":\""}) CHECK(!LinkCodeBody(bad));

  CHECK_EQ(LinkPollDelay(base::Seconds(0)), base::Seconds(15));
  CHECK_EQ(LinkPollDelay(base::Minutes(9)), base::Seconds(15));
  CHECK_EQ(LinkPollDelay(base::Minutes(10)), base::Minutes(1));
  CHECK_EQ(LinkPollDelay(base::Hours(5)), base::Minutes(1));
  CHECK_LE(crescent::cloud::kLinkCodeLife, base::Minutes(10));
  std::cout << "ACCOUNT_LINK_PASS\n";
}

// Crescent Cloud: which sync service goes with which accounts service, what a plan answers Welcome, and the words for a refusal.
void HostedCrescentCloud() {
  using namespace crescent::cloud;
  CHECK(HostedSyncOrigin(GURL("https://accounts.crescentbrowser.com")) == std::string_view("https://sync.crescentbrowser.com"));
  CHECK(HostedSyncOrigin(GURL("https://accounts-dev.crescentbrowser.com")) == std::string_view("https://sync-dev.crescentbrowser.com"));
  CHECK(!HostedSyncOrigin(GURL("http://localhost:8790")));
  CHECK(!HostedSyncOrigin(GURL("https://accounts.example.com")));
  CHECK(HostedRealm(GURL("https://accounts.crescentbrowser.com")) == "production");
  CHECK(HostedRealm(GURL("https://accounts-dev.crescentbrowser.com")) == "development");
  CHECK(IsHostedSyncEndpoint(GURL("https://sync.crescentbrowser.com/v2/vaults/a/v2/hello")));
  CHECK(IsHostedSyncEndpoint(GURL("wss://sync-dev.crescentbrowser.com/v2/vaults/a/v2/watch")));
  CHECK(!IsHostedSyncEndpoint(GURL("http://sync.crescentbrowser.com/")));
  CHECK(!IsHostedSyncEndpoint(GURL("https://sync.crescentbrowser.com:8443/")));
  CHECK(!IsHostedSyncEndpoint(GURL("https://sync.crescentbrowser.com.evil.example/")));
  CHECK(!IsHostedSyncEndpoint(GURL("https://accounts.crescentbrowser.com/")));

  // A device asks to join, and a computer of the vault answers.
  const auto joins = ParseHostedJoinRequests(200, R"({"requests":[
      {"id":"4b4f6d2e-7c1a-4c53-9d0e-2f1a3b5c7d9e","device":"d1","publicKey":"k1","nonce":"n"},
      {"id":"not-a-uuid","device":"d2","publicKey":"k2"},{"id":"4b4f6d2e-7c1a-4c53-9d0e-2f1a3b5c7d9f","device":"d3"},7]})");
  CHECK(joins.size() == 1 && joins[0].id == "4b4f6d2e-7c1a-4c53-9d0e-2f1a3b5c7d9e");
  CHECK(joins[0].device.size() == 2 && *joins[0].device.FindString("device") == "d1" && *joins[0].device.FindString("publicKey") == "k1");
  // What is allowed is the key whose number the person compared, not the request's name alone: the service could put another key under it.
  HostedJoinAllowed allowed;
  CHECK(!HostedJoinIsAllowed(allowed, joins[0]));
  allowed.insert_or_assign(joins[0].id, "k1");
  CHECK(HostedJoinIsAllowed(allowed, joins[0]));
  const auto swapped = ParseHostedJoinRequests(200, R"({"requests":[{"id":"4b4f6d2e-7c1a-4c53-9d0e-2f1a3b5c7d9e","device":"d1","publicKey":"k9"}]})");
  CHECK(swapped.size() == 1 && !HostedJoinIsAllowed(allowed, swapped[0]));
  allowed.insert_or_assign(joins[0].id, "");
  CHECK(!HostedJoinIsAllowed(allowed, ParseHostedJoinRequests(200, R"({"requests":[{"id":"4b4f6d2e-7c1a-4c53-9d0e-2f1a3b5c7d9e","device":"d1","publicKey":""}]})")[0]));
  CHECK(ParseHostedJoinRequests(403, R"({"error":"not_approver"})").empty());
  CHECK(ParseHostedJoinRequests(0, "").empty());
  CHECK(HostedJoinStillWaiting(200, R"({"state":"pending"})"));
  for (const char* over : {R"({"state":"approved"})", R"({"state":"refused","error":"device_limit"})", "{}", ""}) CHECK(!HostedJoinStillWaiting(200, over));
  CHECK(!HostedJoinStillWaiting(404, R"({"error":"not_found"})") && !HostedJoinStillWaiting(0, ""));
  const auto let_in = ParseObject(HostedJoinAnswer(R"({"ok":true,"record":{"a":1},"membership":[]})").value_or(""));
  CHECK(let_in && let_in->size() == 2 && let_in->FindDict("record") && let_in->FindList("membership"));
  CHECK(HostedJoinAnswer(R"({"ok":false,"error":"DEVICE_LIMIT"})") == R"({"error":"device_limit"})");
  for (const char* later : {R"({"ok":false,"error":"UNAVAILABLE"})", R"({"ok":false,"error":"NOT_READY"})", R"({"ok":false,"error":"ENTITLEMENT_INACTIVE"})", "{}", ""}) CHECK(!HostedJoinAnswer(later));
  CHECK(HostedJoinedText(1) != HostedJoinedText(2));
  // The person did not allow it: the service is told, and the device waits for its own person before it asks again.
  CHECK(HostedTurnedAwayAnswer() == R"({"error":"denied"})");
  CHECK(HostedRefusalProblem("device_limit") == "DEVICE_LIMIT" && HostedRefusalProblem("denied") == kJoinTurnedAway && HostedRefusalProblem("") == "enrollment_closed");
  CHECK(HostedProblemText(kJoinTurnedAway) != HostedProblemText("enrollment_closed"));
  // Both computers show the same number: it comes from the key the device asks with, and another key has another number.
  CHECK(HostedJoinNumber("k1") == u"570 987" && HostedJoinNumber("k2") != HostedJoinNumber("k1"));
  const auto question = HostedJoinQuestionText(u"ana@example.com", HostedJoinNumber("k1"), 1);
  CHECK(question.text.find(u"ana@example.com") != std::u16string::npos && question.number == HostedJoinNumber("k1") && !question.caption.empty());
  CHECK(HostedJoinQuestionText(u"", u"1", 1).text.find(u"your Crescent account") != std::u16string::npos);
  CHECK(HostedJoinQuestionText(u"", u"1", 2).text.size() > HostedJoinQuestionText(u"", u"1", 1).text.size());
  // Asking again and again does not bring more and more questions.
  CHECK(AsksAboutJoin(0, 0) && AsksAboutJoin(1, 1) && AsksAboutJoin(1, 3) && AsksAboutJoin(0, 3));
  CHECK(!AsksAboutJoin(2, 2) && !AsksAboutJoin(0, 4) && !AsksAboutJoin(1, 9));

  // A Mac and a PC start a library on Crescent Cloud and buy its plan; only a Mac asks its account to be linked to a Hub with no code.
  static_assert(MayFoundCloudLibrary() && MayBuyCloudPlan() && MayMoveCloudLibrary());
  static_assert(MayLinkThroughAccount() == !BUILDFLAG(IS_WIN));
  const auto checkout = ParseObject(HostedCheckoutBody("cloud-plus", "year").value_or(""));
  CHECK(checkout && checkout->size() == 2 && *checkout->FindString("plan") == "cloud-plus" && *checkout->FindString("interval") == "year");
  CHECK(HostedCheckoutBody("cloud", "month"));
  CHECK(!HostedCheckoutBody("team", "month"));
  CHECK(!HostedCheckoutBody("cloud", "week"));
  CHECK(!HostedCheckoutBody("", ""));
  CHECK(ParseHostedCheckout(R"({"url":"https://checkout.stripe.com/c/pay/cs_test_1#frag"})") == GURL("https://checkout.stripe.com/c/pay/cs_test_1#frag"));
  for (const char* refused : {R"({"url":"http://checkout.stripe.com/c/pay/a"})", R"({"url":"https://checkout.stripe.com.evil.example/c/pay/a"})",
                              R"({"url":"https://checkout.stripe.com:8443/c/pay/a"})", R"({"url":"https://me@checkout.stripe.com/c/pay/a"})",
                              R"({"url":"https://accounts.crescentbrowser.com/"})", R"({"url":"javascript:void 0"})", R"({"url":7})", "{}", "[]", ""}) {
    CHECK(!ParseHostedCheckout(refused).is_valid());
  }
  const GURL accounts("https://accounts.crescentbrowser.com");
  CHECK(HostedCheckoutResult(GURL("https://accounts.crescentbrowser.com/checkout-complete"), accounts) == "paid");
  CHECK(HostedCheckoutResult(GURL("https://accounts.crescentbrowser.com/checkout-cancelled?a=b"), accounts) == "cancelled");
  CHECK(HostedCheckoutResult(GURL("https://accounts.crescentbrowser.com/"), accounts).empty());
  CHECK(HostedCheckoutResult(GURL("https://accounts-dev.crescentbrowser.com/checkout-complete"), accounts).empty());
  CHECK(HostedCheckoutResult(GURL("http://accounts.crescentbrowser.com/checkout-complete"), accounts).empty());
  CHECK(HostedCheckoutResult(GURL("https://checkout.stripe.com/checkout-complete"), accounts).empty());
  CHECK(HostedCheckoutRefusal(409, "subscription_exists") == "subscribed");
  CHECK(HostedCheckoutRefusal(409, "granted") == "subscribed");
  CHECK(HostedCheckoutRefusal(403, "computer_session_required") == "computerSession");
  CHECK(HostedCheckoutRefusal(403, "email_not_verified") == "failed");
  CHECK(HostedCheckoutRefusal(0, "") == "offline");
  CHECK(HostedCheckoutRefusal(429, "rate_limited") == "failed");
  CHECK(HostedCheckoutRefusal(404, "not_found") == "failed");
  CHECK(HostedCheckoutRefusal(200, "") == "failed");  // an answer with no Stripe page in it

  const auto state = [](const base::DictValue& answer) { return *answer.FindString("state"); };
  CHECK(state(HostedEntitlementAnswer("entitled", "cloud", "active", false)) == "active");
  CHECK(state(HostedEntitlementAnswer("entitled", "", "", false)) == "active");  // an operator grant has no subscription
  CHECK(state(HostedEntitlementAnswer("preview", "", "", true)) == "active");
  CHECK(state(HostedEntitlementAnswer("preview", "", "", false)) == "none");
  CHECK(state(HostedEntitlementAnswer("none", "cloud", "incomplete", false)) == "pending");
  CHECK(state(HostedEntitlementAnswer("none", "cloud", "canceled", false)) == "none");
  const auto plus = HostedEntitlementAnswer("entitled", "cloud-plus", "active", false);
  CHECK(*plus.FindString("plan") == "cloud-plus");
  CHECK(plus.FindInt("devices") == 6 && plus.FindDouble("storageBytes") == 25e9);
  const auto cloud_plan = HostedEntitlementAnswer("entitled", "cloud", "active", false);
  CHECK(cloud_plan.FindInt("devices") == 2 && cloud_plan.FindDouble("storageBytes") == 1e9);

  CHECK(ComputerSessionAnswer(409, "not_owner").empty());
  CHECK(ComputerSessionAnswer(403, "computer_session_required") == "computerSession");
  CHECK(ComputerSessionAnswer(403, "installation_required") == "computerSession");
  CHECK(ComputerSessionAnswer(0, "") == "offline");
  CHECK(ComputerSessionAnswer(200, "") == "failed");  // an answer the service cannot give: nobody is sent to pay
  CHECK(ComputerSessionAnswer(409, "reservation_changed") == "failed");
  CHECK(ComputerSessionAnswer(401, "unauthorized") == "failed");
  // The Hub setup (CloudAccount::OnSetupResponse) reads the same refusal from the body of POST /api/hub-setup: an email sign-in is its own answer, never "can't reach your account".
  CHECK(ComputerSessionAnswer(403, ErrorCode(R"({"error":"computer_session_required"})")) == "computerSession");
  CHECK(ComputerSessionAnswer(403, ErrorCode(R"({"error":"installation_required"})")) == "computerSession");
  CHECK(ComputerSessionAnswer(403, ErrorCode(R"({"error":"forbidden"})")) == "failed");
  CHECK(ComputerSessionAnswer(409, ErrorCode(R"({"error":"hub_conflict"})")) == "failed");

  CHECK(HostedProblemText("subscription_required") == HostedProblemText("ENTITLEMENT_INACTIVE"));
  CHECK(HostedProblemText("computer_session_required").find("Sign out") != std::string_view::npos);
  CHECK(HostedProblemText("DEVICE_LIMIT") != HostedProblemText("STORAGE_FULL"));
  CHECK(HostedProblemText("something_new").find("Try again") != std::string_view::npos);
}

}  // namespace

// The account service's move answers (issue #274): the row with its move, a refusal with its code, what an old service says.
void HubMoveAnswers() {
  using crescent::cloud::HubMoveAnswer;
  using crescent::cloud::HubMoveBody;
  using crescent::cloud::ParseHubMoveAnswer;
  const std::string rel = "0f0f0f0f-0f0f-4f0f-8f0f-0f0f0f0f0f0f";
  HubMoveAnswer none = ParseHubMoveAnswer(200, R"({"role":"host","hosting":"personal","relationship":")" + rel + R"(","ready":true,"initialized":true,"canRelease":false,"moveSeq":3,"move":{"id":"m1","to":"other"}})");
  CHECK(none.row && none.role == "host" && none.relationship == rel && none.ready && none.move_seq == 3 && none.move_id == "m1" && none.move_to == "other");
  HubMoveAnswer mine = ParseHubMoveAnswer(200, R"({"role":"client","hosting":"personal","relationship":")" + rel + R"(","ready":true,"initialized":true,"moveSeq":4,"move":{"id":"m2","to":"this"}})");
  CHECK(mine.row && mine.role == "client" && mine.move_to == "this" && mine.move_id == "m2");
  // An old service has neither field: the row is the row of today.
  HubMoveAnswer old = ParseHubMoveAnswer(200, R"({"role":"client","hosting":"personal","relationship":")" + rel + R"(","ready":true,"initialized":true})");
  CHECK(old.row && old.move_seq == 0 && old.move_id.empty() && old.move_to.empty());
  HubMoveAnswer nothing = ParseHubMoveAnswer(200, R"({"role":"host","hosting":"personal","relationship":")" + rel + R"(","ready":true,"initialized":true,"moveSeq":0,"move":null})");
  CHECK(nothing.row && nothing.move_id.empty());
  // A value that is not "this" or "other" is no move target.
  HubMoveAnswer odd = ParseHubMoveAnswer(200, R"({"role":"host","ready":true,"initialized":true,"move":{"id":"m","to":"somebody"}})");
  CHECK(odd.row && odd.move_to.empty());
  // Refusals keep their code, and move_conflict carries the sequence.
  HubMoveAnswer refused = ParseHubMoveAnswer(409, R"({"error":"move_conflict","moveSeq":7})");
  CHECK(!refused.row && refused.status == 409 && refused.error == "move_conflict" && refused.move_seq == 7);
  CHECK(ParseHubMoveAnswer(409, R"({"error":"not_owner"})").error == "not_owner");
  CHECK(ParseHubMoveAnswer(409, R"({"error":"move_cancelled"})").error == "move_cancelled");
  CHECK(ParseHubMoveAnswer(400, R"({"error":"invalid_request"})").error == "invalid_request");
  // Nothing that is not an answer is believed.
  CHECK(!ParseHubMoveAnswer(200, "not json").row);
  CHECK(!ParseHubMoveAnswer(500, R"({"role":"host","ready":true})").row);
  CHECK(!ParseHubMoveAnswer(200, R"({"role":"host"})").row);
  CHECK(!ParseHubMoveAnswer(0, "").row && ParseHubMoveAnswer(0, "").status == 0);
  // The bodies of the three actions (design 5.1): offer to a target with a seq, accept with the move, cancel with the seq.
  CHECK(HubMoveBody("offer", rel, std::string(64, 'a'), "m1", 5) == R"({"action":"offer","move":"m1","relationship":")" + rel + R"(","seq":5,"to":")" + std::string(64, 'a') + R"("})");
  CHECK(HubMoveBody("accept", rel, "", "m1", 0) == R"({"action":"accept","move":"m1","relationship":")" + rel + R"("})");
  CHECK(HubMoveBody("cancel", rel, "", "m1", 5) == R"({"action":"cancel","move":"m1","relationship":")" + rel + R"(","seq":5})");
  CHECK(HubMoveBody("lookup", "", "", "", 0) == R"({"action":"lookup"})");
}

void ProfileKeptForSync() {
  using crescent::cloud::KeepsProfileForSync;
  // A Mac that joined, on Crescent Cloud or on a Hub, and the Mac that is the Hub: each goes on with no window open.
  CHECK(KeepsProfileForSync({.signed_in = true, .joined = true}));
  CHECK(KeepsProfileForSync({.signed_in = true, .hosts_hub = true}));
  // Nothing to sync, signed out, or on its way to be deleted: unloaded as any other Profile.
  CHECK(!KeepsProfileForSync({.signed_in = true}));
  CHECK(!KeepsProfileForSync({.hosts_hub = true, .joined = true}));
  CHECK(!KeepsProfileForSync({.signed_in = true, .hosts_hub = true, .joined = true, .being_deleted = true}));
  CHECK(!KeepsProfileForSync({.signed_in = true, .joined = true, .ephemeral = true}));
  // Two Profiles signed in to one account: only the account's Profile is kept (AccountProfileFolder), whichever window closes.
  CHECK(!KeepsProfileForSync({.signed_in = true, .joined = true, .not_account_profile = true}));
}

void AccountProfileChoice() {
  using namespace crescent::cloud;
  const auto pick = [](std::vector<AccountCandidate> c) { return AccountProfileFolder(c); };
  CHECK(pick({}) == "");
  CHECK(pick({{"Profile 3", "acc", false}}) == "Profile 3");
  CHECK(pick({{"Profile 3", "acc", false}, {"Default", "acc", false}}) == "Default");
  CHECK(pick({{"Profile 10", "acc", false}, {"Profile 2", "acc", false}}) == "Profile 2");  // (Profile 2 before Profile 10)
  CHECK(pick({{"Default", "acc", false}, {"Profile 4", "acc", true}}) == "Profile 4");        // (the one that hosts the Hub comes first)
  CHECK(pick({{"Default", "a", false}, {"Profile 1", "b", false}}) == "");                    // (two accounts: none is chosen for the person)
  CHECK(pick({{"Default", "", false}, {"Profile 1", "", false}}) == "");                      // (sessions with no account id cannot be told apart)
  CHECK(pick({{"Profile 1", "", false}}) == "Profile 1");                                      // (one older session: the only Profile)
  // One that is loaded comes before one that would have to be loaded, and the one that is held for sync already stays the one.
  CHECK(pick({{.folder = "Default", .account_id = "acc"}, {.folder = "Profile 2", .account_id = "acc", .loaded = true}}) == "Profile 2");
  CHECK(pick({{.folder = "Default", .account_id = "acc", .loaded = true}, {.folder = "Profile 2", .account_id = "acc", .held = true, .loaded = true}}) == "Profile 2");
  CHECK(pick({{.folder = "Default", .account_id = "acc", .loaded = true}, {.folder = "Profile 2", .account_id = "acc", .loaded = true}}) == "Default");
  // What Local State says at the start, before anything is loaded.
  base::DictValue recorded;
  recorded.Set("Profile 1", "acc");
  recorded.Set("Default", "");
  CHECK(pick(RecordedCandidates(recorded)) == "Profile 1");
  // Loaded at the start only when sync is set up here, nothing else is in the way, and it is not loaded already.
  const LaunchLoadFacts ok{.sync_set_up = true};
  {
    // This computer was removed from A's library: a session of A that was saved here is none, in any Profile, until a person signs in there.
    const base::DictValue nobody, second = base::DictValue().Set("Profile 2", true);
    CHECK(SavedSessionCounts("A", "Default", "", nobody, ""));
    CHECK(!SavedSessionCounts("A", "Default", "A", nobody, "") && !SavedSessionCounts("A", "Profile 2", "A", nobody, "B"));
    CHECK(SavedSessionCounts("B", "Default", "A", nobody, ""));
    CHECK(SavedSessionCounts("A", "Profile 2", "A", second, "") && !SavedSessionCounts("A", "Default", "A", second, ""));
    CHECK(SavedSessionCounts("A", "Default", "A", nobody, "A"));  // (the Hub of the account is on this computer: a note an earlier build left says nothing)
  }
  CHECK(LoadsAccountProfileAtLaunch("Default", ok));
  CHECK(!LoadsAccountProfileAtLaunch("", ok));
  CHECK(!LoadsAccountProfileAtLaunch("Default", {}));  // (a person who does not sync: nothing is loaded)
  CHECK(!LoadsAccountProfileAtLaunch("Default", {.sync_set_up = true, .welcome_open = true}));
  CHECK(!LoadsAccountProfileAtLaunch("Default", {.sync_set_up = true, .loaded = true}));
  CHECK(!LoadsAccountProfileAtLaunch("Default", {.sync_set_up = true, .resting = true}));
  CHECK(!LoadsAccountProfileAtLaunch("Default", {.sync_set_up = true, .unusable = true}));  // (ephemeral, being deleted, gone)
  CHECK(LaunchLoadRest(1) == base::Seconds(15) && LaunchLoadRest(2) == base::Seconds(30) && LaunchLoadRest(3) == base::Seconds(60));
  CHECK(LaunchLoadRest(20) == base::Minutes(10));
  // One list from the record and the loaded sessions: a Profile that signed in to another account since it was linked is that, loaded or not.
  const auto usable = [](const std::string& folder) { return folder != "Deleted"; };
  const std::vector<AccountCandidate> list = SessionCandidates({{"Default", "a", false}, {"Profile 1", "a", false}, {"Deleted", "a", false}}, {{"Profile 1", "b", false}}, usable);
  CHECK(list.size() == 2 && AccountProfileFolder(list) == "");  // (two accounts: none is chosen, whether or not the second is loaded)
  CHECK(FoldersOfOtherAccounts("a", list) == std::set<std::string>{"Profile 1"});
  CHECK(FoldersOfOtherAccounts("", list) == (std::set<std::string>{"Default", "Profile 1"}));
  // A Profile an organization manages carries the account when no other does (its own things are not synced), and never stands beside one that is not managed.
  const auto any = [](const std::string&) { return true; };
  CHECK(AccountProfileFolder(SessionCandidates({{.folder = "Default", .account_id = "a", .managed = true}}, {}, any)) == "Default");
  CHECK(AccountProfileFolder(SessionCandidates({{.folder = "Default", .account_id = "b", .managed = true}, {.folder = "Profile 1", .account_id = "a"}}, {}, any)) == "Profile 1");
  // Signed in to another account since it was put in the library: no longer the library's, signed in now or not.
  base::DictValue since;
  since.Set("Default", base::ListValue().Append("a"));
  since.Set("Profile 1", base::ListValue().Append("a").Append("b"));
  since.Set("Profile 2", base::ListValue().Append("b"));
  since.Set("Profile 3", base::ListValue());
  CHECK(FoldersSignedInElsewhere(since, "a") == (std::set<std::string>{"Profile 1", "Profile 2"}));
  CHECK(FoldersSignedInElsewhere(since, "b") == (std::set<std::string>{"Default", "Profile 1"}));
  CHECK(FoldersSignedInElsewhere(since, "").empty());  // (which account syncs here is not known: nothing is let go of)
  // An unusable Profile is left out before one is picked, so the next of the account is.
  CHECK(AccountProfileFolder(SessionCandidates({{"Default", "a", false}, {"Profile 2", "a", false}}, {}, [](const std::string& folder) { return folder != "Default"; })) == "Profile 2");
  CHECK(MayBeHostedSource(true, false, "", "a") && MayBeHostedSource(false, true, "a", "a") && !MayBeHostedSource(false, true, "b", "a") && !MayBeHostedSource(false, false, "a", "a") && !MayBeHostedSource(false, true, "", ""));
}

int main() {
  HostedCrescentCloud();
  ProfileKeptForSync();
  AccountProfileChoice();
  Classification();
  HubMoveAnswers();
  NativeSocialSignIn();
  NativeSocialCompletionPage();
  StaleReplicaRules();
  ReplicaSlotRules();
  JoinedRules();
  PollingStateMachine();
  // A new account cannot inspect or operate a previous session's desktop
  // replica even when the account registry reports that both are clients.
  using crescent::cloud::MatchesReplicaBinding;
  CHECK(!MatchesReplicaBinding("", "old", "old"));
  CHECK(!MatchesReplicaBinding("new", "old", "old"));
  CHECK(!MatchesReplicaBinding("new", "new", "old"));
  CHECK(MatchesReplicaBinding("new", "new", ""));
  CHECK(MatchesReplicaBinding("new", "new", "new"));
  Parsing();
  Origins();
  Storage();
  SigningOut();
  Linking();
  TwoProfilesLinking();
  ClosedProfilesAndFailedSignOut();
  return 0;
}
