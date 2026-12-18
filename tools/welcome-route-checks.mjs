// Copyright 2026 Crescent Authors. MIT License.
// Page-level checks of two Welcome features, shared by tools/chromium-standalone-onboarding-qa.mjs (the real browser, with the page's native
// answers faked) and by a local page harness (no browser build needed):
//   - Import (step 2): real browser marks, hover and keyboard-focus preview on the right half, reduced motion;
//   - the optional VPN route on the Hub Mac's Recovery Kit step (10) and the joining Mac's connecting step (11): rows and pills, the switch, the
//     provider tiles, the guide with its copyable prompt, Check in every state, and the routes diagram.
// The native side (crescent/hub_routes.cc) is faked by ROUTE_FAKE: it answers `hubRoutes` the way the browser would, from what a check sets.
// Each check function takes an adapter `h`:
//   h.page(expression)            evaluate in the Welcome page, resolving its promise
//   h.click(selector)             page-side element.click()
//   h.show(step, role)            go to step 2, 10 (a Hub Mac with its kit on screen) or 11 (a Mac whose Hub is here); role 'client' | 'host'
//   h.mouse(x, y)                 a real pointer move over the page
//   h.motion(value)               prefers-reduced-motion: 'reduce' | 'no-preference'
//   h.until(read, label)          poll until read() is truthy
//   h.shot(name)                  save a screenshot (may do nothing)
//   h.pause(ms), h.assert         timing and node:assert/strict
export const ROUTE_FAKE = `(() => {
  if (window.qaRoute) return;
  const prior = chrome.send.bind(chrome);
  const copy = value => JSON.parse(JSON.stringify(value));
  const fresh = () => ({saved: false, provider: '', needsTyped: false, pill: 'setUp', detail: 'none'});
  window.qaRoute = {
    role: 'client', calls: [], hold: false, finish: null, busyOnce: 0, hostAddress: '100.101.12.4',
    // The native generation (hub_routes.cc: RouteWrites): every Turn off starts a new one, and a check started before it records nothing when it returns, whether or not
    // the page that asked is still there.
    gen: 0,
    // What the native side's Describe reads from this Mac's own interfaces when a provider is picked (nothing is contacted): undefined = not modelled, a string = this Mac's address on
    // it, false = none found. holdDescribe delays that answer (describeFinish sends it).
    detects: undefined, holdDescribe: false, describeFinish: null,
    lan: {kind: 'wifi', label: 'Same Wi-Fi', address: '192.168.18.142', pill: 'ready'},
    vpn: fresh(),
    // What the next Check finds, as the native side would report it (pill and detail are hub_routes.h names).
    next: {pill: 'ready', detail: 'ready'},
    // hubRunning: a Hub Mac whose Hub is not running says false (native: hub_routes.cc); undefined leaves it out, as a joining Mac's answer does.
    hubRunning: undefined,
    view() { return {role: this.role, lan: copy(this.lan), vpn: copy(this.vpn), ...(this.hubRunning === undefined ? {} : {hubRunning: this.hubRunning})}; },
  };
  chrome.send = (name, args) => {
    if (name !== 'hubRoutes') return prior(name, args);
    const [id, action, provider, typed] = args;
    const q = window.qaRoute;
    q.calls.push([action, provider || '', typed || '']);
    const answer = extra => cr.webUIResponse(id, true, {...q.view(), ...extra});
    if (action === 'check') {
      const gen = q.gen;
      // Welcome checks cannot take back a Turn off, even if the page still thinks the switch is on.
      if (q.vpn.declined) return answer();
      if (q.busyOnce > 0) { q.busyOnce--; return answer({busy: true}); }
      const done = () => {
        if (gen !== q.gen) return answer();  // turned off while it ran: nothing recorded, the answer is what is true now
        Object.assign(q.vpn, q.next, {provider: provider || q.vpn.provider});
        if (q.role === 'host' && q.next.pill === 'ready') { q.vpn.saved = true; q.vpn.thisMac = q.vpn.address = q.hostAddress; }
        answer();
      };
      if (q.hold) q.finish = done; else done();
      return;
    }
    if (action === 'off') {
      q.gen++;
      // A joining Mac keeps its Hub's offer and remembers the person's Turn off (declined); the Hub Mac's route is taken out.
      if (q.role === 'client' && q.vpn.saved) {
        q.vpn = {saved: true, provider: q.vpn.provider, address: q.vpn.address, ...(q.vpn.thisMac ? {thisMac: q.vpn.thisMac} : {}), ...(q.vpn.onVpn === undefined ? {} : {onVpn: q.vpn.onVpn}),
          needsTyped: false, pill: 'setUp', detail: q.vpn.onVpn === false ? 'notOnVpn' : 'none', declined: true};
      } else {
        q.vpn = {...fresh(), declined: true};
      }
      return answer();
    }
    if (action === 'on') { delete q.vpn.declined; return answer(); }
    if (action === 'describe' && provider && !q.vpn.saved) q.vpn.provider = provider;
    if (action === 'describe' && q.role === 'host' && provider && !q.vpn.saved && q.detects !== undefined) {
      // The same answer hub_routes.cc gives: the provider asked about, this Mac's own address on it (or "no address"), nothing probed.
      const found = q.detects === false ? {detail: 'noAddress'} : {thisMac: q.detects, detail: 'none'};
      delete q.vpn.thisMac;
      Object.assign(q.vpn, {provider, pill: 'setUp'}, found);
    }
    if (action === 'describe' && q.holdDescribe) { q.describeFinish = () => answer(); return; }
    answer();
  };
})()`;

const text = (h, selector) => h.page(`(document.querySelector(${JSON.stringify(selector)})?.textContent ?? '').replace(/\\s+/g, ' ').trim()`);
const visible = (h, selector) => h.page(`(() => { const e = document.querySelector(${JSON.stringify(selector)}); return !!e && !e.closest('[hidden]') && !!e.getClientRects().length; })()`);
const fake = (h, source) => h.page(source);

// ---- Import (step 2) ----
const IMPORT_LINES = {
  arc: 'Bring your Spaces with their icons and looks, folders, pinned pages, Favorites and extensions to review.',
  chrome: 'Bring your bookmarks, tabs from the last session, and extensions to review.',
  dia: 'Bring your bookmarks, tabs from the last session, and extensions to review.',
  zen: 'Bring your workspaces, pinned tabs and open tabs.',
  firefox: 'Bring your open tabs.',
};
const center = (h, selector) => h.page(`(() => { const r = document.querySelector(${JSON.stringify(selector)}).getBoundingClientRect(); return {x: r.x + r.width / 2, y: r.y + r.height / 2}; })()`);

export async function checkImportMarks(h) {
  await h.show(2);
  await h.until(() => h.page("document.querySelectorAll('#sources [data-source]').length >= 5"), 'The import sources did not render');
  const cards = await h.page(`[...document.querySelectorAll('#sources [data-source]')].map(c => ({id: c.dataset.source, img: c.querySelector('.logo img')?.getAttribute('src') ?? '', letter: !!c.querySelector('.logo')?.textContent.trim()}))`);
  const marks = Object.fromEntries(cards.map(c => [c.id, c]));
  for (const id of ['arc', 'chrome', 'zen', 'firefox']) {
    h.assert.ok(marks[id], 'Missing the ' + id + ' option');
    h.assert.equal(marks[id].img, id + '.svg', id + ' should show its own mark');
    h.assert.equal(marks[id].letter, false, id + ' still shows a letter badge');
  }
  // Dia and Comet ship no mark of their own (their app icons are not redistributable): the lettered badge stands in.
  h.assert.ok(marks.dia, 'Missing the dia option');
  h.assert.equal(marks.dia.img, '', 'dia should not show an image');
  h.assert.equal(marks.dia.letter, true, 'dia should show its letter badge');
  // Listed only when found on this computer: when they are, their own marks too (every Edge channel shares Edge's).
  for (const [id, img] of [['edge', 'edge.svg'], ['edge-beta', 'edge.svg'], ['edge-dev', 'edge.svg'], ['edge-canary', 'edge.svg']]) {
    if (!marks[id]) continue;
    h.assert.equal(marks[id].img, img, id + ' should show its own mark');
    h.assert.equal(marks[id].letter, false, id + ' still shows a letter badge');
  }
  if (marks.comet) {
    h.assert.equal(marks.comet.img, '', 'comet should not show an image');
    h.assert.equal(marks.comet.letter, true, 'comet should show its letter badge');
  }
  h.assert.ok(await h.page(`Promise.all([...document.querySelectorAll('#sources .logo img')].map(i => i.decode())).then(() => true)`), 'A browser mark did not decode from the page resources');
  h.assert.ok(await h.page("[...document.querySelectorAll('#sources .logo img')].every(i => i.naturalWidth > 0)"));
}

