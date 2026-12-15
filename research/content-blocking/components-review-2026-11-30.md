# What Google's components do in our build, and which to turn off (2026-11-30)

The owner asked for a review of every component the build fetches or registers, before anything changes. **Nothing was changed.**
Build: the official test build, `com.crescentbrowser.macos.dev` 160.0.8171.0, on macOS. **(seen)** means observed in a run;
**(source)** means read in the Chromium 160 tree and not exercised.

A "component" is a package the browser downloads from Google on its own, apart from app updates.

## In short

- A fresh, idle Profile downloads **18 of 19 components** from Google within about 75 seconds (20.6 MB downloaded, 48 MB on
  disk); the nineteenth had nothing new. **(seen)**
- **Three more Google AI packages can be pulled in later with no setting turned on (seen, offline):**
  a web page can ask for **translation** and for **on-device speech recognition** (after a click), and merely **opening a scanned
  PDF** registers Google's text-recognition library. No existing "no built-in AI" check covers these.
- Recommendation for the 19: **keep 9, turn off 9, decide 1**. Of the three on-demand packages: turn off 1, decide 2. Also
  remove the AI features Chromium offers to web pages.

## The rule this is judged against

`AGENTS.md` (owner, 2026-11-23): "AI is deferred, not excluded. Build no AI features until the owner adds their own feature
designs … and keep Chromium's built-in Google AI off." `plan.json` DEC-AI says the same, and
`docs/plans/summarize-snoozed-tabs.md` reads it as including Chrome's Summarizer API (Gemini Nano). What the build enforces
today is Gemini/Glic, Contextual Tasks, AI Mode, three AI component *extensions* and the AI settings and buttons (patch 0008,
`tools/chromium-no-ai-smoke.mjs`). **Neither checks downloaded components or the AI features offered to web pages.** The rule's
text does not say whether it covers on-device AI used for accessibility; those are marked **Decide**.

## The table

"Used?" is whether anything in our build reads it.

### Turn off

| Component (name in `chrome://components`) | What it does, in plain words | Used? | Google AI? | Recommendation and reason |
|---|---|---|---|---|
| Optimization Guide On DeviceModels Manifest | Catalogue of Google's on-device AI models (Gemini Nano, Gemma 4) and the features that use them. Asked for first, at every start | Read at start; no model is downloaded | **Yes** | **Turn off.** It exists only for built-in AI |
| Optimization Guide Geolocation Permission Predictions | A small machine-learning model that guesses whether you will refuse a site's location request, to show a quieter prompt | Yes, on location requests (source) | **Yes** (Google model) | **Turn off.** A Google model judging your choices; without it you get the normal prompt |
| Actor Safety Lists | Sites Google's AI agent may or may not act on (about 20,700 allowed, 2,100 blocked) | No: only the agent features read it, and ours are off (source) | **Yes** | **Turn off.** It serves a feature we removed |
| Optimization Hints | Site lists for Google features: card, pay-later and wallet offers, shopping, Lens, the AI agent's block list, autofill experiments | Mostly not: those features need a Google account (source) | Partly (AI agent and Lens lists) | **Turn off.** Nothing a person would notice is expected to depend on it |
| Subresource Filter Rules | Google's list for blocking intrusive ads | Never applied without Safe Browsing (source) | No | **Turn off. Already decided**, with content blocking |
| OnDeviceHeadSuggest | A word list of popular Google searches, to suggest completions before the server answers | Our command bar leaves it out; Chromium's own address bar could use it (source) | No | **Turn off.** 8 MB for something our search bar does not use |
| Crowd Deny | Sites that abuse notification requests | No effect: the check it feeds needs Safe Browsing, which we lack (source) | No | **Turn off.** It changes nothing today; revisit if Safe Browsing is added |
| Captcha Providers | Ten address patterns that identify captcha services | Only Chromium's usage statistics, which we do not send (source) | No | **Turn off.** No benefit to the person |
| Amount Extraction Heuristic Regexes | Patterns to read a checkout total for Google's "buy now, pay later" offers | No: needs a Google payments account (source) | Related (an AI variant exists) | **Turn off.** A Google payments feature we do not offer |

### Turn off: fetched when asked, and the web features that ask

