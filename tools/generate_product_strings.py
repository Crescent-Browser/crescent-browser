#!/usr/bin/env python3
"""Make Crescent's product-name string files from upstream's, by rule, instead of by hand-merged patch.

Patch 0003 changes Chromium's string files: every user-visible "Chromium" becomes "Crescent", and so does every "Chrome"
that means the browser (Chromium's own strings say "Chrome" outright in hundreds of places; the Safe Browsing warning
pages are reworded: REWORDED). Done once by hand, it
conflicts on nearly every Chromium milestone (49 conflict blocks in two files at 160), because upstream edits the strings
around those lines all the time. The change is mechanical, so this tool makes it by rule and the rebase tool regenerates
those files from the new upstream instead of merging them.

  generate_product_strings.py check [--source SRC]       the rule reproduces the files of the current stack exactly
  generate_product_strings.py review --old REV --new REV   messages new upstream strings add that the rule changed or kept,
                                                         for a person to read (the rule cannot know what a new string means)

The rule, per line of a string file (.grd / .grdp):
  - an XML comment, a `<message ...>` tag and any line holding a `desc="..."` attribute are left alone (they are notes for
    translators, not what people read); when a message's text follows its opening tag on the same line, that text is not;
  - the attribution sentences ("Chromium is made possible by the Chromium open source project ...") keep the credit; only
    the product they open with becomes `Crescent` ("Crescent is made possible by the Chromium open source project");
  - the body of a message named in KEEP_MESSAGES is left alone (IDS_CHROMIUM_SHORCUT_DESCRIPTION names the `.crwebloc` file
    type);
  - elsewhere `Chromium` becomes `Crescent` (also inside `ChromiumOS`), except inside `<ex>...</ex>` examples and in "The
    Chromium Authors" (the copyright line);
  - inside a message, the word `Chrome` becomes `Crescent` too (not inside `ChromeOS`, `ChromeVox` or `chrome://`), except
    inside `<ex>...</ex>` examples and in OTHER_PRODUCTS, the names of things that are not this browser and keep their
    name (Google Chrome, the Chrome Web Store, Chrome Remote Desktop, Chrome Apps, ...); BROWSER_PHRASES first rewords
    the few places where the plain swap would be untrue;
  - a message named in REWORDED, whose upstream words are untrue in Crescent, gets those words once, in the place of its whole
    body, however upstream lays the message out: on the line of its opening tag, on one body line, or wrapped over several
    (the further body lines are dropped, so such a message may have fewer lines than upstream's);
  - the app's text says "computer" and "menu bar", never "Mac": each PHRASES entry is replaced where the name is.
`check` proves the rule against the real files: patch 0003's result at the pinned revision must equal the rule's output
byte for byte. The unit tests cover the rule on small files.
"""
import argparse
import json
from pathlib import Path
import re
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))