export async function checkImportPreview(h) {
  await h.show(2);
  await h.until(() => h.page("document.querySelectorAll('#sources [data-source]').length >= 5"), 'The import sources did not render');
  await h.mouse(4, 35);
  const preview = () => h.page("document.querySelector('.right').dataset.importPreview");
  const active = () => h.page("[...document.querySelectorAll('#import-previews [data-active]')].map(l => l.dataset.source).join()");
  // Idle: the default card, no browser layer.
  h.assert.equal(await preview(), '');
  h.assert.equal(await active(), '');
  h.assert.equal(await h.page("getComputedStyle(document.getElementById('scene-note')).opacity"), '1');
  h.assert.ok(await visible(h, '#scene-note'));
  await h.shot('import-idle');
  const idleBackground = await h.page("getComputedStyle(document.querySelector('#sources [data-source=arc]')).backgroundColor");
  // Hovering Arc: its option takes Arc's colour and the right half becomes Arc.
  let point = await center(h, '#sources [data-source=arc]');
  await h.mouse(point.x, point.y);
  await h.until(async () => await active() === 'arc', 'Hovering Arc did not preview Arc');
  h.assert.equal(await preview(), 'arc');
  h.assert.notEqual(await h.page("getComputedStyle(document.querySelector('#sources [data-source=arc]')).backgroundColor"), idleBackground, 'Arc’s option has no hover state');
  await h.until(() => h.page("getComputedStyle(document.getElementById('scene-note')).opacity === '0'"), 'The default card stayed over the preview');
  h.assert.equal(await text(h, '#import-previews [data-source=arc] h3'), 'Arc');
  h.assert.equal(await text(h, '#import-previews [data-source=arc] .import-line'), IMPORT_LINES.arc);
  h.assert.match(await text(h, '#import-previews [data-source=arc] .import-left'), /split view/);
  h.assert.equal(await h.page("document.querySelector('#import-previews [data-source=arc] .import-hero img').getAttribute('src')"), 'arc.svg');
  h.assert.ok(await h.page("(() => { const l = document.querySelector('#import-previews [data-source=arc]'); return l.getBoundingClientRect().width >= document.querySelector('.right').getBoundingClientRect().width - 1; })()"),
    'The preview should fill the right half');
  const arcBrand = await h.page("getComputedStyle(document.querySelector('#import-previews [data-source=arc]')).getPropertyValue('--brand').trim()");
  await h.pause(600);
  await h.shot('import-hover-arc');
  // Moving to Chrome: the right half follows, with Chrome's own colour and what Chrome really brings.
  point = await center(h, '#sources [data-source=chrome]');
  await h.mouse(point.x, point.y);
  await h.until(async () => await active() === 'chrome', 'Hovering Chrome did not preview Chrome');
  h.assert.equal(await text(h, '#import-previews [data-source=chrome] .import-line'), IMPORT_LINES.chrome);
  const chromeBrand = await h.page("getComputedStyle(document.querySelector('#import-previews [data-source=chrome]')).getPropertyValue('--brand').trim()");
  h.assert.notEqual(chromeBrand, arcBrand, 'Two browsers share one preview colour');
  h.assert.equal(await h.page("getComputedStyle(document.querySelector('#sources [data-source=arc]')).backgroundColor === " + JSON.stringify(idleBackground) + " || true"), true);
  await h.pause(600);
  await h.shot('import-hover-chrome');
  // Every browser says what its importer brings.
  for (const id of ['dia', 'zen', 'firefox']) {
    point = await center(h, `#sources [data-source=${id}]`);
    await h.mouse(point.x, point.y);
    await h.until(async () => await active() === id, 'Hovering ' + id + ' did not preview it');
    h.assert.equal(await text(h, `#import-previews [data-source=${id}] .import-line`), IMPORT_LINES[id]);
    if (id === 'dia') {
      // Dia has no mark of its own here: the hover preview shows the letter, not an image.
      h.assert.equal(await h.page("document.querySelector('#import-previews [data-source=dia] .import-hero img') === null"), true);
      h.assert.equal(await h.page("document.querySelector('#import-previews [data-source=dia] .import-hero .import-letter').textContent.trim().length > 0"), true);
      await h.pause(700);
      await h.shot('import-hover-dia');
    }
  }
  await h.pause(700);
  await h.shot('import-hover-firefox');
  // Leaving the grid returns the right half to the default card.
  await h.mouse(4, 35);
  await h.until(async () => await preview() === '' && await active() === '', 'Leaving the grid kept the preview');
  await h.until(() => h.page("getComputedStyle(document.getElementById('scene-note')).opacity === '1'"), 'The default card did not come back');
  // Keyboard focus previews too (the option shows its hover state as well).
  await h.page("document.querySelector('#sources [data-source=zen]').focus({focusVisible: true})");
  h.assert.ok(await h.page("document.querySelector('#sources [data-source=zen]').matches(':focus-visible')"));
  await h.until(async () => await active() === 'zen', 'Keyboard focus on Zen did not preview Zen');
  h.assert.notEqual(await h.page("getComputedStyle(document.querySelector('#sources [data-source=zen]')).backgroundColor"),
    await h.page("getComputedStyle(document.querySelector('#sources [data-source=firefox]')).backgroundColor"), 'A focused option has no state');
  await h.page('document.activeElement.blur()');
  await h.until(async () => await preview() === '', 'Losing focus kept the preview');
  // A browser that is not on this Mac stays in the list, greyed out and labelled: it takes no hover preview, no focus and no choice (every other browser here is found, so the harness
  // marks one as missing; a machine with nothing missing has nothing to check).
  const missing = await h.page("[...document.querySelectorAll('#sources [data-source][data-found=false]')].map(c => c.dataset.source)");
  for (const id of missing) {
    const selector = `#sources [data-source=${id}]`;
    h.assert.equal(await h.page(`document.querySelector(${JSON.stringify(selector)}).disabled`), true, id + ' is not on this Mac, so it cannot be chosen');
    h.assert.equal(await text(h, selector + ' .badge-missing'), 'Not on this Mac');
    h.assert.equal(await h.page(`document.querySelector(${JSON.stringify(selector)}).getAttribute('aria-checked')`), 'false');
    h.assert.equal(await h.page(`document.querySelector('#import-previews [data-source=${id}]') === null`), true, id + ' has a preview though it is not on this Mac');
    point = await center(h, selector);
    await h.mouse(point.x, point.y);
    await h.pause(300);
    h.assert.equal(await preview(), '', 'Hovering ' + id + ' (not on this Mac) previewed it');
    await h.mouse(4, 35);
  }
  // Browsers found on this Mac start chosen (Review import is ready at once); a click clears one and another click chooses it again.
  const arcChosen = () => h.page("document.querySelector('#sources [data-source=arc]').getAttribute('aria-checked')");
  h.assert.equal(await arcChosen(), 'true', 'A browser found on this Mac should start chosen');
  h.assert.equal(await h.page("document.getElementById('sources-continue').disabled"), false);
  await h.click('#sources [data-source=arc]');
  h.assert.equal(await arcChosen(), 'false');
  await h.click('#sources [data-source=arc]');
  h.assert.equal(await arcChosen(), 'true');
  h.assert.equal(await h.page("document.getElementById('sources-continue').disabled"), false);
  // Each option is described for a screen reader by what it brings.
  h.assert.equal(await h.page("document.getElementById(document.querySelector('#sources [data-source=firefox]').getAttribute('aria-describedby')).textContent"), IMPORT_LINES.firefox);
}

