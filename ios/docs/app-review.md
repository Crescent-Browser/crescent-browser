# App Review: what to enter in App Store Connect

This page was written for the first build with Crescent account sign-in (#122) and is kept current for each version (last: 1.1.1,
build 6, 2026-12-20). The owner enters it in App Store Connect, under the app (Apple ID 6838622148), the version, then **App Review
Information**, and the version's **What's New in This Version**. The demo account's email and password go only into App Store
Connect, never into this repository.

## Before you submit

1. **Prove Sign in with Apple on production.** Open `https://accounts.crescentbrowser.com/` in Safari and sign in with Apple once
   for real. Then delete that account: Delete account on the same page. Nothing else tests the production key, and reviewers try
   Sign in with Apple when it is offered (guideline 4.8).
2. **Make the demo account.**
   - On `https://accounts.crescentbrowser.com/`, choose Create account. Use an address you can read, such as
     `admin+appreview@crescentbrowser.com` (it lands in the admin mailbox), with a new password.
   - Confirm the email.
   - Sign in once, in a TestFlight build or on the accounts page, to check it works.
   - Reviewers may delete it while testing guideline 5.1.1(v). Make a new one before each submission.
3. **Match the App Privacy label to the app (done 2026-12-01).** An earlier label also listed Product Interaction (Analytics), Crash Data and
   Performance Data. The app collects none of them (issue #104), so they are not on the label.
   - **Keep:** Name, Email Address and User ID, linked to the user, for App Functionality, not used for tracking. These match
     `PrivacyInfo.xcprivacy` and `https://crescentbrowser.com/privacy.html`. The published label (2026-12-01) has those three and Other Data Types (below).
   - **IP address (decided 2026-12-01): declared.** Each session stores its IP address and browser string, and a rate-limit counter keeps the IP address with the path (the
     accounts database's `session` and `rateLimit` tables, `crescent-cloud/docs/data-inventory.md`); nothing in Crescent reads them, but they exist, so the label says so:
     **Other Data Types**, linked to the user, for App Functionality, not used for tracking (Apple's list has no IP-address type). The privacy page already says it ("a session with
     its IP address"). Cleanup has not been scheduled in production (`wrangler.toml`: the Workers cron needs an account-level change that needs the owner's approval), so those rows
     are not purged yet. Dropping it from the label later needs, first: the session IP and browser no longer stored, the rate limit moved off the database (or its rows purged within
     minutes), and Cloudflare's own logs checked for client IPs. The label can then be edited without a new build.
4. **Privacy Policy URL:** `https://crescentbrowser.com/privacy.html`. Its Crescent Mobile and account-deletion sections describe this
   build.
5. **Sign-In Information:** tick **Sign-in required**, then enter the demo account's email and password. Signing in is optional in the
   app, but reviewers need an account to check sign-in and in-app deletion.

## Search suggestions and visited icons

**Before the next TestFlight or store build, the owner must confirm the App Store privacy answers and
each enabled provider’s retention.** Confirm whether the providers’ use of search terms and connection IPs
requires changes to the existing App Privacy disclosures and update the public privacy policy before
distribution. This repository does not contain the published privacy page.

Settings › Search Engine lets reviewers turn off **Search suggestions**, which defaults on for normal
tabs, and turn on **Also in Private Browsing**, which defaults off. A suggestion request goes directly to
the chosen engine with eligible terms. The engine receives the connection IP and timing as well. Requests
carry no cookies, account identifiers, browsing history or referring page. Explicitly choosing Search is a
regular navigation to the chosen engine. Earlier searches and icons of locally visited addresses are kept
on-device and excluded from backup and sync. On a successful normal page visit, the app can request a
declared same-origin icon without credentials or a referrer. Private Browsing keeps neither local store.
Profile browsing-data deletion erases both stores. Settings also offers Clear Earlier Searches.

## What's New in This Version (1.1.1)

1.1.1 changes only how the iPhone joins the person's library (#68): no code on Crescent Cloud, a refusal when the plan is full, a
cancelled wait taken back, and a number to check when a computer asks to allow the iPhone. A Mac needs Crescent Browser 0.1.4 or later
to let an iPhone in by itself.

```text
Joining your Crescent library is simpler.

• Crescent Cloud: after you sign in on this iPhone, a Mac that's already on your plan lets it in by itself. There's no code to compare and nothing to approve. Your Mac needs Crescent Browser 0.1.4 or later.
• If your plan has no room for another device, the iPhone now tells you, and you can try again once a place is free.
• Cancelling while the iPhone waits now takes its request back, so it doesn't use a place on your plan.
• Syncing straight with your own computer: when your computer asks whether to allow this iPhone, the iPhone shows a number to check before you choose Allow.
```

## Notes (paste into the Notes box)

Step 3 describes the accounts page (`accounts.crescentbrowser.com`), which is not in this repository: check it still shows a code before
pasting, and drop "and shows the same code as the app" if it does not.

```text
Crescent Browser is a web browser. It works without an account: on the welcome screen, tap "Not now" to browse, use Spaces and pin pages.

What changed in 1.1.1: only how this iPhone joins the user's library for syncing. When the user signs in, a Mac already on their Crescent Cloud plan lets the iPhone in by itself, with no code to approve. Browsing, sign-in and account deletion are unchanged from 1.1.0.

The Crescent account is optional for browsing. Syncing needs it, plus Crescent Browser for Mac (free download at https://crescentbrowser.com) signed in to the same account. The iPhone then syncs Spaces, pins and tabs with it. Without a Mac, the app (and Settings, then Sync with Computer) shows that it is waiting for the computer, and browsing, sign-in and account deletion all work.

To review sign-in and account deletion with the demo account:
1. On the welcome screen, tap Continue. (Later: Settings, then "Sign in to Crescent" at the top.)
2. The Crescent accounts page opens in an in-app Safari view. Enter the demo account's email and password, then tap Sign in. Sign in with Apple, Google and Microsoft are offered on the same page.
3. The page asks "Allow this device?" and shows the same code as the app. Tap Allow. The app then shows "You're signed in".
4. To delete the account, open Settings, tap the account row at the top, then Delete Account..., and confirm with Delete Account. The account is deleted on our server and the app signs out. For accounts that used Sign in with Apple, we also revoke the token with Apple.

Privacy: the app has no ads, no tracking, no analytics and no crash reporting. It collects nothing unless the user signs in, and then only their name, email address and account ID, to run the account. The password is entered on our accounts page in the Safari view, never in the app.
```

## When this changes

- **Analytics or crash reports added (issue #104):** add the consent screens to the notes, the data types back to the label, and the
  matching sections to the privacy page and `PrivacyInfo.xcprivacy`, all in the same release.
- **The Mac app released (done for 1.1.1):** the notes say where to get it. If the demo account gets a Crescent Cloud plan, add how a
  reviewer can try the Cloud join with it.
- **Each new version:** add its What's New text above and say in the notes what changed.
