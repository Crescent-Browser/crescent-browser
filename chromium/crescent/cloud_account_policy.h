// Copyright 2026 Crescent Authors. MIT License.
// Crescent Cloud device sign-in (RFC 8628 device authorization grant), as
// specified by crescent-cloud/docs/device-sign-in.md. Pure rules: the accounts
// origin, request bodies, response parsing and the polling state machine.
// Checked by cloud_account_smoke; the network side is cloud_account.cc.
//
// An account is only for Crescent Cloud. Browsing, import and self-hosted Hub
// sync never depend on it, and nothing here sends sync keys or telemetry.
#ifndef CRESCENT_CLOUD_ACCOUNT_POLICY_H_
#define CRESCENT_CLOUD_ACCOUNT_POLICY_H_

#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "base/containers/span.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "base/values.h"
#include "build/build_config.h"
#include "crescent/cloud_endpoints.h"
#include "crescent/computer_word.h"
#include "crescent/hosted_follow_policy.h"
#include "crescent/replica_slots.h"
#include "crypto/hash.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace crescent::cloud {

// --crescent-accounts-origin=https://accounts-dev.crescentbrowser.com or
// http://localhost:8790 selects the dev or local service. Only accounts
// endpoints (cloud_endpoints.h) are accepted; anything else falls back to
// production.
inline constexpr char kAccountsOriginSwitch[] = "crescent-accounts-origin";
inline constexpr char kDesktopClientId[] = "crescent-desktop";
inline constexpr char kDeviceCodeGrantType[] = "urn:ietf:params:oauth:grant-type:device_code";
// Responses are small JSON documents; anything larger is refused.
inline constexpr size_t kMaxResponseBytes = 64 * 1024;

// A valid override, reduced to its origin; nullopt if it isn't one.
inline std::optional<GURL> ParseAccountsOrigin(std::string_view text) {
  const GURL url{std::string(text)};
  if (!IsAccountsEndpoint(url) || url.has_username() || url.has_password() ||
      url.has_query() || url.has_ref() || (url.path() != "/" && !url.path().empty())) {
    return std::nullopt;
  }
  return url.DeprecatedGetOriginAsURL();
}

inline GURL AccountsOrigin(std::optional<std::string_view> override_text) {
  if (override_text) {
    if (auto origin = ParseAccountsOrigin(*override_text)) return *origin;
  }
  return GURL(kProductionAccountsOrigin);
}

// <origin>/api/auth/<path>
inline GURL AccountsEndpoint(const GURL& origin, std::string_view path) {
  return origin.Resolve("/api/auth/" + std::string(path));
}

inline std::string CodeRequestBody() {
  base::DictValue body;
  body.Set("client_id", kDesktopClientId);
  return base::WriteJson(body).value_or("{}");
}

inline std::string TokenRequestBody(std::string_view device_code) {
  base::DictValue body;
  body.Set("grant_type", kDeviceCodeGrantType);
  body.Set("device_code", device_code);
  body.Set("client_id", kDesktopClientId);
  return base::WriteJson(body).value_or("{}");
}

inline std::optional<base::DictValue> ParseObject(std::string_view body) {
  if (body.size() > kMaxResponseBytes) return std::nullopt;
  return base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
}

// Buying a plan from Welcome. POST /api/computers/checkout answers the Stripe page for the signed-in account, so nobody signs in a second time to pay. This is its
// body, for the two plans and intervals the accounts service knows; opening the page charges nothing by itself.
inline std::optional<std::string> HostedCheckoutBody(std::string_view plan, std::string_view interval) {
  if ((plan != "cloud" && plan != "cloud-plus") || (interval != "month" && interval != "year")) return std::nullopt;
  base::DictValue body;
  body.Set("plan", plan);
  body.Set("interval", interval);
  return base::WriteJson(body);
}

// The page to open from that answer: Stripe's own checkout over https and nothing else, whatever the answer says. Invalid otherwise.
inline GURL ParseHostedCheckout(std::string_view body) {
  const auto answer = ParseObject(body);
  const auto* url = answer ? answer->FindString("url") : nullptr;
  if (!url) return GURL();
  GURL page(*url);
  const bool stripe = page.is_valid() && page.SchemeIs("https") && page.host() == "checkout.stripe.com" && page.EffectiveIntPort() == 443 &&
                      !page.has_username() && !page.has_password();
  return stripe ? page : GURL();
}

// Where Stripe sends the person afterwards: pages of the accounts service that need no sign-in. "paid", "cancelled", or "" for any other page. "paid" only closes
// the window; the plan starts when the accounts service says so.
inline std::string_view HostedCheckoutResult(const GURL& page, const GURL& accounts_origin) {
  if (!url::IsSameOriginWith(page, accounts_origin)) return "";
  if (page.path() == "/checkout-complete") return "paid";
  return page.path() == "/checkout-cancelled" ? "cancelled" : "";
}

// Welcome's cloudEntitlement answer, from get-session's user.hostedAccess and the plan and subscription status of GET /api/billing.
// The limits are packages/cloud/plans.mjs's (tests/onboarding_cloud_checkout.test.mjs checks them). "preview" opens hosted sync on the development service only.
inline base::DictValue HostedEntitlementAnswer(std::string_view hosted_access, std::string_view plan,
                                               std::string_view subscription_status, bool development) {
  base::DictValue answer;
  const bool active = hosted_access == "entitled" || (development && hosted_access == "preview");
  answer.Set("state", active ? "active" : subscription_status == "incomplete" ? "pending" : "none");
  const bool plus = plan == "cloud-plus";
  answer.Set("plan", plus ? "cloud-plus" : "cloud");
  answer.Set("devices", plus ? 6 : 2);
  answer.Set("storageBytes", plus ? 25e9 : 1e9);
  return answer;
}

// What POST /api/hub-setup says about this sign-in. Only a computer's own session gets as far as "not_owner"; an email-and-password sign-in, or one from before
// computer sessions, is refused first and could never make a Hub or a vault. "" (a computer's session), "computerSession", "offline" or "failed" (not known).
inline std::string_view ComputerSessionAnswer(int status, std::string_view error) {
  if (status == 409 && error == "not_owner") return "";
  if (status == 403 && (error == "computer_session_required" || error == "installation_required")) return "computerSession";
  return status == 0 ? "offline" : "failed";
}

// Why POST /api/computers/checkout answered no page: "computerSession" (the accounts service sells only to a sign-in that can set up the vault), "subscribed" (there
// is a plan already, starting or needing attention on the account page), "offline" or "failed".
inline std::string_view HostedCheckoutRefusal(int status, std::string_view error) {
  if (status == 409 && (error == "subscription_exists" || error == "granted")) return "subscribed";
  return ComputerSessionAnswer(status, error) == "computerSession" ? "computerSession" : status == 0 ? "offline" : "failed";
}

// HostedProblemText of a Mac the person turned away on another computer of the vault. It asks again only when somebody at this Mac says so.
inline constexpr std::string_view kJoinTurnedAway = "JOIN_TURNED_AWAY";

