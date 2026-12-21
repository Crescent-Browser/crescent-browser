# Security policy

## Supported versions

The latest stable release (see the repository's Releases page) and the current
development channel receive security fixes; older builds do not. Releases update
themselves inside the browser, and fixes land on the `main` branch first.

Crescent is a Chromium fork. Chromium security fixes reach Crescent when it moves to a
newer Chromium stable release (`tools/chromium-target.json` records the pinned
version). A Chromium issue that is already fixed upstream is in scope if Crescent's
pinned version still has it.

## Reporting a vulnerability

Please report privately through GitHub's **Report a vulnerability** button on this
repository's Security tab. Do not open a public issue, pull request or discussion for
an undisclosed vulnerability.

Include the Crescent commit or build, macOS version, steps to reproduce, and what an
attacker gains. Use test accounts and synthetic data in reports; never send real
credentials, cookies or browsing history.

We aim to acknowledge reports within 3 working days and to share a fix plan within
14 days. We credit reporters who want credit once a fix is available.

## Scope

In scope:
- Crescent's own code (`chromium/crescent/`, `chromium/patches/`, `native/`, `tools/`
  that produce or verify builds) and the browser it builds.
- Data isolation between Profiles and Spaces, the browser importer (it must read
  source browsers read-only, parse them in a sandboxed process, never read cookies,
  history or payment data, and read saved passwords only when the person chooses to
  bring them), keychain use, extension install and update paths, updates and
  release packaging.
- Network requests Crescent itself makes, and any that send browsing data to a third
  party without the user asking.

Out of scope:
- Bugs in websites, extensions or other browsers.
- Attacks that need an already compromised Mac or a malicious local administrator.
- Missing hardening headers on project web pages that hold no user data.

## Handling secrets in this repository

Signing identities, notarization credentials, API keys and `.env` files never belong in
the repository. `tools/check-index.py` rejects them before a commit; run it with
`python3 tools/check-index.py` before committing.

Nor do home-directory paths (`/Users/<login>/...`, `C:\Users\<login>\...`): they name the person who ran a tool.
Research receipts and logs write `<home>` in their place (obvious placeholders such as `/Users/me` are fine).
`check-index.py` rejects a new one before a commit, and `python3 tools/check-index.py --tracked` (also run by
`tests/check_index_test.py`; the `hygiene.yml` workflow runs it on every pull request and merge, paths included) finds any in the tracked tree, in plain text, in JSON strings (a doubled backslash or an escaped slash before the login) and in URL-encoded form. History from before 2026-12-02 still holds the old paths.
