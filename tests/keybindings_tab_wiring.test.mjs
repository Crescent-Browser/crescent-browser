// Rules of Settings > Shortcuts > Keybindings file that live in Chromium-only sources, and that no smoke reaches because they need the window.
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import test from "node:test";

const read = (path) => readFileSync(new URL(`../${path}`, import.meta.url), "utf8");
// The text of the function or class that starts with `opening`, up to the first line that closes it at `indent`.
function block(text, opening, indent = "") {
  const start = text.indexOf(opening);
  assert.notEqual(start, -1, `missing: ${opening}`);
  assert.equal(text.indexOf(opening, start + 1), -1, `more than one: ${opening}`);
  const end = text.indexOf(`\n${indent}}`, start);
  assert.notEqual(end, -1, `unclosed: ${opening}`);
  return text.slice(start, end);
}
const before = (text, first, second) => {
  const a = text.indexOf(first);
  const b = text.indexOf(second);
  assert.notEqual(a, -1, `missing: ${first}`);
  assert.notEqual(b, -1, `missing: ${second}`);
  assert.ok(a < b, `${first} comes before ${second}`);
};

const settings = read("chromium/crescent/settings_view.cc");
const service = read("chromium/crescent/config_service.cc");
const pane = block(settings, "class KeybindingsFilePane : public views::View {");
const line = block(settings, "class KeybindingsLineView : public views::View {");

test("the tab is changed where it is, and never built again while the person reads it", () => {
  before(block(settings, "  void Refresh(size_t section) {", "  "), "if (keys_pane_) {\n      UpdateKeybindingsFile();\n      return;", "Select(section, sub_");
  before(block(settings, "  void ShortcutFileChanged() {", "  "), "UpdateKeybindingsFile();\n    if (keys_pane_) return;", "QueueSelect(kPageShortcuts)");
  assert.match(settings, /shortcut_file_subscription_ = service->Subscribe\(base::BindRepeating\(&SettingsView::ShortcutFileChanged, weak_\.GetWeakPtr\(\)\)\);/);
});