// Why Crescent Cloud could not be set up or is not syncing, in plain words. `code` is the accounts service's, the sync service's or the sync core's refusal.
inline std::string_view HostedProblemText(std::string_view code) {
  if (code == "subscription_required" || code == "ENTITLEMENT_INACTIVE")
    return "Your Crescent Cloud plan isn’t active. Your library stays on this " CRESCENT_COMPUTER ", and changes not sent yet are kept.";
  if (code == "enrollment_closed") return "Crescent Cloud isn’t taking new devices for this account. Check that your plan is active, then try again.";
  if (code == "DEVICE_LIMIT") return "Your plan has no room for another device (Cloud covers 2, Cloud Plus 6). Remove a device or change your plan.";
  if (code == kJoinTurnedAway) return "Another computer on your plan didn’t let this " CRESCENT_COMPUTER " in. If you didn’t choose that, check again here and choose Allow there.";
  if (code == "STORAGE_FULL") return "Your Crescent Cloud storage is full. Changes not sent yet are kept on this " CRESCENT_COMPUTER ".";
  if (code == "deletion_unresolved") return "Crescent Cloud is still dealing with this account’s earlier vault. Try again later.";
  if (code == "hub_conflict") return "This account already has a Hub. To move it to Crescent Cloud, open Settings › Account on the computer that hosts it.";
  if (code == "computer_session_required" || code == "installation_required")
    return "Sign out and sign in again. If you use email and password, sign in with Apple, Google or Microsoft for now.";
  if (code == "hosted_unavailable") return "Crescent Cloud isn’t available right now. Try again later.";
  if (code == "too_many_requests") return "Too many attempts. Wait a few minutes and try again.";
  if (code == "placement_changed") return hosted_follow::kMovedText;  // (only where this Mac cannot go after it by itself: hosted_follow.h)
  if (code == "offline" || code == "UNAVAILABLE") return "Crescent Browser couldn’t reach Crescent Cloud. Check your connection and try again.";
  return "Crescent Cloud couldn’t finish setting up. Try again.";
}

// Whether the signed-in Profile stays loaded with no window of it open. Chromium unloads a Profile when its last window closes, and what goes on for the account
// goes with it: the loop that syncs a Mac that joined (Crescent Cloud or a Hub of the person's own), and on the Mac that is the Hub the phones and computers that ask
// the account to be let in. While the browser runs, sync goes on; signing out and deleting the Profile end it.
struct SyncHoldFacts {
  bool signed_in = false;      // signed in, or signing out (which still takes this computer off the Hub)
  bool hosts_hub = false;      // the account's Hub is on this computer
  bool joined = false;         // this computer joined the account's library, on Crescent Cloud or on a Hub
  bool being_deleted = false;  // the person deletes this Profile
  bool ephemeral = false;      // this Profile goes when its last window closes, and is only then deleted
  bool not_account_profile = false;  // another Profile is the one the account is signed in on here (AccountProfileFolder): only that one is held
};
inline bool KeepsProfileForSync(const SyncHoldFacts& f) {
  return f.signed_in && (f.hosts_hub || f.joined) && !f.being_deleted && !f.ephemeral && !f.not_account_profile;
}

// ---- The Profile the account is signed in on, here (docs/plans/all-profiles-sync.md, section 9) ----
// Two Profiles of one computer may be signed in to one account. Sync (the joined computer's loop, the hold of the Profile with no window, what starts at launch) uses ONE of them: the one that hosts the Hub,
// else the one that is held for it already (so that opening or closing a window never changes who syncs), else one that is loaded (nothing has to be loaded then), else `Default`, else the lowest folder
// (Profile 2 before Profile 10).
struct AccountCandidate {
  std::string folder;      // the Profile's folder name ("Default", "Profile 1")
  std::string account_id;  // "" when its session has no account id (an older session)
  bool hosts_hub = false;  // known only for a Profile that is loaded: the account service says this Profile hosts the Hub
  bool held = false;       // it is kept loaded for sync now
  bool loaded = false;
  bool managed = false;    // an organization manages it: it is the account's only when no other Profile is signed in, and what is in it is not synced either way
};
inline bool FolderComesBefore(const std::string& x, const std::string& y) {
  const bool first_x = x == "Default", first_y = y == "Default";
  if (first_x != first_y) return first_x;
  return x.size() != y.size() ? x.size() < y.size() : x < y;
}
// The folder of the account's Profile, "" when there is none or the Profiles are not of one account: with several, a session with no account id cannot be told from another account's.
inline std::string AccountProfileFolder(const std::vector<AccountCandidate>& signed_in) {
  if (signed_in.empty()) return std::string();
  if (signed_in.size() > 1) {
    if (signed_in.front().account_id.empty()) return std::string();
    for (const AccountCandidate& one : signed_in) {
      if (one.account_id != signed_in.front().account_id) return std::string();
    }
  }
  const auto better = [](const AccountCandidate& x, const AccountCandidate& y) {
    if (x.hosts_hub != y.hosts_hub) return x.hosts_hub;
    if (x.held != y.held) return x.held;
    if (x.loaded != y.loaded) return x.loaded;
    return FolderComesBefore(x.folder, y.folder);
  };
  return std::min_element(signed_in.begin(), signed_in.end(), better)->folder;
}
// What the browser has recorded at the start (Local State's folder -> account id, kProfileAccountsPref), as candidates: the folders whose account is known, none for an empty id.
inline std::vector<AccountCandidate> RecordedCandidates(const base::DictValue& recorded) {
  std::vector<AccountCandidate> out;
  for (const auto [folder, id] : recorded) {
    if (id.is_string() && !id.GetString().empty()) out.push_back({.folder = folder, .account_id = id.GetString()});
  }
  return out;
}
// Whether a session of `account` that is saved in the Profile `folder` may be used: not when this computer was removed from that account's library (`removed`: the account, "" for none) and nobody has signed in there
// since (`since`: kSignedInAfterRemovalPref). `hub_owner`: the account whose Hub is on this computer: a computer that is the library's Hub is no removed one, whatever an earlier build has left written.
inline bool SavedSessionCounts(const std::string& account, const std::string& folder, const std::string& removed, const base::DictValue& since, const std::string& hub_owner) {
  return removed.empty() || account != removed || account == hub_owner || since.Find(folder) != nullptr;
}
// One list from what is recorded and what is loaded (a loaded session is newer than the record), of the Profiles that can be used at all (`usable`: in the list of Profiles, not ephemeral, omitted,
// or being deleted). Every question about "which account" is asked of this one list, so that it has one answer whichever windows are open: a Profile that is signed in to
// another account is that whether or not it is loaded.
template <class Usable>
inline std::vector<AccountCandidate> SessionCandidates(const std::vector<AccountCandidate>& recorded, const std::vector<AccountCandidate>& loaded, const Usable& usable) {
  std::vector<AccountCandidate> out;
  for (const AccountCandidate& one : loaded) {
    if (usable(one.folder)) out.push_back(one);
  }
  for (const AccountCandidate& one : recorded) {
    if (usable(one.folder) && std::none_of(loaded.begin(), loaded.end(), [&](const AccountCandidate& other) { return other.folder == one.folder; })) out.push_back(one);
  }
  if (std::any_of(out.begin(), out.end(), [](const AccountCandidate& one) { return !one.managed; })) std::erase_if(out, [](const AccountCandidate& one) { return one.managed; });
  return out;
}
// The folders that hold a session of an account other than `active`: nothing of them is read or sent. With no active account (none is chosen: several accounts), every signed-in folder.
inline std::set<std::string> FoldersOfOtherAccounts(const std::string& active, const std::vector<AccountCandidate>& candidates) {
  std::set<std::string> out;
  for (const AccountCandidate& one : candidates) {
    if (active.empty() || one.account_id != active) out.insert(one.folder);
  }
  return out;
}
// The folders that have been signed in to an account other than `account` since they were last put in a library here (`since`: kProfileAccountsSincePref), signed in now or not. What was added there under the
// other account must never go to this one by itself: such a Profile is no longer this account's library's, whatever link it had, until the person adds it.
inline std::set<std::string> FoldersSignedInElsewhere(const base::DictValue& since, const std::string& account) {
  std::set<std::string> out;
  if (account.empty()) return out;
  for (const auto [folder, ids] : since) {
    if (!ids.is_list()) continue;
    for (const base::Value& id : ids.GetList()) if (id.is_string() && !id.GetString().empty() && id.GetString() != account) out.insert(folder);
  }
  return out;
}
// Whether a Profile may be put in the library the account's computer syncs: it is signed out, or signed in to that same account.
inline bool MayBeHostedSource(bool signed_out, bool signed_in, const std::string& its_account, const std::string& account) {
  return signed_out || (signed_in && !account.empty() && its_account == account);
}
// Whether the browser loads the account's Profile at its start, with no window: sync is set up on this computer (a pairing is saved, or it hosts a Hub), a Profile is named, it is not loaded
// already, the first-run flow is not open, and its last try is not resting.
struct LaunchLoadFacts {
  bool sync_set_up = false;  // for the account the Profile is recorded as signed in to
  bool welcome_open = false;
  bool loaded = false;
  bool resting = false;
  bool unusable = false;  // ephemeral, omitted, marked for deletion, or not in the list of Profiles
};
inline bool LoadsAccountProfileAtLaunch(const std::string& folder, const LaunchLoadFacts& f) {
  return !folder.empty() && f.sync_set_up && !f.welcome_open && !f.loaded && !f.resting && !f.unusable;
}
// How long a failed load rests: 15 s, doubling to 10 minutes.
inline base::TimeDelta LaunchLoadRest(int failures) {
  base::TimeDelta rest = base::Seconds(15);
  for (int i = 1; i < failures && rest < base::Minutes(10); ++i) rest *= 2;
  return std::min(rest, base::Minutes(10));
}

