// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the Library's Snoozed page (owner request 2026-12-18): a page button of its own in the Library's column, a search field and a
// filter panel (Profiles, Spaces, Wakes) at the top of the list as the Archived Tabs and Downloads pages have, and the Space's icon in each row.
// The rules (buckets, filter, search, chips) are checked natively by all_snoozed_smoke; these guard the wiring a refactor could quietly undo.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
// A Windows checkout has CRLF line ends; the guards below match LF.
const read = name => readFileSync(resolve(root, 'chromium/crescent', name), 'utf8').replace(/\r\n/g, '\n');
const views = read('library_views.cc');
const archive = read('archive_views.cc');
const policy = read('all_snoozed_policy.h');

/** The body of `class AllSnoozedView ...` up to its metadata. */
function snoozedView() {
  const start = archive.indexOf('class AllSnoozedView : public');
  const end = archive.indexOf('BEGIN_METADATA(AllSnoozedView)');
  assert.ok(start >= 0 && end > start, 'AllSnoozedView is missing');
  return archive.slice(start, end);
}

test('Snoozed is a page button of the Library, after Archived Tabs, with the alarm clock', () => {
  assert.match(views, /\{LibraryPage::kArchive,u"Archived Tabs",&kArchiveBoxIcon\},\n\s*\{LibraryPage::kSnoozed,u"Snoozed",&kAlarmIcon\}\};/);
  assert.match(views, /#include "crescent\/snooze_icon\.h"/);
  // The same buttons as the others: selected for its page, named for a screen reader, the page it opens is the one the commands open.
  assert.match(views, /section\.label,\*section\.icon,page==section\.page/);
  assert.match(views, /else if\(page==LibraryPage::kSnoozed\) body=CreateAllSnoozedPanel\(browser\);/);
  assert.match(archive, /ShowLibraryPage\(browser, LibraryPage::kSnoozed\);/);
});

test('the Snoozed page has a search field and a filter panel like the Archived Tabs page, and the card has neither', () => {
  const body = snoozedView();
  assert.match(body, /public views::TextfieldController/);
  assert.match(body, /AllSnoozedSearchPlaceholder\(\)/);
  assert.match(policy, /u"Search Snoozed…"/);
  assert.match(body, /void BuildFilterPanel\(/);
  assert.match(body, /AddLibraryFilterTitle\(panel_, AllSnoozedFilterName\(\)/);
  for (const row of ['Profiles', 'Spaces', 'Wakes'])
    assert.match(body, new RegExp(`AddLibraryFilterSection\\(panel_, u"${row}"\\)`), `${row} row`);
  assert.match(body, /LibraryFilterChip>\(keyboard_->GetWeakPtr\(\)/);
  assert.match(body, /UseLibraryRing\(filter_button_, 10, keyboard_->GetWeakPtr\(\)\)/);
  // The same Filter button, Esc, and focus handling as the Archive.
  assert.match(body, /ArchiveFilterButtonText\(/);
  assert.match(body, /event\.key_code\(\) == ui::VKEY_ESCAPE && filters_open_/);
  assert.match(body, /filter_button_->RequestFocus\(\);/);
  assert.match(body, /SetFocusBehavior\(views::View::FocusBehavior::ALWAYS\)/);
  // The card (hooks) is built without them.
  assert.match(body, /if \(hooks_\) \{\n\s*rows_ = scroll->SetContents\(std::move\(rows\)\);\n\s*\} else \{/);
  assert.match(body, /if \(hooks_\) return kept;/);
});

test('the filter and the search survive a Library page built again in place, and change what a look compares', () => {
  const body = snoozedView();
  assert.match(archive, /std::vector<AllSnoozedView\*>& LiveSnoozedPages\(\)/);
  assert.match(body, /filter_ = old->filter_;\n\s*filters_open_ = old->filters_open_;/);
  assert.match(body, /AllSnoozedKeptSignature\(kept\)/);
  assert.match(body, /void Refilter\(\) \{/);
  assert.match(body, /void ContentsChanged\(views::Textfield\*, const std::u16string&\) override \{ Refilter\(\); \}/);
  assert.match(body, /AllSnoozedNoMatch\(\)/);
  // The Profiles row is the policy's call: only with more than one Profile listed.
  assert.match(body, /AllSnoozedShowsProfileRow\(found\.listed\)/);
});

test('a row names its Space with the Space icon the Space bar uses', () => {
  assert.match(archive, /pin\.line\.space_icon = SpaceIcon\(\*record\);/);
  assert.match(policy, /pin\.space_icon\.empty\(\) \? pin\.space : pin\.space_icon \+ u" " \+ pin\.space/);
});

test('there is no snooze note to show: the snooze data holds a wake time and nothing else', () => {
  const data = read('snooze_policy.h') + read('snoozed_tab.h') + read('phone_sync_snooze.h');
  assert.ok(!/\b(note|memo|reminder_text)\b/i.test(data.replace(/\/\/.*$/gm, '')), 'a snooze note field appeared: show it as a second line in SleepingRow');
});
