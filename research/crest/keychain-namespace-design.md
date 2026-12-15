# Keychain namespace (E1) — design v10, for design review

Status: design agreed in review round 10 (2026-11-17), after the one remaining test-list
correction it asked for. Implemented 2026-11-18; the build changed it in two places, both
marked "Implementation" below: crash reports no longer make the default directory used,
and the alert bounces the Dock icon. Port plan PR 3; this answers the open
requirements of review rounds 3–5 (`port-plan.md`, "PR 3") and the design reviews of v6
(round 6, findings 1–10), v7 (round 7, finding 4 left open plus new findings 1–5), v8
(round 8, findings 1–4 and the still-open allowlist item) and v9 (round 9, findings 1–2).

## Goal and guarantee

Crescent keeps its Safe Storage key (the macOS keychain item that OSCrypt's key comes from)
under its own name instead of the "Chromium Safe Storage" item that every unbranded Chromium
build on the Mac shares. A keychain item's access list trusts the signer that created it, and
a data directory does not namespace it. So today Crescent dev, QA and future release builds
share one item with each other and with any other Chromium on the Mac.

Guarantee: **never worse than stock Chromium 157.** Crescent never picks a keychain item
automatically unless the directory's own records name it, or the directory is provably fresh.
Every other case stops startup before any encrypted store opens, and asks.

Out of scope (unchanged stock behaviour):
- A deleted item is recreated with a new random secret, and a denied or locked keychain
  leaves the key unavailable, both exactly as in stock Chromium. Making those cases
  non-destructive is the separate backlog design "keychain loss resilience" (round 4
  requirements).
- `--use-mock-keychain` uses a throwaway in-memory key, as in stock Chromium (see "Mock
  keychain").
- `headless_shell` and iOS construct `KeychainKeyProvider` in their own startup code
  (`headless_browser_impl.cc`, `application_context_impl.mm`). Crescent ships neither. If
  that changes, they need the same decision first. Chrome's own `--headless` mode goes
  through `ChromeBrowserMainParts` and is covered.

## Names

| Bundle ID | Service | Account |
|---|---|---|
| `org.crescent.browser` (release) | Crescent Safe Storage | Crescent |
| `org.crescent.browser.qa`, or `org.crescent.browser.qa.` + anything | Crescent QA Safe Storage | Crescent QA |
| `org.crescent.browser.dev`, or `org.crescent.browser.dev.` + anything | Crescent Dev Safe Storage | Crescent Dev |
| shared ("legacy") | Chromium Safe Storage | Chromium |

The bundle ID is `base::apple::BaseBundleID()`, which is the outer app's ID once
`chrome_main_mac.mm` has called `SetBaseBundleIDOverride` (before this hook). The table is
the whole derivation: a fixed lookup with two prefix rows, not a string transform. The
project's isolated QA packages (`org.crescent.browser.qa.<run>`) therefore share the QA
item (round 7, new finding 1). Any other ID, including the unbranded default
`org.chromium.Chromium` and `org.crescent.browser.beta`, is a build **without Crescent
names**:
- a fresh directory stops with "unknown build" and writes nothing (round 6, finding 8);
- at "unrecorded" it is offered only the shared item and Quit, and
  `--crescent-keychain-namespace=crescent` is refused with the "unknown build" code.

Names are used only to mint records for a fresh directory. After that, the directory's
records name the item, so a release build opening a QA directory keeps the QA item (round 2:
identity persists across bundles).

## Where it hooks in

On macOS in Chromium 157, `KeychainPassword` has one non-test consumer in the browser,
`os_crypt_async::KeychainKeyProvider`, and the old sync OSCrypt keychain path is gone.
`BrowserProcessImpl::PreMainMessageLoopRun()` constructs the provider (when
`features::kUseKeychainKeyProvider` is on, the default) and immediately calls
`os_crypt_async_->GetInstance(...)`. That method returns `void`, and an empty provider list
publishes an empty encryptor, so a stop cannot happen inside it (round 6, finding 3).

The decision runs in `ChromeBrowserMainParts::OnLocalStateLoaded()`, under
`#if BUILDFLAG(IS_MAC)`, immediately before `ApplyFirstRunPrefs()`.
- `OnLocalStateLoaded` is called from `PreEarlyInitialization()`, and its result is
  returned from there. `BrowserMainLoop::EarlyInitialization()` runs that before
  `CreateStartupTasks()`.
- The feature list and Local State are already loaded at this point
  (`ChromeFeatureListCreator`, from the main delegate).
- The thread pool (fenced until `CreateThreads()`) and the IO thread already exist. No
  Profile, cookie, Login Data, Web Data or tracked-pref store exists, and nothing has read
  the keychain password.
- It is earlier than v7's hook, so it also precedes `InitializePrefsFromMasterPrefs`, which
  `ApplyFirstRunPrefs` runs when an initial-preferences file is present (round 7, new
  finding 3). It precedes the `NativeMessagingHosts` directory that `PreCreateThreadsImpl`
  creates.

The outcomes:
- **Feature off:** if `kUseKeychainKeyProvider` is disabled, the decision does not run and
  no records are read or written (stock behaviour).
- **Selection:** the required record writes happen, then the decision assigns
  `KeychainPassword::GetServiceName()` and `GetAccountName()` on the UI thread, and
  startup continues. The provider reads them only when it fetches the key, on its worker
  after `GetInstance()`.
- **Stop:** the dialog (see "Stop") runs right here, synchronously, before
  `OnLocalStateLoaded` returns. Nothing after the hook (the `NativeMessagingHosts`
  directory, `ApplyFirstRunPrefs`, threads, `os_crypt_async_`, Profiles) runs until the
  choice has been written (round 8, finding 1).
  - Quit, and every stop with no UI, end the process right there with the stop's
    positive result code (`base::Process::TerminateCurrentProcessImmediately`, as
    Chromium does after its own dialog in `ChromeMainDelegate::OnResourceExhausted`), so
    `os_crypt_async_` is never constructed and no Profile is created (round 8,
    finding 3). Returning the code instead took content's early exit, whose teardown ran
    the fenced thread pool's tasks (the code-sign clone on its destroyed manager, Local
    State's last write) as the process exited and could crash it, losing the code.
  - A choice writes both primaries, assigns the names, and continues with
    `ApplyFirstRunPrefs()`.
  - The dialog is an `NSAlert` run with `-runModal` after activating the app.
    `NSApplication` already exists here: `RegisterBrowserCrApp()` runs in the main
    delegate before browser main. No Chromium dialog runs this early on Mac today, so
    the first integration test confirms on the dev build that the alert appears and takes
    input. If an alert can't be shown (no `NSApp`, or the app can't come to the front),
    the stop is treated as having no UI. It exits with the code; it never continues.

Result codes: a new positive value per stop kind ("conflict", "unrecorded", "unknown
build", "write failed") is added to `chrome/common/chrome_result_codes.h`, after the last
existing code and before `CHROME_RESULT_CODE_CHROME_LAST_CODE` (round 8, finding 4):
- the header's `static_assert` on the last code moves with it;
- the same values are added to `tools/metrics/histograms/metadata/stability/enums.xml`,
  as the header asks.
`RESULT_CODE_NORMAL_EXIT` (0) is never used for a stop, because a zero result continues
startup (round 7, new finding 5). The integration tests check that the exit shuts down
cleanly.

Making the names assignable: in Chromium 157 the two statics are `const` unless
`ALLOW_RUNTIME_CONFIGURABLE_KEY_STORAGE` is defined, and nothing defines it (round 6,
finding 1). Patch 0004 adds `config("runtime_configurable_key_storage")` with that define to
`components/os_crypt/common/BUILD.gn` and adds it to the `keychain_password_mac` target's
`public_configs`. That way every file that includes the header, such as
`keychain_key_provider.mm`, sees the same non-const type. `keychain_password_mac.mm` itself
is not patched.

Child processes are unchanged. They use the brokered encryptor, and no names are passed to
them.

Code: `chromium/crescent/keychain_namespace.{h,cc}`, pure. It covers record parsing, the
decision table, the freshness test and the name lookup, and is unit-tested by a new
`keychain_namespace_smoke` target. File reads and writes plus the dialog live in
`keychain_startup_mac.mm`; the integration checks are `tools/chromium-keychain-smoke.mjs`. The hook
is about 12 lines in `chrome_browser_main.cc`; the BUILD.gn config is a few more. Both are
in patch 0004.

## Records

A record is JSON: `{"version":1,"service":"…","account":"…","namespace":"crescent"|"legacy"}`.
A record is valid when the version is 1, both names are 1–128 bytes of printable ASCII
(bytes 0x20–0x7E, not `isprint()`), and the namespace is known. Two records name **the same
item** when their service and account are byte-for-byte equal.

The v6 `directory_id` field is dropped (round 6, finding 10). It was in neither validity nor
equality. A directory copied whole, records included, is meant to keep its item.

| | Where | Written | Role |
|---|---|---|---|
| R1 | `<user-data-dir>/Crescent Keychain` | synchronously, before acquisition | primary |
| R2 | `<user-data-dir>/Crescent Keychain Backup` | synchronously, before acquisition | primary |
| R3 | Local State pref `crescent.keychain` | normal Local State write, later | backup |
| R4 | each Profile's Preferences pref `crescent.keychain` | when the Profile loads, later | backup |

- R1 and R2 are written with `base::ImportantFileWriter::WriteFileAtomically`, which is
  synchronous (temp file, flush, rename) and returns success. A power loss can still tear a
  file. A torn primary does not parse, so it is "unknown".
- R3 and R4 are later backups only. They never need to exist before acquisition.
- **R3** is read from the loaded Local State. Its result follows
  `local_state()->GetInitializationStatus()` (round 6, finding 7):
  - `INITIALIZATION_STATUS_SUCCESS`: valid, or absent when the key is missing;
  - `INITIALIZATION_STATUS_CREATED_NEW_PREF_STORE`: absent;
  - any other status (an error, or still waiting): unknown, whatever the in-memory
    prefs hold. A corrupt Local State is moved aside and replaced by empty prefs, so a
    missing key there proves nothing.
- **R4** is read by an early JSON pass over every directory directly under the user-data
  dir that holds a `Preferences` file, custom `--profile-directory` names included. The pass
  never constructs a Profile and reads only the `crescent.keychain` key. It runs only when
  the primaries are not both valid and the same item.

The pref `crescent.keychain` is registered on Local State (`RegisterLocalState`) and on
Profile prefs (`RegisterProfilePrefs`). An unregistered pref reads as missing and can't be
set (`components/prefs/pref_service.cc`), which would make R3 always "absent" (round 7,
new finding 2). The R4 pass reads the JSON file directly and doesn't depend on this.

Read results: **absent** (the file or key is not there, confirmed by a successful lookup),
**valid**, or **unknown**. Unknown covers parse errors, invalid fields, I/O errors,
enumeration failures and the Local State statuses above. Unknown never counts as absent.

## Decision table

Evaluated in this order:

1. **R1 and R2 both valid and the same item:** select it. This is the fast path; the
   backups are not read.
2. **R1 or R2 unknown, or both valid but different items:** stop with "conflict". No
   primary wins. The backups are still read for this stop, so that the dialog can offer
   every distinct valid item found in R1–R4 as an explicit button. A torn primary, with the
   other absent and a valid R3, offers R3's item (round 7, new finding 4). Nothing is
   selected automatically.
3. **Exactly one primary valid, the other absent:** read the backups. Select the surviving
   primary's item only if every backup is absent or names that same item, and rewrite the
   missing primary from it first. Any backup that is unknown, or that names a different
   item, means stop with "conflict" (round 6, finding 2). The common crash case (R1
   written, R2 not, no backups yet) therefore rewrites R2 from R1.
4. **R1 and R2 both absent:** read the backups.
   - At least one valid backup, all valid backups the same item, and none unknown: select
     it, and rewrite both primaries first.
   - Any backup that disagrees or is unknown: stop with "conflict".
   - No backups at all: apply the freshness test.
     - Fresh, with Crescent names for this bundle: mint them, and write R1 and R2 first.
     - Fresh, but an unknown build: stop with "unknown build".
     - Not fresh: stop with "unrecorded".

Every required write must succeed (both primaries for a mint, a rewrite or an explicit
choice). Otherwise startup stops with "write failed". The switch below is consulted only
once the table has reached "unrecorded"; on every other branch it is ignored, with a log
line (round 6, finding 5).

### Freshness

A directory is fresh only when all four conditions hold:
- **(a)** Local State's initialization status is `INITIALIZATION_STATUS_CREATED_NEW_PREF_STORE`
  (its original read was `PREF_READ_ERROR_NO_FILE`; `read_error_` is not cleared by later
  writes). A parse or access error is not fresh.
- **(b)** Enumerating the user-data dir, and the allowlisted directories in it, succeeded.
  An enumeration or stat failure means "unknown", never empty.
- **(c)** Every entry matches the measured allowlist, including the children each
  allowlisted directory may hold.
- **(d)** None of the hard-reject entries is present, whatever the allowlist says:
  - any directory not on the allowlist, so any `Default`, `Profile *` or custom Profile
    directory;
  - `Cookies`, `Login Data`, `Web Data`, `Preferences`;
  - any `Crescent Keychain*` temp file.

What exists before this hook on a never-used directory, from the source (round 7, finding
4). The measurement below confirms or corrects it:

| Entry | Kind | May contain | When |
|---|---|---|---|
| `SingletonCookie`, `SingletonLock`, `SingletonSocket` | links | — | always |
| `Variations` | file | — | always |
| `BrowserMetrics` | directory | only files named `BrowserMetrics-*.pma` | every non-headless launch (`InstantiatePersistentHistograms`) |
| `Crashpad` | directory | only `new`, `pending`, `completed` and `attachments` (their contents not inspected), and the file `settings.dat` | only when the user-data dir is the default one (`DIR_CRASH_DUMPS`) |
| `chrome_debug.log` | file | — | when logging to a file is on (a logging build, or `--enable-logging`) |

`First Run`, `Last Version` and `NativeMessagingHosts` are created after this hook, and
`Crashpad` never appears in a custom `--user-data-dir`. The `.pma` name holds a time and a
pid, which is why its directory gets a pattern rather than a literal. A log holds no
encrypted data, so allowing it can't hide a used directory (round 8, R7.4).

Crashpad's database creates its four directories in `Initialize`. Chromium then calls
`SetUploadConsent` on every browser start, consent or not. That opens the settings, which
creates `settings.dat` before this hook (`components/crash/core/app/crashpad.cc`; round 9,
finding 1). The crash-metrics file `CrashpadMetrics-active.pma` would be written at the
user-data root, not inside `Crashpad`, and only with stats consent, which
`GetCollectStatsConsent()` never gives on a non-official build. It is not on the list. If an official build
later allows consent, `CrashpadMetrics-active.pma` at the root joins the list then, from a
new measurement.

**Implementation: crash reports.** The default directory's `Crashpad` collects crash reports
from every user-data directory of the build, not only its own: `DIR_CRASH_DUMPS` is
always under the default directory ("The crash reports are always stored relative to the
default user data directory", `chrome/common/chrome_paths.cc`). On the development Mac the
dev build's default directory held nothing but `Crashpad`, with three reports in `pending`
from QA runs on throwaway directories. Under the agreed rule (each database directory
empty) that directory would count as used, and the first real launch on it would stop with
"unrecorded". A crash report holds no data encrypted with the Safe Storage key, so the
database directories' contents are no longer inspected; their names, `settings.dat`, and
the default-directory condition still are.

The allowlist is measured at the hook, not guessed. A logging build enumerates a never-used
directory at the hook point, recursively, in two configurations:
1. the default user-data directory;
2. a throwaway `--user-data-dir`.
Each is run twice, logging to a file and logging to stderr only.
Both listings must pass the freshness rule, and they are kept with the test that freezes
the list in `keychain_namespace.cc`.

Measured 2026-11-18 on the dev build, with windows (not headless), mock keychain and the
test switch: a throwaway directory logging to a file and one logging to stderr were both
fresh and minted the dev item. The default directory wasn't launched: on macOS it can't be
redirected (the Library path ignores `HOME`), and a launch would have minted the dev item
into the real default directory. Its `Crashpad` tree was measured by listing it instead
(above), and the unit test uses that tree. A list that turns out too small fails closed: the
dialog appears and nothing is minted. The measurement is run before the feature is
enabled in any build.

### Stop

"Stop" means a modal native alert (NSAlert, before any browser window exists), then an exit
with the stop's result code unless an explicit choice was made. The alert names the
user-data dir and explains that opening the data with the wrong item would sign the user
out of sites and lose saved passwords. Quit is the default button and Esc.

**Implementation: activation.** A browser started from a background process (a terminal, a
test runner) can't take focus on current macOS, so the alert opens behind other windows.
The alert also requests critical attention, which bounces the Dock icon until the app is
active; it has no effect when the app is already active (a Dock or Finder launch).

**Known limitation: accessibility.** The alert runs before `-[NSApplication run]` has
finished launching the app. An accessibility client's request for the app's windows got no
answer (`kAXErrorCannotComplete`) while the alert was up; the main thread sat idle in the
alert's modal loop. Chromium's own pre-launch alert (`MaybeInstallFromDiskImage`) runs at the
same stage. Return and Esc both quit, so keyboard users can always leave. Whether VoiceOver
can read the alert is unverified; that check belongs with the accessibility pass.
- **"conflict":** one button per distinct item found in the records ("Use “Crescent Safe
  Storage”", "Use “Chromium Safe Storage”").
- **"unrecorded":** "Use the shared Chromium item", described as the item Crescent builds
  before this one already used, so the folder's sign-ins and passwords open with it. "Use
  Crescent's own item", described as new: it will not open anything already saved in this
  folder. Quit stays the default. A build without Crescent names offers only the shared
  item and Quit.
- **"unknown build":** Quit only. This build has no Crescent names.
- **"write failed":** Quit only, with the OS error.

A choice is an explicit decision, not an automatic fallback. Both primaries are written with
it, and must succeed, before startup continues. With no UI (`--headless`, or
`--noerrdialogs`, which headless mode also adds), a stop shows no dialog: it logs one line,
and the process ends with the result code. No item is chosen by default. The switch
`--crescent-keychain-namespace=<legacy|crescent>` makes the same explicit choice without a
dialog, for "unrecorded" only. A conflict needs the dialog or a manual repair.

A stop on a fresh directory ("unknown build", "write failed", or Quit) still leaves a
`Local State` file behind. Startup sets a pref before the hook, and the pref store writes it
on exit. The next launch therefore finds no records and a Local State, and asks
("unrecorded") instead of minting. That is fail-closed: it asks, and never picks an item
by itself (round 9, finding 2).

Directories that predate this build see the "unrecorded" choice once. There has been no
public release, so these are developer and QA directories. Step A of draft 5 (record
"legacy" for every directory) is not used. Round 6 agreed that dropping it is sound: a fresh
directory mints its own item and never shares the Chromium one, and a directory with no
records stops for an explicit choice. That holds because a real first launch passes the
measured freshness test, and because the "unrecorded" buttons say plainly which one keeps
existing data.

### Mock keychain

With `--use-mock-keychain`, stock Chromium's provider builds an in-memory fake keychain,
and on a miss it stores a new random password for this run only. The key never comes from,
or goes to, a real keychain item, so a name cannot pick the wrong item. By default the
decision is skipped: no records are read or written. This keeps browser tests, chromedriver
and Crescent's own QA runs (which use throwaway or copied directories) working as they do
in stock Chromium.

The test switch `--crescent-keychain-test-records` runs the full decision under the mock
keychain. A stop ("conflict", "unrecorded", "unknown build", "write failed") ends the
process with its result code exactly as with the real keychain. It never falls through into Profile
creation.

Round 6, finding 6 asked that `--use-mock-keychain` stop whenever records or hard-reject
entries exist. That is not adopted, and round 7 accepted the objection, for two reasons. The switch changes no keychain item,
so it cannot break the guarantee. And it would make every existing test and QA directory
unusable under the switch those runs depend on.

## Crash windows

- **Crash before R1 is written:** nothing new exists. The next start sees the same fresh
  directory and mints again; nothing was encrypted.
- **Crash between R1 and R2:** step 3 rewrites R2 from R1, since a fresh directory has no
  backups yet. A backup naming a different item stops with "conflict".
- **Crash after both primaries, before R3/R4:** step 1.
- **Interrupted write:** `WriteFileAtomically` renames into place, so after a process crash
  a primary holds either its old or its new content. A torn file after power loss is
  "unknown", and leads to "conflict". A leftover temp file is a hard reject for freshness,
  which is conservative.

## How this answers the reviews

| Requirement | Answer |
|---|---|
| R3–5: no new wrong-key path; lost or conflicting records must not fall back automatically | Steps 2–4. Step 3 now requires the backups to agree with the surviving primary. A stop exits before any encrypted store; a dialog choice or the switch is explicit. |
| R3–5: records exist before key acquisition | R1 and R2 are written synchronously in `OnLocalStateLoaded`, before `browser_process_->PreMainMessageLoopRun()`. R3 and R4 are later backups only. |
| R3–5: persistence failure aborts startup, never publishes an unavailable encryptor | A stop ends the process with a positive result code inside `OnLocalStateLoaded`, before `os_crypt_async_` is constructed. |
| R3–5: fresh-directory test (NO_FILE, successful enumeration, only pre-acquisition entries) | Freshness (a)–(d), with a measured allowlist and a hard-reject set. |
| R3–5: custom Profile directories | The R4 pass covers every directory with a Preferences file; freshness rejects any directory not on the list. |
| R6.1: names not assignable | `public_configs` define, so every includer sees the same type; assignment happens on the UI thread before the provider exists. |
| R6.2: step 3 could select a backup the surviving primary contradicts | Rewritten as above; exact-bytes equality. |
| R6.3: a stop inside `BrowserProcessImpl::PreMainMessageLoopRun` can't stop | The decision and its dialog run in `OnLocalStateLoaded`; a stop ends the process with a result code; feature-off is stock. |
| R6.4: expected allowlist wrong | Measured at the hook in two configurations; hard rejects added; see R7.4. |
| R6.5: unrecorded advice and switch scope | New button copy; the switch is read only at "unrecorded"; no-UI runs exit with the code. |
| R6.6: mock keychain | Not adopted (see "Mock keychain"); the test switch never falls through on a stop. |
| R6.7: corrupt Local State read as absent | R3 follows the initialization status. |
| R6.8: bundle derivation | Fixed lookup; any other ID stops at mint. |
| R6.9: other binaries | `headless_shell` and iOS declared out of scope. |
| R6.10: `directory_id`, printable ASCII | Field dropped; 0x20–0x7E. |
| R7.4 (open from R6.4): pre-hook directories with children | Allowlisted directories with measured child patterns (`BrowserMetrics`, default-dir `Crashpad`); measurement must pass the rule. |
| R7 new 1: "unrecorded" on a build without names | Shared item and Quit only; `crescent` on the switch refused; `qa.*` and `dev.*` prefixes defined. |
| R7 new 2: unregistered pref | `crescent.keychain` registered on Local State and Profile prefs. |
| R7 new 3: initial-preferences path before the hook | The decision moved before `ApplyFirstRunPrefs`. |
| R7 new 4: a conflict dialog with no item to offer | Backups read for the stop; every distinct valid item is a button. |
| R7 new 5: a zero result code continues startup | New positive result codes. |
| R8.1: a held dialog let startup change the directory first | The dialog runs at the hook; Quit and no-UI stops return before anything else runs; an alert that can't be shown exits. |
| R8.2, R9.1: Crashpad row | Its four empty directories and `settings.dat`; the metrics file left off. |
| R9.2: a stop leaves Local State behind | Stated, and the test expects "unrecorded" on the next launch. |
| R8.3: threads already exist at the hook | Wording corrected; the stop returns before the startup task runner. |
| R8.4: result-code bookkeeping | Added before the last code, with the `static_assert` and `enums.xml`. |
| R8, R7.4: `chrome_debug.log` | Allowed as a file; the measurement runs with and without file logging. |
| R4: deferred keychain-loss resilience keeps round 4's requirements | Unchanged backlog item. |
| Implementation (2026-11-18): crash reports in the default `Crashpad` | Contents of the database directories no longer inspected; see "Implementation: crash reports". |
| Implementation: an alert behind other windows | Critical attention request (Dock bounce). |
| Code review 1 (2026-11-18), high: `FileEnumerator`'s default policy ignores a failed open or read, and it drops an entry it can't stat, so a listing that failed looked empty (a used directory could mint, or a Profile's record go unread) | The readers list names only and stop on any error, then stat each name; any failure makes the listing not ok, or adds an unknown Profile record. Tested on temporary directories. |
| Code review 1, low: integration checks that couldn't fail | The fast path checks that neither primary is rewritten; recovery is checked on a legacy directory; the corrupt case checks the records too. |
| Code review 2 (2026-11-18): high finding fixed; low: the unreadable-folder browser check proves an unknown backup, not the listing fix; the no-UI switch is `--noerrdialogs` | Check relabelled (the `Files` unit group is the regression guard); switch name corrected. |

## Tests

- `keychain_namespace_smoke` (pure), every row of the table:
  - fresh mint for each of the three bundles;
  - a fresh directory on `org.chromium.Chromium` and on `org.crescent.browser.beta`:
    "unknown build", nothing written;
  - `org.crescent.browser.qa.import15` mints the QA names; `org.crescent.browser.qax` has
    none;
  - "unrecorded" on a build without names: only the shared item offered, and the
    `crescent` switch refused;
  - a torn R1 with R2 absent and a valid R3: "conflict", offering R3's item, nothing
    selected;
  - the fast path;
  - each primary lost and rewritten, with no backups and with agreeing backups;
  - R1 = A, R2 absent, R3 = B: "conflict", no selection;
  - R1 = A, R2 absent, R3 unknown: "conflict";
  - both primaries lost, recovered from Local State alone and from a custom Profile's
    Preferences alone;
  - backup disagreement;
  - primaries in conflict, including names that differ only in case;
  - a primary unknown (bad JSON, bad version, a name over 128 bytes, a byte outside
    0x20–0x7E);
  - Local State in an error status: R3 unknown;
  - an unreadable Preferences file in the backup path;
  - fresh with `BrowserMetrics/BrowserMetrics-<time>-<pid>.pma`, with `chrome_debug.log`,
    and, for the default directory, a `Crashpad` tree, with or without crash reports;
  - not fresh because of Local State present, a `Profile 3` directory, a custom-named
    directory, another file inside `BrowserMetrics`, `Crashpad` in a custom directory,
    an unknown entry inside `Crashpad`, a
    `Cookies` file, a `NativeMessagingHosts` directory, or a leftover temp file;
  - enumeration failure;
  - a release bundle keeping a QA record;
  - a legacy record kept by every bundle;
  - the switch accepted at "unrecorded" and ignored on the fresh, fast-path and conflict
    branches.
- Integration, under `--use-mock-keychain --crescent-keychain-test-records`, on throwaway
  user-data dirs:
  - first launch writes R1 and R2 with the dev names, and the selected names are logged;
  - the second launch takes the fast path;
  - delete R1, relaunch: R1 is rewritten;
  - corrupt R1, relaunch with `--noerrdialogs`: exit code "conflict"; no Profile
    directory or Cookies file is created, and the process exits cleanly. Without that
    switch the dialog appears before any window. Quit exits with the same code, and the
    directory holds no new entry (no `NativeMessagingHosts`, no Profile directory);
  - a fresh directory on a build without names: "unknown build". The exit still writes
    `Local State` (startup set a pref before the hook), so the next launch is
    "unrecorded", offering only the shared item and Quit;
  - an initial-preferences file next to the app on a fresh directory: the first launch
    still mints;
  - the Local State backup is written and read back (the pref is registered): delete R1
    and R2, relaunch, and both are rewritten from R3;
  - seed a directory with `Local State` and no records: exit code "unrecorded". Then
    relaunch with the switch: R1 and R2 say legacy;
  - the same seeded directory with `--headless`: no dialog, exit code "unrecorded";
  - make R2's path a directory: it can't be read, so exit code "conflict", and no
    record is written. "write failed" can't be produced from outside the process
    without fault injection; its path is checked by review;
  - without the test switch, `--use-mock-keychain` on the seeded directory starts as in
    stock and writes no records.

Run on 2026-11-18 (dev build):
- `keychain_namespace_smoke`: all five groups pass. The fifth (`Files`) runs the directory readers
  (`crescent/keychain_files.cc`) on temporary directories: record files (absent, valid, a directory,
  a link, over 4096 bytes), a never-used listing with dangling Singleton links, Profile backups
  (valid, unreadable, a linked Profile, entries that add nothing), and the failures that must not
  read as an empty folder: a subdirectory that can't be opened, names that can be read but not
  looked up, and a user-data directory that can't be opened.
- `tools/chromium-keychain-smoke.mjs`, headless: 11 of 11. It covers:
  - the first launch;
  - the fast path, with neither primary rewritten;
  - the Local State backup, and R1 rewritten;
  - corrupt R1: "conflict", the file left as it was, no R2, no `Default` and no
    `NativeMessagingHosts`;
  - the seeded directory: "unrecorded", then the switch writes legacy;
  - both primaries rewritten from the backups (legacy, which a mint never writes);
  - a user-data directory that doesn't exist yet (it mints);
  - a fresh directory with a folder that can't be read: "conflict" (an unreadable folder might be
    a Profile with a record, so it is an unknown backup; the listing failures themselves are
    locked by the `Files` unit group);
  - R2's path as a directory: "conflict";
  - the mock keychain without the test switch.
- By hand, with windows, on a seeded throwaway directory: the "unrecorded" alert appeared before any
  window; Quit and Esc each exited 44 with no record written; "Use the shared Chromium item" wrote R1
  and R2 as legacy, and startup continued; the next launch took the fast path.
- Not run: "unknown build" (the bundle ID is fixed per build; unit-tested instead), the
  initial-preferences launch (macOS reads that file only from the real default directory or
  `/Library`; the hook's place before `ApplyFirstRunPrefs` is checked by review), and the conflict
  alert by hand (same alert code as "unrecorded").
- The allowlist measurement (above) is run once and its listings kept with the test.
- Not verifiable here: the real keychain (QA never touches it). The owner verifies on a
  signed build that a fresh directory creates "Crescent Safe Storage", and that an
  "unrecorded" choice of the shared item keeps existing cookies and passwords.