// The "error" of an OAuth error response, or empty.
inline std::string ErrorCode(std::string_view body) {
  const auto dict = ParseObject(body);
  const std::string* error = dict ? dict->FindString("error") : nullptr;
  return error ? *error : std::string();
}

// ---- A device asks to join the vault on Crescent Cloud, and a computer of the vault answers (CloudAccount::LetDevicesIn) ----

// One request of GET /api/hosted-hub/enroll: its id, and the device as the sync core's `approve` takes it.
struct HostedJoinRequest {
  std::string id;
  base::DictValue device;
};

// What the person allowed: the request, and the key whose number they compared (HostedJoinNumber). The list is read again before the device is let in, and the service that gives it is not
// trusted with the library: the same request with another key is another device, which was never allowed.
using HostedJoinAllowed = std::map<std::string, std::string, std::less<>>;  // request id -> public key
inline bool HostedJoinIsAllowed(const HostedJoinAllowed& allowed, const HostedJoinRequest& request) {
  const auto found = allowed.find(request.id);
  const std::string* const key = request.device.FindString("publicKey");
  return found != allowed.end() && key && !key->empty() && found->second == *key;
}

inline std::vector<HostedJoinRequest> ParseHostedJoinRequests(int status, std::string_view body) {
  std::vector<HostedJoinRequest> requests;
  const auto answer = status == 200 ? ParseObject(body) : std::nullopt;
  const auto* list = answer ? answer->FindList("requests") : nullptr;
  if (!list) return requests;
  for (const base::Value& item : *list) {
    const auto* row = item.GetIfDict();
    const auto* id = row ? row->FindString("id") : nullptr;
    const auto* device = row ? row->FindString("device") : nullptr;
    const auto* key = row ? row->FindString("publicKey") : nullptr;
    if (!id || !device || !key || !base::Uuid::ParseLowercase(*id).is_valid()) continue;
    requests.push_back({*id, base::DictValue().Set("device", *device).Set("publicKey", *key)});
    if (requests.size() == 12) break;  // the service keeps no more for one account
  }
  return requests;
}

// What GET /api/hosted-hub/enroll/<id> says of a request nobody has answered and whose device has not stopped waiting.
inline bool HostedJoinStillWaiting(int status, std::string_view body) {
  const auto answer = status == 200 ? ParseObject(body) : std::nullopt;
  const auto* state = answer ? answer->FindString("state") : nullptr;
  return state && *state == "pending";
}

// What the waiting device is told when the plan has no room for it.
inline constexpr std::string_view kNoRoomAnswer = "device_limit";

// What the waiting device is told when the person did not allow it.
inline constexpr std::string_view kTurnedAwayAnswer = "denied";
inline std::string HostedTurnedAwayAnswer() { return base::WriteJson(base::DictValue().Set("error", kTurnedAwayAnswer)).value_or("{}"); }

// The problem a refusal of the service means for the device that asked.
inline std::string_view HostedRefusalProblem(std::string_view error) {
  return error == kNoRoomAnswer ? "DEVICE_LIMIT" : error == kTurnedAwayAnswer ? kJoinTurnedAway : "enrollment_closed";
}

// The number both computers show, so that the person can tell the device in front of them from any other that asks: six digits of the SHA-256 of the key the device asks with, which is the key
// an approval admits.
inline std::u16string HostedJoinNumber(std::string_view public_key) {
  const auto digest = crypto::hash::Sha256(base::as_byte_span(public_key));
  const uint32_t number = ((uint32_t{digest[0]} << 24) | (uint32_t{digest[1]} << 16) | (uint32_t{digest[2]} << 8) | digest[3]) % 1000000;
  const std::string digits = base::NumberToString(1000000 + number);
  return base::ASCIIToUTF16(digits.substr(1, 3) + " " + digits.substr(4));
}

// What a computer of the vault asks before it lets a device in (join_prompt.h shows it). An iPhone, and a Mac with an older version, show no number.
struct HostedJoinQuestion {
  std::u16string title, text, caption, number;  // (join_prompt.h: JoinPromptText)
};
inline HostedJoinQuestion HostedJoinQuestionText(std::u16string_view email, std::u16string_view number, size_t waiting) {
  return {u"Let a new device into your library?",
          std::u16string(u"A device signed in to ") + std::u16string(email.empty() ? u"your Crescent account" : email) +
              u" asks to join your Crescent Cloud library. If you allow it, it gets your Spaces, folders, pins and open tabs.\n\nAllow it only if you are setting up that device now." + (waiting > 1 ? u" More than one device is asking: compare the number." : u""),
          u"If the new device shows a number, it must be", std::u16string(number)};
}

// Whether a request is put to the person. Not for a device they turned away twice, nor after four refusals of any device: somebody who asks until a tired person allows it gets no more questions
// until Crescent starts again.
inline bool AsksAboutJoin(int times_this_device_was_turned_away, int turned_away_in_all) { return times_this_device_was_turned_away < 2 && turned_away_in_all < 4; }

// What to PUT as the answer, from what the core's `approve` gave: the signed record, or that there is no room. nullopt: it could not be done now (no connection, a plan that isn’t
// active, a busy core), so nothing is answered and the request stays for a later look.
inline std::optional<std::string> HostedJoinAnswer(std::string_view approved) {
  auto answer = ParseObject(approved);
  if (!answer) return std::nullopt;
  if (answer->FindBool("ok").value_or(false)) {
    answer->Remove("ok");
    return base::WriteJson(*answer);
  }
  if (ErrorCode(approved) == "DEVICE_LIMIT") return base::WriteJson(base::DictValue().Set("error", kNoRoomAnswer));
  return std::nullopt;
}

// Said on the Mac that let devices in.
inline std::u16string_view HostedJoinedText(int devices) {
  return devices == 1 ? u"A new device joined your plan. It is signed in to your Crescent account. If it isn’t yours, secure your account’s sign-in."
                      : u"New devices joined your plan. They are signed in to your Crescent account. If one isn’t yours, secure your account’s sign-in.";
}

// The listener accepts only this origin-form HTTP request target.
inline constexpr std::string_view kNativeCallbackPrefix = "/oauth/callback?";

enum class SocialAuthBrowserTarget { kSystem, kCrescent, kArc };

inline SocialAuthBrowserTarget SocialAuthBrowserForBundle(std::string_view bundle_id) {
  if (bundle_id == "com.crescentbrowser.macos" ||
      bundle_id == "com.crescentbrowser.macos.dev" ||
      bundle_id == "com.crescentbrowser.macos.qa" ||
      bundle_id.starts_with("com.crescentbrowser.macos.dev.") ||
      bundle_id.starts_with("com.crescentbrowser.macos.qa.")) {
    return SocialAuthBrowserTarget::kCrescent;
  }
  if (bundle_id == "company.thebrowser.Browser") return SocialAuthBrowserTarget::kArc;
  return SocialAuthBrowserTarget::kSystem;
}

enum class SocialAuthBrowserLaunch {
  kFailed,
  kDefaultBrowser,
  kLittleCrescent,
  kLittleArc,
  kArcDefault,
  kArcUnconfirmed,
};

