// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the command bar's look (docs/manual/themes.md, "The command bar"): the wiring in the Views code, which no smoke can run without a browser. The
// choices and the painting are in command_bar_look_smoke, the tokens in the core's crescent_config_themes test.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = name => readFileSync(resolve(root, name), 'utf8').replace(/\r\n/g, '\n');
// Without // comments (none of the lines looked at has an address in it).
const code = name => read(`chromium/crescent/${name}`).replace(/(^|\s)\/\/[^\n]*/g, '$1');
const block = (text, start, end = '\n}\n') => {
  const at = text.indexOf(start);
  assert.ok(at >= 0 && text.indexOf(start, at + 1) < 0, `${start} is there once`);
  const stop = text.indexOf(end, at);
  assert.ok(stop > at, `${start} ends`);
  return text.slice(at, stop);
};
const bar = code('command_bar.cc');
const editor = code('space_theme_editor.cc');

test('the bar takes the look of its window\'s active Space, and none in a private or Guest window', () => {
  assert.match(block(bar, 'std::string LookSpace('), /CommandBarSpace\(CanUseSpaces\(browser\), profile->IsOffTheRecord\(\) \|\| profile->IsGuestSession\(\), ActiveSpace\(browser\)\)/);
  const palette = block(bar, 'CommandBarPalette MakePalette(');
  // With no Space: the Profile's stored theme (SavedSpaceThemeSettings), not the Space that a normal window of the Profile shows.
  assert.match(palette, /const ThemeTokens t = SpaceThemeTokens\(profile, LookSpace\(browser\)\);/);
  assert.doesNotMatch(palette, /CurrentThemeTokens/);
  assert.match(palette, /p\.look = CommandBarLookFor\(t, ModeFor\(browser\)\);/);
});

test('an open bar follows its Space, and nothing outlives it', () => {
  assert.match(bar, /look_subscription_ = SubscribeShownLookChanged\(base::BindRepeating\(&CommandBar::OnLookChanged, weak_\.GetWeakPtr\(\)\)\);/);
  const changed = block(bar, 'void CommandBar::OnLookChanged(');
  assert.match(changed, /^[^\n]*\n\s*if \(closing_ \|\| !browser_ \|\| !contents_ \|\| !widget_ \|\| browser_->GetProfile\(\)->GetOriginalProfile\(\)->GetPath\(\) != profile_path\) return;/);
  const steps = ['CommandBarFollows(space, active, look_space_)', 'look_space_ = active;', 'if (now == Palette()) return;', 'Palette() = now;', 'ShowPalette();', 'contents_->LookChanged();', 'ScheduleRefresh();'];
  const places = steps.map(step => changed.indexOf(step));
  assert.ok(places.every((at, i) => at > (places[i - 1] ?? 0)), JSON.stringify(places));
});