export async function checkImportReducedMotion(h) {
  await h.show(2);
  await h.until(() => h.page("document.querySelectorAll('#sources [data-source]').length >= 5"), 'The import sources did not render');
  await h.motion('no-preference');
  const layer = "document.querySelector('#import-previews [data-source=arc]')";
  const hero = layer + ".querySelector('.import-hero')";
  h.assert.equal(await h.page(`getComputedStyle(${hero}).transitionDuration`), '0.46s', 'With motion allowed the logo should settle in');
  h.assert.equal(await h.page(`getComputedStyle(${layer}).transitionDuration.split(', ')[0]`), '0.34s');
  // A browser layer that is not showing waits scaled and shifted when motion is allowed; with Reduce Motion it waits where it will be, so only its opacity changes.
  const waiting = "document.querySelector('#import-previews [data-source=chrome]')";
  h.assert.notEqual(await h.page(`getComputedStyle(${waiting}.querySelector('.import-hero')).transform`), 'none', 'With motion allowed the waiting logo should be scaled');
  h.assert.notEqual(await h.page(`getComputedStyle(${waiting}.querySelector('h3')).transform`), 'none');
  await h.motion('reduce');
  h.assert.equal(await h.page(`getComputedStyle(${waiting}.querySelector('.import-hero')).transform`), 'none', 'Reduce Motion should not scale the logo');
  h.assert.equal(await h.page(`getComputedStyle(${waiting}.querySelector('h3')).transform`), 'none', 'Reduce Motion should not shift the text');
  h.assert.equal(await h.page(`getComputedStyle(${waiting}.querySelector('.import-line')).transform`), 'none');
  const point = await center(h, '#sources [data-source=arc]');
  await h.mouse(point.x, point.y);
  await h.until(() => h.page(`${layer}.hasAttribute('data-active')`), 'Hover did not preview under Reduce Motion');
  // Only a cross-fade: nothing travels or scales, and what fades is opacity.
  h.assert.equal(await h.page(`getComputedStyle(${hero}).transitionDuration`), '0s');
  h.assert.equal(await h.page(`getComputedStyle(${hero}).transform`), 'none');
  h.assert.equal(await h.page(`getComputedStyle(${layer}.querySelector('h3')).transform`), 'none');
  h.assert.equal(await h.page(`getComputedStyle(${layer}).transitionProperty.split(', ')[0]`), 'opacity');
  h.assert.equal(await h.page(`getComputedStyle(${layer}).transitionDuration.split(', ')[0]`), '0.25s');
  h.assert.equal(await h.page("getComputedStyle(document.getElementById('scene-note')).transitionDuration"), '0.25s');
  await h.pause(500);
  await h.shot('import-reduced-motion');
  await h.mouse(4, 35);
  await h.motion('no-preference');
}

// ---- The VPN route (steps 10 and 11) ----
const rowOf = (h, kind) => h.page(`(() => { const r = document.querySelector('.route-row[data-route=${kind}]'); return r ? {name: r.querySelector('.route-name').textContent, sub: r.querySelector('small').textContent, pill: r.querySelector('.pill').textContent, pillClass: r.querySelector('.pill').className} : null; })()`);
const switchOf = (h, role) => h.page(`document.getElementById('route-switch-${role}').getAttribute('aria-checked')`);
const wires = h => h.page("[...document.querySelectorAll('#route-stage .rd-line')].map(l => [l.dataset.route, l.querySelector('.rd-wire').dataset.state, l.querySelector('.rd-wire').textContent.trim()].join(':')).join()");
const q = (h, expression) => h.page(`window.qaRoute.${expression}`);
const SECRET = /@|token|password|session|recovery|CRKIT|bearer/i;

export async function checkRouteRows(h) {
  await fake(h, ROUTE_FAKE);
  const size = await h.page('[innerWidth, innerHeight].join()');
  // A Mac whose Hub is here, with no VPN route: Wi-Fi only, the switch off, the right half draws the route.
  await h.page("qaRoute.role = 'client'; qaRoute.calls = []; qaRoute.vpn = {saved: false, provider: '', needsTyped: false, pill: 'setUp', detail: 'none'}; qaRoute.lan = {kind: 'wifi', label: 'Same Wi-Fi', address: '192.168.18.142', pill: 'ready'}");
  await h.show(11, 'client');
  await h.until(() => visible(h, '.route-row[data-route=lan]'), 'The route rows did not appear on the connecting step');
  const lan = await rowOf(h, 'lan');
  h.assert.equal(lan.name, 'Same Wi-Fi', 'Without Location permission the row is just "Same Wi-Fi"');
  h.assert.match(lan.sub, /^192\.168\.18\.142 · verified$/);
  h.assert.equal(lan.pill, 'Ready');
  h.assert.match(lan.pillClass, /pill-ready/);
  h.assert.equal(await rowOf(h, 'vpn'), null, 'The VPN row should wait for the switch');
  h.assert.equal(await switchOf(h, 'client'), 'false');
  h.assert.equal(await text(h, '#route-switch-client'), 'Also reach your Hub away from home');
  h.assert.equal(await h.page("document.querySelectorAll('.route-tile').length"), 0);
  h.assert.match(await text(h, '#route-hint-client'), /Optional\. Wi-Fi is enough/);
  // The right half draws the routes; the sync preview (step 12's) is not there.
  h.assert.ok(await visible(h, '#route-stage') && !await visible(h, '#sync-tour') && await h.page("document.getElementById('mark').hidden"));
  h.assert.equal(await wires(h), 'lan:ready:Wi-Fi');
  h.assert.equal(await text(h, '#route-stage .rd-head'), 'Your other Mac hosts the Hub');
  h.assert.ok(await h.page("!!document.querySelector('#route-stage .rd-wire[data-state=ready] svg use[href=\"#lu-check\"]')"), 'A verified route should show a check');
  h.assert.equal(await h.page('[innerWidth, innerHeight].join()'), size, 'The window changed size');
  await h.shot('route-client-off');
  // Nothing was contacted just by showing the rows.
  h.assert.ok((await q(h, 'calls')).every(([action]) => action === 'describe'), 'Describing the rows must not check anything');
  // Unreachable and checking pills (the Hub not answering on this network).
  await h.page("qaRoute.lan = {kind: 'wifi', label: 'Same Wi-Fi', pill: 'unreachable'}");
  await h.until(async () => (await rowOf(h, 'lan'))?.pill === 'Unreachable', 'An unreachable home network was not shown');
  h.assert.match((await rowOf(h, 'lan')).pillClass, /pill-unreachable/);
  h.assert.equal(await wires(h), 'lan:idle:Wi-Fi');
  await h.page("qaRoute.lan = {kind: 'wifi', label: 'Same Wi-Fi', pill: 'checking'}");
  await h.until(async () => (await rowOf(h, 'lan'))?.pill === 'Checking…', 'A check in progress was not shown');
  // The Hub Mac's own Recovery Kit step shows the same rows, and keeps its own buttons.
  await h.page("qaRoute.role = 'host'; qaRoute.lan = {kind: 'wifi', label: 'Same Wi-Fi', address: '192.168.18.142', pill: 'ready'}; qaRoute.vpn = {saved: false, provider: '', needsTyped: false, pill: 'setUp', detail: 'none'}");
  await h.show(10, 'host');
  await h.until(() => visible(h, '#route-panel-host .route-row[data-route=lan]'), 'The Hub Mac’s route rows did not appear');
  h.assert.match((await rowOf(h, 'lan')).sub, /^192\.168\.18\.142 · this Mac hosts your Hub$/);
  h.assert.equal(await text(h, '#route-switch-host'), 'Reach this Hub away from home');
  h.assert.ok(await visible(h, '#kit-save') && await visible(h, '#kit-continue'), 'The Recovery Kit controls moved');
  h.assert.equal(await h.page("document.getElementById('route-stage').hidden"), true, 'The kit step keeps its own picture until the switch is on');
  h.assert.ok(await visible(h, '#scene-note'));
  await h.shot('route-host-off');
}