inline bool IsSocialProvider(std::string_view provider) {
  return provider == "apple" || provider == "google" || provider == "microsoft";
}

inline std::vector<std::string> ParseNativeSocialProviders(std::string_view body) {
  const auto response = ParseObject(body);
  if (!response || !response->FindBool("nativeOAuthLoopback").value_or(false)) return {};
  const auto* providers = response->FindList("providers");
  if (!providers) return {};

  std::vector<std::string> result;
  for (const auto& provider : *providers) {
    const auto* id = provider.GetIfString();
    if (id && IsSocialProvider(*id) && !std::ranges::contains(result, *id)) {
      result.push_back(*id);
    }
  }
  return result;
}

// ---- The sign-in options Welcome and Settings > Account both show (owner request 2026-12-06) ----
// A person whose account uses Apple, Google or Microsoft signs in from Settings the way Welcome does: the same native sign-in (CloudAccount::SocialAuth), the same providers in the same order,
// only the ones the account service offers, the same progress words and the same words for how it ended. welcome.js has the same texts (tests/leaving_the_hub.test.mjs compares them).
inline constexpr std::array<std::string_view, 3> kSocialProviderOrder = {"apple", "google", "microsoft"};
inline constexpr std::string_view kSocialCancelText = "Cancel sign-in";
inline constexpr std::string_view kEmailSignInText = "Sign in with email";
// The providers the account service offers, in Welcome's order (Apple, Google, Microsoft); anything else, and a repeat, is left out.
inline std::vector<std::string> OrderedSocialProviders(const std::vector<std::string>& offered) {
  std::vector<std::string> result;
  for (std::string_view provider : kSocialProviderOrder) {
    if (std::ranges::contains(offered, provider)) result.emplace_back(provider);
  }
  return result;
}
inline std::string_view SocialProviderName(std::string_view provider) {
  if (provider == "apple") return "Apple";
  if (provider == "google") return "Google";
  if (provider == "microsoft") return "Microsoft";
  return {};
}
inline std::string SocialButtonText(std::string_view provider) { return "Continue with " + std::string(SocialProviderName(provider)); }
// What the sign-in says from the press until the browser window is open.
inline std::string SocialWaitingText(std::string_view provider) {
  return "Finish signing in with " + std::string(SocialProviderName(provider)) + " in the window that opens.";
}
// Once it is open: the window it opened in (Little Crescent in this app, or the person's own default browser). `unconfirmed`: Arc was asked and has not said it opened the page.
inline std::string SocialProgressText(std::string_view provider, SocialAuthBrowserLaunch launch) {
  std::string browser;
  switch (launch) {
    case SocialAuthBrowserLaunch::kLittleCrescent: browser = "Little Crescent"; break;
    case SocialAuthBrowserLaunch::kLittleArc: browser = "Little Arc"; break;
    case SocialAuthBrowserLaunch::kArcDefault:
    case SocialAuthBrowserLaunch::kArcUnconfirmed: browser = "Arc"; break;
    case SocialAuthBrowserLaunch::kDefaultBrowser: browser = "your default browser"; break;
    case SocialAuthBrowserLaunch::kFailed: return SocialWaitingText(provider);
  }
  if (launch == SocialAuthBrowserLaunch::kArcUnconfirmed)
    return "Check " + browser + " for the " + std::string(SocialProviderName(provider)) + " sign-in window. If it didn’t open, cancel and try again.";
  return "Finish signing in with " + std::string(SocialProviderName(provider)) + " in " + browser + ".";
}
// How a sign-in that did not finish ended (the reply CloudAccount::SocialAuth gives). "" for a sign-in that worked. An unknown answer is the general failure.
inline std::string_view SocialResultText(std::string_view result) {
  if (result == "signedIn") return {};
  if (result == "cancelled") return "Sign-in cancelled.";
  if (result == "unverified") return "Open the verification link in your email, then choose the same sign-in option again.";
  if (result == "expired") return "The sign-in window expired. Start sign-in again.";
  if (result == "unavailable") return "This sign-in option is unavailable. Try another option.";
#if defined(_WIN32)
  if (result == "browserOpenFailed") return "Crescent Browser couldn’t open your default browser. Check your Windows default browser setting and try again.";
#else
  if (result == "browserOpenFailed") return "Crescent Browser couldn’t open your default browser. Check your macOS default browser setting and try again.";
#endif
  if (result == "busy") return "Another account request is in progress. Try again in a moment.";
  if (result == "offline") return "Crescent Browser couldn’t reach the account service. Check your connection and try again.";
  if (result == "rateLimited") return "Too many attempts. Wait a few minutes and try again.";
  return "Crescent Browser couldn’t complete sign-in. Try again.";
}

inline bool IsNativeOpaqueValue(std::string_view value) {
  return value.size() >= 16 && value.size() <= 128 &&
         std::ranges::all_of(value, [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == '-' || c == '_';
         });
}

inline GURL ParseNativeAuthorizationURL(std::string_view body,
                                        const GURL& accounts_origin) {
  const auto response = ParseObject(body);
  const std::string* start_url =
      response ? response->FindString("authorization_url") : nullptr;
  const GURL url(start_url ? *start_url : std::string());
  constexpr std::string_view kRequestPrefix = "request=";
  if (!url.is_valid() || url.DeprecatedGetOriginAsURL() != accounts_origin ||
      url.has_username() || url.has_password() || url.has_ref() ||
      url.path() != "/api/auth/native/authorize" ||
      !url.query().starts_with(kRequestPrefix) ||
      !IsNativeOpaqueValue(url.query().substr(kRequestPrefix.size()))) {
    return GURL();
  }
  return url;
}

struct NativeAuthorizationCallback {
  std::string code;
  std::string error;
};

inline std::optional<NativeAuthorizationCallback> ParseNativeLoopbackRequest(
    std::string_view method,
    std::string_view host,
    std::string_view target,
    int port,
    std::string_view expected_state) {
  if (method != "GET" || port < 1024 || port > 65535 ||
      host != "127.0.0.1:" + std::to_string(port) ||
      !target.starts_with(kNativeCallbackPrefix) || target.size() > 320 ||
      !IsNativeOpaqueValue(expected_state)) {
    return std::nullopt;
  }
  const auto params = base::SplitStringPiece(target.substr(kNativeCallbackPrefix.size()),
                                             "&", base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL);
  if (params.size() != 2) return std::nullopt;
  const auto state = params.front().starts_with("state=") ? params.front() : params.back();
  const auto result = params.front().starts_with("state=") ? params.back() : params.front();
  if (!state.starts_with("state=") || state.substr(6) != expected_state) {
    return std::nullopt;
  }
  if (result == "error=access_denied") return NativeAuthorizationCallback{.error = "cancelled"};
  if (result == "error=email_not_verified") return NativeAuthorizationCallback{.error = "unverified"};
  if (result == "error=authentication_failed") return NativeAuthorizationCallback{.error = "failed"};
  if (!result.starts_with("code=") || !IsNativeOpaqueValue(result.substr(5))) {
    return std::nullopt;
  }
  return NativeAuthorizationCallback{.code = std::string(result.substr(5))};
}

// 1. POST /device/code.
struct CodeResponse {
  std::string device_code;  // Secret: memory only.
  std::string user_code;
  GURL page;                // Where the user approves (on the accounts origin).
  base::TimeDelta expires_in;
  base::TimeDelta interval;
};

// A registry role blocks a competing import even when the stored replica
// belongs to a different account. Inspecting or driving it needs the binding.
inline bool MatchesReplicaBinding(std::string_view confirmed,
                                  std::string_view active,
                                  std::string_view persisted) {
  return !confirmed.empty() && confirmed == active &&
         (persisted.empty() || persisted == confirmed);
}

