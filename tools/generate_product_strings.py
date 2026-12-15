#!/usr/bin/env python3
"""Make Crescent's product-name string files from upstream's, by rule, instead of by hand-merged patch.

Patch 0003 changes three Chromium string files: every user-visible "Chromium" becomes "Crescent". Done once by hand, it
conflicts on nearly every Chromium milestone (49 conflict blocks in two files at 160), because upstream edits the strings
around those lines all the time. The change is mechanical, so this tool makes it by rule and the rebase tool regenerates
those files from the new upstream instead of merging them.

  generate_product_strings.py check [--source SRC]       the rule reproduces the files of the current stack exactly
  generate_product_strings.py review --old REV --new REV   messages new upstream strings add that the rule changed or kept,
                                                         for a person to read (the rule cannot know what a new string means)

The rule, per line of a string file (.grd / .grdp):
  - an XML comment, a `<message ...>` tag and any line holding a `desc="..."` attribute are left alone (they are notes for
    translators, not what people read); when a message's text follows its opening tag on the same line, that text is not;
  - the attribution sentences ("Chromium is made possible by ...") are left alone;
  - the body of a message named in KEEP_MESSAGES is left alone (IDS_CHROMIUM_SHORCUT_DESCRIPTION names the `.crwebloc` file
    type);
  - elsewhere `Chromium` becomes `Crescent` (also inside `ChromiumOS`), except inside `<ex>...</ex>` examples and in "The
    Chromium Authors" (the copyright line);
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
         'components/components_chromium_strings.grd')
KEEP_MESSAGES = frozenset({'IDS_CHROMIUM_SHORCUT_DESCRIPTION'})
REWORDED = {
    # Safe Browsing's download checks are not built in: nobody turned them off.
    'IDS_BLOCK_DOWNLOAD_REASON_UNVERIFIED_NO_SAFE_BROWSING':
        "Crescent blocked this download because it can't check this file, and files like it can harm your computer",
}
PHRASES = {'in Mac menu bar': 'in the menu bar'}
NAME = re.compile(r'Chromium(?! Authors)')
EXAMPLE = re.compile(r'(<ex>.*?</ex>)')  # an example for translators, kept as it is
ATTRIBUTION = re.compile(r'made possible by')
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


def replace_name(line):
    """`line` with the product name, and each of PHRASES, replaced everywhere except inside `<ex>...</ex>` examples."""
    def one(part):
        part = NAME.sub('Crescent', part)
        for old, new in PHRASES.items():
            part = part.replace(old, new)
        return part
    parts = EXAMPLE.split(line)
    return ''.join(part if index % 2 else one(part) for index, part in enumerate(parts))


def transform(text):
    """`text` (a string file) with the rule applied. Line structure is unchanged, except that the further body lines of a
    reworded message are dropped."""
    def convert(line, message, kind):
        indent = line[:len(line) - len(line.lstrip())]
        if kind == 'replace':
            return replace_name(line)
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
        if message and message not in known and kind != 'note' and NAME.search(EXAMPLE.sub('', text)):
            decided[message] = 'changed' if kind in ('replace', 'tail') else decided.get(message, 'kept')
            if kind in ('replace', 'tail'):
                decided[message] = 'changed'
    return sorted(decided.items())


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
        revision = json.loads((ROOT / 'tools/chromium-target.json').read_text())['revision']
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