ROOT = Path(__file__).resolve().parents[1]
FILES = ('chrome/app/chromium_strings.grd', 'chrome/app/settings_chromium_strings.grdp',
         'components/components_chromium_strings.grd', 'components/security_interstitials_strings.grdp',
         # Strings that say "Chrome" for the browser. Only Google-branded builds use the google_chrome_* files, and the
         # Chrome OS, Android, iOS, Remote Desktop and Windows sign-in strings are not in a Mac browser, so none is here.
         # Two are also edited by another patch (0004), which is stacked on this rule's result.
         'chrome/app/access_code_cast_strings.grdp', 'chrome/app/actor_strings.grdp',
         'chrome/app/app_management_strings.grdp', 'chrome/app/certificate_manager.grdp',
         'chrome/app/extensions_strings.grdp', 'chrome/app/generated_resources.grd', 'chrome/app/glic_strings.grdp',
         'chrome/app/media_router_strings.grdp', 'chrome/app/password_manager_ui_strings.grdp',
         'chrome/app/profiles_strings.grdp', 'chrome/app/settings_strings.grdp', 'chrome/app/shared_settings_strings.grdp',
         'chrome/app/skills_strings.grdp', 'chrome/app/support_tool_strings.grdp',
         'components/autofill_payments_strings.grdp', 'components/autofill_strings.grdp',
         'components/browsing_data_strings.grdp', 'components/collaboration_strings.grdp',
         'components/commerce_strings.grdp', 'components/contextual_cueing_strings.grdp',
         'components/contextual_tasks_strings.grdp', 'components/enterprise_strings.grdp',
         'components/error_page_strings.grdp', 'components/facilitated_payments_strings.grdp',
         'components/heavy_ad_intervention_strings.grdp', 'components/history_strings.grdp',
         'components/management_strings.grdp', 'components/new_or_sad_tab_strings.grdp',
         'components/omnibox_pedal_ui_strings.grdp', 'components/omnibox_strings.grdp',
         'components/page_info_strings.grdp', 'components/password_manager_strings.grdp',
         'components/payments_strings.grdp', 'components/permissions_strings.grdp',
         'components/personal_context_strings.grdp', 'components/policy_strings.grdp',
         'components/privacy_sandbox_strings.grd', 'components/reset_password_strings.grdp',
         'components/search_engine_choice_strings.grdp', 'components/send_tab_to_self_strings.grdp',
         'components/smart_tab_sharing.grdp', 'components/ssl_errors_strings.grdp',
         'extensions/strings/extensions_chromium_strings.grdp', 'extensions/strings/extensions_strings.grd')