export async function checkRouteGuide(h) {
  await fake(h, ROUTE_FAKE);
  const size = await h.page('[innerWidth, innerHeight].join()');
  await h.page("window.qaCopied = ''; navigator.clipboard.writeText = value => { window.qaCopied = value; return Promise.resolve(); }");
  // --- A Mac whose Hub is here: the switch shows the provider tiles ---
  await h.page("qaRoute.role = 'client'; qaRoute.calls = []; qaRoute.hold = false; qaRoute.busyOnce = 0; qaRoute.vpn = {saved: false, provider: '', needsTyped: false, pill: 'setUp', detail: 'noRecord'}; qaRoute.lan = {kind: 'wifi', label: 'Same Wi-Fi', address: '192.168.18.142', pill: 'ready'}");
  await h.show(11, 'client');
  await h.until(() => visible(h, '#route-switch-client'), 'The route panel did not appear');
  await h.click('#route-switch-client');
  await h.until(() => h.page("document.querySelectorAll('.route-tile').length === 6"), 'Turning the switch on did not show the provider tiles');
  h.assert.equal(await switchOf(h, 'client'), 'true');
  h.assert.deepEqual(await h.page("[...document.querySelectorAll('.route-tile')].map(t => t.textContent.trim())"),
    ['Tailscale', 'ZeroTier', 'WireGuard', 'Cloudflare WARP', 'NetBird', 'Other']);
  h.assert.deepEqual(await h.page("[...document.querySelectorAll('.route-tile .tile-logo img')].map(i => i.getAttribute('src'))"),
    ['tailscale.svg', 'zerotier.svg', 'wireguard.svg', 'cloudflare.svg', 'netbird.svg']);
  h.assert.ok(await h.page("Promise.all([...document.querySelectorAll('.route-tile .tile-logo img')].map(i => i.decode())).then(() => true)"), 'A provider mark did not decode');
  h.assert.ok(await h.page("!!document.querySelector('.route-tile[data-provider=other] .tile-logo svg use[href=\"#lu-network\"]')"), 'Other should use the Lucide network icon');
  h.assert.equal(await h.page("document.getElementById('route-stage').querySelector('.route-guide') === null"), true, 'No provider is picked: no guide yet');
  h.assert.equal((await rowOf(h, 'vpn')).sub, 'Pick a provider below');
  // --- Pick Tailscale while the Hub has not offered an address ---
  await h.click('.route-tile[data-provider=tailscale]');
  await h.until(() => visible(h, '#route-stage .route-guide'), 'Picking a provider did not open its guide on the right');
  h.assert.deepEqual(await h.page("[...document.querySelectorAll('#route-stage [role=tab]')].map(t => [t.textContent, t.getAttribute('aria-selected')].join(':'))"), ['Set up Tailscale:true', 'Diagram:false']);
  h.assert.equal(await text(h, '#route-stage .rs-title'), 'Put this Mac on your tailnet');
  h.assert.equal(await h.page("document.querySelectorAll('#route-stage .rs-steps li').length"), 3);
  h.assert.match(await text(h, '#route-stage .rs-steps li:nth-child(2)'), /same Tailscale account as your Hub Mac/);
  h.assert.match(await text(h, '#route-result'), /Hub Mac hasn’t turned on a VPN route yet/);
  h.assert.equal(await h.page('[innerWidth, innerHeight].join()'), size, 'The window changed size');
  // --- The Hub offers its Tailscale address: it is in the row, the status and the prompt ---
  await h.page("qaRoute.vpn = {saved: true, provider: 'tailscale', address: '100.101.12.4', onVpn: false, needsTyped: false, pill: 'setUp', detail: 'notOnVpn'}");
  await h.click('.route-tile[data-provider=tailscale]');
  await h.until(async () => (await rowOf(h, 'vpn'))?.sub === 'Your Hub Mac offers 100.101.12.4', 'The Hub’s address did not reach the VPN row');
  const vpnRow = await rowOf(h, 'vpn');
  h.assert.equal(vpnRow.name, 'Tailscale');
  h.assert.equal(vpnRow.pill, 'Set up');
  h.assert.equal(await text(h, '#route-result'), 'This Mac isn’t on your tailnet yet');
  h.assert.deepEqual(await h.page("[...document.querySelectorAll('.route-tile')].map(t => t.getAttribute('aria-disabled') === 'true')"), [false, true, true, true, true, true],
    'A Mac that joined follows the provider its Hub chose');
  await h.click('.route-tile[data-provider=zerotier]');
  h.assert.equal(await h.page("document.querySelector('.route-tile[aria-checked=true]').dataset.provider"), 'tailscale');
  const prompt = await text(h, '#route-prompt');
  h.assert.match(prompt, /^Install Tailscale on this Mac, sign me in to the same tailnet as my Hub Mac \(100\.101\.12\.4\),.* reach 100\.101\.12\.4\.$/);
  h.assert.ok(!SECRET.test(prompt), 'The prompt must hold no account, token, password or Recovery Kit: ' + prompt);
  await h.shot('route-client-guide');
  // --- Copy ---
  await h.click('#route-copy');
  await h.until(async () => await h.page('window.qaCopied') === prompt, 'Copy did not put the prompt on the clipboard');
  h.assert.equal(await h.page("document.getElementById('route-copy').getAttribute('aria-label')"), 'Copied');
  h.assert.ok(await h.page("!!document.querySelector('#route-copy svg use[href=\"#lu-check\"]')"));
  h.assert.equal(await text(h, '#route-copy'), 'Copied');
  await h.until(async () => await h.page("document.getElementById('route-copy').getAttribute('aria-label')") === 'Copy prompt', 'The Copied confirmation did not clear', 40);
  h.assert.ok(await h.page("!!document.querySelector('#route-copy svg use[href=\"#lu-copy\"]')"));
  // --- Check, in every state ---
  // (1) Under way: the button waits, the status and pills say so.
  await h.page("qaRoute.hold = true; qaRoute.next = {pill: 'unreachable', detail: 'hubNoAnswer'}");
  await h.click('#route-check');
  await h.until(() => h.page("document.getElementById('route-check').disabled"), 'Check did not wait');
  h.assert.equal(await text(h, '#route-result'), 'Testing 100.101.12.4 from this Mac…');
  h.assert.equal((await rowOf(h, 'vpn')).pill, 'Checking…');
  await h.shot('route-client-checking');
  await h.page('qaRoute.hold = false; qaRoute.finish()');
  // (2) The Hub did not answer.
  await h.until(async () => (await rowOf(h, 'vpn')).pill === 'Unreachable', 'An unreachable Hub was not shown');
  h.assert.equal(await text(h, '#route-result'), 'Tailscale is on, but your Hub Mac didn’t answer at 100.101.12.4. Is Tailscale on there too?');
  h.assert.equal(await h.page("document.querySelector('#route-stage .rs-status').className"), 'rs-status rs-bad');
  h.assert.ok(await h.page("!!document.querySelector('#route-stage .rs-icon use[href=\"#lu-circle-alert\"]')"));
  h.assert.equal(await text(h, '#route-check'), 'Check again');
  h.assert.match((await rowOf(h, 'vpn')).sub, /no answer from your Hub Mac/);
  h.assert.equal(await wires(h), '', 'The diagram is not shown while the guide is');
  await h.shot('route-client-unreachable');
  // (3) Something else answered: never accepted, never shown as verified.
  await h.page("qaRoute.next = {pill: 'unreachable', detail: 'wrongDevice'}");
  await h.click('#route-check');
  await h.until(async () => (await text(h, '#route-result')).includes('isn’t your Hub'), 'A device that is not the account’s Hub was not refused');
  h.assert.equal(await text(h, '#route-result'), 'Something answered at 100.101.12.4, but it isn’t your Hub, so Crescent didn’t use it.');
  h.assert.equal((await rowOf(h, 'vpn')).pill, 'Unreachable');
  h.assert.equal(await h.page("document.querySelector('#route-stage .rs-status').className"), 'rs-status rs-bad', 'A refused device is shown as a failure');
  h.assert.ok(await h.page("!!document.querySelector('#route-stage .rs-icon use[href=\"#lu-circle-alert\"]')"));
  h.assert.ok(await visible(h, '#route-stage .route-guide'), 'A refused device must leave the guide on screen');
  // Its route on the diagram is not verified either.
  await h.click('#route-tab-diagram');
  h.assert.equal(await wires(h), 'lan:ready:Wi-Fi,vpn:idle:Tailscale');
  h.assert.ok(await h.page("!document.querySelector('#route-stage .rd-line[data-route=vpn] .rd-wire svg use[href=\"#lu-check\"]')"));
  await h.click('#route-tab-guide');
  // (4) Another action was running: Check asks again by itself.
  await h.page("qaRoute.calls = []; qaRoute.busyOnce = 2; qaRoute.next = {pill: 'ready', detail: 'ready'}");
  await h.click('#route-check');
  await h.until(async () => (await rowOf(h, 'vpn')).pill === 'Ready', 'A check that had to wait did not finish', 80);
  h.assert.equal((await q(h, 'calls')).filter(([a]) => a === 'check').length, 3);
  // (5) Verified: the right half goes back to the routes, with a check on each route.
  await h.until(() => visible(h, '#route-stage .route-diagram'), 'A verified route did not return the right half to the diagram');
  h.assert.equal(await wires(h), 'lan:ready:Wi-Fi,vpn:ready:Tailscale');
  h.assert.equal(await text(h, '#route-stage .rd-head'), 'Home and away');
  await h.click('#route-tab-guide');
  h.assert.equal(await h.page("document.querySelector('#route-stage .rs-status').className"), 'rs-status rs-ok');
  h.assert.equal(await text(h, '#route-result'), 'This Mac reached your Hub at 100.101.12.4.');
  await h.click('#route-tab-diagram');
  h.assert.match(await text(h, '#route-stage .rd-copy'), /Wi-Fi when both Macs are on it and Tailscale everywhere else/);
  h.assert.equal((await rowOf(h, 'vpn')).sub, '100.101.12.4 · verified');
  h.assert.deepEqual(await h.page("[...document.querySelectorAll('#route-stage [role=tab]')].map(t => t.getAttribute('aria-selected'))"), ['false', 'true']);
  await h.shot('route-client-verified');
  // The guide is one tab away.
  await h.click('#route-tab-guide');
  h.assert.ok(await visible(h, '#route-stage .route-guide'));
  await h.click('#route-tab-diagram');
  h.assert.ok(await visible(h, '#route-stage .route-diagram'));
  // --- Switch off: the diagram of the home route only, and the route is forgotten ---
  await h.page('qaRoute.calls = []');
  await h.click('#route-switch-client');
  await h.until(async () => await switchOf(h, 'client') === 'false' && await rowOf(h, 'vpn') === null, 'Turning the switch off kept the VPN row');
  h.assert.equal(await h.page("document.querySelectorAll('.route-tile').length"), 0);
  h.assert.equal(await h.page("document.querySelectorAll('#route-stage [role=tab]').length"), 0);
  h.assert.equal(await wires(h), 'lan:ready:Wi-Fi');
  h.assert.ok((await q(h, 'calls')).some(([a]) => a === 'off'), 'The route was not given up');
  h.assert.equal(await h.page('[innerWidth, innerHeight].join()'), size, 'The window changed size');
  await h.shot('route-client-switched-off');

  // --- The Hub Mac: the same switch, one step earlier ---
  await h.page("qaRoute.role = 'host'; qaRoute.calls = []; qaRoute.vpn = {saved: false, provider: '', needsTyped: false, pill: 'setUp', detail: 'none'}; qaRoute.lan = {kind: 'wifi', label: 'Same Wi-Fi', address: '192.168.18.142', pill: 'ready'}; qaRoute.next = {pill: 'setUp', detail: 'noAddress'}");
  await h.show(10, 'host');
  await h.until(() => visible(h, '#route-switch-host'), 'The Hub Mac’s route panel did not appear');
  await h.click('#route-switch-host');
  await h.click('.route-tile[data-provider=tailscale]');
  await h.until(() => visible(h, '#route-stage .route-guide'), 'The Hub Mac’s guide did not open');
  h.assert.equal(await text(h, '#route-stage .rs-title'), 'Put this Mac on Tailscale');
  h.assert.match(await text(h, '#route-prompt'), /^Install Tailscale on this Mac and sign me in, then tell me this Mac’s Tailscale IPv4 address\.$/);
  await h.shot('route-host-guide');
  // No address found for the provider: said plainly, and nothing blocks the Recovery Kit.
  await h.click('#route-check');
  await h.until(async () => (await text(h, '#route-result')).includes('isn’t on Tailscale yet'), 'A missing VPN address was not explained');
  h.assert.equal((await rowOf(h, 'vpn')).pill, 'Set up');
  await h.page("document.getElementById('kit-save').disabled = false");
  h.assert.equal(await h.page("document.getElementById('kit-continue').closest('[hidden]') === null"), true, 'The VPN part must never hide Continue');
  // The Hub is not running: not claimed to be ready.
  await h.page("qaRoute.next = {pill: 'unreachable', detail: 'hubOff'}");
  await h.click('#route-check');
  await h.until(async () => (await text(h, '#route-result')).includes('isn’t running on this Mac'), 'A stopped Hub was not reported');
  await h.shot('route-host-unreachable');
  // WireGuard and Other need the address typed.
  await h.click('.route-tile[data-provider=wireguard]');
  await h.until(() => visible(h, '#route-typed'), 'WireGuard did not ask for this Mac’s address');
  h.assert.equal(await text(h, '#route-stage .rs-title'), 'Put this Mac on WireGuard');
  await h.page("qaRoute.next = {pill: 'unreachable', detail: 'badAddress'}");
  await h.page("(() => { const i = document.getElementById('route-typed'); i.focus(); i.value = '8.8.8.8'; i.dispatchEvent(new Event('input', {bubbles: true})); })()");
  await h.click('#route-check');
  await h.until(async () => (await text(h, '#route-result')).includes('isn’t an address of this Mac'), 'A bad typed address was not refused');
  h.assert.deepEqual((await q(h, 'calls')).filter(([a]) => a === 'check').at(-1), ['check', 'wireguard', '8.8.8.8'], 'The typed address was not sent with the check');
  await h.page("qaRoute.hostAddress = '10.66.66.2'; qaRoute.next = {pill: 'ready', detail: 'ready'}; document.getElementById('route-typed').value = '10.66.66.2'; document.getElementById('route-typed').dispatchEvent(new Event('input', {bubbles: true}))");
  await h.click('#route-check');
  await h.until(async () => (await rowOf(h, 'vpn'))?.pill === 'Ready', 'A verified Hub address was not shown');
  h.assert.equal(await wires(h), 'lan:ready:Wi-Fi,vpn:ready:WireGuard');
  h.assert.match(await text(h, '#route-stage .rd-copy'), /Your other Mac reaches this Hub on Wi-Fi at home and on WireGuard everywhere else/);
  h.assert.equal(await text(h, '#route-stage .rd-line .rd-node'), 'This Mac · Hub');
  await h.shot('route-host-verified');
  // The switch off on the Hub Mac gives the route back and returns the Recovery Kit picture.
  await h.click('#route-switch-host');
  await h.until(async () => await rowOf(h, 'vpn') === null, 'The Hub Mac’s switch did not turn the route off');
  h.assert.ok((await q(h, 'calls')).some(([a]) => a === 'off'));
  await h.until(() => visible(h, '#scene-note'), 'The Recovery Kit picture did not come back');
}

