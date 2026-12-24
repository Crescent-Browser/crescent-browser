"""Tests for tools/generate_product_strings.py on small string files, plus one check against the real pinned checkout
(skipped when there is none, as in CI)."""
import json
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import generate_product_strings as gen  # noqa: E402

SAMPLE = '''<?xml version="1.0" encoding="UTF-8"?>
<!-- Copyright 2026 The Chromium Authors -->
<grit>
  <messages>
    <!-- A multi-line comment that mentions Chromium
         and goes on about Chromium for a second line. -->
    <message name="IDS_PRODUCT_NAME" desc="The name of Chromium">
      Chromium
    </message>
    <message name="IDS_WELCOME" desc="Welcome to Chromium">
      Welcome to Chromium; the new <ph name="NAME">$1<ex>Chromium</ex></ph> window opened
    </message>
    <message name="IDS_OS" desc="Restart ChromiumOS">
      Restart &amp;ChromiumOS
    </message>
    <message name="IDS_COPYRIGHT" desc="Copyright">
      Copyright <ph name="YEAR">{0,date,y}<ex>2016</ex></ph> The Chromium Authors. All rights reserved.
    </message>
    <message name="IDS_CREDIT" desc="Credit">
      Chromium is made possible by the <ph name="LINK">$1</ph>Chromium<ph name="END">$2</ph> open source project.
    </message>
    <message name="IDS_CHROMIUM_SHORCUT_DESCRIPTION" desc="The .crwebloc file type">
      Chromium Shortcut
    </message>
    <message name="IDS_AFTER_KEEP">
      Back to Chromium
    </message>
  </messages>
</grit>
'''


ONE_LINE = '''<grit><messages>
<message name="IDS_A" desc="Chromium note">Welcome to Chromium</message>
<message name="IDS_B" desc="a > b">Chromium is made possible by Chromium</message>
<message name="IDS_CHROMIUM_SHORCUT_DESCRIPTION" desc="x">Chromium Shortcut</message>
<message name="IDS_C" desc="x > y">The <ex>Chromium</ex> app, Chromium</message>
</messages></grit>'''


class OneLineMessages(unittest.TestCase):
    """A message whose text is on the line of its opening tag: the tag is a note for translators, the text is not."""

    def setUp(self):
        self.out = gen.transform(ONE_LINE).split('\n')

    def test_the_text_after_the_tag_is_replaced_and_the_tag_is_not(self):
        self.assertEqual(self.out[1], '<message name="IDS_A" desc="Chromium note">Welcome to Crescent</message>')

    def test_a_greater_than_sign_inside_an_attribute_does_not_end_the_tag(self):
        self.assertEqual(self.out[4], '<message name="IDS_C" desc="x > y">The <ex>Chromium</ex> app, Crescent</message>')

    def test_the_rules_that_keep_a_name_still_apply(self):
        # attribution: the credited project stays, the product it opens with is Crescent
        self.assertEqual(self.out[2], '<message name="IDS_B" desc="a > b">Crescent is made possible by Chromium</message>')
        self.assertEqual(self.out[3], ONE_LINE.split('\n')[3])  # a kept message

    def test_review_lists_what_the_rule_decided_for_new_one_line_messages(self):
        old = '<grit><messages>\n<message name="IDS_OLD" desc="d">Chromium</message>\n</messages></grit>'
        self.assertEqual(gen.new_messages_to_review(old, ONE_LINE),
                         [('IDS_A', 'changed'), ('IDS_B', 'kept'), ('IDS_C', 'changed'), ('IDS_CHROMIUM_SHORCUT_DESCRIPTION', 'kept')])