KEEP_MESSAGES = frozenset({'IDS_CHROMIUM_SHORCUT_DESCRIPTION'})
REWORDED = {
    # Safe Browsing's download checks are not built in: nobody turned them off.
    'IDS_BLOCK_DOWNLOAD_REASON_UNVERIFIED_NO_SAFE_BROWSING':
        "Crescent blocked this download because it can't check this file, and files like it can harm your computer",
    # The Safe Browsing warning pages (security_interstitials_strings.grdp) name "Chrome" outright, in every Chromium build.
    # They say Crescent, and name Google's list with the notice Web Risk's terms ask for wherever a warning is shown
    # (attribution, and that the list can't be guaranteed complete or error-free; docs/plans/safe-browsing.md).
    'IDS_MALWARE_V3_PRIMARY_PARAGRAPH':
        'Attackers on the site you tried visiting might install harmful software that steals or deletes things like your passwords, photos, messages, or credit card numbers. Crescent strongly recommends going back to safety. This warning is based on Google\'s list of unsafe sites, which can\'t be guaranteed to be complete or error-free. <ph name="BEGIN_LEARN_MORE_LINK">&lt;a href="#" id="learn-more-link"&gt;</ph>Learn more about this warning<ph name="END_LEARN_MORE_LINK">&lt;/a&gt;</ph>',
    'IDS_MALWARE_V3_EXPLANATION_PARAGRAPH':
        'Google Safe Browsing <ph name="BEGIN_LINK">&lt;a href="#" id="diagnostic-link"&gt;</ph>recently found malware<ph name="END_LINK">&lt;/a&gt;</ph> on the site you tried visiting. Google works to provide the most accurate and up-to-date information about unsafe sites, but can\'t guarantee that it\'s complete and error-free: some risky sites may not be identified, and some safe sites may be identified in error.',
    'IDS_HARMFUL_V3_PRIMARY_PARAGRAPH':
        'Attackers on the site you tried visiting might trick you into installing harmful software that affects the way you browse — for example, by changing your homepage or showing you extra ads on sites you visit. Crescent strongly recommends going back to safety to avoid harm. This warning is based on Google\'s list of unsafe sites, which can\'t be guaranteed to be complete or error-free. <ph name="BEGIN_LEARN_MORE_LINK">&lt;a href="#" id="learn-more-link"&gt;</ph>Learn more about this warning<ph name="END_LEARN_MORE_LINK">&lt;/a&gt;</ph>',
    'IDS_HARMFUL_V3_EXPLANATION_PARAGRAPH':
        'Google Safe Browsing recently <ph name="BEGIN_LINK">&lt;a href="#" id="diagnostic-link"&gt;</ph>found harmful software<ph name="END_LINK">&lt;/a&gt;</ph> on the site you tried visiting. Google works to provide the most accurate and up-to-date information about unsafe sites, but can\'t guarantee that it\'s complete and error-free: some risky sites may not be identified, and some safe sites may be identified in error.',
    'IDS_PHISHING_V4_PRIMARY_PARAGRAPH':
        'Attackers on the site you tried visiting might trick you into installing software or revealing things like your passwords, phone, or credit card numbers. Crescent strongly recommends going back to safety. This warning is based on Google\'s list of unsafe sites, which can\'t be guaranteed to be complete or error-free. <ph name="BEGIN_LEARN_MORE_LINK">&lt;a href="#" id="learn-more-link"&gt;</ph>Learn more about this warning<ph name="END_LEARN_MORE_LINK">&lt;/a&gt;</ph>',
    'IDS_PHISHING_V4_EXPLANATION_PARAGRAPH':
        'Google Safe Browsing <ph name="BEGIN_LINK">&lt;a href="#" id="diagnostic-link"&gt;</ph>recently found phishing<ph name="END_LINK">&lt;/a&gt;</ph> on the site you tried visiting. Phishing sites pretend to be other sites to trick you. Google works to provide the most accurate and up-to-date information about unsafe sites, but can\'t guarantee that it\'s complete and error-free: some risky sites may not be identified, and some safe sites may be identified in error.<ph name="NEW_LINE">&lt;br/&gt;&lt;br/&gt;</ph>Even sites that are normally safe are sometimes compromised by attackers. <ph name="BEGIN_ERROR_LINK">&lt;a href="#" id="report-error-link"&gt;</ph>Let us know<ph name="END_ERROR_LINK">&lt;/a&gt;</ph> if you think there\'s been a mistake and that this site doesn\'t pose a danger.',
    'IDS_SAFE_BROWSING_ENHANCED_PROTECTION_MESSAGE':
        '<ph name="BEGIN_ENHANCED_PROTECTION_LINK">&lt;a href="#" id="enhanced-protection-link"&gt;</ph>Turn on enhanced protection<ph name="END_ENHANCED_PROTECTION_LINK">&lt;/a&gt;</ph> to get Crescent\'s highest level of security',
}
PHRASES = {'in Mac menu bar': 'in the menu bar'}
NAME = re.compile(r'Chromium(?! Authors)')
# Products that are not this browser, named as their owners name them: they keep "Chrome".
OTHER_PRODUCTS = (r'Google Chrome', r'Chrome Web ?[Ss]tore', r'Chrome Webstore', r'Chrome Remote Desktop',
                  r'Chrome Enterprise', r'Chrome Browser Cloud', r'Chrome Root (?:Store|Program)', r'Chrome [Aa]pps?\b',
                  r'Chrome for Testing')
# Where "Chrome" names Google's help pages (where their links go), not the browser.
BROWSER_PHRASES = {'Chrome help center': "Google's help center", 'Google Chrome help<': "Google's help pages<"}
BROWSER = re.compile(r'\b(?:' + '|'.join(OTHER_PRODUCTS) + r')|\bChrome\b')
EXAMPLE = re.compile(r'(<ex>.*?</ex>)')  # an example for translators, kept as it is
ATTRIBUTION = re.compile(r'made possible by')
# The product an attribution sentence opens with ("Chromium is made possible by ..."): the browser, not the project credited.
MADE_POSSIBLE = re.compile(r'\b(?:Google Chrome|Chromium|Chrome)(?= is (?:also )?made possible by)')
MESSAGE = re.compile(r'<message\s+name="([^"]+)"')
# A line that opens with a complete `<message ...>` tag (quote-aware: a `>` may sit inside an attribute value), then the rest.
OPENING_TAG = re.compile(r'''^(\s*<message\b(?:[^>"']|"[^"]*"|'[^']*')*>)(.*)$''', re.S)


