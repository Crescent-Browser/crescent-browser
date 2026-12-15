# Plan: one list of everything you have snoozed, and later a summary of it ("Browse for Me" for your reminders)

Status: **idea, not started, 2026-11-28; Step 0 is now its own decided plan (`all-snoozed-list.md`); every AI question below stays with the owner (DEC-AI).** This is a placeholder so the idea is written down. Nothing here is built, and no AI feature is built until the owner gives the design (DEC-AI in `plan.json`). Owner decisions are marked **Decision**. The plan was challenged by a read-only review (Opus 5.5) on 2026-11-28 and corrected; what it changed is in the text.

**Decision (owner, 2026-11-28):** we want something like Arc's "Browse for Me", but aimed at the snoozed tabs: one short summary of what you have put to sleep, on the phone and on the desktop. Do not start it yet.

## What exists today (read in the code)

A pin can be snoozed ("Remind me"): it sleeps until a time, then comes back marked Due.

- **Both platforms already list the sleeping pins of one Space.** The desktop has a "Snoozed" section in the sidebar, soonest first, each with its folder underneath and a label such as "45m" (`chromium/crescent/folder_views.cc`, `UpdateSnoozed`; the order is `SortSnoozed` in `snooze_policy.h`; described in `docs/implementation-status.md`). The iPhone has "Snoozed · N" with the site icon, a Snapshot icon when the pin has a saved copy, the title and the time left; a swipe offers Delete, Wake and Unpin (`ios/CrescentMobile/UI/SidebarView.swift`, `snoozedSection`).
- **There is no list across Spaces or Profiles**, and nothing says what a page is. (An earlier version of this plan said no list existed at all. That was wrong.)
- **Snooze syncs from the phone, not yet from the desktop.** The protocol has `content.snooze`, in milliseconds since the Unix epoch (`packages/protocol/SPEC.md`, section 6.1), and the phone reads and writes it. The desktop publisher does not send it: `ContentOf` in `native/core/sync/publisher.cc` writes only url, title and icon, and `docs/implementation-status.md` (line 32) lists snooze among the things that stay on the device. Not traced: the spec says a client that does not show snooze must keep the field when it rewrites a pin's `content`; check that a desktop rename does not drop a snooze set on the phone.
- **Private tabs cannot be snoozed**, because a private tab can never be pinned (`TabStore.move`, `ios/CrescentMobile/Model/TabStore.swift`). No new rule is needed for that.

## Step 0, before any AI: one list of everything snoozed (decided: now its own plan, `docs/plans/all-snoozed-list.md`)

The review's main finding: the first thing worth building needs no AI, breaks no rule, and any summary would need it anyway. One screen that lists every snoozed pin across all Spaces and Profiles, soonest first, each with its title, site, Space or folder, and the time left.

- It is a small step from the two per-Space lists that exist.
- To be useful on both platforms it needs the desktop to publish `snooze` (`publisher.cc`, and the apply side), which uses a field the protocol already has, so it is not a protocol change.
- A line saying what each page is could come from the page's own description or first sentence, saved when the pin is snoozed, with no model. That would add a field to what is saved, and a field in `capture` would change the protocol, so it needs the owner's OK in its own PR.
- **Is this a separate plan?** I would say yes: it is not AI, so it can ship before DEC-AI is settled. This document stays the AI half.

## What Arc offers, and on which platform