| What | What it does | Today | Recommendation and reason |
|---|---|---|---|
| **Chrome TranslateKit** and language packs | Google's on-device translator | A web page's request after a click registers it and asks Google for it **(seen)** | **Turn off.** Built-in Google AI any website can switch on |
| AI features offered to web pages: Prompt, Summarizer, Translator, Language Detector; on-device speech "install" | Let any website use the browser's built-in AI | All visible to pages. Prompt and Summarizer answer "unavailable"; Translator and Language Detector say "downloadable" **(seen)** | **Turn off**, all of them, so a page cannot even see them |

### Decide

| Component | What it does | Used? | Google AI? | Recommendation and reason |
|---|---|---|---|---|
| WASM TTS Engine | Google's natural-sounding voices for Reading mode's "read aloud" (24 MB; more voices download when used) | Only if Reading mode is opened (source) | **Yes**, speech synthesis | **Decide** (lean: turn off). Google AI voices; without them the Mac's own voices remain (expected, not tried) |
| *Fetched when asked:* **SODA** Library and language models | Google's on-device speech recognition | A web page can request it after a click **(seen)**; also Chrome's Live Caption (source) | **Yes** | **Decide:** turn the web request off now; whether to keep **Live Caption** (captions for people who cannot hear) is yours |
| *Fetched when asked:* **ScreenAI** Library | Google's text recognition for pictures of text | **Opening a scanned PDF** requests it, no click **(seen)** | **Yes** | **Decide** (lean: off, per the rule). It is what lets screen readers read scanned PDFs |

### Keep

| Component | What it does, in plain words | If it were turned off | Google AI? | Reason |
|---|---|---|---|---|
| CRLSet | List of website certificates that have been cancelled | The browser would trust some revoked certificates; there is no other routine check | No | **Keep: security** |
| PKI Metadata | Which certificate authorities and logs to trust, and pinned keys | Our certificate-transparency enforcement lapses after 70 days (`docs/privacy.md`) | No | **Keep: security** |
| Certificate Error Assistant | Better certificate warnings (hotel and café sign-in pages, known interfering software) | Vaguer, sometimes wrong, warnings | No | **Keep: security** |
| Safety Tips | Settings for warnings about look-alike web addresses | **The look-alike warning never shows**: without this data it lets every page through (source) | No | **Keep: anti-phishing** |
| File Type Policies | Which download types are dangerous | Download warnings fall back to the copy shipped with the browser and age | No | **Keep: safety** |
| Origin Trials | Google's emergency off switch for experimental web features | A faulty experiment could not be switched off remotely. Nothing new on offer today | No | **Keep: safety** |
| Zxcvbn Data Dictionaries | Common words and passwords for the weak-password check, used on this computer | Weak passwords rated stronger than they are (source) | No | **Keep: protects the person** |
| Trust Token Key Commitments | Public keys for a privacy-preserving anti-fraud web feature | Sites using it (for example some large shops) lose it | No | **Keep: ordinary web feature** |
| MEI Preload | Sites allowed to play video with sound at once; a copy ships inside the app | Some players start muted until you have used the site | No | **Keep: tiny, expected behaviour** |

## Where they come from, and how

- The check is `POST https://update.googleapis.com/service/update2/json` (signed answer). It sends the macOS version,
  architecture, memory size, browser version, random request ids, and each component's id and version with `en-US`; no account.
  Crescent already turns event pings off. **(seen)**
- All 18 files came **over plain HTTP** from **`http://edgedl.me.gvt1.com/edgedl/…`**, the only download host this run allowed.
  **(seen)** The packages are signed and checked against keys built into the browser (source). The browser also tries
  `dl.google.com`, `www.google.com/dl` and `redirector.gvt1.com` (seen in the earlier run that closed every download host).
- The AI manifest is requested at once; the others arrived by about 75 seconds after the first start. No on-device AI model was
  downloaded in 15 idle minutes. **(seen)**
- TranslateKit, SODA and ScreenAI were **registered** offline (registration is what makes the browser fetch a component). Only
  TranslateKit's update request was observed, and none of the three was downloaded, so their sizes are unknown. TranslateKit and
  ScreenAI are then remembered and registered again at later starts (source).

## Technical detail

Sizes are download / on disk. "Switch" is what removes it; **tried** switches were run offline together
(`components_ai_probe.mjs`): the list fell from 19 to 15, the AI web features disappeared, and neither a page's requests nor a
scanned PDF registered anything.