// Whose is the pairing a Mac saved with a Hub? Each account has its own (replica_slots.h), so what matters for the signed-in account is only whether ITS pairing is saved:
//   kThisAccount     the account's own slot, or the legacy pairing (saved before slots) that is recorded as theirs or that their own answers show to be theirs (the service's
//                    registered Hub, or the Hub this session saved, is that pairing's Hub): it moves into their slot
//   kAnotherAccount  the legacy pairing, recorded as another account's: not this account's, never judged by this account's answers
//   kUnknown         the legacy pairing, owner never recorded, nothing shows whose it is: nobody's yet, never deleted on anybody's answer
//   kNone            nothing is saved for this account
// A pairing that is not provably this account's is never deleted on this account's answer, and it no longer stops this account from joining a Hub of its own (its slot is separate).
enum class ReplicaOwner { kNone, kThisAccount, kAnotherAccount, kUnknown };
inline ReplicaOwner OwnerOfSlot(SlotKind kind) {
  switch (kind) {
    case SlotKind::kNone: return ReplicaOwner::kNone;
    case SlotKind::kOwn:
    case SlotKind::kLegacyOwn:
    case SlotKind::kLegacyAdoptable: return ReplicaOwner::kThisAccount;
    case SlotKind::kLegacyForeign: return ReplicaOwner::kAnotherAccount;
    case SlotKind::kLegacyUnproven: return ReplicaOwner::kUnknown;
  }
  return ReplicaOwner::kNone;
}

// Another account's pairing is saved on this computer. An account may still join its own library on Crescent Cloud: each account keeps its pairing (replica_slots.h), and what another one synced is
// never put into its library (mac_sync_policy.h: HoldsAnotherAccountsLibrary). It may not make a library of what is here (`founds`) until its own pairing has `joined`: that would upload what the
// other account synced.
inline bool OtherPairingRefusesCloud(bool other_pairing_here, bool founds, bool joined) {
  return other_pairing_here && founds && !joined;
}

// A joining Mac has JOINED its Hub once its replica has left the first full pull: it is enrolled (it holds the vault) and the replica is past "pairing" and "bootstrap" (the
// replica's own durable needsBootstrap flag, desktop_replica.cc: Status). "blocked" is not evidence either way (it hides that flag), and a failed later pull never undoes it.
inline bool ReplicaFirstPullDone(std::string_view phase, bool has_vault) {
  return has_vault && (phase == "selectProfile" || phase == "projectProfile" || phase == "profileMissing" || phase == "ready");
}
// When the joined mark is written: the relationship this run is joining for is the saved replica, its first pull is done, and the mark does not say so yet.
inline bool ShouldRecordJoined(std::string_view relationship, std::string_view saved, std::string_view joined, std::string_view phase, bool has_vault) {
  return !relationship.empty() && relationship == saved && ReplicaFirstPullDone(phase, has_vault) && joined != relationship;
}
// The saved replica is the one that completed its first pull: the joined mark names the same relationship as the saved replica. Neither Welcome's reloads, the Hub being
// switched off, nor the once-a-minute routine pull change it.
inline bool ReplicaJoined(std::string_view saved, std::string_view joined) {
  return !saved.empty() && saved == joined;
}

// The account service has answered authoritatively for the one signed-in account: it registered no Hub at all ("none"), or a Hub of a different relationship.
// Then a saved replica THAT THIS ACCOUNT OWNS can never sync again and would keep this Mac from hosting or from joining the new Hub, so it is stale. A replica of
// the registered Hub is live and never stale; one that belongs to another account, or to nobody this Mac can name, is never judged by this answer (switching
// accounts must not cost the first account its pairing). Nothing is judged while several Profiles are signed in or without a saved replica.
inline bool ReplicaIsStale(std::string_view role,
                           std::string_view registered,
                           std::string_view saved,
                           int signed_in_count,
                           ReplicaOwner owner) {
  if (signed_in_count != 1 || saved.empty() || owner != ReplicaOwner::kThisAccount) return false;
  return role == "none" || (!registered.empty() && registered != saved);
}

// Does the saved pairing make this Mac a joining Mac for the signed-in account? Only the account's own does.
inline bool ReplicaMakesThisAccountAClient(ReplicaOwner owner) {
  return owner == ReplicaOwner::kThisAccount;
}

// This Mac hosts the account's Hub, its Hub is not running (Crescent was just opened: only a browser window starts the Hub by itself, and Welcome
// has none), and the account service says setup is finished (the Recovery Kit was confirmed here). Nothing is left for the person to decide,
// so the Hub starts without a click, as it will once the first browser window opens. Not when onboarding already ended: from then on the Hub
// follows the person's own Phone sync switch, and a Mac they turned it off on stays off. An unfinished host (the kit never confirmed) is
// never started by itself; "Start my Personal Hub" stays an explicit choice there, with Undo.
inline bool ShouldResumeFinishedHub(bool hub_off, bool server_ready, bool server_initialized,
                                    bool onboarding_completed) {
  return hub_off && (server_ready || server_initialized) && !onboarding_completed;
}

// Why a Hub could not be claimed or joined, for the Welcome page: each reason has its own words there.
//   profiles      several Profiles are signed in (a rule of the browser)
//   otherAccount  another account of this browser holds a connection to its own Hub from this Mac, and a Mac is either a Hub or a joining Mac, so this account cannot host here
//   otherHub      this Mac hosts another account's Hub, so this account cannot join a Hub here (and is never offered to retire it)
//   relationship  a saved connection to another Hub that the account service has not (yet) said is dead
//   revoked       the Hub this Mac joined removed it
//   connection    the saved connection is stopped (paused, blocked or unreadable)
//   leftover      sync data from an earlier join is on this Mac without a finished connection
//   other         anything else
enum class SetupConflict { kProfiles, kOtherAccount, kOtherHub, kRelationship, kRevoked, kConnection, kLeftover, kOther };
struct ConflictFacts {
  int signed_in_count = 1;
  bool replica_saved = false;          // THIS account's own pairing is saved
  bool other_pairing_here = false;     // another account's (or nobody's nameable) pairing is saved on this Mac
  bool hub_of_another_account = false; // the Hub on this Mac belongs to another account
  std::string_view join_phase;
  bool leftover_client_data = false;
};
inline SetupConflict ClassifySetupConflict(const ConflictFacts& facts) {
  if (facts.signed_in_count != 1) return SetupConflict::kProfiles;
  if (facts.replica_saved) {
    if (facts.join_phase == "revoked") return SetupConflict::kRevoked;
    if (facts.join_phase == "paused" || facts.join_phase == "blocked" || facts.join_phase == "unavailable")
      return SetupConflict::kConnection;
    return SetupConflict::kRelationship;
  }
  if (facts.hub_of_another_account) return SetupConflict::kOtherHub;
  if (facts.other_pairing_here) return SetupConflict::kOtherAccount;
  return facts.leftover_client_data ? SetupConflict::kLeftover : SetupConflict::kOther;
}
inline std::string_view SetupConflictName(SetupConflict conflict) {
  switch (conflict) {
    case SetupConflict::kProfiles: return "profiles";
    case SetupConflict::kOtherAccount: return "otherAccount";
    case SetupConflict::kOtherHub: return "otherHub";
    case SetupConflict::kRelationship: return "relationship";
    case SetupConflict::kRevoked: return "revoked";
    case SetupConflict::kConnection: return "connection";
    case SetupConflict::kLeftover: return "leftover";
    case SetupConflict::kOther: return "other";
  }
  return "other";
}

// This Mac has a Hub of its own on disk (a Hub it hosted before: its folder holds the Hub's vault), and the account's Hub is on another Mac. A Mac is either a Hub or
// a joining Mac, never both at once, so joining first needs an explicit choice: the old Hub is retired (moved aside whole, never deleted). Never while a connection
// to another Hub is saved (that is a different refusal), and never for the Mac the account service names as the host.
// A Hub that belongs to another account is never this account's to retire (replica_slots.h: HubOwnerIsAnotherAccount); it blocks joining outright.
inline bool MustRetireOldHubToJoin(bool old_hub_on_disk, bool replica_saved, bool account_host_is_this_mac, bool hub_of_another_account = false) {
  return old_hub_on_disk && !replica_saved && !account_host_is_this_mac && !hub_of_another_account;
}