def walk(text):
    """[(line, message name or None, kind)] for each line of `text`. kind is `note` for an XML comment, a `<message>` tag
    line or a `desc=` line (for translators, left alone), `rule` for a line the rule keeps on purpose (attribution, a
    KEEP_MESSAGES body), `replace` for the rest (the product name in it is replaced), and `tail` for a one-line message:
    its opening tag is left alone and the product name is replaced in the text after it. A message in REWORDED has its
    whole body replaced by one sentence, once: `reword` is its first body line, `reword_tail` the text after its opening
    tag when the body starts there, `reword_close` a first body line that also holds the closing tag, `drop` a further
    body line, and `close` a further line that holds the closing tag (only the tag stays)."""
    found, in_comment, message, worded = [], False, None, False
    for line in text.split('\n'):
        comment_line = in_comment or '<!--' in line
        if '<!--' in line and '-->' not in line.split('<!--')[-1]:
            in_comment = True
        elif in_comment and '-->' in line:
            in_comment = False
        match = MESSAGE.search(line)
        if match:
            message, worded = match.group(1), False
        opening = None if comment_line else OPENING_TAG.match(line)
        reworded = message in REWORDED and not comment_line
        if opening and opening.group(2).strip():
            if ATTRIBUTION.search(opening.group(2)) or message in KEEP_MESSAGES:
                kind = 'rule'
            elif reworded:
                kind, worded = 'reword_tail', True
            else:
                kind = 'tail'
        elif comment_line or line.strip().startswith('<message') or 'desc="' in line:
            kind = 'note'
        elif ATTRIBUTION.search(line) or message in KEEP_MESSAGES:
            kind = 'rule'
        elif reworded and line.strip() and line.strip() != '</message>':
            closes = '</message>' in line
            kind = ('reword_close' if closes else 'reword') if not worded else ('close' if closes else 'drop')
            worded = True
        else:
            kind = 'replace'
        found.append((line, message, kind))
        if '</message>' in line:
            message = None
    return found


def replace_browser(text):
    """`text` with each "Chrome" that means the browser replaced (see OTHER_PRODUCTS and BROWSER_PHRASES)."""
    for old, new in BROWSER_PHRASES.items():
        text = text.replace(old, new)
    return BROWSER.sub(lambda found: 'Crescent' if found.group(0) == 'Chrome' else found.group(0), text)


def replace_name(line, in_message=True):
    """`line` with the product name, and each of PHRASES, replaced everywhere except inside `<ex>...</ex>` examples; the
    browser's other name ("Chrome") only in a message's text."""
    def one(part):
        part = NAME.sub('Crescent', part)
        for old, new in PHRASES.items():
            part = part.replace(old, new)
        return replace_browser(part) if in_message else part
    parts = EXAMPLE.split(line)
    return ''.join(part if index % 2 else one(part) for index, part in enumerate(parts))


def transform(text):
    """`text` (a string file) with the rule applied. Line structure is unchanged, except that the further body lines of a
    reworded message are dropped."""
    def convert(line, message, kind):
        indent = line[:len(line) - len(line.lstrip())]
        if kind == 'replace':
            return replace_name(line, message is not None)
        if kind == 'reword':
            return indent + REWORDED[message]
        if kind == 'reword_close':  # the first body line also closes the message: what follows the closing tag stays
            return indent + REWORDED[message] + '</message>' + line.partition('</message>')[2]
        if kind == 'close':
            return indent + '</message>' + line.partition('</message>')[2]
        if kind == 'reword_tail':
            head, tail = OPENING_TAG.match(line).groups()
            closing, rest = tail.partition('</message>')[1:]
            return head + REWORDED[message] + closing + rest
        if kind == 'tail':
            head, tail = OPENING_TAG.match(line).groups()
            return head + replace_name(tail)
        if kind == 'rule' and ATTRIBUTION.search(line):
            opening = OPENING_TAG.match(line)
            if opening:  # the text follows the tag: only the text is read
                return opening.group(1) + MADE_POSSIBLE.sub('Crescent', opening.group(2))
            return MADE_POSSIBLE.sub('Crescent', line)
        return line
    converted = (convert(line, message, kind) for line, message, kind in walk(text) if kind != 'drop')
    return '\n'.join(converted)


