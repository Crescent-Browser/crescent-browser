// Two source guards (owner decisions 2026-12-06).
// 1. Every scrolling panel Crescent owns uses the one subtle scroll bar (no track, a thin translucent thumb), so a
//    new views::ScrollView cannot bring back macOS's wide legacy track.
// 2. The Start Page is only the empty page: no logo, title, search field, shortcuts or notice in its files, and no
//    Settings choice or code path that could bring them back.
import assert from 'node:assert/strict';
import {readdirSync, readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const crescent = resolve(root, 'chromium/crescent');
const read = name => readFileSync(resolve(crescent, name), 'utf8');
const sources = readdirSync(crescent).filter(n => /\.(cc|mm)$/.test(n));

test('every Crescent ScrollView gets the subtle scroll bars', () => {
  // Hidden scroll bars (command bar, Quick Window, Space row) are covered too, so a later change of mode stays subtle.
  const make = /make_unique<\s*(?:views::ScrollView|SpaceRowScrollView|BoardListScrollView)\s*>/g;
  let total = 0;
  for (const name of sources.filter(n => n !== 'subtle_scroll.cc')) {
    const text = read(name);
    const made = (text.match(make) ?? []).length;
    const subclasses = (text.match(/class \w+ : public views::ScrollView\b/g) ?? []).length;
    const used = (text.match(/\b(?:UseSubtleScrollBars|MakeSubtleScrollView)\(/g) ?? []).length;
    total += made;
    // Each construction (a subclass uses it in its own constructor) is followed by one call. Neither subclass in library_views.cc does: the cards' lists are given it as they are made, and the
    // board has the bar that stays.
    assert.equal(used, made - (name === 'library_views.cc' ? 2 : 0) - (name === 'folder_views.cc' ? 1 : 0) + subclasses,
      `${name}: ${made} ScrollViews made (${subclasses} subclasses), ${used} UseSubtleScrollBars calls`);
  }
  assert.ok(total >= 10, 'The scan found no ScrollViews; it is out of date');
});

test('the scroll bar draws no track and takes the look from the policy header', () => {
  const bar = read('subtle_scroll.cc');
  assert.match(bar, /OverlapsContent\(\) const override \{ return true; \}/);
  assert.ok(!/DrawRect|DrawColor|kColorSysSurface/.test(bar), 'the bar must draw only its thumb');
  assert.ok(!/CocoaScrollBar|NSScroller/.test(bar), 'never the legacy Cocoa scroller');
  const policy = read('subtle_scroll_policy.h');
  assert.match(policy, /kSubtleThumbWidthHovered = [1-8];/);
});

test('the Start Page files hold nothing but the empty page', () => {
  const html = read('start_page/start.html');
  const css = read('start_page/start.css');
  const js = read('start_page/start.js');
  for (const word of ['id="field"', 'id="mark"', 'id="title"', 'id="tiles"', 'id="notice"', 'id="head"', 'Search or Enter URL', '<img', '<h1', '<button', '<nav']) {
    assert.ok(!html.includes(word), `start.html still has ${word}`);
  }
  for (const word of ['#field', '#mark', '#title', '#tiles', '#notice', '#head', 'a.tile', 'Geist']) {
    assert.ok(!css.includes(word), `start.css still styles ${word}`);
  }
  for (const word of ['getElementById', 'startPageTiles', 'mark.png', 'loadTiles', 'notice', 'classList']) {
    assert.ok(!js.includes(word), `start.js still uses ${word}`);
  }
  assert.ok(/linear-gradient/.test(css), 'the Space gradient is the page');
});

test('no setting or code path chooses a page with a logo or a search field', () => {
  const startPage = read('start_page.h');
  assert.ok(!/kNewTabPagePref|NewTabPage::kStart|StartPageContent|\bkStartPageURL\b/.test(startPage));
  for (const name of ['settings_view.cc', 'settings_features.h', 'workspace_prefs.h', 'start_page_ui.cc', 'start_page_policy.h']) {
    const text = read(name);
    assert.ok(!/kNewTabPagePref|kStartPageContentPref|StartPageContent|StartTiles|StartPageNotice|NewTabPage::/.test(text), `${name} still knows the old Start Page choices`);
  }
  const settings = read('settings_view.cc');
  assert.ok(!settings.includes('Start Page shows') && !settings.includes('New tab page'), 'Settings still offers a new tab page');
  // Chromium's search.cc patch sends every new tab to the empty page unless a developer switch asks otherwise.
  const patch = readFileSync(resolve(root, 'chromium/patches/0008-browser-services-and-features.patch'), 'utf8');
  assert.match(patch, /StockNewTabPageRequested\(\)/);
  assert.ok(!patch.includes('crescent::NewTabPageFor') && !/\bkStartPageURL\b/.test(patch));
});