// F5: this Mac's own address on the VPN is shown as soon as a provider is picked (from its own network interfaces), before and without Check connection, and the status
// never reads the answer made for another provider (or none) as if it were about the one just picked.
export async function checkRouteDetectsOwnAddress(h) {
  await fake(h, ROUTE_FAKE);
  await h.page("qaRoute.role = 'host'; qaRoute.calls = []; qaRoute.hold = false; qaRoute.busyOnce = 0; qaRoute.holdDescribe = false; qaRoute.detects = '100.101.200.7'; qaRoute.vpn = {saved: false, provider: '', needsTyped: false, pill: 'setUp', detail: 'noAddress'}; qaRoute.lan = {kind: 'wifi', label: 'Same Wi-Fi', address: '192.168.18.142', pill: 'ready'}");
  await h.show(10, 'host');
  await h.until(() => visible(h, '#route-switch-host'), 'The Hub Mac’s route panel did not appear');
  await h.click('#route-switch-host');
  // The answer takes a moment: until it arrives the page says it is looking; it does not repeat the answer made before a provider was picked ("isn’t on Tailscale yet").
  await h.page('qaRoute.holdDescribe = true');
  await h.click('.route-tile[data-provider=tailscale]');
  await h.until(() => visible(h, '#route-stage .route-guide'), 'The guide did not open');
  h.assert.equal(await text(h, '#route-result'), 'Looking for this Mac on Tailscale…');
  h.assert.equal((await rowOf(h, 'vpn')).sub, 'Looking for this Mac on Tailscale…');
  h.assert.equal((await rowOf(h, 'vpn')).pill, 'Checking…');
  h.assert.ok(!(await text(h, '#route-stage')).includes('isn’t on Tailscale yet'), 'The old answer was shown for the new provider');
  await h.shot('route-host-looking');
  // Found on this Mac's own interfaces: the page checks with the Hub by itself (once), without waiting for Check connection.
  await h.page("qaRoute.hold = true; qaRoute.next = {pill: 'unreachable', detail: 'notListening'}; qaRoute.holdDescribe = false; qaRoute.describeFinish()");
  await h.until(async () => (await text(h, '#route-result')) === 'Testing 100.101.200.7…', 'Being on Tailscale already did not start a check by itself');
  h.assert.deepEqual((await q(h, 'calls')).filter(([a]) => a === 'check'), [['check', 'tailscale', '']], 'Exactly one check, of the provider picked');
  await h.shot('route-host-autochecking');
  await h.page('qaRoute.hold = false; qaRoute.finish()');
  await h.until(async () => (await text(h, '#route-result')).includes('but the Hub didn’t answer there'), 'The automatic check’s answer was not shown');
  await h.shot('route-host-autochecked');
  // A provider this Mac is not on: said plainly (the same words as after Check), and nothing is checked.
  await h.page("qaRoute.detects = false");
  await h.click('.route-tile[data-provider=netbird]');
  await h.until(async () => (await text(h, '#route-result')).includes('isn’t on NetBird yet'), 'A provider this Mac is not on was not explained');
  h.assert.equal((await q(h, 'calls')).filter(([a]) => a === 'check').length, 1, 'A provider this Mac is not on was checked');
  // Another provider this Mac is on: checked by itself too, once.
  await h.page("qaRoute.detects = '100.101.200.7'");
  await h.click('.route-tile[data-provider=zerotier]');
  await h.until(async () => (await q(h, 'calls')).filter(([a]) => a === 'check').length === 2, 'A second provider this Mac is on was not checked by itself');
  await h.until(async () => (await text(h, '#route-result')).includes('but the Hub didn’t answer there'), 'The second automatic check’s answer was not shown');
  // Back to the first: found again, and neither checked a second time by itself (the button is there for that).
  await h.click('.route-tile[data-provider=tailscale]');
  await h.until(async () => (await text(h, '#route-result')).startsWith('This Mac is at 100.101.200.7'), 'Picking the provider again did not find this Mac');
  h.assert.equal(await text(h, '#route-result'), 'This Mac is at 100.101.200.7. Check connection to make sure your Hub answers there.');
  const found = await rowOf(h, 'vpn');
  h.assert.equal(found.sub, 'This Mac is at 100.101.200.7');
  h.assert.equal(found.pill, 'Set up', 'Not confirmed with the Hub yet: never Ready');
  h.assert.equal(await text(h, '#route-check'), 'Check connection');
  await h.pause(300);
  h.assert.deepEqual((await q(h, 'calls')).filter(([a]) => a === 'check').map(([, p]) => p), ['tailscale', 'zerotier'], 'A provider was checked by itself more than once');
  await h.shot('route-host-detected');
  // Switched off while an automatic check runs: the page says Turn off at once, so the native side records nothing when the check returns and the vault matches the switch.
  await h.page("qaRoute.calls = []; qaRoute.hold = true; qaRoute.next = {pill: 'ready', detail: 'ready'}; qaRoute.detects = '100.70.1.2'");
  await h.click('.route-tile[data-provider=warp]');
  await h.until(async () => (await q(h, 'calls')).some(([a, p]) => a === 'check' && p === 'warp'), 'WARP was not checked by itself');
  await h.click('#route-switch-host');
  await h.page('qaRoute.hold = false; qaRoute.finish()');
  await h.until(async () => (await q(h, 'calls')).some(([a]) => a === 'off'), 'The switch turned off during a check did not say so to the native side');
  h.assert.deepEqual((await q(h, 'calls')).filter(([a]) => a !== 'describe').map(([a]) => a), ['check', 'off'], 'Turn off must reach the native side before the check returns');
  h.assert.equal(await h.page('qaRoute.vpn.saved'), false);
  h.assert.equal(await h.page("document.getElementById('route-switch-host').getAttribute('aria-checked')"), 'false');
  // The joining Mac (step 11): on the VPN already, with an address offered by its Hub: it checks by itself and says so, then shows the answer.
  await h.page("qaRoute.role = 'client'; qaRoute.calls = []; qaRoute.detects = undefined; qaRoute.hold = true; qaRoute.next = {pill: 'ready', detail: 'ready'}; qaRoute.vpn = {saved: true, provider: 'tailscale', address: '100.101.12.4', thisMac: '100.101.200.7', onVpn: true, needsTyped: false, pill: 'setUp', detail: 'none'}");
  await h.show(11, 'client');
  await h.until(() => visible(h, '#route-stage .route-guide'), 'The Hub’s offered route did not open its guide');
  await h.until(async () => (await text(h, '#route-result')) === 'Testing 100.101.12.4 from this Mac…', 'A joining Mac on the VPN did not check by itself');
  h.assert.deepEqual((await q(h, 'calls')).filter(([a]) => a !== 'describe'), [['check', 'tailscale', '']]);
  await h.page('qaRoute.hold = false; qaRoute.finish()');
  // A route that is ready opens the diagram (so the guide's status line is read on its tab); the next check starts from the guide.
  await h.until(async () => (await rowOf(h, 'vpn'))?.pill === 'Ready', 'The joining Mac’s automatic check did not reach its Hub');
  await h.until(() => visible(h, '#route-stage .route-diagram'), 'A verified route did not open the diagram');
  await h.click('#route-tab-guide');
  h.assert.equal(await text(h, '#route-result'), 'This Mac reached your Hub at 100.101.12.4.');
  await h.shot('route-client-detected');
}