- **Phone (Arc Search):** "Browse for Me" reads several sites for a search and builds one summary page; "Pinch to Summarize" summarizes the page you are on ([MacRumors](https://www.macrumors.com/2024/01/29/arc-search-iphone-app-ai/)). It was on iPhone and, from the 2024 beta, on Android without Pinch to Summarize ([How-To Geek](https://www.howtogeek.com/arc-search-browser-android-launch/)).
- **Desktop (Arc Max):** "5-Second Previews" and "Tidy Tab Titles" ([Warren Web](https://blog.warrenweb.net/arc-max/)); Ask on Page was removed.
- **Arc is ending.** arc.net says that on 2026-11-23 "Browse for Me and other AI features will be disabled" on iOS and Android, and that Arc stops working on macOS and Windows on 2026-12-22; the work moved to Dia ([arc.net](https://arc.net/)). The earlier note that Browse for Me "still ships" came from a May 2026 article and is out of date. So we would be copying a feature its maker has just switched off.
- **No Arc feature summarizes a list of snoozed tabs.** I found none. This would be our own design, not a copy.

## What stops us from just building it

1. **No AI until the owner's design (DEC-AI).** Chromium's built-in Google AI stays off on the desktop; that includes Chrome's Summarizer API (it is Gemini Nano, needs Chrome 138 or later and a large download, and supports few languages: [Chrome docs](https://developer.chrome.com/docs/ai/summarizer-api)).
2. **The privacy label.** "1.0 collects no data" is the working rule, but `docs/identifiers.md` (line 196) records that the owner published an App Privacy label with Name, Email and User ID (Crescent Cloud account), Product Interaction and Crash data. The owner should say which is right before any feature that sends page text anywhere. Either way, sending page text to a server is sharing personal data with a third-party AI under App Store guideline 5.1.2(i), which asks for a clear disclosure and explicit permission ([guidelines](https://developer.apple.com/app-store/review/guidelines/)). Pages the person was logged in to can hold other people's data too.
3. **Where the summary is made.** Checked against current documentation, except where marked:
   - **iPhone, Apple's on-device model (Foundation Models):** iOS 26 or later, with Apple Intelligence on, so iPhone 15 Pro and newer; 16 languages ([Apple](https://support.apple.com/en-us/121115)); a context of about 4,096 tokens ([Apple forums](https://developer.apple.com/forums/thread/806542)), enough for an excerpt, not a whole article. Our floor is iOS 17, so it would sit behind an availability check and be absent on older phones. Not build-tested.
   - **Desktop, a small model we ship ourselves:** candidates under permissive licences are Phi-4-mini (MIT), SmolLM2 and Qwen3 small models (Apache-2.0). Qwen2.5-3B is under a research licence and is out; Gemma and Llama have their own terms. Only the Qwen2.5-3B licence was checked; the other licences, and every size and speed, are unverified. Runtimes would be llama.cpp or MLX on the desktop and Core ML on the phone.
   - **A server, for Crescent Cloud users only, as an opt-in:** needs the consent and the label change above, and a cost per summary.
4. **Getting the text.** The phone and the desktop can read a page into clean text for a Snapshot (`docs/page-snapshots.md`), but a Snapshot is taken on purpose, not for every pin, so most snoozed pins have no saved text. The saved record has no excerpt (`capture {hash, bytes, key, capturedAt, mode}`); the text is inside a sealed file on the Hub. A summary would need text taken when the pin is snoozed, or when the page is open. A page that needs a login cannot be fetched for a summary without that Profile's cookies.
5. **Is an extractive summary "AI"?** Picking the page's description or its first sentences uses no model. Ranking sentences statistically is closer to AI. Apple's NaturalLanguage framework only splits and tags text; it does not summarize. Whether an extractive summary counts under DEC-AI is the owner's call, so ask before using it.

## The questions (answered by an Opus 5.5 review on the owner's delegation, 2026-11-28, except the AI design, which stays with the owner)

The owner's rule (DEC-AI, 2026-11-23) is that no AI feature is built until the owner supplies their own design, so none of the AI questions was answered; each says what the owner will need to decide.

1. **Plain list of everything snoozed first, without AI, as its own plan?** Decided: yes (`all-snoozed-list.md`).
2. **A page's own description as the line per pin, with no model?** Decided: acceptable, but it is a new field in `capture`, which is a contract change for the owner and goes in its own PR. Not in Step 0.
3. **Which privacy label applies?** The owner's fact: `docs/identifiers.md` line 196 records a published label (account, usage and crash data); "1.0 collects no data" is the working rule. The owner must confirm which, and that no analytics event carries page titles or URLs. The plain list needs no data to leave the device under either.
4. **On-device only for the first AI version?** DEFERRED to the owner (DEC-AI).
5. **One summary, a line per pin, or both?** DEFERRED.
6. **When is it made?** DEFERRED.
7. **Kept on one device or synced?** The list syncs only through `snooze`. Whether a summary syncs: DEFERRED.
8. **Phone first, desktop first, or both?** The list: phone first, desktop in two PRs. The AI half: DEFERRED.
9. **No saved text, a login page, or offline?** The list shows title and site only. What a summary says: DEFERRED.
10. **Delete summaries, turn the feature off, VoiceOver?** The list's rows can be deleted and are read by VoiceOver as specified in `all-snoozed-list.md`. Deleting summaries and turning the feature off: DEFERRED.
11. **Languages?** The list uses the app's languages. A summary's: DEFERRED.
12. **Cost and label if summaries are made on Crescent Cloud?** DEFERRED.

## Not in this plan

No code, no model choice and no screen design. When the owner has answered the questions, the next step is a short design, then a PR per platform.