| Component | Update id | Size | Reader in the code | Switch |
|---|---|---|---|---|
| Optimization Guide On DeviceModels Manifest | `ceofaddefefcbblgcgnibnonglccbfja` | 14 KB / 131 KB | `ManifestBrokerState`, built at every start | **No flag.** Patch (it is registered unconditionally); or build with `use_on_device_model_service=false` (not tried) |
| …Geolocation Permission Predictions | `kpfeefaldebcckpkaeelpiecbjfpbmle` | 24 KB / 34 KB | `PermissionsAiUiSelector`; preference on by default | Feature `PermissionOnDeviceGeolocationPredictions` (**tried**) |
| Actor Safety Lists | `ninodabcejpeglfjbkhdplaoglpcbffj` | 264 KB / 2.6 MB | `actor::SafetyListManager` (agent, agent autofill) | Patch `registration.cc` |
| Optimization Hints | `lmelglejhemejginpboagddgdfbepgmp` | 482 KB / 570 KB | Hint users (autofill payments, shopping, Lens, agent); the file holds only site block and allow lists | Feature `OptimizationHints` (**tried**) |
| Subresource Filter Rules | `gcmjkmgdlgnkkcocmoeiminaijmmjnii` | 59 KB / 437 KB | Subresource filter, activated only by Safe Browsing | Feature `SubresourceFilter` (**tried**) |
| OnDeviceHeadSuggest | `obedbbhbpmojnkanicioggnmelmoomoc` | 4.6 MB / 7.9 MB | `OnDeviceHeadProvider` | Features `OmniboxOnDeviceHeadProviderIncognito` and `…NonIncognito` (**tried**) |
| Crowd Deny | `ggkkehgbnfjpeggfpleeakpidbkibbmn` | 82 KB / 244 KB | Notification prompt selector, confirmed by `CrowdDenySafeBrowsingRequest` | Patch `registration.cc` |
| Captcha Providers | `pficcddpglkpaaihklmahepgjmefdnom` | 4 KB / 2 KB | `CaptchaMetricsObserver` only | Patch `registration.cc` |
| Amount Extraction Heuristic Regexes | `hajigopbbjhghbfimgkfmpenfkclmohk` | 4 KB / 2 KB | `AmountExtractionManager` (pay-later) | Patch `registration.cc` |
| WASM TTS Engine | `bjbcblmdcnggnibecjikpoljcgkbgphl` | 4.5 MB / 24 MB | `ReadAnythingService` installs it; voices from `redirector.gvt1.com` | Patch `registration.cc`. Feature `WasmTtsEngineAutoInstallDisabled` stops installation, not the download (source) |
| CRLSet | `hfnkpimlhhgieaddgfemjhofmfblmnib` | 9.3 MB / 9.8 MB | Certificate checking | keep |
| PKI Metadata | `efniojlnjndmcbiieegkicadnoecjjef` | 305 KB / 440 KB | Certificate transparency, root store, key pins | keep |
| Certificate Error Assistant | `giekcmmlnklenlaomppkphknjmnnpneh` | 5 KB / 5 KB | Certificate error pages | keep |
| Safety Tips | `jflookgnkcckhobaglndicnbbgbonegd` | 66 KB / 180 KB | `LookalikeUrlNavigationThrottle` | keep |
| File Type Policies | `khaoiebndkojlmppeemjhbpbandiljpe` | 5 KB / 10 KB | Download danger levels | keep |
| Origin Trials | `llkgjffcdpffmhiakmfcdcblohccpfmo` | none today | Origin trial checks | keep |
| Zxcvbn Data Dictionaries | `ojhpjlocmbogdgmfpkhlaaeamibhnphh` | 878 KB / 1.7 MB | Password checkup | keep |
| Trust Token Key Commitments | `kiabhabjdbkjdpjbpigfodbdjmbglcoo` | 7 KB / 7 KB | Network service | keep |
| MEI Preload | `laoigpblnllgcgjnjnllmfolckpjlhki` | 11 KB / 10 KB | Media autoplay | keep |
| Chrome TranslateKit (+ packs) | `lbimbicckdokpoicboneldipejkhjgdg`, `gdlnbajieokkmdlodloaihlkadfnhngo` (en–es) | not measured | Translator web feature | Runtime features `TranslationAPI`, `LanguageDetectionAPI` (**tried**); preference `on_device_translation.translator_api_allowed` (source) |
| Prompt, Summarizer, Writer, Rewriter, Proofreader | — | — | Web pages | Runtime features `AIPromptAPI`, `AIPromptAPIMultimodalInput`, `AISummarizationAPI`, `AIWriterAPI`, `AIRewriterAPI`, `AIProofreadingAPI`, `AIEmbeddingsAPI` (**tried**; Writer, Rewriter and Proofreader are already hidden from pages) |
| SODA | — | not measured | Web speech "install"; Live Caption | Features `OnDeviceWebSpeech`, runtime features `InstallOnDeviceSpeechRecognition`, `OnDeviceWebSpeechAvailable` (**tried**); Live Caption is the feature `LiveCaption` (source) |
| ScreenAI | — | not measured | PDF text recognition; screen-reading helpers | Feature `ScreenAIOCREnabled` (**tried** for the PDF trigger; other triggers (source) not tried) |

