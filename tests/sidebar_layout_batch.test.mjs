// Copyright 2026 Crescent Authors. MIT License.
// Source guards for what makes the sidebar's rebuilds cheap at 600 tabs (docs/sidebar-rows-design.md, step 2b-2a). Each is a change that is easy to undo by accident and
// that a feature check would not notice: the numbers are in the PR; these keep the wiring.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = name => readFileSync(resolve(root, name), 'utf8').replace(/\r\n/g, '\n');
const patch = read('chromium/patches/0006-sidebar-and-window-views.patch');
const folders = read('chromium/crescent/folder_views.cc');
const commands = read('chromium/crescent/workspace_commands.h');

// The patch's added lines of one file, without the leading plus.
function added(file) {
  const start = patch.indexOf(`diff --git a/${file} `);
  assert.ok(start >= 0, `${file} is patched`);
  const next = patch.indexOf('\ndiff --git ', start + 1);
  return patch.slice(start, next < 0 ? undefined : next).split('\n').filter(line => line.startsWith('+') && !line.startsWith('+++')).map(line => line.slice(1)).join('\n');
}

test('the tab strip\'s animating layout recalculates its target once for a burst, not for every invalidation', () => {
  const manager = added('chrome/browser/ui/views/tabs/common/tab_collection_animating_layout_manager.cc');
  const header = added('chrome/browser/ui/views/tabs/common/tab_collection_animating_layout_manager.h');
  assert.match(header, /class ScopedRecalculationBatch \{/);
  // OnLayoutChanged remembers the manager while a batch is open instead of recalculating (the pass walks every tab view).
  assert.match(manager, /if \(RecalculationBatchDepth\(\) > 0\) \{[\s\S]*?PendingRecalculations\(\)\.push_back\(this\);[\s\S]*?return;/);
  // The last batch to close does the pass, for each manager that was invalidated, once.
  // One at a time, off the list first: a manager that another's pass destroys is not used after it.
  assert.match(manager, /~ScopedRecalculationBatch\(\) \{[\s\S]*?--RecalculationBatchDepth\(\) > 0[\s\S]*?while \(!PendingRecalculations\(\)\.empty\(\)\) \{[\s\S]*?erase\(PendingRecalculations\(\)\.begin\(\)\);\n\s*manager->PropagateRecalculateTarget\(\)/);
  assert.doesNotMatch(manager, /pending\.swap/);
  // A layout pass inside a batch recalculates what waits first (it would apply a stale target and clear the view's need of layout).
  assert.match(manager, /a layout pass that runs inside a batch[\s\S]*?RecalculationBatchDepth\(\) > 0[\s\S]*?std::erase\(PendingRecalculations\(\), top\) > 0[\s\S]*?top->PropagateRecalculateTarget\(\)/);
  // A manager that goes while it waits is forgotten.
  assert.match(manager, /std::erase\(PendingRecalculations\(\), this\);/);
});

test('the folder panel and the Space switch\'s pass over the tab views hold the batch', () => {
  assert.match(commands, /class TabLayoutBatch \{/);
  assert.match(folders, /struct TabLayoutBatch::Impl \{\n\s*TabCollectionAnimatingLayoutManager::ScopedRecalculationBatch batch;/);
  const rebuild = folders.slice(folders.indexOf('  void Rebuild() {\n  TRACE_EVENT0("views", "Crescent.FolderPanel.Rebuild");'), folders.indexOf('  void BuildIncoming() {'));
  assert.match(rebuild, /TabLayoutBatch batch;/, 'Rebuild is one batch');
  // The batch closes first: its calculation reads the row gap, which is this window's only while the metrics are its own.
  assert.ok(rebuild.indexOf('ScopedSidebarMetrics own_metrics(applied_metrics_);') < rebuild.indexOf('TabLayoutBatch batch;'), 'the batch is declared after the metrics');
  assert.match(folders, /void RefreshRows\(\) \{\n\s*TabLayoutBatch batch;/, 'a row-state refresh is one batch');
  assert.match(patch, /TRACE_EVENT0\("views", "Crescent\.FilterSpaceNode"\); TabLayoutBatch batch; FilterSpaceNode\(/, 'the Space switch\'s pass over the tab views is one batch');
});

test('a Space\'s other tab views cost the layouts nothing: they are not sized, and hiding one does not invalidate twice', () => {
  const layout = added('chrome/browser/ui/views/tabs/common/pinned_tab_container_view_vertical_layout.cc');
  const hidden = layout.indexOf('const bool should_show_child = !crescent::IsSpaceViewHidden(child)');
  const sized = layout.indexOf('child->GetPreferredSize(views::SizeBounds(pass_width, {}))');
  assert.ok(hidden > 0 && sized > hidden, 'a row of another Space is skipped before it is asked its size');
  const filter = added('chrome/browser/ui/views/frame/browser_view.cc');
  assert.match(filter, /view->SetVisible\(!hidden && !parent_collapsed\);\n\s*if \(!hidden\) view->InvalidateLayout\(\);/, 'hiding already invalidated the parents; only showing invalidates the view');
});

test('a folder is built apart from the window and put in whole, in its place, after the old Space\'s folders are gone', () => {
  const append = folders.slice(folders.indexOf('  views::View* AppendFolder('), folders.indexOf('  void AppendList('));
  assert.match(append, /auto owned_group = std::make_unique<SidebarFolderGroup>/);
  assert.match(append, /return parent->AddChildView\(std::move\(owned_group\)\)/);
  assert.doesNotMatch(append, /parent->AddChildView\(std::make_unique<SidebarFolderGroup>/, 'the group is not added to the window before it is whole');
  const rebuild = folders.slice(folders.indexOf('  void Rebuild() {\n  TRACE_EVENT0("views", "Crescent.FolderPanel.Rebuild");'), folders.indexOf('  void BuildIncoming() {'));
  assert.ok(rebuild.indexOf('changed |= RemoveBlocks(live);') < rebuild.indexOf('AddChildViewAt(std::move(fresh)'), 'folders that left go first');
  assert.match(rebuild, /AddChildViewAt\(std::move\(fresh\), std::min\(\*parent\(\)->GetIndexOf\(this\) \+ block_order_\.size\(\), parent\(\)->children\(\)\.size\(\)\)\)/, 'a new folder is put in where it belongs, not at the front');
});

test('the strip\'s and the pinned area\'s layouts keep their proposals until they are invalidated (step 2b-2b)', () => {
  const memo = read('chromium/crescent/proposal_memo.h');
  assert.match(memo, /template <typename Calculate>\n\s*Value GetOrCalculate\(/);
  assert.deepEqual([...memo.matchAll(/#include "([^"]+)"/g)], [], 'the memo is portable: standard headers only');
  assert.match(memo, /int salt = 0;/, 'what the bounds do not say (the row gap) is part of the key');
  const layouts = [
    ['chrome/browser/ui/views/tabs/common/tab_strip_view_layout', 'TabStripViewLayout', 'views::LayoutManagerBase', 'vertical_memo_'],
    ['chrome/browser/ui/views/tabs/common/pinned_tab_container_view_vertical_layout', 'PinnedTabContainerViewVerticalLayout', 'PinnedTabContainerView::LayoutManager', 'memo_'],
  ];
  for (const [file, cls, base, member] of layouts) {
    const source = added(`${file}.cc`);
    const header = added(`${file}.h`);
    assert.match(source, new RegExp(`${member}\\.GetOrCalculate\\(crescent::ProposalKeyOf\\(size_bounds, crescent::SidebarRowGap\\(\\)\\)`), `${cls} asks its memo, with the row gap in the key`);
    assert.match(header, new RegExp(`mutable crescent::ProposalMemo<views::ProposedLayout> ${member};`));
    // The memo goes with the layout manager's caches, and with every change of the children: a proposal lists the hidden ones too (other Spaces' pins), and a
    // view that was closed while hidden must not come back out of the memo.
    for (const hook of ['OnLayoutChanged()', 'OnViewAdded(views::View* host, views::View* view)', 'OnViewRemoved(views::View* host, views::View* view)',
                        'OnViewVisibilitySet(views::View* host, views::View* view, bool visible)', 'OnChildViewIncludedInLayoutSet(views::View* child_view, bool included)']) {
      const at = source.indexOf(`${cls}::${hook} {`);
      assert.ok(at >= 0, `${cls} overrides ${hook}`);
      const body = source.slice(at, source.indexOf('\n}\n', at));
      assert.match(body, new RegExp(`${member}\\.Clear\\(\\);`), `${hook} clears the memo`);
      assert.ok(body.includes(`${base}::${hook.split('(')[0]}(`), `${hook} goes on to ${base}`);
      assert.ok(header.includes(`${hook} override;`), `${hook} is declared as an override`);
    }
  }
  // The smoke and the build know the header.
  const build = read('chromium/crescent/BUILD.gn');
  assert.ok(build.includes('"preview_look_policy.h", "proposal_memo.h" ]'), 'the header is public (gn check) in sidebar_commands');
  assert.match(read('chromium/crescent/sidebar_policy_smoke.cc'), /PROPOSAL_MEMO_PASS/);
  assert.equal(JSON.parse(read('chromium/crescent/PROVENANCE.json')).files['proposal_memo.h']?.provenance, 'crescent');
});

test('a pressed pin row: the mark is taken back only if the row is still there, and only rows that take changes in place are marked', () => {
  const row = folders.slice(folders.indexOf('  void MarkPress('), folders.indexOf('  static int MarkOf'));
  assert.match(row, /!registered_/, 'a Snoozed section\'s row (not in rows_) is not marked: UpdateState would not take the mark back');
  assert.match(folders, /const auto self = weak_\.GetWeakPtr\(\);\n\s*views::LabelButton::OnMouseReleased\(event\);\n\s*if \(!self\) return;\n\s*UnmarkPress\(\);/, 'the click can remove the row');
  assert.match(folders, /base::WeakPtrFactory<FolderPinButton> weak_\{this\};/);
});

test('a bulk insertion of tabs (a Space\'s pins, an import batch) calculates the strip\'s layout target once (PR 3 slice a)', () => {
  const menu = read('chromium/crescent/space_menu.cc');
  const add = menu.slice(menu.indexOf('void AddUnloadedSpaceTabs('), menu.indexOf('RefreshSpaces(window, false);', menu.indexOf('void AddUnloadedSpaceTabs(')));
  assert.match(add, /PauseSpaceRefresh\(true\);[\s\S]*?TabLayoutBatch batch;[\s\S]*?for \(const auto& spec : tabs\)/, 'the batch is open for the whole loop');
  const materializer = read('chromium/crescent/import_materializer.cc');
  assert.match(materializer, /PauseSpaceRefresh\(true\);[\s\S]*?TabLayoutBatch layout_batch;[\s\S]*?for \(size_t i = start; i < end; \+\+i\)/);
});
