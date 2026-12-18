// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the Downloads page's filter (owner request 2026-12-18): the Filter button unfolds a panel under the search field, as the
// Archived Tabs page's does (rows of toggle chips: Profiles, File Types, Status), and the old dropdown menu is gone. The rules of the filter are
// checked natively by sidebar_policy_smoke (DownloadFilterPolicy); these guard the wiring a refactor could quietly undo.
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
const controls = read('library_controls.h');

/** The body of `class DownloadsView ...` up to its metadata. */
function downloadsView() {
  const start = views.indexOf('class DownloadsView : public');
  const end = views.indexOf('BEGIN_METADATA(DownloadsView)');
  assert.ok(start >= 0 && end > start, 'DownloadsView is missing');
  return views.slice(start, end);
}

test('the Downloads page filters with a panel of chips, not a dropdown menu', () => {
  const body = downloadsView();
  for (const gone of [/ShowFilters/, /filters_\b/, /filter_menu_/, /IsCommandIdChecked/, /SimpleMenuModel::Delegate/, /u"All Downloads",u"Images"/])
    assert.ok(!gone.test(body), `${gone} is still in DownloadsView`);
  assert.match(body, /void BuildFilterPanel\(/);
  assert.match(body, /AddLibraryFilterTitle\(panel_, u"Filter Downloads"/);
  for (const row of ['Profiles', 'File Types', 'Status'])
    assert.match(body, new RegExp(`AddLibraryFilterSection\\(panel_, u"${row}"\\)`), `${row} row`);
  for (const chip of ['Images', 'Videos', 'Audio', 'Documents', 'Archives'])
    assert.match(body, new RegExp(`u"${chip}"`), `${chip} chip`);
  assert.match(body, /u"In Progress", u"In Progress"/);
  // The same Filter button, Esc, and focus handling as the Archive.
  assert.match(body, /ArchiveFilterButtonText\(/);
  assert.match(body, /event\.key_code\(\) == ui::VKEY_ESCAPE && filters_open_/);
  assert.match(body, /if \(open\) FirstChip\(\)->RequestFocus\(\);\n\s*else filter_button_->RequestFocus\(\);/);
  // Rebuilt in place: the filters and the fold state stay.
  assert.match(body, /filter_ = old->filter_;\n\s*filters_open_ = old->filters_open_;/);
});

test('the chips, their wrap and the focus rings are shared with the Archive, not copied', () => {
  for (const shared of ['LibraryFilterChip', 'LibraryChipWrap', 'LibraryKeyboardWatch', 'UseLibraryRing', 'AddLibraryFilterSection'])
    assert.match(controls, new RegExp(shared), `${shared} lives in library_controls.h`);
  for (const copied of [/class ArchiveFilterChip/, /class ArchiveChipWrap/, /ArchiveRingShown/, /class InputWatch/])
    assert.ok(!copied.test(archive), `${copied} is still in archive_views.cc`);
  assert.match(archive, /std::make_unique<LibraryFilterChip>\(keyboard_\.GetWeakPtr\(\)/);
  assert.ok(!/class \w*FilterChip\b/.test(views), 'library_views.cc makes no chip class of its own');
});

test('the page lists every loaded regular Profile and acts on each download in its own Profile', () => {
  const body = downloadsView();
  assert.match(views, /std::vector<Profile\*> DownloadProfiles\(Profile\* own\) \{[\s\S]*?own->IsOffTheRecord\(\)\) return profiles;[\s\S]*?IsOmitted\(\)[\s\S]*?IsRegularProfile\(\)/);
  assert.match(views, /GetProfileByPath\(entry->GetPath\(\)\)/, 'only Profiles that are loaded');
  assert.match(body, /ManagerGoingDown\(content::DownloadManager\* manager\) override \{\n\s*if \(ProfileDownloads\* source = SourceOfManager\(manager\)\) RemoveSource\(source\);/);
  assert.match(body, /LibraryProfileObserver/);
  // A download is found through its owner's Profile, never the window's.
  assert.match(views, /Item\* FindDownload\(const DownloadOwner& owner, const std::string& guid\) \{\n\s*return owner\.window && owner\.profile \? FindListedDownload\(owner\.profile\.get\(\), guid\)/);
  assert.ok(!/FindDownload\(window_/.test(views), 'no lookup through the list window');
  assert.ok(!/manager_->|history_->/.test(body), 'the page keeps no single manager or history');
  // The Profile chip reads as the Spaces page's: emoji, then the shortened name.
  assert.match(views, /\(emoji\.empty\(\) \? u"" : emoji \+ u" "\) \+ ShortProfileName\(name\)/);
});