class Rule(unittest.TestCase):
    def setUp(self):
        self.out = gen.transform(SAMPLE).split('\n')
        self.in_ = SAMPLE.split('\n')

    def line(self, needle):
        return next(o for i, o in zip(self.in_, self.out) if needle in i)

    def test_body_text_is_replaced(self):
        self.assertEqual(self.out[self.in_.index('      Chromium')], '      Crescent')
        self.assertIn('Welcome to Crescent; the new', self.line('Welcome to Chromium; the new'))
        self.assertIn('Restart &amp;CrescentOS', self.line('Restart &amp;ChromiumOS'))

    def test_examples_are_left_alone(self):
        self.assertIn('<ex>Chromium</ex>', self.line('Welcome to Chromium; the new'))

    def test_text_inside_an_example_is_left_alone_whatever_it_says(self):
        out = gen.transform('<message name="X">\n  Sign in to Chromium <ph name="N">$1<ex>Open Chromium now</ex></ph> then Chromium\n</message>')
        self.assertIn('Sign in to Crescent <ph name="N">$1<ex>Open Chromium now</ex></ph> then Crescent', out)

    def test_notes_for_translators_are_left_alone(self):
        text = '\n'.join(self.out)
        self.assertIn('desc="The name of Chromium"', text)
        self.assertIn('desc="Welcome to Chromium"', text)
        self.assertIn('A multi-line comment that mentions Chromium', text)
        self.assertIn('and goes on about Chromium for a second line.', text)

    def test_copyright_attribution_and_kept_messages_are_left_alone(self):
        self.assertIn('The Chromium Authors', self.line('All rights reserved'))
        self.assertIn('Copyright 2026 The Chromium Authors', '\n'.join(self.out))
        self.assertIn('Crescent is made possible by the', self.line('made possible by'))  # the product, not the credit
        self.assertIn('Chromium<ph name="END">', self.line('made possible by'))
        self.assertEqual(self.out[self.in_.index('      Chromium Shortcut')], '      Chromium Shortcut')

    def test_the_message_after_a_kept_one_is_replaced_again(self):
        self.assertEqual(self.out[self.in_.index('      Back to Chromium')], '      Back to Crescent')

    def test_structure_is_unchanged_and_the_rule_is_idempotent(self):
        self.assertEqual(len(self.out), len(self.in_))
        self.assertEqual(gen.transform('\n'.join(self.out)), '\n'.join(self.out))
        self.assertEqual(gen.transform('no trailing newline Chromium'), 'no trailing newline Crescent')

    def test_a_comment_that_opens_and_closes_on_one_line_does_not_hide_the_next_line(self):
        text = gen.transform('<!-- note about Chromium -->\n<message name="X">\n  Chromium\n</message>')
        self.assertEqual(text.split('\n')[2], '  Crescent')


class Reworded(unittest.TestCase):
    def test_a_message_crescent_words_differently_gets_its_words_and_keeps_its_tag(self):
        name = 'IDS_BLOCK_DOWNLOAD_REASON_UNVERIFIED_NO_SAFE_BROWSING'
        text = (f'<message name="{name}"\n         desc="Chromium note">\n    Chromium blocked it as you asked\n</message>\n'
                '<message name="IDS_NEXT">\n  Chromium\n</message>')
        out = gen.transform(text).split('\n')
        self.assertEqual(out[:2], text.split('\n')[:2])
        self.assertEqual(out[2], '    ' + gen.REWORDED[name])
        self.assertNotIn('Safe Browsing', out[2])
        self.assertEqual(out[3:], ['</message>', '<message name="IDS_NEXT">', '  Crescent', '</message>'])
        self.assertEqual(gen.transform('\n'.join(out)), '\n'.join(out))