def new_messages_to_review(old_text, new_text):
    """[(name, 'changed' or 'kept')] for messages in `new_text` that are not in `old_text` and whose text mentions
    Chromium: strings the rule decided about without a person having seen them. `changed` means the rule replaced the
    name, `kept` means a rule kept it."""
    known = set(MESSAGE.findall(old_text))
    decided = {}
    for line, message, kind in walk(new_text):
        if message and message not in known and kind in ('reword', 'reword_tail', 'reword_close'):
            decided[message] = 'changed'  # the rule replaced its whole body with its own words
            continue
        text = OPENING_TAG.match(line).group(2) if kind in ('tail', 'rule', 'reword_tail') and OPENING_TAG.match(line) else line
        if message and message not in known and kind != 'note' and names_the_browser(EXAMPLE.sub('', text)):
            decided[message] = 'changed' if kind in ('replace', 'tail') else decided.get(message, 'kept')
            if kind in ('replace', 'tail'):
                decided[message] = 'changed'
    return sorted(decided.items())


def names_the_browser(text):
    """Whether `text` says "Chromium", or "Chrome" for the browser (a name the rule replaces)."""
    return bool(NAME.search(text)) or any(found.group(0) == 'Chrome' for found in BROWSER.finditer(text))


def git_text(repo, rev, path):
    result = subprocess.run(['git', '-C', str(repo), 'cat-file', 'blob', f'{rev}:{path}'], capture_output=True)
    return result.stdout.decode() if result.returncode == 0 else None


def check(source, revision, patch):
    """[] when the rule reproduces patch 0003's result at `revision` for every file, else the messages why not."""
    import patch_stream
    final = patch_stream.patched_files([patch], lambda path: (git_text(source, revision, path) or '').encode() or None)
    problems = []
    for path in FILES:
        base = git_text(source, revision, path)
        if base is None or final.get(path) is None:
            problems.append(f'{path}: missing at {revision} or in the patch')
            continue
        want = final[path].decode().split('\n')
        got = transform(base).split('\n')
        if len(want) != len(got):
            problems.append(f'{path}: {len(want)} lines in the patch result, {len(got)} from the rule')
            continue
        for number, (a, b) in enumerate(zip(want, got), 1):
            if a != b:
                problems.append(f'{path}:{number}: patch has {a.strip()[:80]!r}, the rule gives {b.strip()[:80]!r}')
    return problems


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest='command', required=True)
    verify = commands.add_parser('check')
    verify.add_argument('--source', type=Path, default=ROOT / '.cache/chromium/src')
    verify.add_argument('--patch', type=Path, default=ROOT / 'chromium/patches/0003-crescent-product-strings.patch')
    review = commands.add_parser('review')
    review.add_argument('--source', type=Path, default=ROOT / '.cache/chromium/src')
    review.add_argument('--old', required=True)
    review.add_argument('--new', required=True)
    args = parser.parse_args(argv)
    if args.command == 'check':
        revision = json.loads((ROOT / 'tools/chromium-target.json').read_text(encoding='utf-8'))['revision']
        problems = check(args.source, revision, args.patch)
        for line in problems[:30]:
            print(line)
        print('The rule reproduces patch 0003 exactly.' if not problems else f'{len(problems)} differences.')
        return 1 if problems else 0
    for path in FILES:
        old, new = git_text(args.source, args.old, path), git_text(args.source, args.new, path)
        if old is None or new is None:
            print(f'{path}: not in both revisions')
            continue
        for name, what in new_messages_to_review(old, new):
            print(f'{path}: {name} ({what})')
    return 0


if __name__ == '__main__':
    sys.exit(main())