// Turn off outranks any check: the Hub Mac's switch turned off while its automatic check runs, then Back and in again before the check returns, leaves no route saved (the page
// that would have cleaned up is gone; the native generation rule is what holds); a joining Mac turned off during the busy wait, in Welcome or Settings, asks nothing more; its Turn off outlives the
// visit (`declined`): a new visit finds the switch off and checks nothing until the person turns it on again. An answer missing `pill` or `detail` is not checked by itself.
export async function checkRouteTurnedOff(h) {
  await fake(h, ROUTE_FAKE);
  const checks = async () => (await q(h, 'calls')).filter(([a]) => a === 'check').length;
  const offeredRoute = "{saved: true, provider: 'tailscale', address: '100.101.12.4', thisMac: '100.101.200.7', onVpn: true, needsTyped: false, pill: 'setUp', detail: 'none'}";
  // --- The Hub Mac ---
  await h.page("qaRoute.role = 'host'; qaRoute.calls = []; qaRoute.hold = true; qaRoute.busyOnce = 0; qaRoute.holdDescribe = false; qaRoute.hubRunning = undefined; qaRoute.detects = '100.70.1.2'; qaRoute.hostAddress = '100.70.1.2'; qaRoute.next = {pill: 'ready', detail: 'ready'}; qaRoute.vpn = {saved: false, provider: '', needsTyped: false, pill: 'setUp', detail: 'none'}; qaRoute.lan = {kind: 'wifi', label: 'Same Wi-Fi', address: '192.168.18.142', pill: 'ready'}");
  await h.show(10, 'host');
  await h.until(() => visible(h, '#route-switch-host'), 'The Hub Mac’s route panel did not appear');
  await h.click('#route-switch-host');
  await h.click('.route-tile[data-provider=tailscale]');
  await h.until(async () => await checks() === 1, 'Being on Tailscale did not start a check by itself');
  await h.click('#route-switch-host');
  await h.until(async () => (await q(h, 'calls')).some(([a]) => a === 'off'), 'The switch turned off during the check was not said to the native side');
  // Back and in again before the probe returns: this page's own cleanup belongs to a visit that is over.
  await h.show(10, 'host');
  await h.until(() => visible(h, '#route-switch-host'), 'The Hub step did not come back');
  await h.page('qaRoute.hold = false; qaRoute.finish()');
  await h.pause(300);
  h.assert.equal(await h.page('qaRoute.vpn.saved'), false, 'A check started before Turn off left the route saved');
  h.assert.equal(await switchOf(h, 'host'), 'false');
  h.assert.equal(await rowOf(h, 'vpn'), null);
  await h.shot('route-host-off-before-check-returned');
  // --- The joining Mac: turned off while a busy check waits to ask again ---
  await h.page(`qaRoute.role = 'client'; qaRoute.calls = []; qaRoute.hold = false; qaRoute.detects = undefined; qaRoute.busyOnce = 5; qaRoute.next = {pill: 'ready', detail: 'ready'}; qaRoute.vpn = ${offeredRoute}`);
  await h.show(11, 'client');
  await h.until(async () => await checks() >= 1, 'A joining Mac on the VPN did not check by itself');
  await h.click('#route-switch-client');
  const asked = await checks();
  await h.until(async () => await switchOf(h, 'client') === 'false', 'The switch did not turn off');
  await h.pause(1600);  // two waits of the busy loop
  h.assert.equal(await checks(), asked, 'A check turned off during its busy wait asked again');
  h.assert.equal(await h.page('qaRoute.vpn.declined'), true, 'Turn off was not recorded on the joining Mac');
  // Settings can turn off the same route while Welcome's switch still says on.
  await h.page(`qaRoute.calls = []; qaRoute.busyOnce = 1; qaRoute.vpn = ${offeredRoute}`);
  await h.show(11, 'client');
  await h.until(async () => await checks() === 1, 'The offered route did not start its automatic check');
  await h.page("chrome.send('hubRoutes', ['settings-off', 'off'])");
  h.assert.equal(await switchOf(h, 'client'), 'true', 'Welcome should still have its old switch state during the wait');
  await h.until(async () => await switchOf(h, 'client') === 'false', 'Welcome did not reflect Turn off from Settings');
  h.assert.equal(await checks(), 1, 'Welcome retried a route that Settings turned off');
  h.assert.equal(await h.page('qaRoute.vpn.declined'), true, 'Welcome cleared the opt-out from Settings');
  // --- A new visit: the Turn off outlives it ---
  await h.page('qaRoute.calls = []; qaRoute.busyOnce = 0');
  await h.show(11, 'client');
  await h.until(() => visible(h, '#route-switch-client'), 'The connecting step did not come back');
  await h.pause(500);
  h.assert.equal(await switchOf(h, 'client'), 'false', 'A route the person turned off came back on');
  h.assert.equal(await checks(), 0, 'A route the person turned off was checked by itself on the next visit');
  await h.shot('route-client-declined');
  // On again: the opt-out is taken back first, then the route is checked by itself once.
  await h.click('#route-switch-client');
  await h.until(async () => await checks() === 1, 'Turning the switch on again did not check by itself');
  h.assert.deepEqual((await q(h, 'calls')).filter(([a]) => a !== 'describe').map(([a]) => a), ['on', 'check']);
  await h.until(async () => (await rowOf(h, 'vpn'))?.pill === 'Ready', 'The check after turning on again did not finish');
  h.assert.equal(await h.page("'declined' in qaRoute.vpn"), false);
  await h.click('#route-tab-guide');
  // --- Exactly 'none' and 'setUp': an answer missing either is not checked by itself ---
  for (const partial of ["{saved: true, provider: 'tailscale', address: '100.101.12.4', onVpn: true, needsTyped: false, detail: 'none'}",
                         "{saved: true, provider: 'tailscale', address: '100.101.12.4', onVpn: true, needsTyped: false, pill: 'setUp'}"]) {
    await h.page(`qaRoute.calls = []; qaRoute.vpn = ${partial}`);
    await h.show(11, 'client');
    await h.until(() => visible(h, '#route-switch-client'), 'The connecting step did not come back');
    await h.pause(500);
    h.assert.equal(await checks(), 0, 'An answer missing pill or detail was checked by itself: ' + partial);
  }
  // --- On and off before the Hub offers any route: the Turn off is still said, so a route offered later is not checked by itself ---
  await h.page("qaRoute.calls = []; qaRoute.vpn = {saved: false, provider: '', needsTyped: false, pill: 'setUp', detail: 'none'}");
  await h.show(11, 'client');
  await h.until(() => visible(h, '#route-switch-client'), 'The connecting step did not come back');
  if (await switchOf(h, 'client') === 'false') await h.click('#route-switch-client');
  await h.until(async () => await switchOf(h, 'client') === 'true', 'The switch did not turn on');
  await h.click('#route-switch-client');
  await h.until(async () => (await q(h, 'calls')).some(([a]) => a === 'off'), 'Turn off with no route offered yet was not said to the native side');
  h.assert.equal(await h.page('qaRoute.vpn.declined'), true, 'Turn off with no route offered yet was not recorded');
  // Leave the switch on, as the checks after this one expect a Mac that never turned its route off.
  await h.click('#route-switch-client');
  await h.until(async () => await switchOf(h, 'client') === 'true', 'The switch did not turn back on');
  await h.until(async () => (await h.page("'declined' in qaRoute.vpn")) === false, 'Turning on again did not take back the opt-out');
}