**How to make a change stick.** Crescent's own rule for built-in AI is to disable it in code so that no command-line switch can
turn it back on (`chromium/crescent/feature_defaults.h`). So: patch these off rather than ship flags, and extend
`tools/chromium-no-ai-smoke.mjs` to check that the AI features are absent from a page, and that neither asking for them nor
opening a scanned PDF adds a component. Files already downloaded stay in existing Profiles unless the change deletes them
(not checked per component).

**Do not use the two all-or-nothing switches.** `--disable-component-update` stops everything. The policy
`ComponentUpdatesEnabled=false` still updates only CRLSet and the subresource filter (source): certificate data would freeze.

### Components that did not register on a fresh Profile (source)

| Component | Why it stays away |
|---|---|
| Improved Recovery, Platform Runtime | Google Chrome builds only |
| Widevine | Not built into our build |
| Hyphenation, Dynamic Patch, Smart Dim, app deprecation list, real-time URL allowlist | Other platforms |
| Indigo, Dictation Connector, Private Verification Tokens, PKI fast push | Their features are off by default |
| IWA Key Distribution | Feature off on macOS (a copy ships inside the app) |
| Commerce Heuristics, AI component extensions (AI Mode eligibility, New Tab) | Their features are off or removed |
| AI Embeddings | Needs an eligibility we do not reach; its web feature is not offered |
| Gemini Nano / Gemma models | Only if "on-device AI" is switched on; it is off by default in this build. Removing the manifest removes the path |
| Notification-permission and phishing models | Not delivered as components by default |

## Open questions for the owner

1. Does "built-in Google AI stays off" cover **accessibility** features that run Google's models on the computer: reading scanned
   PDFs (ScreenAI), Live Caption (SODA) and natural read-aloud voices (WASM TTS)?
2. Confirm removing **every AI feature offered to web pages**, including translation, which sites could use without Google's servers.
3. Should turning a component off also **delete what existing Profiles already downloaded**? Recommended: yes.
4. If a Safe Browsing key is ever added, bring Crowd Deny (and the subresource filter question) back.

## Method, limits, reproducing

- **Idle run** (`components_inventory.mjs`, 15 minutes, headless): fresh Profile; only `update.googleapis.com` and
  `edgedl.me.gvt1.com` reachable. It recorded every download, the update answers and every file; the files were read in scratch
  and are not committed.
- **Offline probe** (`components_ai_probe.mjs`): the real browser with its windows hidden; the component updater pointed at a
  loopback server that answers nothing, so nothing left the computer. A page asked for each AI feature as a click would; a
  one-page picture-only PDF was opened.
- Limits: macOS only; who reads each component, and what breaks without it, is from the source unless marked seen; the tried
  switches were applied together; Live Caption, Reading mode, screen readers and the download of the three on-demand packages
  were not exercised; Settings pages that might expose these features were not walked.
- Reproduce, from `research/content-blocking/dnr-measurement/` with `CRESCENT_DNR_APP` and `CRESCENT_DNR_WORK` set:
  `node components_inventory.mjs --seconds 900` (reaches Google's update service), `node components_ai_probe.mjs`,
  `python3 -I receipts.py "$CRESCENT_DNR_WORK"`. Results: `results/components-inventory.json`, `results/components-ai-probe.json`.
