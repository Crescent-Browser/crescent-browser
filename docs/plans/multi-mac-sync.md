# Joining a personal Hub from Crescent Browser

## Goal and scope

Use one vault on a Mac mini from three real applications: Crescent Browser on the mini, Crescent Browser on a MacBook, and Crescent Mobile on an iPhone. The mini owns the Hub journal. Each client has its own identity, local browsing state, and durable queue of changes. LAN and the owner's tailnet are alternative ways to reach the same Hub. This is follow-on desktop client work beyond the original one-desktop first-release decision, DEC-SYNC-V1.

## What the T3 Code implementation teaches us

Source reviewed from upstream main at `9a08ffb84084c441dcf4a2f595682a44632ecc89` in the owner's Downloads clone. These are observations from the source.

| T3 Code behavior | How it applies to Crescent |
| --- | --- |
| Both clients select one host environment. The desktop can operate with its local server switched off. LAN and tailnet endpoints can refer to the same environment. [Remote access](https://github.com/pingdotgg/t3code/blob/9a08ffb84084c441dcf4a2f595682a44632ecc89/docs/user/remote-access.md) | Make hosting and joining explicit in desktop Settings. An address is a route. Persist the vault identity and pinned Hub key independently of addresses. |
| The host persists events in sequence order and publishes them after transaction commit. [Event store](https://github.com/pingdotgg/t3code/blob/9a08ffb84084c441dcf4a2f595682a44632ecc89/apps/server/src/persistence/OrchestrationEventStore.ts) | Use the existing Hub journal and device outbox. Commit locally before sending, and resume from durable state after a disconnect or lost response. |
| On reconnect the server selects bounded replay or a current snapshot. The client replaces its projection from a snapshot and ignores events it has already applied. [Server replay](https://github.com/pingdotgg/t3code/blob/9a08ffb84084c441dcf4a2f595682a44632ecc89/apps/server/src/orchestration-v2/ThreadStream.ts) · [Client reducer](https://github.com/pingdotgg/t3code/blob/9a08ffb84084c441dcf4a2f595682a44632ecc89/packages/client-runtime/src/state/threadStream.ts) | Crescent's signed, encrypted v2 protocol already provides bounded pull, bootstrap, retries and verification. Reuse its conflict semantics and keep one cursor per replica. A client can edit while its Hub sleeps. |

T3 Code's environment credentials and WebSocket messages belong to its application. Crescent uses its own membership, device keys, sealed storage, acknowledgments and Recovery Kit. No T3 source or credentials are imported.

## Starting point

At Crescent `328a5fd`, desktop Phone sync starts a local `SyncHubService` and `DesktopHub`. `PhoneSync` owns the collector, publisher record and apply path. The iPhone already joins via the Crescent account and syncs over a verified route. `HubClient` and `DeviceCore` accept a joining platform of `macos`. The audit's three-peer loopback test exercised the core with one Hub and two synthetic clients, including an offline Mac edit. Production desktop enrollment, remote transport, and browser reconciliation still need integration. The supported tree is Profiles, Spaces, folders, pins, Favorites and pin reminders. Today-tab publication is separate reader-v4 work.

## Implementation proposal

1. **Explicit role.** Represent Off, Host this Hub and Join an existing Hub in the browser. An existing enabled host resumes as Host. A client launches without founding a vault, opening a listener, advertising Bonjour or responding to account-link requests as a host. Require an explicit user action for changing an established relationship. Disconnect preserves local browser data.
2. **Enroll and bind the replica.** Join the mini's vault under a fresh device identity, with the mini's saved Recovery Kit and membership approval. Reuse the existing authenticated account link where its contracts permit a desktop requester. A QA enrollment using an operator-provided, short-lived Hub pairing code should use the existing checks and approval. Treat the code as secret and keep it out of command arguments, logs and evidence. Store the device key and secret namespaces with the platform protection already used for sync. Keep the remote replica separate from an existing host store. Reject a mismatched vault, Hub key or account.
3. **Drive the real transport.** Connect the production desktop to the shared `HubClient` through a bounded, cancelable transport on a sequenced worker. Use only the validated private-network route set for this feature. Disable ambient cookies, redirects and browser authentication on these requests. Preserve response size limits for reads and reject unverified responses. Rediscovery or a change from Wi-Fi to tailnet must verify the pinned Hub before accepting a new endpoint.
4. **Connect actual browser changes.** Bootstrap before interpreting an empty tree as deletion. Reuse the desktop collector, publish planner and apply planner against the client's device core. Track the acknowledged baseline and stable node IDs durably. Suppress echo from remote application and keep edits made during an in-flight pass. Existing mixed or independently populated Profiles need an explicit non-destructive import/merge policy. Start live QA with disposable profile directories on both Macs. Private URLs, cookies, site storage and credentials stay local.
5. **Reconnect and observability.** Coalesce local edits, network changes, wake and manual sync. Drain the outbox across quit/restart with bounded work and backoff. Surface role, Hub identity, verified route, pending count, last successful sync, revocation and update-required states. Ensure late callbacks from a previous session cannot change the current relationship. Destructive host administration belongs to the mini.

## Independent design review and implementation gates

Two independent Astra reviews identified the following requirements for the first browser slice.

- **Enrollment compatibility.** The existing account link policy accepts phone platforms and automatically approves eligible requests. A first Mac-to-Mac QA flow can use the existing short-lived manual pairing code with a matching check number and explicit host approval. Give it a separate Settings entry. Keep automatic macOS account enrollment behind an explicit requester/claim/approval contract. A saved Kit is a gate on the host. The joining device never needs the Kit contents.
- **Bootstrap and Profile binding.** Approval and successful initial pull are separate states (`HubClient::PairPoll`, `BootstrapNow`). Persist or recover that boundary across process death. Before projecting anything, bind an explicitly selected remote Profile ID to a dedicated, empty regular local Profile. `PlanApply` only reaches covered local IDs and the existing browser adapter cannot create a missing Chromium Profile. Preserve that binding across relaunch and use it to scope collection. Two Profiles with identical names must stay distinct.
- **Offline causality.** Capture eligible local changes against the last browser-applied baseline before an incoming pull advances the device cursor. Keep captured intent, server acknowledgement and applied browser state distinct. A locally visible pending change cannot prove server acceptance. Use durable idempotency across the transaction that queues a command and the write that records browser progress. Include process termination between these writes, edits to the same operation group, and lost replies in the tests.
- **Relationship storage.** Bind the client database, published and applied records, node-ID map, local Profile map, pending work and deletion tracking to the same vault and device. The client cannot invoke host repair, purge, or re-publication over a damaged baseline. On mismatch or corruption, pause the relationship while preserving pending local work.
- **Transport ownership.** The current core transport is synchronous and the host worker can block shutdown. Give remote I/O its own cancellable lifetime, per-request/pass deadlines and response bounds. Validate the actual destination after name resolution, use direct connections, and accept a replacement route only after signed verification. Test disconnect and quit against a silent peer and callbacks from an obsolete session.
- **First vertical acceptance.** On a mini with an existing QA folder and pin, join from a dedicated MacBook Profile, bootstrap, show that folder and pin in the browser, and reopen without a second Hub or duplicate. Create one local pin while offline, quit, resume and deliver it once. Exercise the three peers on one vault before expanding the synced surface. Record any unbuilt or unverified part at handoff.

## Validation and live handoff

Track source commits, unsigned or QA build identity, route, synthetic node counts, queue status and elapsed time for each run. Record component, browser and physical-device outcomes separately.

- **Component.** One Hub and two uniquely identified members register, write one tagged pin apiece, and converge. Queue a Mac edit offline, restart the client, edit a different operation group on iOS, reconnect and check both outboxes and the complete ordered tree. Exercise lost responses, stale cursors, rejected identities and revocation. Run the existing protocol and native sync suites.
- **Production browser.** Start two isolated Crescent instances. Host on one, join from the other using the user-visible entry point. Observe only the host listening. Create, edit, reorder and remove synthetic nodes through the UI from each side. Reopen the client and verify its role, vault and changes persist. A hello response alone establishes reachability.
- **Physical run.** Use a dedicated synthetic data directory on each Mac and disposable iOS state with a compatible account environment. The mini enables Phone sync and confirms its Kit. The MacBook joins that Hub, then the iPhone joins the same vault. Check one tagged pin originating on each device, correct Profile/folder placement, offline replay, Hub restart and a Wi-Fi/tailnet route change. Test on Wi-Fi with the phone's USB cable unplugged. Confirm a private tab and a test site's storage stay local.
- **Handoff if remote login is unavailable.** Give the Mac mini build session the reviewed commit, reproducible build commands and a synthetic launch command. The operator enters account and pairing secrets locally and returns a redacted Hub-ready status with build revision, hostname and port. A build from an older commit can act as a compatibility host once verified. The MacBook must run a client-capable binary for three-product acceptance.

## Implemented QA slice and live results

The non-official macOS build accepts `--crescent-join-hub-qa` with a dedicated user-data directory and mock keychain. Settings → Account can enroll this browser, display the comparison number, poll for approval, bootstrap, bind an empty regular local Profile to one Hub Profile ID, and show a bounded tree preview. The operator confirms the preview revision, queues a uniquely identified synthetic Favorite and uses **Sync now**. An enrolled Mac can enter another private IPv4 address and port under **Verify route**, including when the original route failed before first bootstrap. A probe authenticated by the pinned Hub must succeed before the replacement is persisted. Pausing preserves membership. Reopening the QA directory without client mode displayed the host-role refusal and opened no TCP listener in the two-Mac run.

Astra's code review reproduced a cross-Profile replay case when a queued write targeted a Space that moved between Profiles before delivery. The QA write now targets only the bound Profile's immutable Favorites parent. The native tests cover an older Space-targeted outbox, interrupted enrollment and its local cancellation, missing Profiles, and commands that reach the journal but produce no current Favorite. A missing or moved Favorite has its own status. A successful transport pass can report that the item has since been removed.

### Evidence from two physical Macs

- **Component run at `4af45fe`.** On both LAN and tailnet the MacBook used the new replica and socket transport to reach the Mac mini's synthetic Hub. It read a host pin, sent its own Favorite and verified a signed response. A committed write with a deliberately lost acknowledgement was retried with the same journal head. The LAN run also reconstructed the client in a fresh process with its synthetic store.
- **Running browsers at `4af45fe` (MacBook QA client) and `328a5fd` (mini compatibility host).** The client compiled against pinned arm64 Chromium on the mini and ran on the MacBook. The normal host pairing prompt and client Settings showed matching check numbers. The client verified the LAN endpoint. A pin created using the mini's native **Pin Tab** action appeared in the MacBook preview. With the mini browser closed, the MacBook queued a test Favorite, restarted, retained one pending command, and reported an unavailable Hub on retry. Restarting the mini reopened the same vault and port. The MacBook drained to zero and showed the Favorite as confirmed. With a native Space registered, the identical tagged Favorite appeared in both browser accessibility trees. The client process had no TCP listener.
- **Fixture finding.** The older mini build can publish an implicit Home for a pristine profile. The Hub accepted the Favorite while the native mini UI still showed no Favorites. Initializing a real Space in the disposable host fixture allowed the existing apply path to materialize the Favorite. The launcher seeds a named Space on a new host and leaves the client Profile empty. Journal acceptance, client preview and host UI are separate assertions.
- **Route changes in the running browsers at `9fae86e`.** The MacBook reopened its paired directory on LAN. Settings refused a loopback address and retained the verified LAN route. The MacBook then verified the mini's Tailscale address, sent a second tagged Favorite and drained its queue. Two probes on the way back to LAN reported `ROUTE_UNVERIFIED` and preserved the working tailnet address. A later retry verified LAN without re-enrollment. After **Sync now**, both browser windows showed the same two distinct Favorites and the MacBook showed zero pending commands. The cause of the two transient refusals remains unknown.
- **Automated checks at `9fae86e`.** All 50 protocol tests, 10 native core suites, and 24 Chromium smoke suites passed. The desktop replica suite recorded 197 passing checks, including switching routes before first bootstrap. The pinned arm64 Chromium browser built on the mini and its packaged application passed strict code-signature verification.

Ordinary MacBook sidebar pin capture and remote edits applied to the MacBook sidebar, general Profile merge, automatic account enrollment for a second Mac, and automatic client sync on edits/wake/network changes are further integration work. Physical iPhone enrollment into this same vault and real Keychain behavior are still unverified.

### Commands for the desktop build session

Run these from a prepared PR checkout on the mini. The build uses the checkout's existing pinned Chromium tree and output directory.

```sh
tools/multi-mac-hub-qa.sh build
tools/multi-mac-hub-qa.sh launch
```

In the QA host window choose **Settings → Account → Phone sync → Turn On**, save and confirm its disposable Kit, then take the pairing code from the dev Hub (`--code-file`, as `tools/chromium-mac-sync-qa.mjs` does), because Settings no longer shows **Show Pairing Code** (2026-12-07). On the MacBook with a component QA package built from this PR, run:

```sh
tools/multi-mac-hub-qa.sh launch-client "/path/to/Crescent Browser.app"
```

Enter the invitation in **Settings → Account → Join a personal Hub (QA)**. Compare the two windows' check numbers privately, approve on the mini, and choose **Check approval** on the MacBook. Select the intended Hub Profile, confirm its preview revision, queue a test Favorite, and sync. Verify that the mini's Favorites and the MacBook preview contain the same tag. Reopen an existing test with its printed `--user-data-dir` and original role flags to exercise restart. Each new invocation of the launcher creates a separate fixture.

To repeat the network check, enter the mini's numeric Tailscale IPv4 address and Hub port under **Alternate Hub route**, then choose **Verify route**. Check **Last verified Hub route** before sending a new Favorite. Repeat with the mini's LAN IPv4 address and the same port. On each route, check the pending count reaches zero and compare the tags in both windows. Both routes use the same enrollment. This manual Mac QA pairing uses a one-time invitation and requires no shared username or password.