class RewordedShapes(unittest.TestCase):
    """The reworded message however upstream lays it out: the sentence stands once, in the place of the whole body."""
    NAME = 'IDS_BLOCK_DOWNLOAD_REASON_UNVERIFIED_NO_SAFE_BROWSING'
    OLD = "Chromium blocked this download because Safe Browsing can't check this file, and files like it can harm your computer"
    NEXT = '<message name="IDS_NEXT">\n  Chromium\n</message>'

    def out(self, text):
        out = gen.transform(text)
        self.assertEqual(gen.transform(out), out)  # the rule is idempotent for every shape
        return out

    def check(self, message, expected):
        out = self.out(message + '\n' + self.NEXT)
        self.assertEqual(out, expected + '\n<message name="IDS_NEXT">\n  Crescent\n</message>')
        self.assertEqual(out.count(gen.REWORDED[self.NAME]), 1, 'the replacement stands once')
        self.assertNotIn('Safe Browsing', out)
        self.assertNotIn('Chromium blocked', out)

    def test_a_message_on_one_line_loses_the_old_claim(self):
        tag = f'<message name="{self.NAME}" desc="Chromium note">'
        self.check(f'{tag}{self.OLD}</message>', f'{tag}{gen.REWORDED[self.NAME]}</message>')

    def test_a_body_wrapped_over_two_lines_gets_the_sentence_once(self):
        self.check(f'<message name="{self.NAME}" desc="d">\n    Chromium blocked this download because Safe Browsing\n'
                   "    can't check this file, and files like it can harm your computer\n</message>",
                   f'<message name="{self.NAME}" desc="d">\n    {gen.REWORDED[self.NAME]}\n</message>')

    def test_a_body_over_three_lines_gets_the_sentence_once(self):
        self.check(f'<message name="{self.NAME}">\n  Chromium blocked this download\n  because Safe Browsing can\'t check it,\n  '
                   'and files like it can harm your computer\n</message>',
                   f'<message name="{self.NAME}">\n  {gen.REWORDED[self.NAME]}\n</message>')

    def test_a_body_that_starts_on_the_tag_line_and_continues(self):
        tag = f'<message name="{self.NAME}" desc="Chromium note">'
        self.check(f'{tag}Chromium blocked this download\n  because Safe Browsing can\'t check it\n</message>',
                   f'{tag}{gen.REWORDED[self.NAME]}\n</message>')

    def test_a_closing_tag_on_the_last_body_line(self):
        self.check(f'<message name="{self.NAME}">\n  Chromium blocked this download because\n  Safe Browsing can\'t check it</message>',
                   f'<message name="{self.NAME}">\n  {gen.REWORDED[self.NAME]}\n  </message>')
        self.check(f'<message name="{self.NAME}">\n  Chromium blocked this download because Safe Browsing can\'t check it</message>',
                   f'<message name="{self.NAME}">\n  {gen.REWORDED[self.NAME]}</message>')

    def test_what_follows_a_closing_tag_on_the_same_line_stays(self):
        words = gen.REWORDED[self.NAME]
        tag = f'<message name="{self.NAME}" desc="d">'
        for before, after in (
                (f'{tag}{self.OLD}</message></messages>', f'{tag}{words}</message></messages>'),
                (f'{tag}{self.OLD}</message>  ', f'{tag}{words}</message>  '),
                (f'{tag}\n  Chromium blocked this\n  and Chromium again</message></messages>',
                 f'{tag}\n  {words}\n  </message></messages>'),
                (f'{tag}\n  {self.OLD}</message></messages>', f'{tag}\n  {words}</message></messages>')):
            with self.subTest(before=before[-60:]):
                self.assertEqual(self.out(before), after)

    def test_the_two_comments_and_other_messages_around_it_are_untouched(self):
        text = (f'<!-- Chromium note -->\n<message name="IDS_BEFORE">\n  Chromium\n</message>\n'
                f'<message name="{self.NAME}">{self.OLD}</message>\n<!-- about Chromium -->')
        self.assertEqual(self.out(text), f'<!-- Chromium note -->\n<message name="IDS_BEFORE">\n  Crescent\n</message>\n'
                                         f'<message name="{self.NAME}">{gen.REWORDED[self.NAME]}</message>\n<!-- about Chromium -->')

    def test_review_still_lists_a_reworded_message_as_decided_by_the_rule(self):
        old = '<message name="IDS_OLD">\n  x\n</message>\n'
        new = old + f'<message name="{self.NAME}" desc="Chromium note">{self.OLD}</message>\n'
        self.assertEqual(gen.new_messages_to_review(old, new), [(self.NAME, 'changed')])  # the rule rewrote it
        for shape in (f'<message name="{self.NAME}">\n  {self.OLD}\n</message>\n',
                      f'<message name="{self.NAME}">\n  Chromium blocked\n  because Chromium cannot check\n</message>\n',
                      f'<message name="{self.NAME}">\n  Chromium blocked it</message>\n'):
            self.assertEqual(gen.new_messages_to_review(old, old + shape), [(self.NAME, 'changed')], shape)


class Phrases(unittest.TestCase):
    def test_the_menu_bar_is_not_the_mac_s(self):
        text = ('<message name="IDS_X" desc="Shown in the menu bar (on Mac only).">\n'
                '  Show Chromium in Mac menu bar\n</message>')
        out = gen.transform(text).split('\n')
        self.assertEqual(out[0], text.split('\n')[0])
        self.assertEqual(out[1], '  Show Crescent in the menu bar')
        self.assertEqual(gen.transform('\n'.join(out)), '\n'.join(out))


