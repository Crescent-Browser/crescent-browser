// How a page that a script's click opens becomes a tab of the script's session, and when a throwaway window waits for the person's downloads, where no smoke can
// see it. What a click of whom is, is native/core/control/test/act_test.cc (Openings); what a session takes is control_test.cc (OpenedPages) and
// chromium/crescent/control_smoke.cc (OpenedByAScript); the browser is tools/chromium-page-act-live-smoke.mjs, for the most part only with --assisted.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import test from 'node:test';

const read = path => readFileSync(new URL('../' + path, import.meta.url), 'utf8');
const crescent = file => read('chromium/crescent/' + file);
// Each of `words` is in `text`, after the one before it.
const inOrder = (text, ...words) => words.reduce((from, word) => {
  const at = text.indexOf(word, from);
  assert.ok(at >= 0, word);
  return at + word.length;
}, 0);
const part = (text, from, to) => {
  const at = text.indexOf(from);
  assert.ok(at >= 0, from);
  const end = text.indexOf(to, at);
  assert.ok(end > at, to);
  return text.slice(at, end);
};

test('only a tab in front that was opened with an activation is looked at, before any Peek', () => {
  const body = part(crescent('peek.cc'), 'bool MaybePeekNewContents(', '\n}');
  inOrder(body, 'tab->GetBrowserWindowInterface() != browser) return false;',
    'if (user_gesture && disposition == WindowOpenDisposition::kNewForegroundTab && TakePageForScript(source, new_contents, target_url)) return true;',
    'const PeekNewTabFacts facts{');
  // Shift-click and a pin's link are the person's alone.
  assert.equal((crescent('peek.cc').match(/TakePageForScript\(/g) ?? []).length, 1);
});

test('nothing is taken without the control channel, nor after it stopped', () => {
  assert.match(crescent('script_marks.cc'), /const ScriptPageTaker taker = TheMarks\(\)\.taker;\n  return taker && opener && page && taker\.Run\(opener, page, address\);/);
  const host = crescent('control_browser.cc');
  inOrder(host.slice(host.indexOf('void StopControlService() {')), 'SetScriptPageTaker(ScriptPageTaker());', 'BrowserControlService().reset();');
  assert.equal((host.match(/base::Unretained\(host\.get\(\)\)/g) ?? []).length, 1);
});

test('a page is taken only from a held tab of a normal window of the Profile, when the script gave the activation, and is marked before it is in the window', () => {
  const body = part(crescent('control_browser.cc'), '  bool TakePage(', '\n  }\n');
  inOrder(body,
    'from && IsHeld(from) ? ClientOf(opener) : nullptr;',
    'if (!client || !client->OpensForScript()) return false;',
    '!IsOpenNormalWindow(browser) || !browser->GetProfile()->IsRegularProfile() || page->GetBrowserContext() != browser->GetProfile()) return false;',
    'if (!IsAddressOfATab(address) || !service->MayTakeOpened(live)) return false;',
    'SetTabSpace(added, space);',
    'SetScriptPage(added, true);',
    'added->WasHidden();',
    'taking(&taking_, true);',
    'strip->InsertWebContentsAt(strip->IndexOfFirstNonPinnedTab(), std::move(page), AddTabTypes::ADD_NONE);',
    'if (!tab || !service->TakeOpened(live, LiveOf(tab), TabArchiveIdentity(added))) {',
    'SetScriptPage(added, false);',
    'if (tab) strip->ActivateTabAt(strip->GetIndexOfTab(tab));\n    }\n',
    'RefreshSpaces(browser, false);',
    'return true;');
  // Behind, as `tab new`: nothing here brings a tab or a window to the front, but for the page that the session did not take after all.
  assert.equal((body.match(/ActivateTabAt\(/g) ?? []).length, 1);
  assert.doesNotMatch(body, /ADD_ACTIVE|->Show\(|Focus\(/);
  // Nothing is changed before the last reason to refuse.
  assert.ok(body.lastIndexOf('return false;') < body.indexOf('SetTabSpace('));
});

test('the mark stays on the page while it comes into the window, and nothing is attached to it in that call', () => {
  const host = crescent('control_browser.cc');
  assert.ok(host.includes('SetScriptPage(inserted.contents, IsHeld(inserted.tab) || (taking_ && IsScriptPage(inserted.contents)));'));
  assert.ok(host.includes('if (!taking_) Mark();'));
  assert.match(crescent('script_marks.cc'), /bool IsAutofillOff\(content::WebContents\* page\) \{ return page && \(IsScriptPage\(page\) /);
});

test('the client tells whose input a page hears: all it sends is noted, and what is not marked as sent by a protocol client is the person\'s', () => {
  const client = crescent('page_devtools_client.cc');
  // Every message to a page is noted just before it goes.
  const sends = client.match(/InputSent\(method, params\);\n  host_->DispatchProtocolMessage\(this, /g) ?? [];
  assert.equal(sends.length, 2);
  assert.equal((client.match(/host_->DispatchProtocolMessage\(/g) ?? []).length, 2);
  const heard = part(client, 'void PageDevToolsClient::DidGetUserInteraction(', '\n}');
  inOrder(heard, 'Type::kGestureScrollBegin) return;', 'opening_.InputHeard((event.GetModifiers() & blink::WebInputEvent::kFromDebugger) != 0, ');
  inOrder(part(client, 'void PageDevToolsClient::FrameReceivedUserActivation(', '\n}'), 'if (!frame->IsInPrimaryMainFrame()) return;', 'opening_.Activated(now);', 'if (IsPointerHeld()) opening_.PersonActed(now);');
  assert.ok(part(client, 'void PageDevToolsClient::PrimaryPageChanged(', '\n}').includes('opening_.NewDocument();'));
  assert.ok(part(client, 'void PageDevToolsClient::InputSent(', '\n}').includes('IsPointerHeld()) opening_.PersonActed(now);'));
  // What the person did just before the script took the tab counts too.
  const made = part(client, 'PageDevToolsClient::PageDevToolsClient(', '\n}');
  inOrder(made, 'opening_(blink::kActivationLifespan.InMilliseconds())', 'GetLastInteractionTimeTicks()', 'opening_.PersonActed(', 'HasTransientUserActivation()', 'opening_.PersonActed(');
});

test('a throwaway window that is the last waits for the person\'s downloads, and never on macOS', () => {
  const contexts = crescent('script_contexts.cc');
  const would = part(contexts, 'bool WouldEndDownloads(', '\n}');
  assert.match(would, /\{\n  if \(browser_defaults::kBrowserAliveWithNoWindows\) return false;/);
  inOrder(would, 'const bool ended = IsScriptContext(of) && ScriptContextPlace(of).empty();', 'others = of != profile && !ended && ', 'return !others && DownloadCoreService::BlockingShutdownCountAllProfiles() > 0;');
  inOrder(part(contexts, 'void Close(base::WeakPtr<Profile> profile) {', '\n}'), 'if (WouldEndDownloads(profile.get())) {', 'PostDelayedTask(FROM_HERE, base::BindOnce(&Close, profile), kDownloadsLook);', 'return;', 'chrome::CloseAllBrowsersWithIncognitoProfile(');
});
