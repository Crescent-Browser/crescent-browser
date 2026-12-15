// Copyright 2026 Crescent Authors. MIT License.
// The two routes between a Hub Mac and a Mac that joined it, as the Welcome page and Settings show and change them: the home network ("Same Wi-Fi", always there) and an optional VPN
// route to reach the Hub away from home (vpn_route.h has the rules, native/core/sync/desktop_replica.h the sync side).
//
// - The Hub Mac picks a provider; Check finds this Mac's own address on that VPN (or validates a typed one), confirms the RUNNING Hub answers on it as the same Hub it answers as on
//   127.0.0.1, then records it in the vault's `settings` (PhoneSync::PublishVpnRoute): sealed with the vault key, so the account service never sees it.
// - A joining Mac reads that record from its own copy of the vault, and Check contacts the Hub there. The address is kept as a second route only when the answer is signed by the Hub key
//   this Mac pinned when it paired: the same check the LAN route is verified with (DesktopSyncJoin::VerifyVpn -> DesktopReplica::VerifyVpnRoute).
// Describe reads this Mac's own interfaces only and contacts nothing. Check is what contacts the Hub: the Welcome page and Settings run it by themselves once
// when this Mac is already on the VPN (and, on the Hub Mac, a provider is picked), and again whenever a person presses Check connection.
// Turn off wins over any check still running, whoever asked for it and whether or not its page is still open: a check started before the last TurnOff records nothing (the Hub Mac
// publishes nothing, a joining Mac keeps no answer), and the Hub Mac's publications and retractions of the record run one at a time, in the order asked for (vpn_route.h:
// RouteWrites). A joining Mac's clear waits for a verification under way instead of being dropped (DesktopSyncJoin::ClearVpn).
// A joining Mac remembers that its person turned the route off (Local State, workspace_prefs.h: kHubVpnDeclinedPref, for the Hub it is joined to).
// Its `vpn` says `declined: true` and its row is not "Ready". Only an explicit Turn on takes that back.
#ifndef CRESCENT_HUB_ROUTES_H_
#define CRESCENT_HUB_ROUTES_H_

#include <string>

#include "base/functional/callback.h"
#include "base/values.h"

namespace crescent::vpn {

// Every call answers on the UI thread with the same dictionary (omitted keys are unknown or empty):
//   role: "host" | "client" | "none". A Hub Mac whose Hub is not running is still "host", with hubRunning false.
//   busy: true when a check could not start because another action is running (ask again)
//   lan:  {kind: "wifi"|"wired"|"none", label, ssid?, address?, pill, lastReached?}
//   vpn:  {saved, provider, address?, thisMac?, needsTyped, onVpn?, pill, detail, lastReached?, declined?}
// `pill` is "ready" | "setUp" | "checking" | "unreachable" | "silent". "silent" is a route verified earlier whose Hub does not answer now (a joining Mac: it did not answer the last time
// this Mac asked; a Hub Mac: its Hub is not running), with `lastReached` (ms since the epoch) when it last did; it returns to "ready" by itself when the Hub answers again.
// A joining Mac's rows follow the answer of its own pulls, and the routine once-a-minute pull does not change them while it runs. `detail` is a vpn_route.h Detail name. `ssid` is present only when Location Services already allows it.
using Reply = base::OnceCallback<void(base::DictValue)>;

// `provider_hint` is the provider the page has picked (it picks before it checks); empty means the saved or offered one.
void Describe(const std::string& provider_hint, Reply reply);
// Hub Mac: finds or validates this Mac's address on `provider` (`typed_address` for WireGuard and Other), confirms the Hub answers on it and records it.
// Joining Mac: contacts the Hub's offered address. For either role, pass `turn_on` only for a control that explicitly enables the route.
void Check(const std::string& provider, const std::string& typed_address, bool turn_on, Reply reply);
// Hub Mac: takes the route out of the vault (after a publication under way) and forgets it. Joining Mac: forgets the second route it verified (after a verification under way)
// and records that the person turned it off. Either way, no check started before it records anything.
void TurnOff(Reply reply);
// The switch turned on again: forgets the user's Turn off, then answers as Describe.
void TurnOn(const std::string& provider_hint, Reply reply);

}  // namespace crescent::vpn

#endif  // CRESCENT_HUB_ROUTES_H_
