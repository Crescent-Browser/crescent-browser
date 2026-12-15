// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the footer of a Space's card on the Library's Spaces page (owner request 2026-12-14, like Arc): a thin line, a drag handle
// at the start and "⋯" at the end. The rules (when the handle works, the arrow keys, the places of a move) are in space_card_footer_policy.h and
// checked natively by sidebar_policy_smoke (SPACE_CARD_FOOTER_PASS); these guard the wiring a refactor could quietly undo.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = name => readFileSync(resolve(root, 'chromium/crescent', name), 'utf8').replace(/\r\n/g, '\n');
const views = read('library_views.cc');
const board = views.slice(views.indexOf('std::unique_ptr<views::View> SpacesBoard('));
const footer = board.slice(board.indexOf('// The footer: its own row'), board.indexOf('page->EnableHandles();'));

test('the footer is its own row under the list, with a line above it', () => {
  assert.ok(footer.length > 0, 'the footer block is missing');
  assert.match(footer, /CreateSolidSidedBorder\(gfx::Insets::TLBR\(1,0,0,0\)/, 'a thin line above the footer');
  assert.match(footer, /card->AddChildView\(std::make_unique<views::View>\(\)\)/, 'a child of the card, not of the scrolling list');
  const items = board.indexOf('card->AddChildView(std::move(items))');
  assert.ok(items > 0 && items < board.indexOf('// The footer: its own row'), 'after the list');
});

test('the handle is the four-way move cross (arrows up, down, left and right from the centre); "⋯" is the horizontal ellipsis; both keep the icon colour and a name', () => {
  assert.match(views, /FromVectorIcon\(kMoveCrossIcon,kColorToolbarButtonIcon,16\)/);
  assert.match(footer, /views::kMoreHorizIcon,kColorToolbarButtonIcon/);
  assert.match(views, /SetName\(u"Move "\+name\)/);
  assert.match(footer, /SetName\(u"Space options: "\+name\)/);
  assert.match(footer, /SetFocusBehavior\(views::View::FocusBehavior::ALWAYS\)/, '"⋯" takes the keyboard');
  assert.match(views, /SetFocusBehavior\(FocusBehavior::ALWAYS\);\n  GetViewAccessibility\(\)\.SetName\(u"Move "/, 'the handle takes the keyboard');
});

test('"⋯" opens the Space menu from the button, above it and back from it', () => {
  assert.match(footer, /ShowSpaceMenu\(s\.get\(\),path,id,button,gfx::Point\(\),\/\*context_menu=\*\/false,base::RepeatingClosure\(\),SpaceMenuPlacement::kAboveBack\)/);
  const menu = read('space_menu.cc');
  assert.match(menu, /placement == SpaceMenuPlacement::kAboveBack/);
  assert.match(menu, /MenuAnchorPosition::kTopRight/);
  assert.match(menu, /SpaceMenuAboveAnchor\(/);
});

test('a card moves through the Space bar\'s drop, not a copy of it', () => {
  // One save path: the plan, the registry rules and the saved row are SaveSpaceRowOrder's (declared in space_row.h, defined in space_icon_views.cc).
  assert.match(views, /base::BindOnce\(&SaveSpaceRowOrder,window_,row_,move->from,move->to\)/);
  assert.match(read('space_row.h'), /void SaveSpaceRowOrder\(/);
  const icons = read('space_icon_views.cc');
  const start = icons.indexOf('void SaveSpaceRowOrder(');
  assert.ok(start > 0 && icons.lastIndexOf('}  // namespace', start) > icons.lastIndexOf('namespace {', start), 'defined outside the anonymous namespace');
  assert.match(icons, /base::BindOnce\(&SaveSpaceRowOrder,window_,drag\.row,drag\.from,drag\.to\)/, 'the Space bar still saves through it');
  // The geometry is the shared policy's.
  for (const name of ['SpaceDragLeft', 'SpaceDragPlace', 'SpaceDragMirror', 'SpaceSlotWhileDragged', 'SpaceDragScrollStep', 'SpaceDragScrollTarget', 'SpaceDragLiftTransform']) {
    assert.match(views, new RegExp(`\\b${name}\\(`), `${name} is the shared geometry`);
  }
  assert.doesNotMatch(icons, /LiftTransform\(int dx/, 'one lift transform, in space_drag_policy.h');
});

test('the handle is disabled when the card cannot move, and its keys and cursor are wired', () => {
  assert.match(views, /SpaceCardHandleEnabled\(\{\.cards=cards_\.size\(\),\.order_writable=SpaceRowOrderWritable\(\)/);
  assert.match(views, /SpaceMovesNow\(SpaceRowProfileName\(slot\.entry\.profile\),slot\.entry\.space\)/);
  assert.match(views, /page->EnableHandles\(\);/);
  assert.match(views, /SpaceCardKeyTarget\(\*index,cards_\.size\(\),right_arrow,base::i18n::IsRTL\(\)\)/);
  assert.match(views, /ui::mojom::CursorType::kGrab\b/);
  assert.match(views, /ui::mojom::CursorType::kGrabbing\b/);
  assert.match(views, /key_code\(\)!=ui::VKEY_ESCAPE/, 'Esc calls the drag off');
});

test('the page is not rebuilt under a press, keeps its scroll and focus, and counts its cards itself (a drag adds a shadow child to the board)', () => {
  assert.match(views, /if\(pressed_\) \{rebuild_owed_=true;return;\}/);
  assert.match(views, /page->Track\("move:"\+key,handle\)/);
  assert.match(views, /page->Track\("more:"\+key,more\)/);
  assert.match(views, /SpacesPageFit\(int\(cards_\.size\(\)\),/);
  assert.doesNotMatch(views, /SpacesPageFit\(int\(strip_->children\(\)\.size\(\)\)/);
});

test('the SpaceCard comment names the footer, not a "⋯" in a title row it does not have', () => {
  const comment = views.slice(views.indexOf("// A Space's card on the Spaces page."), views.indexOf('class SpaceCard '));
  assert.doesNotMatch(comment, /title row/);
  assert.match(comment, /footer/);
});

test('the policy header is built into the smoke and has provenance', () => {
  assert.match(read('BUILD.gn'), /"space_card_footer_policy\.h"/);
  assert.match(read('PROVENANCE.json'), /"space_card_footer_policy\.h"/);
  assert.match(read('sidebar_policy_smoke.cc'), /SPACE_CARD_FOOTER_PASS/);
  assert.match(read('sidebar_policy_smoke.cc'), /^  SpaceCardFooter\(\);$/m);
});