test("no pointer to the tab outlives it", () => {
  const select = block(settings, "  void Select(size_t section, size_t sub = 0, bool record = true) {", "  ");
  before(select, "shortcut_tabs_ = nullptr;", "body_->RemoveAllChildViews();");
  before(select, "keys_pane_ = nullptr;", "body_->RemoveAllChildViews();");
  before(select, "keys_text_subscription_ = {};", "body_->RemoveAllChildViews();");
  for (const opening of ["  void ShortcutTabs() {", "  void KeybindingsFile() {", "  void OpenKeybindingsFile() {", "  void OpenKnownKeybindingsFile(CommandPathFacts facts) {"]) {
    const body = block(settings, opening, "  ");
    assert.doesNotMatch(body, /Unretained|BindOnce\(&SettingsView::\w+, this|BindRepeating\(&SettingsView::\w+, this/);
    assert.match(body, /weak_\.GetWeakPtr\(\)/);
  }
});

test("Open in Editor looks at what the name leads to first, off the UI thread, and opens that", () => {
  const ask = block(settings, "  void OpenKeybindingsFile() {", "  ");
  assert.match(ask, /PostTaskAndReplyWithResult\(FROM_HERE, \{base::MayBlock\(\)/);
  assert.match(ask, /&LookAtCommandPath, file/);
  assert.doesNotMatch(ask, /OpenItem/);
  const open = block(settings, "  void OpenKnownKeybindingsFile(CommandPathFacts facts) {", "  ");
  before(open, "if (!refusal.empty()) return;", "platform_util::OpenItem(");
  assert.match(open, /OpenItem\(browser_->GetProfile\(\), facts\.real, platform_util::OPEN_FILE/);
  // Windows follows no link in the look: there a link is refused (settings_actions_smoke has the refusal).
  const look = block(read("chromium/crescent/command_actions.cc"), "CommandPathFacts LookAtCommandPath(const base::FilePath& path, const base::FilePath& config_folder, const std::string& file) {");
  assert.match(look, /#if BUILDFLAG\(IS_WIN\)\n  facts\.unfollowed_link = base::IsLink\(path\);/);
});

test("the tab writes nothing", () => {
  const parts = [pane, line, block(settings, "  void KeybindingsFile() {", "  "), block(settings, "  void UpdateKeybindingsFile() {", "  "),
    block(settings, "  void OpenKeybindingsFile() {", "  "), block(settings, "  void OpenKnownKeybindingsFile(CommandPathFacts facts) {", "  ")];
  for (const part of parts) assert.doesNotMatch(part, /SaveKeybindings|ChangeKeybindings|WriteValue|WriteFile|SetString|SetBoolean/);
});

test("the text of the file reaches a view only through the page", () => {
  assert.doesNotMatch(settings, /keybindings_text\(\)|keybindings_lines\(\)/);
  assert.match(line, /text_->SetText\(base::UTF8ToUTF16\(row\.text\)\)/);
  assert.match(line, /text_->SetDirectionalityMode\(gfx::DirectionalityMode::DIRECTIONALITY_FORCE_LTR\)/);
});

test("a screen reader has one item for each line, and the Tab key one stop for them all", () => {
  assert.match(line, /SetRole\(ax::mojom::Role::kListItem\)/);
  assert.match(line, /SetIsLeaf\(true\)/);
  assert.match(line, /SetName\(base::UTF8ToUTF16\(row\.spoken\)\)/);
  assert.doesNotMatch(line, /SetFocusBehavior|SetSelectable/);
  assert.match(pane, /box->SetFocusBehavior\(views::View::FocusBehavior::ALWAYS\)/);
  assert.match(block(settings, "class KeybindingsLinesView : public views::View {"), /SetRole\(ax::mojom::Role::kList\)/);
  const tabs = block(settings, "  void ShortcutTabs() {", "  ");
  assert.match(tabs, /Role::kTabList/);
  assert.match(tabs, /SetIsSelected\(i == sub_\)/);
});

test("the text is asked for by the tab alone, while it is open, and no other page hears of it", () => {
  const file = block(settings, "  void KeybindingsFile() {", "  ");
  assert.match(file, /keys_text_subscription_ = service->SubscribeToKeybindingsText\(base::BindRepeating\(&SettingsView::UpdateKeybindingsFile, weak_\.GetWeakPtr\(\)\)\);/);
  assert.equal(settings.match(/SubscribeToKeybindingsText/g).length, 1);
  const updates = block(service, "void ConfigService::OnUpdates(UpdateBatch batch) {");
  before(updates, "if (batch.only_keys_text) {\n    if (keys_text_changed) keys_text_subscribers_.Notify();\n    return;", "subscribers_.Notify();\n  if (keys_text_changed)");
});

test("a line's row stays its row while the filter and the file change the ones around it", () => {
  const show = block(block(settings, "class KeybindingsLinesView : public views::View {"), "  void Show(const std::vector<config::KeybindingsPageRow>& rows) {", "  ");
  assert.match(show, /while \(old < rows_\.size\(\) && rows_\[old\]->number\(\) < row\.number\) drop\(\);/);
  assert.match(show, /if \(old < rows_\.size\(\) && rows_\[old\]->number\(\) == row\.number\) \{\n        now\.push_back\(rows_\[old\+\+\]\);/);
  assert.match(show, /AddChildViewAt\(std::make_unique<KeybindingsLineView>\(font_\), now\.size\(\)\)/);
});

test("the place in the text is kept by line, once the new text is laid out", () => {
  const show = block(pane, "  void Show(const config::KeybindingsPage& page) {", "  ");
  before(show, "lines_->RowAt(y)", "lines_->Show(page.rows)");
  before(show, "GetWidget()->LayoutRootViewIfNecessary();", "box_->ScrollToOffset(");
  assert.match(show, /config::RowForLine\(page\.rows, place_line_\)/);
  // A list that fits (Only changes) has no place of its own: the one of the whole file is kept for when the filter goes.
  assert.match(show, /if \(!page_\.rows\.empty\(\) && lines_->height\(\) > box_->GetVisibleRect\(\)\.height\(\)\) \{\n      const int y = /);
  // A row that is less high than before keeps the place inside it.
  assert.match(show, /lines_->PlaceIn\(row, /);
  assert.match(settings, /rows_\[row\]->y\(\) \+ std::clamp\(below, 0, std::max\(0, rows_\[row\]->height\(\) - 1\)\)/);
});

test("the service makes the text and the notes with each read while a tab watches, tells of them, and logs neither", () => {
  const load = block(service, "  bool LoadOne(const std::string& name) {", "  ");
  before(load, "keys_file_text_ = std::move(keys_file_text);", "LookAtKeysText();");
  const look = block(service, "  void LookAtKeysText() {", "  ");
  before(look, "if (keys_watch_ == 0 || !entry.loaded) return;", "config::DescribeKeybindingLines(");
  assert.doesNotMatch(look, /LOG\(/);
  for (const reload of ["  void ReloadAfterChange(const std::string& file) {", "  void Reload(bool only_changed, bool watched = false) {"]) {
    before(block(service, reload, "  "), "Publish(std::move(batch), ", "TellKeysText();\n    EnsureWatchers();");
  }
  before(block(service, "  void Publish(UpdateBatch batch, bool status_changed) {", "  "), "std::exchange(keys_shown_news_, false)", "deliver_.Run(");
});