BROWSER = """<grit>
  <!-- Strings for Chrome's menus. -->
  <messages>
    <message name="IDS_RELAUNCH" desc="Asks to relaunch Chrome.">
      Relaunch Chrome to finish updating Chrome's settings
    </message>
    <message name="IDS_STORE" desc="d">
      Open Chrome Web Store, or import from Google Chrome. Chrome Apps and Chrome apps stay, so do Chrome Remote Desktop and Chrome Enterprise Core.
    </message>
    <message name="IDS_OTHER_WORDS" desc="d">
      ChromeOS, ChromeVox, chrome://settings and <ph name="NAME">$1<ex>Chrome</ex></ph> are not the name
    </message>
    <message name="IDS_HELP" desc="d">
      See the &lt;a href="https://support.google.com/chrome/answer/1"&gt;Chrome help center&lt;/a&gt;, or <ph name="BEGIN">&lt;a&gt;</ph>Google Chrome help<ph name="END">&lt;/a&gt;</ph>
    </message>
  </messages>
  <part file="Chrome_extra.grdp" />
</grit>"""


class Browser(unittest.TestCase):
    """"Chrome" for the browser becomes Crescent in a message's text; other products keep their names."""

    def setUp(self):
        self.out = gen.transform(BROWSER).split('\n')

    def test_the_browser_is_crescent_in_a_message_s_text(self):
        self.assertEqual(self.out[4], "      Relaunch Crescent to finish updating Crescent's settings")

    def test_notes_and_lines_outside_messages_are_left_alone(self):
        source = BROWSER.split('\n')
        for number in (1, 3, 16):  # the comment, the tag with its desc, and the <part> line
            self.assertEqual(self.out[number], source[number])

    def test_other_products_keep_their_names(self):
        self.assertEqual(self.out[7], BROWSER.split('\n')[7])

    def test_words_that_only_start_with_chrome_and_examples_are_left_alone(self):
        self.assertEqual(self.out[10], BROWSER.split('\n')[10])

    def test_help_links_name_google_s_help_where_they_go(self):
        self.assertEqual(self.out[13], '      See the &lt;a href="https://support.google.com/chrome/answer/1"&gt;'
                                       "Google's help center&lt;/a&gt;, or <ph name=\"BEGIN\">&lt;a&gt;</ph>"
                                       "Google's help pages<ph name=\"END\">&lt;/a&gt;</ph>")

    def test_the_rule_is_idempotent(self):
        self.assertEqual(gen.transform('\n'.join(self.out)), '\n'.join(self.out))

    def test_review_lists_a_new_message_that_says_chrome_but_not_one_that_names_another_product(self):
        new = ('<message name="IDS_A">\n  Update Chrome\n</message>\n'
               '<message name="IDS_B">\n  Visit the Chrome Web Store\n</message>\n')
        self.assertEqual(gen.new_messages_to_review('', new), [('IDS_A', 'changed')])


class Review(unittest.TestCase):
    OLD = '<message name="IDS_OLD">\n  Chromium\n</message>\n'
    NEW = (OLD + '<message name="IDS_NEW_BODY" desc="d">\n  Sign in to Chromium\n</message>\n'
                 '<message name="IDS_NEW_PLAIN">\n  Nothing here\n</message>\n'
                 '<message name="IDS_CHROMIUM_SHORCUT_DESCRIPTION">\n  Chromium Shortcut\n</message>\n')

    def test_lists_new_messages_the_rule_touched_or_kept(self):
        self.assertEqual(gen.new_messages_to_review(self.OLD, self.NEW),
                         [('IDS_CHROMIUM_SHORCUT_DESCRIPTION', 'kept'), ('IDS_NEW_BODY', 'changed')])

    def test_known_messages_are_not_listed(self):
        self.assertEqual(gen.new_messages_to_review(self.NEW, self.NEW), [])


@unittest.skipUnless((ROOT / '.cache/chromium/src/.git').exists(), 'no Chromium checkout')
class PinnedRevision(unittest.TestCase):
    def test_the_rule_reproduces_patch_0003_exactly(self):
        pin = json.loads((ROOT / 'tools/chromium-target.json').read_text(encoding='utf-8'))
        patch = ROOT / 'chromium/patches/0003-crescent-product-strings.patch'
        revision = pin['revision']
        source = ROOT / '.cache/chromium/src'
        if gen.git_text(source, revision, gen.FILES[0]) is None:
            self.skipTest('the checkout does not have the pinned revision')
        patch_text = patch.read_text(encoding='utf-8')
        if f"a/{gen.FILES[0]}" not in patch_text:
            self.skipTest('patch 0003 is no longer a diff of these files')
        self.assertEqual(gen.check(source, revision, patch), [])


if __name__ == '__main__':
    unittest.main()