inline std::optional<CodeResponse> ParseCodeResponse(std::string_view body,
                                                     const GURL& origin) {
  const auto dict = ParseObject(body);
  if (!dict) return std::nullopt;
  const std::string* device_code = dict->FindString("device_code");
  const std::string* user_code = dict->FindString("user_code");
  const std::optional<int> expires_in = dict->FindInt("expires_in");
  // The user code is shown and put in a URL: letters, digits and hyphens only.
  const auto code_char = [](char c) { return base::IsAsciiAlphaNumeric(c) || c == '-'; };
  if (!device_code || device_code->empty() || device_code->size() > 1024 || !user_code ||
      user_code->size() < 4 || user_code->size() > 16 ||
      !std::ranges::all_of(*user_code, code_char) || !expires_in || *expires_in <= 0) {
    return std::nullopt;
  }
  CodeResponse code;
  code.device_code = *device_code;
  code.user_code = *user_code;
  code.expires_in = base::Seconds(std::min(*expires_in, 1800));
  code.interval = base::Seconds(dict->FindInt("interval").value_or(5));
  // Only open a page on the accounts origin, never one the response names
  // elsewhere; fall back to the documented page.
  const std::string* complete = dict->FindString("verification_uri_complete");
  const GURL page = complete ? GURL(*complete) : GURL();
  code.page = page.is_valid() && page.DeprecatedGetOriginAsURL() == origin
                  ? page
                  : origin.Resolve("/device?user_code=" + code.user_code);
  return code;
}

// "EZA8CNQY" -> "EZA8-CNQY", easier to read and compare.
inline std::u16string DisplayUserCode(std::string_view code) {
  std::string text(code);
  if (text.size() == 8) text.insert(4, "-");
  return base::ASCIIToUTF16(text);
}

// 2. POST /device/token.
enum class PollOutcome {
  kPending,      // authorization_pending
  kSlowDown,     // slow_down
  kDenied,       // access_denied
  kExpired,      // expired_token
  kInvalidGrant, // invalid_grant, invalid_client: the code can't be used
  kRateLimited,  // HTTP 429
  kOffline,      // No response at all.
  kServerError,  // 5xx, or a response that makes no sense.
  kApproved,     // 200 with a Bearer token.
};

// `http_status` is 0 when no response arrived.
inline PollOutcome ClassifyTokenResponse(int http_status, std::string_view error,
                                         bool has_token) {
  if (http_status == 0) return PollOutcome::kOffline;
  if (http_status == 200) return has_token ? PollOutcome::kApproved : PollOutcome::kServerError;
  if (http_status == 429) return PollOutcome::kRateLimited;
  if (error == "authorization_pending") return PollOutcome::kPending;
  if (error == "slow_down") return PollOutcome::kSlowDown;
  if (error == "access_denied") return PollOutcome::kDenied;
  if (error == "expired_token") return PollOutcome::kExpired;
  if (error == "invalid_grant" || error == "invalid_client") return PollOutcome::kInvalidGrant;
  return PollOutcome::kServerError;
}

// The access token of a 200 response, if it is a Bearer token.
inline std::optional<std::string> ParseAccessToken(std::string_view body) {
  const auto dict = ParseObject(body);
  const std::string* token = dict ? dict->FindString("access_token") : nullptr;
  const std::string* type = dict ? dict->FindString("token_type") : nullptr;
  if (!token || token->empty() || token->size() > 4096 || !base::IsStringASCII(*token) ||
      !type || !base::EqualsCaseInsensitiveASCII(*type, "bearer")) {
    return std::nullopt;
  }
  return *token;
}

// 3. GET /get-session. JSON null (HTTP 200) means the token no longer works.
struct AccountInfo {
  std::string name;
  std::string email;
  std::string id;  // the service's id for the account; empty when the answer carries none
};
enum class SessionCheck { kSignedIn, kSignedOut, kUnknown };

// 401 is the service's refusal of this session (it answers that only when there is no session it takes), so nothing of the account goes on. Anything else it did not serve (no answer, too busy,
// a fault of its own) says nothing about the session: what is paired keeps syncing and the service is asked again.
inline bool SessionRejected(int http_status) { return http_status == 401; }

inline SessionCheck ParseSession(int http_status, std::string_view body, AccountInfo* info) {
  if (SessionRejected(http_status)) return SessionCheck::kSignedOut;
  if (http_status != 200) return SessionCheck::kUnknown;
  if (body.size() > kMaxResponseBytes) return SessionCheck::kUnknown;
  const auto value = base::JSONReader::Read(body, base::JSON_PARSE_RFC);
  if (!value) return SessionCheck::kUnknown;
  if (value->is_none()) return SessionCheck::kSignedOut;
  const base::DictValue* dict = value->GetIfDict();
  const base::DictValue* user = dict ? dict->FindDict("user") : nullptr;
  const std::string* email = user ? user->FindString("email") : nullptr;
  if (!dict || !dict->FindDict("session") || !email) return SessionCheck::kUnknown;
  if (info) {
    const std::string* name = user->FindString("name");
    info->name = name ? *name : std::string();
    info->email = *email;
    const std::string* id = user->FindString("id");
    info->id = id && !id->empty() && id->size() <= 128 &&
                       std::ranges::all_of(*id, [](char c) { return c > 0x20 && c < 0x7f; })
                   ? *id : std::string();
  }
  return SessionCheck::kSignedIn;
}

// Why starting sign-in failed.
enum class Failure { kOffline, kRateLimited, kServer };

inline Failure ClassifyStartFailure(int http_status) {
  if (http_status == 0) return Failure::kOffline;
  if (http_status == 429) return Failure::kRateLimited;
  return Failure::kServer;
}

// The polling state machine. It never polls faster than the server's interval,
// adds 5 s for each slow_down, backs off on errors and stops at the code's
// expiry, so a user waiting on the page can't cause a tight loop.
class DeviceFlow {
 public:
  enum class State {
    kIdle,
    kRequestingCode,
    kWaiting,
    kApproved,
    kDenied,     // The user chose Deny on the website.
    kExpired,    // The code expired or can't be used: start again.
    kFailed,     // See failure().
    kCancelled,  // The user cancelled in Crescent.
  };

  static constexpr base::TimeDelta kMinInterval = base::Seconds(5);
  static constexpr base::TimeDelta kSlowDownStep = base::Seconds(5);
  static constexpr base::TimeDelta kMaxInterval = base::Seconds(60);
  // Consecutive 429 responses before polling stops with kRateLimited.
  static constexpr int kMaxRateLimited = 3;

  void BeginRequest() {
    state_ = State::kRequestingCode;
    failures_ = 0;
    rate_limited_ = 0;
  }

  // The code arrived: start waiting. `interval` is the server's; Crescent
  // never polls faster than 5 s or slower than 60 s between answers.
  void CodeReceived(base::TimeTicks now, base::TimeDelta expires_in, base::TimeDelta interval) {
    if (state_ != State::kRequestingCode) return;
    interval_ = std::clamp(interval, kMinInterval, kMaxInterval);
    deadline_ = now + expires_in;
    state_ = State::kWaiting;
  }

  void CodeFailed(Failure failure) {
    if (state_ != State::kRequestingCode) return;
    state_ = State::kFailed;
    failure_ = failure;
  }

  // How long to wait before the next poll, or nullopt when there is none. A
  // poll that would land after the code expires ends the flow as kExpired.
  std::optional<base::TimeDelta> NextPollDelay(base::TimeTicks now) {
    if (state_ != State::kWaiting) return std::nullopt;
    const base::TimeDelta delay = CurrentDelay();
    if (now + delay >= deadline_) {
      state_ = State::kExpired;
      return std::nullopt;
    }
    return delay;
  }