test('the field, its placeholder and its hint have the bar\'s colours, as it opens and when the look changes', () => {
  assert.doesNotMatch(bar, /kColorOmnibox/);
  assert.doesNotMatch(bar, /SetPlaceholderText\(|SetTextColorId\(/);
  const field = block(bar, 'class CommandBarField : ', '\n};\n');
  assert.match(field, /void ShowColours\(\) \{\s*SetColor\(Palette\(\)\.title\);\s*SchedulePaint\(\);\s*\}/);
  assert.match(field, /void OnThemeChanged\(\) override \{\s*views::Textfield::OnThemeChanged\(\);\s*ShowColours\(\);\s*\}/);
  assert.match(field, /if \(!GetText\(\)\.empty\(\)\) return;\s*canvas->DrawStringRectWithFlags\(placeholder_, GetFontList\(\), Palette\(\)\.hint, /);
  const shown = block(bar, 'void CommandBar::ShowPalette() {');
  assert.match(shown, /field_->ShowColours\(\);\s*hint_->SetEnabledColor\(Palette\(\)\.hint\);/);
  const opening = block(bar, 'bool CommandBar::Show() {');
  assert.ok(opening.indexOf('ShowPalette();') > opening.indexOf('CreateBubble('), 'it runs as the bar opens');
});

test('the list, which scrolls on a layer, is clipped to the panel\'s corners', () => {
  assert.match(bar, /scroll_ = contents->AddChildView\(std::make_unique<views::ScrollView>\(views::ScrollView::ScrollWithLayers::kEnabled\)\);/);
  assert.match(block(bar, 'void CommandBar::ShowPalette() {'),
    /corner = CommandBarListRadius\(Palette\(\)\.look, kStyle\.padding\);\s*scroll_->SetViewportRoundedCornerRadius\(gfx::RoundedCornersF\(0, 0, corner, corner\)\);/);
});

test('the bar, the editor\'s preview and the theme look have one painter', () => {
  assert.match(block(bar, 'class CommandBarContents'), /OnPaintBackground\(gfx::Canvas\* canvas\) override \{ PaintCommandBarPanel\(canvas, gfx::RectF\(GetLocalBounds\(\)\), Palette\(\)\.look\); \}/);
  assert.match(block(editor, 'class BarPreview'), /PaintCommandBarPanel\(canvas, gfx::RectF\(bar\), look\);/);
  assert.match(code('prism_views.cc'), /CommandBarLook bar_look = CommandBarLookFor\(t, AppearanceMode::kSpectrum\);\s*bar_look\.panel = on\.panel;\s*PaintCommandBarPanel\(&canvas, gfx::RectF\(panel\), bar_look\);/);
  // Both kinds of selected row have the accent bar.
  assert.equal(bar.match(/if \(selected_ && p\.look\.selection_edge\) PaintAccentEdge\(canvas, row\);/g)?.length, 2);
});

test('the Space theme editor has the group, a Profile\'s own theme does not', () => {
  const view = block(editor, 'class SpaceThemeEditorView : ', '\n};\n');
  assert.match(view, /if \(window_\) \{\s*bar_toggle_ = /);
  assert.match(view, /if \(bar_toggle_\) \{\s*bar_group_ = host_->AddChildView\(std::make_unique<BarGroup>\(/);
});

test('the group is as high as the box it takes the place of: its rows scroll', () => {
  const view = block(editor, 'class SpaceThemeEditorView : ', '\n};\n');
  assert.match(view, /std::make_unique<BarGroup>\([^;]*SkColor\(tokens_\.panel_text\),\s*field_box_->GetPreferredSize\(\{\}\)\.height\(\)\)\);/);
  const group = block(editor, 'class BarGroup : ', '\n};\n');
  assert.match(group, /std::make_unique<HintedScroll>\(surface, ink, height - 2 \* kInset - kGap - preview_->GetPreferredSize\(\{\}\)\.height\(\)\)/);
  assert.match(group, /scroll->SetBody\(std::move\(rows\)\);/);
  // Everything but the preview and the scroll view is in the rows.
  assert.deepEqual(group.match(/(?<![\w>])AddChildView\([^<]*<(\w+)/g)?.map(one => one.split('<').at(-1)), ['BarPreview', 'HintedScroll']);
  assert.equal(group.match(/rows_->AddChildView\(/g)?.length, 4);
});

test('the editor closes when its Space goes, and watches the Profile no longer than it is open', () => {
  const view = block(editor, 'class SpaceThemeEditorView : ', '\n};\n');
  assert.match(view, /if \(window_\) \{\s*spaces_\.Init\(profile->GetPrefs\(\)\);\s*spaces_\.Add\(kWorkspaceRegistryPref, base::BindRepeating\(&SpaceThemeEditorView::OnSpacesChanged, base::Unretained\(this\)\)\);/);
  assert.match(view, /void OnSpacesChanged\(\) \{\s*if \(!window_ \|\| SpaceRecord\(window_->GetProfile\(\)->GetPrefs\(\), space_\)\) return;\s*Discard\(\);\s*if \(views::Widget\* widget = GetWidget\(\)\) widget->CloseWithReason\(/);
  assert.match(view, /void Closing\(\) \{\s*spaces_\.Reset\(\);\s*Flush\(\);\s*\}/);
  assert.match(view, /void Discard\(\) \{\s*spaces_\.Reset\(\);\s*save_\.Stop\(\);/);
  assert.match(block(editor, 'views::Widget* OpenEditor('), /RegisterWindowClosingCallback\(base::BindOnce\(\s*\[\]\(base::WeakPtr<SpaceThemeEditorView> editor\) \{\s*if \(editor\) editor->Closing\(\);/);
});

test('the start page keeps its own way to the tab\'s Space', () => {
  for (const file of ['start_page_policy.h', 'theme_vars_policy.h']) assert.doesNotMatch(code(file), /CommandBarLook|LookSpace|CommandBarSpace/, file);
});

test('the live check gets what it imports, and ends its browser', async () => {
  const live = read('tools/chromium-bar-look-live-smoke.mjs');
  const imports = [...live.matchAll(/^import \{([^}]+)\} from '(\.\/[^']+)';$/gm)];
  assert.equal(imports.length, 2);
  for (const [, names, from] of imports) {
    const given = await import(new URL(from, new URL('../tools/', import.meta.url)));
    for (const name of names.split(',').map(one => one.trim())) assert.ok(name in given, `${from} exports ${name}`);
  }
  assert.match(live, /for \(const \[signal, code\] of \[\['SIGINT', 130\], \['SIGTERM', 143\]\]\) process\.on\(signal, \(\) => cleanUp\(\)\.finally\(\(\) => process\.exit\(code\)\)\);/);
  assert.match(live, /const cleanUp = \(\) => ending \?\?= endAll\(\);/);
});

test('the live check reads what the bar says', () => {
  const live = read('tools/chromium-bar-look-live-smoke.mjs');
  assert.match(bar, /BEGIN_METADATA\(CommandBarContents\)\nADD_READONLY_PROPERTY_METADATA\(std::u16string, Look\)\nEND_METADATA/);
  assert.match(live, /node\.name === 'CommandBarContents'/);
  assert.match(live, /property\(bars\[0\]\.id, 'Look'\)/);
  assert.match(live, /'--headless=new', ONLY_LOCAL_HOSTS, '--crescent-config-dir=' \+ config/);
  // What it presses by its text or class is there.
  for (const text of ['Command bar', 'Spectrum', 'All round', 'Accent', 'Save as Theme…', 'Edit Theme', 'Spaces'])
    assert.ok((editor + code('library_views.cc')).includes(`u"${text}"`), text);
  for (const name of ['CommandBarField', 'BarGroup', 'SpaceThemeEditorView', 'LibraryNavButton', 'LibraryTextButton', 'SpaceCard'])
    assert.ok(['command_bar.cc', 'space_theme_editor.cc', 'library_views.cc'].some(file => code(file).includes(`METADATA(${name})`)) || code('library_controls.h').includes(name), name);
});