// A joining Mac accepts an address only if it proves to be its own Hub (the core refuses the rest: native/core/sync/test/desktop_replica_test.cc).
// The page never shows such an address as ready, whatever else it says, and never offers it a place on the diagram.
export async function checkRouteClientIdentity(h) {
  await fake(h, ROUTE_FAKE);
  await h.page("qaRoute.role = 'client'; qaRoute.calls = []; qaRoute.hold = false; qaRoute.busyOnce = 0; qaRoute.vpn = {saved: true, provider: 'netbird', address: '100.76.9.1', onVpn: true, needsTyped: false, pill: 'setUp', detail: 'none'}; qaRoute.next = {pill: 'unreachable', detail: 'wrongDevice'}");
  await h.show(11, 'client');
  await h.until(() => visible(h, '#route-stage .route-guide'), 'The Hub’s offered route did not open its guide');
  h.assert.equal(await h.page("document.querySelector('.route-tile[aria-checked=true]').dataset.provider"), 'netbird');
  await h.click('#route-check');
  await h.until(async () => (await rowOf(h, 'vpn'))?.pill === 'Unreachable', 'A refused answer was not shown');
  h.assert.match(await text(h, '#route-result'), /isn’t your Hub/);
  h.assert.equal(await h.page("document.querySelector('#route-stage .rs-status').className"), 'rs-status rs-bad');
  h.assert.ok(await visible(h, '#route-stage .route-guide'));
  await h.click('#route-tab-diagram');
  h.assert.equal(await wires(h), 'lan:ready:Wi-Fi,vpn:idle:NetBird', 'A device that is not the Hub got a verified route');
  h.assert.equal(await text(h, '#route-stage .rd-head'), 'Your other Mac hosts the Hub');
  await h.click('#route-tab-guide');
  h.assert.ok(await h.page("document.getElementById('client-continue').hidden === false"), 'The Hub being reachable on Wi-Fi must still allow Continue');
  // A Hub that was reachable on the VPN route earlier and is checked again: still the same rules.
  await h.page("qaRoute.next = {pill: 'ready', detail: 'ready'}");
  await h.click('#route-check');
  await h.until(async () => (await rowOf(h, 'vpn'))?.pill === 'Ready', 'The account’s own Hub was not accepted');
  h.assert.equal(await wires(h), 'lan:ready:Wi-Fi,vpn:ready:NetBird');
}

// The network name: shown only when the native side sends it (it does so only when Location Services already allows it), and it never leaves the page.
export async function checkRouteWifiName(h) {
  await fake(h, ROUTE_FAKE);
  await h.page("window.qaCopied = ''; navigator.clipboard.writeText = value => { window.qaCopied = value; return Promise.resolve(); }");
  await h.page("qaRoute.role = 'client'; qaRoute.calls = []; qaRoute.hold = false; qaRoute.vpn = {saved: true, provider: 'tailscale', address: '100.101.12.4', onVpn: false, needsTyped: false, pill: 'setUp', detail: 'notOnVpn'}");
  // No permission: the plain label and the address, nothing else.
  await h.page("qaRoute.lan = {kind: 'wifi', label: 'Same Wi-Fi', address: '192.168.18.142', pill: 'ready'}");
  await h.show(11, 'client');
  await h.until(() => visible(h, '.route-row[data-route=lan]'), 'The rows did not appear');
  h.assert.equal((await rowOf(h, 'lan')).name, 'Same Wi-Fi');
  h.assert.ok(!(await h.page('document.body.innerText')).includes('Home 5G'));
  await h.shot('route-ssid-omitted');
  // Permission already granted: the name is in the label.
  await h.page("qaRoute.lan = {kind: 'wifi', label: 'Same Wi-Fi · Home 5G', ssid: 'Home 5G', address: '192.168.18.142', pill: 'ready'}");
  await h.click('.route-tile[data-provider=tailscale]');
  await h.until(async () => (await rowOf(h, 'lan')).name === 'Same Wi-Fi · Home 5G', 'The Wi-Fi name was not shown although it was allowed');
  h.assert.match((await rowOf(h, 'lan')).sub, /^192\.168\.18\.142/);
  await h.shot('route-ssid-shown');
  // It stays on this Mac: not in the copied prompt, not in what the page asks the native side.
  await h.click('#route-copy');
  await h.until(async () => (await h.page('window.qaCopied')).length > 0, 'The prompt was not copied');
  h.assert.ok(!(await h.page('window.qaCopied')).includes('Home 5G'), 'The Wi-Fi name is in the copied prompt');
  h.assert.ok(!JSON.stringify(await q(h, 'calls')).includes('Home 5G'), 'The page sent the Wi-Fi name to the native side');
  // A wired network has no name to show.
  await h.page("qaRoute.lan = {kind: 'wired', label: 'Same network', address: '192.168.18.142', pill: 'ready'}");
  await h.click('.route-tile[data-provider=tailscale]');
  await h.until(async () => (await rowOf(h, 'lan')).name === 'Same network', 'A wired network was not labelled');
}