  void PollResult(PollOutcome outcome) {
    if (state_ != State::kWaiting) return;
    switch (outcome) {
      case PollOutcome::kPending:
        failures_ = 0;
        rate_limited_ = 0;
        return;
      case PollOutcome::kSlowDown:
        failures_ = 0;
        interval_ = std::min(interval_ + kSlowDownStep, kMaxInterval);
        return;
      case PollOutcome::kRateLimited:
        interval_ = std::min(interval_ + kSlowDownStep, kMaxInterval);
        if (++rate_limited_ >= kMaxRateLimited) {
          state_ = State::kFailed;
          failure_ = Failure::kRateLimited;
        }
        return;
      case PollOutcome::kOffline:
      case PollOutcome::kServerError:
        ++failures_;
        return;
      case PollOutcome::kDenied:
        state_ = State::kDenied;
        return;
      case PollOutcome::kExpired:
      case PollOutcome::kInvalidGrant:
        state_ = State::kExpired;
        return;
      case PollOutcome::kApproved:
        state_ = State::kApproved;
        return;
    }
  }

  void Cancel() {
    if (state_ == State::kRequestingCode || state_ == State::kWaiting) {
      state_ = State::kCancelled;
    }
  }

  State state() const { return state_; }
  Failure failure() const { return failure_; }
  base::TimeDelta interval() const { return interval_; }
  // Polling continues after errors (offline, 5xx), at a longer delay.
  bool retrying() const { return state_ == State::kWaiting && failures_ > 0; }

 private:
  base::TimeDelta CurrentDelay() const {
    if (failures_ == 0) return interval_;
    return std::min(interval_ * (1 << std::min(failures_, 4)), kMaxInterval);
  }

  State state_ = State::kIdle;
  Failure failure_ = Failure::kServer;
  base::TimeDelta interval_ = kMinInterval;
  base::TimeTicks deadline_;
  int failures_ = 0;
  int rate_limited_ = 0;
};

// What the Account page says for a finished or failed flow.
inline std::u16string_view FlowMessage(const DeviceFlow& flow) {
  switch (flow.state()) {
    case DeviceFlow::State::kDenied:
      return u"Sign-in was cancelled.";
    case DeviceFlow::State::kExpired:
      return u"The sign-in code expired. Start again to get a new one.";
    case DeviceFlow::State::kCancelled:
      return u"";
    case DeviceFlow::State::kFailed:
      switch (flow.failure()) {
        case Failure::kOffline:
          return u"Can’t reach Crescent Cloud. Check your connection and try again.";
        case Failure::kRateLimited:
          return u"Too many attempts. Wait a minute, then try again.";
        case Failure::kServer:
          return u"Crescent Cloud couldn’t start sign-in. Try again later.";
      }
      return u"";
    case DeviceFlow::State::kWaiting:
      return flow.retrying() ? u"Can’t reach Crescent Cloud. Still trying…"
                             : u"Waiting for you to allow this device…";
    case DeviceFlow::State::kIdle:
    case DeviceFlow::State::kRequestingCode:
    case DeviceFlow::State::kApproved:
      return u"";
  }
  return u"";
}

// ---- Signing out ----
// `revoked`: the server ended the session. `removed`: nothing saved on this
// computer can sign the Profile in at a later start. With neither, the session
// would come back, so the Profile is not signed out.
inline bool SignOutDone(bool revoked, bool removed) {
  return revoked || removed;
}
inline std::u16string_view SignOutMessage(bool revoked, bool removed) {
  if (revoked && removed) return u"";
  if (removed) {
    return u"Signed out on this device. Crescent Cloud couldn’t be reached, so the session will end when it expires.";
  }
  if (revoked) {
    return u"Signed out. The saved sign-in couldn’t be deleted from this computer, but it no longer works.";
  }
  return u"Not signed out: Crescent Cloud couldn’t be reached and the saved sign-in couldn’t be removed from this computer. Check that the Profile folder can be changed, then sign out again.";
}

// ---- Linking a phone through the account (crescent-cloud docs/device-sign-in.md, `/api/link`) ----
//
// Owner decision 2026-11-25: a phone signed in to the same account (its user ID) syncs with this browser by default, with no QR code and
// no approval click. While this Profile is signed in and phone sync is on, the browser asks the accounts service whether a phone of the
// same account wants to be linked, answers each request with a one-time pairing code from its Hub, and approves a pairing that arrives on
// such a code without the prompt. Every other pairing (a scanned or typed code) keeps the prompt.

struct LinkRequest {
  std::string id;
  std::string name;      // the phone's name, as it asked
  std::string platform;  // "ios" or "android"
};

// What this computer may do with a library and a Hub, and what a Windows computer does not do yet (issue #103). One rule per idea, so that each part can be switched on by itself.
// Whether this computer may make a new Crescent Cloud library from nothing (Welcome and Settings offer it). Moving its Hub's library there is the next rule.
constexpr bool MayFoundCloudLibrary() { return true; }
// Whether a library may be moved between this computer and Crescent Cloud, in either direction (hosted_move.h). The computer that moved its Hub's
// library there is that library's founder, whatever MayFoundCloudLibrary says.
constexpr bool MayMoveCloudLibrary() { return true; }
// Whether this computer may be an account's Personal Hub: claim it at the account service and run the Hub it claimed. A Windows PC may (phone_sync.h: PhoneSyncAvailable).
constexpr bool MayBeAccountHub() { return true; }
// Whether this computer may take the Hub over from another computer (issue #274). The move's browser half is hub_move.h.
constexpr bool MayTakeOverHub() { return true; }
// Whether a Crescent Cloud plan is sold here (the plan's library is made by the computer that buys it).
constexpr bool MayBuyCloudPlan() { return true; }
// Whether this computer asks its account to be linked to the account's Personal Hub with no code (`/api/link`). Today's Crescent Cloud and Macs take that request from a Mac and
// refuse it from Windows, so a PC is paired with the code the Hub shows.
constexpr bool MayLinkThroughAccount() { return !BUILDFLAG(IS_WIN); }

// The service's request ids: 16 to 64 of A-Z a-z 0-9 - _.
inline bool IsLinkId(std::string_view id) {
  return id.size() >= 16 && id.size() <= 64 &&
         std::ranges::all_of(id, [](char c) { return base::IsAsciiAlphaNumeric(c) || c == '-' || c == '_'; });
}

// `GET /api/link` -> the open requests, at most five, each checked; anything malformed is skipped.
inline std::vector<LinkRequest> ParseLinkRequests(int http_status, std::string_view body) {
  std::vector<LinkRequest> requests;
  if (http_status != 200) return requests;
  const auto dict = ParseObject(body);
  const base::ListValue* list = dict ? dict->FindList("requests") : nullptr;
  if (!list) return requests;
  for (const base::Value& item : *list) {
    const base::DictValue* entry = item.GetIfDict();
    const std::string* id = entry ? entry->FindString("id") : nullptr;
    const std::string* name = entry ? entry->FindString("name") : nullptr;
    const std::string* platform = entry ? entry->FindString("platform") : nullptr;
    if (!id || !IsLinkId(*id) || !name || name->empty() || !base::IsStringUTF8(*name) ||
        base::UTF8ToUTF16(*name).size() > 64 ||
        std::ranges::any_of(*name, [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; }) ||
        !platform || (*platform != "ios" && *platform != "android" && *platform != "macos")) {
      continue;
    }
    requests.push_back({*id, *name, *platform});
    if (requests.size() == 5) break;
  }
  return requests;
}

// <origin>/api/link, or <origin>/api/link/<id>/code for the answer.
inline GURL LinkEndpoint(const GURL& origin, std::string_view answer_id = {}) {
  if (answer_id.empty()) return origin.Resolve("/api/link");
  return origin.Resolve("/api/link/" + std::string(answer_id) + "/code");
}

