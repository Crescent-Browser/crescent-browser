// Cua run_script regression. Prefix with `const target = {pid, windowId};`
// from a fresh native window read. Use only the synthetic quote QA Profile,
// with its quote selected in tab 1 and Copy Quote already offered.
const app = await cua.getApp(target);
const state = await app.getState({include_screenshot: false, max_elements: 100});
if (state.window_title !== 'Crescent Shared Quotes QA')
  throw new Error('This test requires the synthetic quote fixture window');
await app.waitFor({role: 'button', name: 'Copy Quote', timeout_ms: 5000});
for (let n = 0; n < 2; n++) {
  await cua.call('hotkey', {pid: target.pid, window_id: target.windowId,
    keys: ['cmd', 't'], delivery_mode: 'foreground'});
  await app.waitFor({role: 'button', name: 'Copy Quote', gone: true, timeout_ms: 5000});
  await cua.call('hotkey', {pid: target.pid, window_id: target.windowId,
    keys: ['cmd', '1'], delivery_mode: 'foreground'});
  await app.waitFor({role: 'button', name: 'Copy Quote', timeout_ms: 5000});
}
return {pass: true, check: 'QUOTE_SELECTION_RETURNS_AFTER_TWO_TAB_SWITCHES_PASS'};