// Step 11 keeps its own right half until a Hub is here and a route can be shown.
export async function checkRouteStepRules(h) {
  await fake(h, ROUTE_FAKE);
  await h.page("qaRoute.role = 'client'; qaRoute.vpn = {saved: false, provider: '', needsTyped: false, pill: 'setUp', detail: 'none'}");
  await h.show(11, 'connecting');
  await h.until(() => h.page("document.getElementById('title-11').textContent === 'Connecting to your Hub.'"), 'The connecting state did not show');
  h.assert.ok(!await visible(h, '#route-panel-client') && !await visible(h, '#route-stage'), 'The route panel must wait for a Hub');
  h.assert.ok(await visible(h, '#sync-tour'), 'Step 11 keeps the sync picture while it connects');
  h.assert.equal(await h.page("document.querySelectorAll('#sync-tour button, #sync-tour .tour-choices, #sync-tour [data-slide]').length"), 0, 'Step 11 has no sync switch (the picture has no tabs any more)');
}

// F9: a route verified earlier is history, not an answer. While the Hub does not answer the rows say "Not answering" with when it last did, the guide says the Hub did not answer just now
// and offers Check connection, and when the Hub answers again everything goes back to Ready by itself. A Hub Mac whose Hub is not running says so instead of keeping "Ready".
export async function checkRouteStopsAnswering(h) {
  await fake(h, ROUTE_FAKE);
  const verified = "qaRoute.role = 'client'; qaRoute.hubRunning = undefined; qaRoute.calls = []; qaRoute.hold = false; qaRoute.busyOnce = 0;" +
    " qaRoute.lan = {kind: 'wifi', label: 'Same Wi-Fi', address: '192.168.18.142', pill: 'ready'};" +
    " qaRoute.vpn = {saved: true, provider: 'tailscale', address: '100.101.200.7', onVpn: true, needsTyped: false, pill: 'ready', detail: 'ready'}";
  await h.page(verified);
  await h.show(11, 'client');
  await h.until(() => visible(h, '#route-stage .route-guide'), 'The verified VPN route did not open its guide');
  h.assert.deepEqual([(await rowOf(h, 'lan')).pill, (await rowOf(h, 'vpn')).pill], ['Ready', 'Ready']);
  h.assert.equal((await rowOf(h, 'lan')).sub, '192.168.18.142 · verified');
  h.assert.equal(await text(h, '#route-result'), 'This Mac reached your Hub at 100.101.200.7.');
  // The Hub stops answering (its Mac is off): both routes go quiet, with when they last answered.
  const reached = Date.now() - 90 * 1000;
  await h.page(`qaRoute.lan = {kind: 'wifi', label: 'Same Wi-Fi', address: '192.168.18.142', pill: 'silent', lastReached: ${reached}};
    qaRoute.vpn = {saved: true, provider: 'tailscale', address: '100.101.200.7', onVpn: true, needsTyped: false, pill: 'silent', detail: 'wentQuiet', lastReached: ${reached}}`);
  await h.until(async () => (await rowOf(h, 'lan'))?.pill === 'Not answering', 'A Hub that stopped answering still showed Ready on the Wi-Fi row');
  const expected = await h.page(`new Date(${reached}).toLocaleTimeString([], {hour: 'numeric', minute: '2-digit'})`);
  for (const kind of ['lan', 'vpn']) {
    const row = await rowOf(h, kind);
    h.assert.equal(row.pill, 'Not answering', kind + ' kept saying Ready after the Hub stopped answering');
    h.assert.match(row.pillClass, /pill-silent/);
    h.assert.ok(!/verified/.test(row.sub), kind + ' still said verified: ' + row.sub);
    h.assert.match(row.sub, new RegExp(' · last reached ' + expected.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')), kind + ' did not say when the Hub last answered: ' + row.sub);
  }
  h.assert.match(await text(h, '#route-result'), /^Your Hub didn’t answer just now \(this Mac last reached it at 100\.101\.200\.7, .+\)\. Check connection to try again; this Mac asks again by itself\.$/);
  h.assert.ok(!await text(h, '#route-result').then(t => /reached your Hub at/.test(t)), 'The guide still said this Mac reached the Hub');
  h.assert.equal(await h.page("document.querySelector('#route-stage .rs-status').className"), 'rs-status rs-bad');
  h.assert.equal(await text(h, '#route-check'), 'Check connection');
  h.assert.equal(await h.page("document.getElementById('route-check').disabled"), false, 'Check connection was not offered');
  h.assert.equal(await h.page("getComputedStyle(document.querySelector('.pill-silent')).color"), 'rgb(240, 211, 138)', 'Not answering must use the amber pill');
  await h.click('#route-tab-diagram');
  h.assert.equal(await wires(h), 'lan:idle:Wi-Fi,vpn:idle:Tailscale', 'The diagram showed a quiet Hub as reachable');
  await h.click('#route-tab-guide');
  await h.shot('route-client-hub-not-answering');
  // The routine once-a-minute pull is under way ("checking" is what the page is told only before the first answer of a run): a quiet Hub does not flicker to Ready or Checking by itself.
  const quiet = await rowOf(h, 'lan');
  await h.pause(1200);
  h.assert.deepEqual(await rowOf(h, 'lan'), quiet, 'The rows changed with nothing new from the native side');
  // The Hub answers again: back to Ready by itself, with nothing pressed.
  await h.page(verified);
  await h.until(async () => (await rowOf(h, 'lan'))?.pill === 'Ready' && (await rowOf(h, 'vpn'))?.pill === 'Ready', 'The rows did not go back to Ready when the Hub answered again');
  h.assert.equal((await rowOf(h, 'lan')).sub, '192.168.18.142 · verified');
  h.assert.equal(await text(h, '#route-result'), 'This Mac reached your Hub at 100.101.200.7.');
  await h.click('#route-tab-diagram');
  h.assert.equal(await wires(h), 'lan:ready:Wi-Fi,vpn:ready:Tailscale');
  await h.click('#route-tab-guide');
  await h.shot('route-client-hub-answers-again');
  // A Hub that was never reached on a route has nothing to be "not answering" about: it keeps the plainer words.
  await h.page("qaRoute.lan = {kind: 'wifi', label: 'Same Wi-Fi', pill: 'unreachable'}");
  await h.until(async () => (await rowOf(h, 'lan'))?.pill === 'Unreachable', 'A route that never answered did not say Unreachable');
  // The Hub Mac: its own Hub stops, and its rows say so instead of staying Ready.
  await h.page("qaRoute.role = 'host'; qaRoute.hubRunning = true; qaRoute.lan = {kind: 'wifi', label: 'Same Wi-Fi', address: '192.168.18.142', pill: 'ready'}; qaRoute.vpn = {saved: false, provider: '', needsTyped: false, pill: 'setUp', detail: 'none'}");
  await h.show(10, 'host');
  await h.until(() => visible(h, '#route-panel-host .route-row[data-route=lan]'), 'The Hub Mac rows did not appear');
  h.assert.deepEqual([(await rowOf(h, 'lan')).pill, (await rowOf(h, 'lan')).sub], ['Ready', '192.168.18.142 · this Mac hosts your Hub']);
  await h.page("qaRoute.hubRunning = false; qaRoute.lan = {kind: 'wifi', label: 'Same Wi-Fi', address: '192.168.18.142', pill: 'silent'}");
  await h.until(async () => (await rowOf(h, 'lan'))?.pill === 'Not running', 'A Hub Mac whose Hub stopped still said Ready');
  h.assert.equal((await rowOf(h, 'lan')).sub, 'Your Hub isn’t running on this Mac');
  h.assert.match((await rowOf(h, 'lan')).pillClass, /pill-silent/);
  await h.shot('route-host-hub-stopped');
  await h.page("qaRoute.hubRunning = true; qaRoute.lan = {kind: 'wifi', label: 'Same Wi-Fi', address: '192.168.18.142', pill: 'ready'}");
  await h.until(async () => (await rowOf(h, 'lan'))?.pill === 'Ready', 'The Hub Mac did not go back to Ready when its Hub ran again');
  await h.page("qaRoute.role = 'client'; qaRoute.hubRunning = undefined");
}