// The answer's body, or nullopt for anything that is not one of this Hub's pairing codes.
inline std::optional<std::string> LinkCodeBody(std::string_view pairing_url) {
  constexpr std::string_view kPrefix = "crescent-pair://v2?d=";
  if (!base::StartsWith(pairing_url, kPrefix) || pairing_url.size() > 4000 ||
      !std::ranges::all_of(pairing_url.substr(kPrefix.size()),
                           [](char c) { return base::IsAsciiAlphaNumeric(c) || c == '-' || c == '_'; })) {
    return std::nullopt;
  }
  base::DictValue body;
  body.Set("code", pairing_url);
  return base::WriteJson(body);
}

// ---- Moving the Hub to another computer (issue #274; docs/design/hub-switch.md, section 5.1) ----
// The account service's three new actions of `POST /api/hub-setup` (offer, accept, cancel) and lookup answer with the row, which now also says `moveSeq` and `move`
// ({"id", "to": "this"|"other"} or null). An old service answers `400 invalid_request` to the actions and has neither field.
struct HubMoveAnswer {
  int status = 0;
  bool row = false;            // a 200 with a role, ready and initialized: the answer is the account's row
  std::string error;           // the body's `error` of a refusal: not_owner, not_ready, target_hosts, move_conflict, move_cancelled, invalid_request, …
  std::string role;            // none | host | client
  std::string relationship;
  std::string hosting;
  bool ready = false;
  int64_t move_seq = 0;
  std::string move_id;         // "" when no move is pending or accepted
  std::string move_to;         // "this" | "other" | ""
};
inline HubMoveAnswer ParseHubMoveAnswer(int http_status, std::string_view body) {
  HubMoveAnswer answer;
  answer.status = http_status;
  const std::optional<base::DictValue> row = ParseObject(body);
  if (!row) return answer;
  if (const std::string* error = row->FindString("error")) answer.error = error->substr(0, 64);
  if (http_status == 409) {
    answer.move_seq = static_cast<int64_t>(row->FindDouble("moveSeq").value_or(0));
    return answer;
  }
  const std::string* role = row->FindString("role");
  if (http_status != 200 || !role || !row->FindBool("ready").has_value()) return answer;
  answer.row = true;
  answer.role = *role;
  if (const std::string* relationship = row->FindString("relationship")) answer.relationship = *relationship;
  if (const std::string* hosting = row->FindString("hosting")) answer.hosting = *hosting;
  answer.ready = *row->FindBool("ready");
  answer.move_seq = static_cast<int64_t>(row->FindDouble("moveSeq").value_or(0));
  if (const base::DictValue* move = row->FindDict("move")) {
    if (const std::string* id = move->FindString("id")) answer.move_id = id->substr(0, 64);
    if (const std::string* to = move->FindString("to")) answer.move_to = (*to == "this" || *to == "other") ? *to : std::string();
  }
  return answer;
}
// The body of one of the actions. `to` is the target installation's SHA-256 (hex), only for offer; `seq` only for offer and cancel; `move` is the move's UUID.
inline std::string HubMoveBody(std::string_view action, std::string_view relationship, std::string_view to, std::string_view move, int64_t seq) {
  base::DictValue body;
  body.Set("action", std::string(action));
  if (!relationship.empty()) body.Set("relationship", std::string(relationship));
  if (!to.empty()) body.Set("to", std::string(to));
  if (!move.empty()) body.Set("move", std::string(move));
  if (seq > 0) body.Set("seq", static_cast<int>(seq));
  return base::WriteJson(body).value_or("{}");
}

// How often to look: every 15 s for the first ten minutes after phone sync is on and the Profile signed in (the person is probably
// setting up their phone now), then every minute. A phone's request lives ten minutes and it asks again while it waits.
inline constexpr base::TimeDelta kLinkQuickPeriod = base::Minutes(10);
inline constexpr base::TimeDelta kLinkQuickInterval = base::Seconds(15);
inline constexpr base::TimeDelta kLinkSlowInterval = base::Minutes(1);
inline base::TimeDelta LinkPollDelay(base::TimeDelta since_start) {
  return since_start < kLinkQuickPeriod ? kLinkQuickInterval : kLinkSlowInterval;
}

// Two or more Profiles of this computer can be signed in to the same account (the Hub computer's Default and a second Profile). A phone of that account is linked once: ONE of those Profiles
// looks for the phone's request, makes the code and answers; the others stay quiet, so there are never two codes and never a refusal for having two Profiles (owner rule 2026-12-12).
struct LinkProfile {
  std::string folder;  // the Profile's folder name ("Default", "Profile 1")
  bool owns_hub;       // the account service says this Profile hosts the account's Hub
};
// The index of the Profile that links phones, -1 when there is none: the one that owns the Hub, else the first by folder name. Every window of every Profile asks with the same list, so they
// all name the same one; when that one signs out or closes, the next ask names the remaining one.
inline int ProfileThatLinksPhones(const std::vector<LinkProfile>& profiles) {
  int best = -1;
  for (int i = 0; i < static_cast<int>(profiles.size()); ++i) {
    if (best < 0 || (profiles[i].owns_hub && !profiles[best].owns_hub) ||
        (profiles[i].owns_hub == profiles[best].owns_hub && profiles[i].folder < profiles[best].folder)) {
      best = i;
    }
  }
  return best;
}
// Whether a code is made for a phone's request. `signed_in`: the Profiles of this computer with a session (the saved files and the loaded ones); `same_account`: those of them that are loaded and
// known to be signed in to this account. A Profile signed in to something unknown (another account's, or one not read yet) is not guessed about: the person is told (the Hub is the whole
// browser's, so a phone of another account would see its Spaces). `leader`: this Profile is ProfileThatLinksPhones.
inline bool MayMintLinkCode(int signed_in, int same_account, bool leader) {
  return leader && same_account >= 1 && signed_in <= same_account;
}

// The loader's "Try again" (retryStart) is for the computer the account names as its Hub. It also goes on where this computer was named and the Hub here could not yet be given to
// the account, because its vault had to be set aside and could not be moved (a file held open): nothing marks this computer as the host until that is through, and the button is
// the page's only way to have it tried again. What it does is a lookup, never a claim.
inline bool MayRetryStart(bool onboarding_host, bool vault_not_moved) { return onboarding_host || vault_not_moved; }

// Whether a loaded Profile counts as "another Profile that keeps the account" for the one that wants to sign out: it is signed in (not signing out), to the same account, and its own sign-out has not
// failed. A Profile stuck in a failed sign-out is not one that can keep the Hub: the same rule leaves it out of the Profiles that may link phones, so counting it would let this Profile sign out
// and leave only a Profile that links nothing.
inline bool KeepsTheAccount(bool signed_in, bool sign_out_failed, bool same_account) { return signed_in && !sign_out_failed && same_account; }

// Which Profiles with a saved session are known to be signed in to `account_id`, without loading or decrypting any session. `session_folders`: the folder names of the Profiles that have a session
// (the saved files and the loaded ones); `same_loaded`: the folder names of the loaded Profiles known to be signed in to this account; `recorded`: Local State's {folder name: account id}
// (kProfileAccountsPref), written when a Profile signs in or its session is checked and cleared when it signs out. A Profile that was closed (Chromium unloads a Profile when its windows
// close) still counts when its recorded id is this account's. An empty or different or missing id never counts: a Profile that is not known is not guessed to be the same account.
inline int CountSameAccountSessions(const std::vector<std::string>& session_folders, const std::vector<std::string>& same_loaded, const base::DictValue& recorded, std::string_view account_id) {
  int count = 0;
  for (const std::string& folder : session_folders) {
    if (std::find(same_loaded.begin(), same_loaded.end(), folder) != same_loaded.end()) {
      ++count;
      continue;
    }
    const std::string* id = recorded.FindString(folder);
    if (!account_id.empty() && id && *id == account_id) ++count;
  }
  return count;
}

// How long a code made for a linked phone stays usable before the browser ends it (the phone uses it within seconds).
inline constexpr base::TimeDelta kLinkCodeLife = base::Minutes(3);

}  // namespace crescent::cloud

#endif  // CRESCENT_CLOUD_ACCOUNT_POLICY_H_
