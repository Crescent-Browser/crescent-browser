// Copyright 2026 Crescent Authors. MIT License.
// chrome://crescent-welcome. Every control maps to a real browser action in
// crescent/onboarding_ui.cc; options Crescent cannot honour are not shown.
// DOM is built with createElement/textContent (WebUI enforces Trusted Types).
(function () {
  'use strict';

  // --- chrome.send promise bridge (WebUIMessageHandler callbacks) ---
  let nextId = 0;
  const pending = new Map();
  window.cr = window.cr || {};
  window.cr.webUIResponse = (id, ok, value) => {
    const entry = pending.get(id);
    if (!entry) return;
    pending.delete(id);
    ok ? entry.resolve(value) : entry.reject(value);
  };
  const listeners = new Map();
  window.cr.webUIListenerCallback = (event, ...args) => listeners.get(event)?.(...args);
  function send(message, ...args) {
    if (!window.chrome || !chrome.send) return Promise.reject(new Error('Not running as chrome://crescent-welcome'));
    const id = `crescent-${++nextId}`;
    return new Promise((resolve, reject) => {
      pending.set(id, {resolve, reject});
      chrome.send(message, [id, ...args]);
    });
  }

  // --- element helpers ---
  const $ = id => document.getElementById(id);
  function el(tag, attrs = {}, ...children) {
    const node = document.createElement(tag);
    for (const [k, v] of Object.entries(attrs)) {
      if (v === undefined || v === null || v === false) continue;
      if (k === 'class') node.className = v;
      else if (k === 'text') node.textContent = v;
      else if (k === 'style') Object.assign(node.style, v);
      else node.setAttribute(k, v === true ? '' : String(v));
    }
    for (const child of children.flat()) if (child) node.append(child);
    return node;
  }

  // The steps, in the order a person meets them: Account (1), How will you use Crescent? (9), then (by the choice) Starting the Hub (13) and its Recovery Kit (10), Crescent Cloud
  // checkout (15), or joining the account's library (11); Set up Crescent (16); Import (2, 3, 4); Appearance (5), Favorites (6) and Privacy (7), the last real step. Finishing is not a
  // step: it plays "You're all set." over the window and closes it (playAllSet). 8 and 12 were the old last page and "Set up your other Mac"; they no longer exist.
  const TITLES = ['', 'Account', 'Import source', 'Review import', 'Import progress',
                  'Appearance', 'Favorites', 'Privacy', '', 'How will you use Crescent?',
                  'Recovery Kit', 'Existing Hub', '', 'Starting your Personal Hub',
                  'Bringing in your library', 'Crescent Cloud checkout', 'Set up Crescent'];
  const PROGRESS = [0, 6, 42, 48, 54, 66, 80, 94, 0, 24, 32, 32, 0, 28, 99, 30, 36];

  const state = {
    step: 1, server: null, sources: [], selected: new Set(), previews: [],
    progressTimer: 0, mode: 'spectrum',
    theme: 'prism', themeOptions: {}, themeTouched: false,
    route: 'local', lookOnly: false, importBack: 2, finishing: false,
    // Step 3's choices (owner, 2026-12-08: confirm once, on this page): the source Profiles left out (by preview token;
    // every Profile comes unless unticked) and the sources whose saved passwords come too.
    leftOut: new Set(), passwords: new Set(), autoNext: 0, movedOn: false,
    // Step 4's import run: the sheet each source opened in it (source id → the run id the page gave that sheet), what
    // the browser says became of each run (run id → {saved, closed}), the source Profiles seen importing in it, and
    // a count that tells a fresh run (Import pressed again) from an earlier one.
    runs: new Map(), outcomes: new Map(), seen: new Set(), runSet: 0, opening: false,
  };
  const root = document.documentElement;
  const frame = $('frame');
  const mark = window.CrescentPrism.mountMark($('mark'), () => state.mode,
    {glow: true, scale: 0.36, host: $('mark').parentElement,
      pointerArea: frame, tiltScale: 0.32, followTimeMs: 360});

  function applyMode(mode) {
    state.mode = mode === 'mono' ? 'mono' : 'spectrum';
    root.dataset.mode = state.mode;
    for (const b of document.querySelectorAll('#modes [data-mode]'))
      b.setAttribute('aria-checked', String(b.dataset.mode === state.mode));
    mark.redraw();
  }

  const sections = [...document.querySelectorAll('.step')];
  function show(step, {focus = true, load = true} = {}) {
    const nextStep = TITLES[step] ? step : 1;
    if (state.step === 9 && nextStep !== 9) stayOnHubChoices = false;
    const enteringLoader = state.step !== 13 && nextStep === 13;
    const leavingLoader = state.step === 13 && nextStep !== 13;
    if (state.step === 14 && nextStep !== 14) stopPull();
    if (state.step === 15 && nextStep !== 15) leaveCloudCheckout();
    // The plan chosen before signing in is kept, and checkout resumes after it; any other way on ends that.
    if (![1, 15].includes(nextStep)) cloud.resume = false;
    if (![1, 15].includes(nextStep)) cloud.auto = false;
    if ([1, 9].includes(nextStep)) state.afterChecklist = false;
    if (state.step === 1 && nextStep !== 1) {
      if (activeSocial && !activeSocial.cancelling) send('cancelSocialAuth').catch(() => {});
      activeSocial = null;
      emailOpen = false;
      setSocialMessage('');
      resetEmailForm();
    }
    if (state.step !== nextStep && [10, 11].includes(nextStep)) resetRoute();
    // Each visit to the Recovery Kit step starts with no file downloaded: Continue downloads the kit first.
    if (state.step !== nextStep && nextStep === 10) { kitFile = ''; kitFolder = ''; kitFileStatus = ''; }
    state.step = nextStep;
    for (const section of sections) section.hidden = Number(section.dataset.step) !== state.step;
    const progress = $('steps');
    progress.style.setProperty('--progress', PROGRESS[state.step] + '%');
    progress.setAttribute('aria-valuenow', PROGRESS[state.step]);
    progress.setAttribute('aria-valuetext', TITLES[state.step]);
    frame.setAttribute('aria-labelledby', `title-${state.step}`);
    frame.querySelector('.left').scrollTop = 0;
    window.scrollTo(0, 0);
    document.body.dataset.step = state.step;
    if (leavingLoader) resetHubStart();
    if (enteringLoader) armHubStartTimer();
    $('announce').textContent = TITLES[state.step];
    if (state.step !== 4) stopProgress();
    if (!accountSteps.has(state.step)) {
      clearTimeout(setupTimer);
      queuedSetup = null;
      showSetupPending('');
    }
    if (focus) $(`title-${state.step}`).focus({preventScroll: true});
    renderScene();
    renderRoute();
    if (load) enter[state.step]?.();
  }

  const enter = {
    1: updateSetup,
    2: loadSources,
    3: loadReview,
    4: startProgress,
    5: enterLook,
    6: loadFavorites,
    7: loadRules,
    9: enterHubChoices,
    10: updateSetup,
    11: updateSetup,
    13: updateSetup,
    14: enterPull,
    15: enterCloudCheckout,
    16: enterChecklist,
  };

  // The right half of the "How will you use Crescent?" page, of the joining pages and of checkout is one picture of how the devices sync. It follows what the left half shows or
  // points at, and never moves by itself (there is no carousel and no tab to press).
  const tour = $('sync-tour');
  const personalHubRoute = 'on the same Wi-Fi or through a personal VPN such as Tailscale.';
  const tourText = {
    single: ['This Mac only', 'Browse the web and organize your Spaces, pins and Today tabs on this Mac. You can add devices later in Settings.'],
    personal: ['Personal Hub', 'Your Mac hosts the Hub. Your other devices sync securely ' + personalHubRoute],
    // Before paying the picture says what it costs; once paid it does not.
    get cloud() {
      const paid = state.step === 16 || (state.step === 11 && setupHosted);
      return ['Crescent Cloud', 'We host your encrypted library, so your Mac can even be switched off.' +
        (paid ? '' : ` Paid, from ${money(cheapestMonthly())}/month.`)];
    },
  };
  const tourHostText = {
    this: ['This Mac hosts your Hub', 'Keep Crescent Browser open here. Your other devices can sync ' + personalHubRoute],
    other: ['Your other Mac hosts the Hub', 'Keep Crescent Browser open on the other Mac. This Mac can sync ' + personalHubRoute],
  };
  const tourReduced = matchMedia('(prefers-reduced-motion: reduce)');
  let tourHost, tourSlide, tourCount;

  function svg(tag, attrs) {
    const node = document.createElementNS('http://www.w3.org/2000/svg', tag);
    for (const [key, value] of Object.entries(attrs)) node.setAttribute(key, value);
    return node;
  }

  // The picture of the devices that sync: with `count` (the "How will you use Crescent?" page) that many devices around this Mac, or around a cloud; without it (joining and
  // checkout) the fixed drawing of a Hub and its devices. At most DRAWN_DEVICES devices are drawn; one place after them is a "+" when there are more.
  const DRAWN_DEVICES = 6;
  function drawTourNetwork(cloudHub, count) {
    const edges = $('tour-edges'), drawn = $('tour-devices');
    edges.replaceChildren();
    drawn.replaceChildren();
    const cx = 168, cy = 112;
    function device(x, y, icon, label, hub = false, more = false) {
      const side = hub ? 55 : 44;
      drawn.append(svg('rect', {x: x - side / 2, y: y - side / 2, width: side, height: side,
        rx: hub ? 15 : 12, class: hub ? 'tour-tile tour-hub' : 'tour-tile'}));
      if (more) {
        const plus = svg('text', {x, y: y + 7, class: 'tour-more'});
        plus.textContent = '+';
        drawn.append(plus);
      } else {
        drawn.append(svg('use', {href: '#tour-' + icon, x: x - 15, y: y - 15, width: 30, height: 30}));
      }
      // (Round a middle with many devices there is no room for a label that the locks and lines do not cross: the picture's caption names it instead.)
      if (!label || (count && hub)) return;
      const attrs = {x, y: hub ? y - side / 2 - 8 : y + side / 2 + 16};
      if (!count) attrs.id = 'tour-label-' + icon;
      const text = svg('text', attrs);
      text.textContent = label;
      drawn.append(text);
    }
    let peers;
    if (count) {
      // This Mac in the middle has the other devices around it; a cloud in the middle has all of them (this Mac too).
      const others = Math.max(1, cloudHub ? count : count - 1);
      const more = others > DRAWN_DEVICES || count >= DEVICES_MAX;  // "7 or more" always shows the "+"
      const shown = more ? DRAWN_DEVICES - 1 : others;
      const total = more ? DRAWN_DEVICES : shown;
      const icons = cloudHub ? ['notebook', 'phone', 'tablet', 'desktop', 'phone', 'tablet'] : ['phone', 'notebook', 'tablet', 'phone', 'desktop', 'tablet'];
      // Evenly round an ellipse, the same either side of the middle; a single other device sits beside it, not above.
      const turn = total === 1 ? Math.PI / 2 : total % 2 === 0 ? Math.PI / total : 0;
      peers = Array.from({length: total}, (_, i) => {
        const angle = -Math.PI / 2 + turn + i * 2 * Math.PI / total;
        return [Math.round(cx + 118 * Math.cos(angle)), Math.round(cy + 80 * Math.sin(angle)), icons[i], '', i >= shown];
      });
    } else {
      peers = (cloudHub
        ? [[46, 40, 'desktop', 'Desktop'], [290, 40, 'notebook', 'Laptop'],
           [46, 184, 'phone', 'Phone'], [290, 184, 'tablet', 'Tablet']]
        : [[46, 40, 'notebook', 'Laptop'], [290, 40, 'phone', 'Phone'], [168, 198, 'tablet', 'Tablet']]).map(peer => [...peer, false]);
    }
    for (const [i, [x, y, icon, label, more]] of peers.entries()) {
      const mx = (x + cx) / 2, my = (y + cy) / 2;
      edges.append(svg('line', {x1: x, y1: y, x2: cx, y2: cy}));
      const packet = svg('circle', {cx: x, cy: y, r: 3, class: 'tour-packet'});
      packet.style.setProperty('--dx', (cx - x) + 'px');
      packet.style.setProperty('--dy', (cy - y) + 'px');
      packet.style.animationDelay = (-0.7 * i) + 's';
      edges.append(packet, svg('circle', {cx: mx, cy: my, r: 9, class: 'tour-lock-bg'}),
        svg('use', {href: '#tour-lock', x: mx - 6, y: my - 6, width: 12, height: 12}));
      device(x, y, icon, label, false, more);
    }
    if (count) device(cx, cy, cloudHub ? 'cloud' : 'notebook', cloudHub ? 'Crescent Cloud' : 'This Mac', true);
    else device(cx, cy, cloudHub ? 'cloud' : 'desktop', cloudHub ? 'Cloud Hub' : 'Personal Hub', true);
  }

  // The Hub choice that says another Mac hosts the Hub shows that Mac on the right, like the steps that connect to it.
  const joiningChoice = () => ['oldHub', 'retireFailed'].includes(setupState);
  // Nothing on several devices can be set up from here: this account's Mac cannot host (noHubConflict), or this sign-in is not a computer's own (email and password: native 'computerSession').
  // The page then keeps only Just this Mac, the reason and Sign out, and the picture shows the one Mac.
  const devicesRefused = () => noHubConflict || setupState === 'computerSession';
  // The account's Hub is on this very Mac and its setup is finished (native 'initialized' is only ever a host's): Welcome was opened again on the Hub Mac.
  const hubHostHere = () => setupState === 'initialized';
  function defaultTourHost() {
    if (state.step === 11 && hubHostHere()) return 'this';
    return state.step === 11 || (state.step === 9 && joiningChoice()) ? 'other' : undefined;
  }

  // "How will you use Crescent?": 2 devices up to 7 or more (one more than the widest Crescent Cloud plan covers: past that nothing on the page changes), and what the two plans say
  // about them.
  const DEVICES_MIN = 2, DEVICES_MAX = 7;
  const deviceText = count => count >= DEVICES_MAX ? `${DEVICES_MAX} or more devices` : `${count} devices`;
  function countCaption(key, count) {
    const text = deviceText(count);
    return key === 'cloud'
      ? [`${text}, in step`, 'Crescent Cloud keeps your encrypted library, so your Mac can even be switched off.']
      : [`${text}, in step`, 'This Mac keeps your devices in sync. Keep Crescent open here; they sync on the same Wi\u2011Fi or through a personal VPN.'];
  }

  function displaySlide(key, host = defaultTourHost(), count = 0) {
    const [title, copy] = count ? countCaption(key, count) : (key === 'personal' && tourHostText[host]) || tourText[key];
    if (key === tourSlide && host === tourHost && count === tourCount && copy === $('tour-copy').textContent) return;
    if (key !== tourSlide || count !== tourCount) {
      const single = key === 'single';
      $('tour-laptop').hidden = !single;
      $('tour-network').toggleAttribute('hidden', single);
      if (single) mark.redraw();
      else drawTourNetwork(key === 'cloud', count);
    }
    tourSlide = key;
    tourHost = host;
    tourCount = count;
    if (key === 'personal' && !count) {
      $('tour-label-desktop').textContent = {this: 'This Mac · Hub', other: 'Other Mac · Hub'}[host] || 'Personal Hub';
      $('tour-label-notebook').textContent = host === 'other' ? 'This Mac' : 'Laptop';
    }
    $('tour-title').textContent = title;
    $('tour-copy').textContent = copy;
  }

  // What the picture shows on each step.
  function sceneForStep() {
    if (state.step === 9) {
      if (joiningChoice()) return {key: 'personal', host: 'other'};
      if (hubMode === 'resume') return {key: 'personal', host: 'this'};
      if (devicesRefused()) return {key: 'single'};
      // Pointing at (or focusing) a choice previews it; otherwise the picture follows the open choice.
      const pointed = [...useScenes.values()].at(-1) || (several.open ? 'free' : 'local');
      return pointed === 'local' ? {key: 'single'} : {key: pointed === 'cloud' ? 'cloud' : 'personal', count: several.count};
    }
    if (state.step === 15 || (state.step === 11 && setupHosted)) return {key: 'cloud'};
    const host = defaultTourHost();
    return {key: host ? 'personal' : 'single', host};
  }
  // Hover and keyboard focus on the left half's choices, the latest of each kind last: 'local', 'free' or 'cloud'.
  const useScenes = new Map();
  function previewOn(node, scene) {
    for (const [start, end] of [['focusin', 'focusout'], ['pointerenter', 'pointerleave']]) {
      node.addEventListener(start, () => {
        useScenes.delete(start);
        useScenes.set(start, scene);
        if (state.step === 9) renderScene();
      });
      node.addEventListener(end, () => {
        if (useScenes.get(start) !== scene) return;
        useScenes.delete(start);
        if (state.step === 9) renderScene();
      });
    }
  }

  // The first page's right side: the animated logo, then (after a click) three
  // short highlights. Nothing here moves focus away from the sign-in controls.
  const INTRO_INTERVAL_MS = 6000;
  const intro = $('intro');
  const introTour = $('intro-tour');
  const logoButton = $('logo-button');
  const introChoices = [...introTour.querySelectorAll('[data-intro]')];
  const introSlides = [...introTour.querySelectorAll('[data-intro-slide]')];
  let introInterval = INTRO_INTERVAL_MS, introState = 'logo', introIndex = 0;
  let introTimer = 0, introStopped = false;

  function showIntroSlide(index) {
    introIndex = index;
    introChoices.forEach((button, i) => button.setAttribute('aria-pressed', String(i === index)));
    introSlides.forEach((slide, i) => {
      slide.toggleAttribute('data-active', i === index);
      slide.toggleAttribute('data-past', i < index);
      slide.inert = i !== index;
    });
  }

  function introPaused() {
    const focused = document.activeElement;
    return intro.matches(':hover') || (introChoices.includes(focused) && focused.matches(':focus-visible'));
  }

  function scheduleIntro() {
    clearTimeout(introTimer);
    introTimer = 0;
    const running = state.step === 1 && introState === 'tour' && !introStopped &&
      !tourReduced.matches && !document.hidden && !introPaused();
    introTour.setAttribute('aria-live', running ? 'off' : 'polite');
    if (running) introTimer = setTimeout(() => {
      showIntroSlide((introIndex + 1) % introSlides.length);
      scheduleIntro();
    }, introInterval);
  }

  function startIntro() {
    if (introState !== 'logo') return;
    introState = 'starting';
    intro.dataset.state = 'starting';
    logoButton.setAttribute('aria-expanded', 'true');
    // The click also spins the logo; show the highlights once it has turned.
    setTimeout(() => {
      introState = 'tour';
      intro.dataset.state = 'tour';
      const refocus = document.activeElement === logoButton;
      renderScene();
      if (refocus) introTour.focus({preventScroll: true});
    }, tourReduced.matches ? 0 : 650);
  }

  logoButton.addEventListener('click', startIntro);
  introChoices.forEach((button, i) => button.addEventListener('click', () => {
    introStopped = true;  // choosing a highlight ends the automatic rotation for good
    showIntroSlide(i);
    scheduleIntro();
  }));
  for (const event of ['pointerenter', 'pointerleave', 'focusin', 'focusout'])
    intro.addEventListener(event, () => setTimeout(scheduleIntro));
  tourReduced.addEventListener('change', scheduleIntro);
  document.addEventListener('visibilitychange', scheduleIntro);

  let tourHostShown = false, tourHostedShown = false;
  function renderScene() {
    tourHostShown = hubHostHere();
    tourHostedShown = setupHosted;
    const preview = [5, 6].includes(state.step);
    const routeStage = routeStageShown();
    const sticker = routeStage ? undefined : {
      2: ['⌑', 'Bring your library'],
      3: ['⌑', 'Bring your library'],
      4: ['⌑', 'Bring your library'],
      7: ['◈', 'Private by default'],
      10: ['✧', 'Recovery Kit'],
    }[state.step];
    const showTour = [9, 15].includes(state.step) || (state.step === 11 && !routeStage);
    const showIntro = state.step === 1;
    const introOpen = showIntro && introState === 'tour';
    intro.hidden = !showIntro;
    logoButton.hidden = introOpen;
    $('logo-hint').hidden = introOpen;
    introTour.hidden = !introOpen;
    tour.hidden = !showTour;
    const canvas = $('mark');
    if (showTour) {
      $('tour-screen').append(canvas);
      const scene = sceneForStep();
      displaySlide(scene.key, scene.host, scene.count);
    } else if ($('tour-screen').contains(canvas)) {
      tour.before(canvas);
    }
    renderPricing();
    $('sidebar-study').hidden = !preview;
    $('import-previews').hidden = state.step !== 2;
    $('hub-reused-note').hidden = !(hubReusedNote && state.step === 2);
    if (state.step !== 2) { importHover = importFocus = ''; showImportPreview(); }
    $('scene-note').hidden = !sticker;
    $('route-stage').hidden = !routeStage;
    $('showcase').hidden = state.step !== 16;
    $('mark').hidden = preview || !!sticker || introOpen || routeStage || state.step === 16;
    scheduleIntro();
    if (sticker) {
      $('scene-symbol').textContent = sticker[0];
      $('scene-title').textContent = sticker[1];
    }
    if (!preview && !sticker) mark.redraw();
  }

  function back() {
    if (state.finishing || savingFavorites || state.lookOnly) return;
    // Whether Favorites comes before Privacy may have changed since (an import finishing, a layout being written).
    if (state.step === 7) return void backFromPrivacy();
    // A payment that is open, waiting or done is not left with Escape.
    if (state.step === 15) return ['opening', 'waiting'].includes(cloudFlow.phase) ? undefined : void show(9);
    if (state.step === 16) {
      if (cloudCommitted()) return;
      cloudSetup.letGo = true;
      cloudSetup.token++;
      clearTimeout(cloudSetup.timer);
      return void show(checklist.back || 9);
    }
    if (state.step === 10) {
      if (activeSetup?.control) return;
      queuedSetup = null;
      // Page 2, with the Hub setup still held: Just this Mac gives it back, and the Self-host card goes on to this step again (no new claim).
      stayOnHubChoices = true;
      show(9);
      return;
    }
    // (Step 9 has no Back: a signed-in person has nothing to go back to on the account step, which would only send them on again.)
    const previous = {
      2: state.afterChecklist ? 16 : state.route === 'host' ? 10 : 9,
      3: 2,
      4: 3,
      5: state.route === 'client' ? 11 : state.importBack,
      6: 5,
    }[state.step];
    if (previous) show(previous);
  }

  const importChosen = () => state.server?.importAvailable && state.selected.size > 0;
  const selectedIds = () => state.sources.map(source => source.id).filter(id => state.selected.has(id));
  function afterImport(from) {
    state.importBack = from;
    // Leaving the progress step, by Continue or by itself, ends this import's automatic moves: coming Back stays.
    if (from === 4) { state.movedOn = true; clearTimeout(state.autoNext); state.autoNext = 0; }
    show(5);
  }

  // --- step 2: sources ---
  let sourceDetection;
  function detectSources() {
    if (!state.server?.importAvailable) return Promise.resolve([]);
    // Detection checks local folders. Import parsing starts only from Review.
    return sourceDetection ||= send('detectSources').then(sources => {
      if (!sources.length) sourceDetection = undefined;
      return sources;
    }, () => {
      sourceDetection = undefined;
      return [];
    });
  }
  // The browsers are searched for on this Mac; only the ones found there can be chosen (the others stay in the list, greyed out, as "Not on this Mac").
  async function loadSources() {
    const available = !!state.server?.importAvailable;
    $('import-unavailable').hidden = available;
    $('import-lede').hidden = !available;
    $('skip-import').hidden = !available;
    $('sources-status').hidden = !available;
    $('sources-continue').textContent = available ? 'Review import' : 'Continue';
    $('sources-continue').disabled = available;
    if (!available) return;
    $('sources-status').textContent = 'Looking for browsers on this Mac…';
    const sources = await detectSources();
    if (state.step !== 2) return;
    if (!state.sources.length) {
      state.sources = sources;
      for (const source of sources) if (source.found) state.selected.add(source.id);
    }
    renderSources();
  }
  // The marks of the browsers the import step lists (brands/, provenance in PROVENANCE.json). A source without a `logo` (Dia and Comet: their app icons are not redistributable)
  // keeps its lettered badge.
  // `brand` is the colour its option and the right half take on while it is hovered or focused: each brand's own, not the table's tile colour.
  const IMPORT_BRANDS = {
    arc: {logo: 'arc.svg', brand: '#ff5a7d'},
    chrome: {logo: 'chrome.svg', brand: '#4285f4'},
    dia: {brand: '#fccb31'},
    edge: {logo: 'edge.svg', brand: '#0078d4'},
    'edge-beta': {logo: 'edge.svg', brand: '#0078d4'},
    'edge-dev': {logo: 'edge.svg', brand: '#0078d4'},
    'edge-canary': {logo: 'edge.svg', brand: '#0078d4'},
    comet: {brand: '#2ec4d6'},
    zen: {logo: 'zen.svg', brand: '#f76f53'},
    firefox: {logo: 'firefox.svg', brand: '#ff7139'},
  };
  const brandOf = s => IMPORT_BRANDS[s.id]?.brand || s.color || '#7c5cff';
  // What this browser really brings, from the importer's own table (import_sources.h `brings`, sent by detectSources), never a hand-written claim.
  const bringsLine = s => s.brings ? `Bring your ${s.brings}.` : `Bring your ${(s.tags || []).join(', ').toLowerCase()}.`;

  let importHover = '', importFocus = '';
  function showImportPreview() {
    const id = importHover || importFocus;
    frame.querySelector('.right').dataset.importPreview = id;
    for (const layer of $('import-previews').children) layer.toggleAttribute('data-active', layer.dataset.source === id);
  }

  function renderSources() {
    // Browsers found on this Mac come first; each known browser is one icon, and the ones not on this Mac cannot be chosen.
    const sources = [...state.sources.filter(s => s.found), ...state.sources.filter(s => !s.found)];
    const found = sources.filter(source => source.found);
    const nothing = !found.length;
    $('sources-status').textContent = nothing ? 'No other browser was found on this Mac. Start fresh to carry on.'
      : `Found ${plural(found.length, 'browser', 'browsers')} on this Mac. Review import brings ${found.length === 1 ? 'it' : 'them'} over; Start fresh skips this.`;
    // With nothing to bring over, Start fresh is the way on (and what Enter does).
    $('sources-continue').hidden = nothing;
    $('sources-continue').disabled = !importChosen();
    $('skip-import').classList.toggle('btn-primary', nothing);
    $('skip-import').classList.toggle('btn-ghost', !nothing);
    $('skip-import').toggleAttribute('data-primary', nothing);
    importHover = importFocus = '';
    $('sources').replaceChildren(...sources.map(s => {
      const on = s.found && state.selected.has(s.id);
      const mark = IMPORT_BRANDS[s.id]?.logo;
      const logo = mark
        ? el('span', {class: 'logo logo-brand', 'aria-hidden': 'true'}, el('img', {src: mark, alt: ''}))
        : el('span', {class: 'logo', style: {background: s.color}, text: s.letter, 'aria-hidden': 'true'});
      const card = el('button', {type: 'button', class: 'optcard cut source-tile', role: 'checkbox', 'aria-checked': String(on), 'data-source': s.id,
                                 'data-found': String(!!s.found), disabled: !s.found,
                                 'aria-label': s.found ? `${s.name}, found on this Mac` : `${s.name}, not on this Mac`,
                                 'aria-describedby': `source-brings-${s.id}`},
        el('span', {class: 'src'}, logo,
          el('span', {class: 'src-text'}, el('span', {text: s.name}),
            s.found ? null : el('span', {class: 'badge badge-missing', text: 'Not on this Mac'}))),
        s.found ? el('span', {class: 'mark-dot', 'aria-hidden': 'true'}) : null,
        el('span', {class: 'sr-only', id: `source-brings-${s.id}`, text: bringsLine(s)}));
      card.style.setProperty('--brand', brandOf(s));
      card.addEventListener('click', () => {
        state.selected.has(s.id) ? state.selected.delete(s.id) : state.selected.add(s.id);
        card.setAttribute('aria-checked', String(state.selected.has(s.id)));
        state.previews = [];
        $('sources-continue').disabled = !importChosen();
      });
      return card;
    }));
    // The right half: one layer per browser found, cross-faded in while its option is hovered or has keyboard focus.
    $('import-previews').replaceChildren(...found.map(s => {
      const mark = IMPORT_BRANDS[s.id]?.logo;
      const layer = el('div', {class: 'import-preview', 'data-source': s.id},
        el('span', {class: 'import-hero'}, mark
          ? el('img', {src: mark, alt: ''})
          : el('span', {class: 'import-letter', text: s.letter})),
        el('h3', {text: s.name}),
        el('p', {class: 'import-line', text: bringsLine(s)}),
        s.leftOut ? el('p', {class: 'import-left', text: s.leftOut}) : null);
      layer.style.setProperty('--brand', brandOf(s));
      return layer;
    }));
    showImportPreview();
  }
  // Hover and keyboard focus both preview; hovering wins, and leaving the whole grid (not a gap between two options) goes back to the default card.
  const sourceGrid = $('sources');
  sourceGrid.addEventListener('pointerover', event => {
    const card = event.target.closest?.('[data-source][data-found="true"]');
    if (card && importHover !== card.dataset.source) { importHover = card.dataset.source; showImportPreview(); }
  });
  sourceGrid.addEventListener('pointerleave', () => { importHover = ''; showImportPreview(); });
  sourceGrid.addEventListener('focusin', event => {
    const card = event.target.closest?.('[data-source]');
    importFocus = card?.matches(':focus-visible') ? card.dataset.source : '';
    showImportPreview();
  });
  sourceGrid.addEventListener('focusout', () => { importFocus = ''; showImportPreview(); });

  // --- step 3: review per Profile ---
  async function loadReview() {
    const review = $('review');
    const start = $('start-import');
    start.disabled = true;
    // Only browsers found on this Mac can be chosen on the step before.
    const ids = selectedIds();
    // Browsers that keep their files encrypted: macOS asks before Crescent can read them.
    const keys = ids.map(id => state.sources.find(s => s.id === id)).filter(s => s.keychainNote);
    review.replaceChildren(el('p', {class: 'muted', text: 'Reading your browsers…'}),
      ...keys.map(s => el('p', {class: 'small muted', text: s.keychainNote})));
    state.previews = ids.length ? await send('previewSources', ids).catch(() => []) : [];
    const cards = [];
    let profiles = 0;
    for (const id of ids) {
      const source = state.sources.find(s => s.id === id);
      const preview = state.previews.find(p => p.id === id);
      const card = el('div', {class: 'card cut'});
      card.append(el('div', {class: 'row'}, el('b', {text: source.name}),
        el('span', {class: 'small muted', text: preview?.profiles ? `${preview.profiles.length} Profile${preview.profiles.length === 1 ? '' : 's'}` : ''})));
      if (preview?.error) {
        card.append(el('p', {class: 'error', text: preview.error}));
      } else if (preview?.profiles) {
        for (const p of preview.profiles) {
          profiles++;
          const parts = [];
          if (p.spaces) parts.push(`${p.spaces} Space${p.spaces === 1 ? '' : 's'}`);
          parts.push(`${p.items} item${p.items === 1 ? '' : 's'}`);
          if (p.extensions) parts.push(`${p.extensions} extension${p.extensions === 1 ? '' : 's'}`);
          if (p.issues) parts.push(`${p.issues} to review`);
          if (p.locked) parts.push('encrypted bookmarks or tabs not read');
          else if (p.olderCopy) parts.push('older copy of encrypted bookmarks or tabs');
          const box = el('input', {type: 'checkbox', 'data-token': p.token});
          box.checked = !state.leftOut.has(p.token);
          box.addEventListener('change', () => { box.checked ? state.leftOut.delete(p.token) : state.leftOut.add(p.token); updateStartImport(); });
          card.append(el('label', {class: 'profile-row choose'}, el('span', {class: 'pick'}, box, el('span', {text: p.name})),
            el('span', {class: 'muted', text: parts.join(' · ')})));
        }
        if (source.passwordsItem) {
          const box = el('input', {type: 'checkbox', 'data-passwords': id});
          box.checked = state.passwords.has(id);
          box.addEventListener('change', () => { box.checked ? state.passwords.add(id) : state.passwords.delete(id); });
          card.append(el('label', {class: 'profile-row choose passwords'}, el('span', {class: 'pick'}, box,
            el('span', {text: `Also import saved passwords. macOS will ask to let Crescent use “${source.passwordsItem}”.`}))));
        }
        if (preview.encryptedNote) card.append(el('p', {class: 'small muted', text: preview.encryptedNote}));
      }
      card.append(el('div', {}, ...(source.tags || []).map(t => el('span', {class: 'tag', text: t}))));
      if (source.leftOut) card.append(el('p', {class: 'small muted', text: source.leftOut}));
      cards.push(card);
    }
    review.replaceChildren(...cards);
    const names = ids.map(id => state.sources.find(s => s.id === id).name);
    $('review-eyebrow').textContent = `${names.join(' · ')}${profiles ? ` · ${profiles} Profile${profiles === 1 ? '' : 's'}` : ''}`;
    start.disabled = ids.length === 0;
    updateStartImport();
  }
  // The Profiles step 3 still has ticked, per source (a source with no preview, such as one whose files could not be read,
  // has none: the person chooses in its sheet).
  const chosenTokens = id => (state.previews.find(p => p.id === id)?.profiles || []).map(p => p.token).filter(t => !state.leftOut.has(t));
  function updateStartImport() {
    const start = $('start-import');
    const ids = selectedIds();
    const previewed = ids.filter(id => state.previews.find(p => p.id === id)?.profiles?.length);
    const count = previewed.reduce((sum, id) => sum + chosenTokens(id).length, 0);
    start.textContent = count ? `Import ${count} Profile${count === 1 ? '' : 's'}` : previewed.length ? 'Choose a Profile to import' : 'Open the import sheet';
    // Every previewed Profile unticked and nothing else to open: there is nothing to import.
    start.disabled = !ids.length || (!count && previewed.length === ids.length);
  }
  // The sources to import, in order: a previewed one only when some of its Profiles are still ticked.
  const importIds = () => selectedIds().filter(id => !state.previews.find(p => p.id === id)?.profiles?.length || chosenTokens(id).length);
  async function startImport() {
    const first = importIds()[0];
    if (!first) return afterImport(2);
    // A fresh run: what earlier runs on this page opened or saved counts for nothing here.
    state.movedOn = false;
    clearTimeout(state.autoNext); state.autoNext = 0;
    state.runSet++; state.runs.clear(); state.outcomes.clear(); state.seen.clear(); state.opening = false;
    $('start-import').disabled = true;
    await openSheet(first);
    if (state.step === 3) show(4);
  }
  // Opens `id`'s sheet under a new run id. The browser records what becomes of that sheet under it (saved when its
  // import is saved, closed when the sheet is gone), with or without the page's choices: a source with no preview
  // is chosen in its sheet and still counts once that sheet saved and closed.
  async function openSheet(id) {
    const tokens = chosenTokens(id);
    const runSet = state.runSet;
    state.opening = true;
    // With the page's choices the sheet starts at once and closes itself when the import is saved. The browser
    // refuses a run id it has seen before ('run-taken', nothing opened): ask again under a new one.
    let run, status = 'run-taken';
    for (let tries = 0; status === 'run-taken' && tries < 3; tries++) {
      run = crypto.randomUUID();
      status = await send('openImport', id, run, tokens, state.passwords.has(id)).catch(() => 'unavailable');
    }
    if (runSet !== state.runSet) return status;
    state.opening = false;
    // Only a sheet opened for this source counts: 'already-open' is another source's, still on screen.
    if (status === 'opened') {
      state.runs.set(id, run);
      for (const t of tokens) state.seen.delete(t);
    }
    $('progress-lede').textContent = status === 'unavailable'
      ? 'The import sheet is not available in this build.'
      : tokens.length ? 'Importing what you chose. Extensions are restored separately, so you approve each install yourself.'
      : 'Confirm the import in the sheet. Extensions are restored separately, so you approve each install yourself.';
    return status;
  }

  // --- step 4: progress ---
  function tokens() { return state.previews.flatMap(p => (p.profiles || []).map(x => x.token)).filter(t => !state.leftOut.has(t)); }
  function stopProgress() { clearInterval(state.progressTimer); state.progressTimer = 0; }
  function startProgress() {
    renderProgress([]);
    stopProgress();
    const poll = async () => {
      const runSet = state.runSet, runs = [...state.runs.values()];
      const [progress, outcomes, sheetOpen] = await Promise.all([
        send('getImportProgress', tokens()).catch(() => []),
        runs.length ? send('importRuns', runs).catch(() => []) : [],
        runs.length ? send('importSheetOpen').catch(() => true) : true]);
      if (state.step !== 4 || runSet !== state.runSet) return;
      for (const outcome of outcomes) if (outcome.known) state.outcomes.set(outcome.run, outcome);
      for (const entry of progress) if (entry.state === 'working' || entry.state === 'saving') state.seen.add(entry.token);
      renderProgress(progress);
      continueImports(sheetOpen);
    };
    poll();
    state.progressTimer = setInterval(poll, 1000);
  }
  // What became of `id`'s sheet in this run, from the browser (never from the importer journal: a Profile imported on
  // an earlier day reads as imported there before this run has done anything).
  const outcomeOf = id => state.runs.has(id) ? state.outcomes.get(state.runs.get(id)) : undefined;
  // Its sheet saved an import from the browser the page asked for (the sheet keeps that browser; this also checks
  // the browser's own record of where the import came from).
  const runSaved = id => !!outcomeOf(id)?.saved && outcomeOf(id).source === id;
  // Done in this run: its sheet saved an import and has closed again (by itself once saved, or by the person after
  // reading its summary).
  const runDone = id => runSaved(id) && !!outcomeOf(id)?.closed;
  // Its sheet closed without saving an import of this source: nothing more happens for it by itself; it offers its
  // sheet again.
  const runStopped = id => !!outcomeOf(id)?.closed && !runSaved(id);
  // One sheet at a time: when every sheet this run opened has closed, the next source chosen opens by itself; when
  // every source is done, the page moves on after a moment to read the ticks (once per import). Neither happens once
  // the person has left this step.
  function continueImports(sheetOpen) {
    if (state.movedOn || state.step !== 4 || state.opening) return;
    const ids = importIds();
    if (!ids.length || !state.runs.size) return;
    const next = ids.find(id => !state.runs.has(id));
    if (next) {
      if (!sheetOpen && ids.filter(id => state.runs.has(id)).every(id => outcomeOf(id)?.closed)) openSheet(next);
      return;
    }
    if (ids.every(runDone) && !state.autoNext) {
      const runSet = state.runSet;
      state.autoNext = setTimeout(() => {
        state.autoNext = 0;
        if (state.step === 4 && !state.movedOn && runSet === state.runSet) afterImport(4);
      }, 1200);
    }
  }
  function renderProgress(progress) {
    const cards = [];
    for (const id of importIds()) {
      const source = state.sources.find(s => s.id === id);
      const preview = state.previews.find(p => p.id === id);
      const list = (preview?.profiles || []).filter(p => !state.leftOut.has(p.token));
      const sent = state.runs.has(id), saved = runSaved(id), finished = runDone(id), stopped = runStopped(id);
      // A Profile counts as imported once this run imported it: seen importing, or its sheet saved.
      const importedNow = p => progress.find(x => x.token === p.token)?.state === 'imported' && (saved || state.seen.has(p.token));
      const done = list.filter(importedNow).length;
      const card = el('div', {class: 'card cut'});
      const nothingImported = !saved && outcomeOf(id)?.source === id;
      const status = nothingImported ? 'Nothing imported'
          : stopped ? 'Closed without importing'
          : finished ? 'Imported ✓'
          : !sent ? 'Waiting'
          : !list.length ? (saved ? 'Imported' : 'In the import sheet')
          : `${done} of ${list.length} Profiles`;
      card.append(el('div', {class: 'row'}, el('span', {text: source.name}), el('span', {class: finished ? 'small ok' : 'small muted', text: status})));
      for (const p of list) {
        const entry = progress.find(x => x.token === p.token);
        const label = importedNow(p) ? `✓ ${entry.profile || p.name}`
            : entry?.state === 'working' ? `${entry.step}…` : entry?.state === 'saving' ? 'Saving…' : 'Pending';
        card.append(el('div', {class: 'profile-row'}, el('span', {text: p.name}), el('span', {class: importedNow(p) ? 'ok' : 'muted', text: label})));
      }
      // Finished Profiles count whole; the one the sheet is on counts by its
      // step. While the sheet reads the source (no step yet) the bar animates.
      const working = list.map(p => progress.find(x => x.token === p.token)).filter(x => x?.state === 'working');
      const partial = working.reduce((sum, x) => sum + Math.max(0, x.fraction || 0), 0);
      const share = finished ? 1 : list.length ? (done + partial) / list.length : 0;
      const busy = sent && !saved && !stopped && !nothingImported && !working.length;
      const bar = el('div', {class: busy ? 'progress busy' : 'progress', role: 'progressbar', 'aria-label': `${source.name} import`,
                             'aria-valuemin': 0, 'aria-valuemax': 100, 'aria-valuenow': Math.round(100 * share),
                             'aria-valuetext': working.length ? `${working[0].step}, ${Math.round(100 * share)}%` : `${done} of ${list.length} Profiles`},
                     el('i', {style: {width: `${busy ? 30 : Math.max(2, Math.round(100 * share))}%`}}));
      card.append(bar);
      if (!sent || stopped) {
        const open = el('button', {class: 'btn btn-ghost cut', text: `${stopped ? 'Open import sheet again' : 'Open import sheet'} for ${source.name}`,
                                   style: {marginTop: '10px'}});
        open.addEventListener('click', async () => { await openSheet(id); startProgress(); });
        card.append(open);
      }
      cards.push(card);
    }
    $('progress').replaceChildren(...cards);
  }

  // --- step 5: look ---
  async function chooseMode(mode) {
    applyMode(mode);
    state.server = await send('setMode', mode).catch(() => state.server);
    if (state.server) applyMode(state.server.mode);
    renderLook();
  }
  // The last layout write, so routing can wait for it (settleFavorites): the preview changes at
  // once, but where Continue goes is read from the layout the browser has.
  let layoutWrite = Promise.resolve();
  async function chooseLayout(layout) {
    // The preview answers at once; the native reply then confirms it.
    $('look-window').dataset.layout = layout;
    const write = layoutWrite = send('setLayout', layout).catch(() => null).then(server => {
      if (server) state.server = server;
    });
    await write;
    renderLayout();
  }
  function renderLayout() {
    const layout = state.server?.layout || 'sidebar';
    for (const b of document.querySelectorAll('[data-layout]')) {
      b.setAttribute('aria-checked', String(b.dataset.layout === layout));
      b.disabled = !state.server?.layoutAvailable;
    }
    for (const b of document.querySelectorAll('#modes [data-mode]')) b.disabled = state.server && !state.server.modeWritable;
    // settings.toml sets the mode for every Profile: say so under the buttons it disables.
    const modeNote = $('mode-note');
    modeNote.textContent = state.server?.modeNote || '';
    modeNote.hidden = !state.server?.modeNote;
    renderLook();
  }

  // Pixel and Aurora use the same persisted presets as the native Space editor.
  const starts = [
    {id: 'pixel', name: 'Pixel', badge: 'Popular', theme: 'eclipse', preset: 'pixel', image: 'pixel.png', sub: 'Dark screen, cursor green'},
    {id: 'aurora', name: 'Aurora', theme: 'afterglow', preset: 'aurora', image: 'aurora.png', sub: 'Sea glass and violet'},
    {id: 'prism', name: 'Prism', theme: 'prism', sub: 'Quiet colour wash'},
    {id: 'afterglow', name: 'Afterglow', theme: 'afterglow', sub: 'Soft Space gradients'},
    {id: 'meridian', name: 'Meridian', theme: 'meridian', sub: 'Tinted glass'},
  ];
  function currentStart() {
    const preset = state.themeOptions[state.theme]?.preset;
    return starts.find(item => item.theme === state.theme && item.preset === preset) ||
           starts.find(item => item.theme === state.theme && !item.preset);
  }
  function renderThemes() {
    const writable = state.server?.themeWritable !== false;
    const selected = currentStart();
    if (!$('themes').children.length) {
      for (const item of starts) {
        const sample = item.image ? el('img', {src: item.image, alt: ''}) :
            el('i', {class: 'sample sample-' + item.id, 'aria-hidden': 'true'});
        $('themes').append(el('button', {class: 'optcard cut', role: 'radio', 'data-theme': item.id},
            sample, el('span', {}, item.name, item.badge && el('span', {class: 'aside', text: ` (${item.badge})`}),
                el('span', {class: 'sub', text: item.sub}))));
      }
    }
    for (const b of $('themes').children) {
      b.setAttribute('aria-checked', String(b.dataset.theme === selected?.id));
      b.disabled = !writable;
    }
    const art = $('look-icon');
    art.hidden = !selected?.image;
    if (selected?.image) art.src = selected.image;
    $('modes').hidden = state.theme !== 'prism';
    $('edit-theme').disabled = !writable;
    renderLook();
  }

  // --- the Appearance preview ---
  // A miniature of the window drawn from the colours the browser itself
  // resolved for this Profile (onboarding_ui.cc State().preview), so a theme,
  // Spectrum or Mono, a custom Space colour and the tab layout all show as they
  // will look. Older builds send fewer colours; the rest are derived from them.
  const LOOK_NAMES = {prism: 'Prism', afterglow: 'Afterglow', lumen: 'Lumen', eclipse: 'Eclipse', meridian: 'Meridian'};
  const hexParts = hex => [1, 3, 5].map(i => parseInt(hex.slice(i, i + 2), 16));
  function mixHex(a, b, t) {
    const [x, y] = [hexParts(a), hexParts(b)];
    return '#' + x.map((v, i) => Math.round(v * (1 - t) + y[i] * t).toString(16).padStart(2, '0')).join('');
  }
  function lookTokens() {
    const p = state.server?.preview || {};
    const theme = p.theme || state.theme;
    const top = p.top || '#433454';
    const bottom = p.bottom || top;
    const mid = p.middle || '';  // a third stop, only where the look has one
    const text = p.text || '#f3e6fa';
    const dark = p.dark ?? theme !== 'lumen';
    const frame = p.frame || bottom;
    const base = dark ? '#ffffff' : '#000000';
    const glow = p.glow && p.glowAlpha ? `rgb(${hexParts(p.glow).join(' ')} / ${(p.glowAlpha / 255).toFixed(3)})` : 'transparent';
    return {
      theme, dark, top, mid, bottom, text, frame, accent: p.accent || '#8b6cff', glow,
      fill: p.fill || 'gradient',
      texture: p.texture || 'theme',
      toolbarStyle: p.toolbarStyle || (theme === 'afterglow' ? 'hidden' : theme === 'meridian' ? 'title' : 'standard'),
      toolbar: p.toolbar || frame,
      omnibox: p.omnibox || mixHex(frame, base, .1),
      dim: p.textDim || mixHex(top, text, .6),
      icon: p.icon || mixHex(top, text, .75),
      separator: p.separator || mixHex(top, base, .1),
      selected: p.selected || mixHex(top, base, .14),
      ink: p.ink || text,
      hover: p.hover || mixHex(top, base, .07),
      bar: p.pageBar || mixHex(frame, base, .1),
      barText: p.pageBarText || text,
      grain: Math.min(1, (p.grain || 0) / 255),
      inset: p.inset ?? 8, radius: p.radius ?? 12,
    };
  }
  function renderLook() {
    const win = $('look-window');
    if (!win) return;
    const t = lookTokens();
    const layout = state.server?.layout || 'sidebar';
    const vars = {
      top: t.top, mid: t.mid, bottom: t.bottom, text: t.text, dim: t.dim, icon: t.icon, sep: t.separator,
      sel: t.selected, 'sel-ink': t.ink, hover: t.hover, accent: t.accent, frame: t.frame,
      toolbar: t.toolbar, omni: t.omnibox, bar: t.bar, 'bar-text': t.barText, glow: t.glow,
      grain: t.grain, fx: t.dark ? '255 255 255' : '0 0 0',
      // The real window's inset and radius, at the preview's smaller scale.
      inset: Math.round(t.inset * .6) + 'px', radius: Math.round(t.radius * .75) + 'px',
    };
    for (const [key, value] of Object.entries(vars)) win.style.setProperty('--lk-' + key, String(value));
    win.toggleAttribute('data-middle', Boolean(t.mid));
    Object.assign(win.dataset, {layout, theme: t.theme, dark: String(t.dark), fill: t.fill, texture: t.texture, toolbar: t.toolbarStyle});
    const name = currentStart()?.name || state.server?.themeName || LOOK_NAMES[t.theme] || 'Theme';
    const colour = t.theme === 'prism' ? (state.mode === 'mono' ? ' · Mono' : ' · Spectrum') : '';
    const where = layout === 'top' ? 'Tabs on top' : 'Sidebar';
    $('look-caption').textContent = `${name}${colour} · ${where}`;
    $('look-stage').setAttribute('aria-label',
      `Preview of the browser window: ${name} theme${colour ? ', ' + colour.slice(3) : ''}, ${layout === 'top' ? 'tabs along the top' : 'tabs in a sidebar'}`);
    fitLook();
  }
  // The window is drawn at 380x250 and scaled to the pane it sits in.
  function fitLook() {
    const stage = $('look-stage');
    const width = stage.clientWidth;
    if (!width) return;
    $('look-window').style.transform = `scale(${(width / 380).toFixed(4)})`;
  }
  if (window.ResizeObserver) new ResizeObserver(fitLook).observe($('look-stage'));
  function readTheme(server) {
    if (!server) return;
    state.server = server;
    state.theme = server.theme;
    state.themeOptions = server.themeOptions;
    renderThemes();
  }
  async function saveTheme(id) {
    const item = starts.find(choice => choice.id === id);
    if (!item) return;
    state.themeTouched = true;
    const options = {...state.themeOptions[item.theme]};
    if (item.preset || starts.some(choice => choice.preset && choice.preset === options.preset)) {
      delete options.custom1;
      delete options.custom2;
      delete options.custom3;
      options.preset = item.preset || '';
    }
    readTheme(await send('setTheme', item.theme, options).catch(() => null));
  }
  // The editor changes the Profile's look as you drag, so the preview follows it
  // while the popover is open instead of waiting for Done.
  let editingTheme = false;
  $('edit-theme').addEventListener('click', async () => {
    if (editingTheme) return;
    editingTheme = true;
    state.themeTouched = true;
    let polling = false;
    const follow = setInterval(async () => {
      if (polling) return;
      polling = true;
      const appearance = await send('getAppearance').catch(() => null);
      polling = false;
      if (editingTheme && appearance) readTheme({...state.server, ...appearance});
    }, 300);
    try {
      readTheme(await send('editTheme').catch(() => null));
    } finally {
      editingTheme = false;
      clearInterval(follow);
    }
  });
  // Arriving from an Arc import preselects Afterglow; from Dia, Meridian.
  function enterLook() {
    renderThemes();
    renderFavorites();
    const ids = selectedIds();
    const pick = ids.includes('arc') ? 'afterglow' : ids.includes('dia') ? 'meridian' : null;
    if (pick && !state.themeTouched && state.theme === 'prism') {
      saveTheme(pick);
      $('theme-note').textContent = `${starts.find(item => item.id === pick).name} is preselected because you are bringing your ${pick === 'afterglow' ? 'Arc' : 'Dia'} setup. Pick any theme you like.`;
      $('theme-note').hidden = false;
    }
  }

  // Favorites are staged until Finish. Existing Favorites stay in place.
  // The step is the person's own Favorites grid: Continue adds the tiles that are left, in the order shown.
  // Logos are the sites' real marks (brands/, provenance in PROVENANCE.json); ids are kFavoriteChoices in onboarding_ui.cc.
  const favoriteTiles = [
    {id: 'calendar', label: 'Calendar', host: 'calendar.google.com', logo: 'google-calendar.svg'},
    {id: 'gmail', label: 'Gmail', host: 'mail.google.com', logo: 'gmail.svg'},
    {id: 'slack', label: 'Slack', host: 'app.slack.com', logo: 'slack.svg'},
    {id: 'notion', label: 'Notion', host: 'notion.so', logo: 'notion.svg'},
    {id: 'github', label: 'GitHub', host: 'github.com', logo: 'github.svg'},
    {id: 'figma', label: 'Figma', host: 'figma.com', logo: 'figma.svg'},
    {id: 'spotify', label: 'Spotify', host: 'open.spotify.com', logo: 'spotify.svg'},
    {id: 'youtube', label: 'YouTube', host: 'youtube.com', logo: 'youtube.svg'},
  ];
  const tileOf = id => favoriteTiles.find(tile => tile.id === id);
  // What the grid shows, in order; and what the native side holds since the last Continue or Skip.
  let favoriteOrder = favoriteTiles.map(tile => tile.id);
  let favoritesSaved = [];
  let favoriteFocus = '';
  let savingFavorites = false;
  let favoriteDrag = null;
  const usesFavorites = () => ['local', 'host'].includes(state.route) && state.server?.favoritesAvailable;
  const favoriteIcon = tile => el('img', {class: 'favorite-icon', src: tile.logo, alt: '', draggable: 'false'});
  const existingFavorites = () => new Set(state.server?.favoriteIds ?? []);

  // The Favorites step is only for a sidebar whose grid is still to be filled. Tabs on top have no
  // sidebar, so no grid; an import whose importer brings Favorites (import_sources.h tags: Arc's)
  // has filled it already. Dia's import is a Chromium one and brings none. Next, Back, Continue,
  // Finish and the step itself all ask here, so the step, Back and the progress bar can't disagree.
  // What was imported comes from the import sheet itself (getImportedSources), not from the
  // page's preview: the sheet may have read a folder the page never saw, and finish at any time.
  let importedSources = [];
  const importBroughtFavorites = () => importedSources.some(source => (source.tags || []).includes('Favorites'));
  const favoritesSkipped = () => state.server?.layout === 'top' || importBroughtFavorites();
  const showsFavorites = () => usesFavorites() && !favoritesSkipped();
  async function refreshImported() {
    const sources = await send('getImportedSources').catch(() => null);
    if (Array.isArray(sources)) importedSources = sources;
  }
  // A skipped step adds nothing: sites kept on an earlier visit are let go, so Finish adds only what the flow showed.
  async function forgetFavorites() {
    if (!favoritesSaved.length) return;
    favoritesSaved = [];
    renderFavoritePreview();
    await send('seedFavorites', []).catch(() => {});
  }
  // Waits for what decides the step (a layout still being written, an import the sheet finished
  // since it was last asked) and lets earlier Favorites go when the step no longer applies.
  // True while the step still applies.
  async function settleFavorites() {
    await Promise.all([layoutWrite, refreshImported()]);
    if (!favoritesSkipped()) return true;
    await forgetFavorites();
    return false;
  }
  async function backFromPrivacy() {
    await settleFavorites();
    if (state.step === 7 && !state.finishing) show(showsFavorites() ? 6 : 5);
  }

  function renderFavoritePreview() {
    const existing = existingFavorites();
    const added = state.step === 6 ? favoriteOrder : favoritesSaved;
    const shown = [...favoriteTiles.filter(tile => existing.has(tile.id)),
                   ...added.filter(id => !existing.has(id)).map(tileOf)];
    // A sidebar shows Favorites as a grid of tiles; a tab strip as small pinned tabs.
    $('preview-favorites').replaceChildren(...shown.map(tile => el('span', {class: 'lw-favtile'}, favoriteIcon(tile))));
    $('preview-favorites-top').replaceChildren(...shown.map(tile => el('span', {class: 'lw-favtile'}, favoriteIcon(tile))));
    $('look-window').dataset.favs = shown.length ? (shown.length > 4 ? '2' : '1') : '0';
  }

  // One tile per site, made once and moved around, so a tile keeps its listeners and animations.
  const favoriteNodes = new Map();
  function favoriteNode(id) {
    if (favoriteNodes.has(id)) return favoriteNodes.get(id);
    const tile = tileOf(id);
    const remove = el('button', {class: 'favorite-remove', type: 'button', 'aria-label': `Remove ${tile.label}`, title: 'Remove'},
      el('span', {'aria-hidden': 'true', text: '×'}));
    const node = el('li', {class: 'favorite', 'data-favorite': id, 'aria-label': tile.label, title: 'https://' + tile.host},
      favoriteIcon(tile), el('span', {class: 'favorite-label', text: tile.label}), remove);
    favoriteNodes.set(id, node);
    return node;
  }

  const reducedMotion = window.matchMedia('(prefers-reduced-motion: reduce)');
  // Puts the tiles in favoriteOrder. Tiles that changed place glide there from where they were
  // drawn, as the sidebar's Favorites make room for a dragged tile; `still` follows the pointer instead.
  function layoutFavorites(still) {
    const grid = $('favorites');
    const before = new Map([...grid.children].map(node => [node, node.getBoundingClientRect()]));
    const nodes = favoriteOrder.map(favoriteNode);
    if (nodes.length !== grid.children.length || nodes.some((node, i) => grid.children[i] !== node)) grid.replaceChildren(...nodes);
    if (reducedMotion.matches) return;
    for (const node of nodes) {
      const was = before.get(node);
      if (!was || node === still) continue;
      node.getAnimations().forEach(animation => animation.cancel());
      const now = node.getBoundingClientRect();
      if (Math.abs(was.left - now.left) < 1 && Math.abs(was.top - now.top) < 1) continue;
      node.animate([{transform: `translate(${was.left - now.left}px, ${was.top - now.top}px)`}, {transform: 'none'}],
                   {duration: 160, easing: 'cubic-bezier(.2, .8, .2, 1)'});
    }
  }

  function renderFavorites() {
    const existing = existingFavorites();
    // Sites that are Favorites already are in the grid already: they are neither offered nor sent again.
    favoriteOrder = favoriteOrder.filter(id => !existing.has(id));
    if (!favoriteOrder.includes(favoriteFocus)) favoriteFocus = favoriteOrder[0] || '';
    if (!favoriteDrag) layoutFavorites();
    const grid = $('favorites');
    grid.toggleAttribute('data-busy', savingFavorites);
    for (const node of grid.children) {
      // One tile is in the Tab order (arrow keys reach the others), and its remove button after it.
      const tabIndex = node.dataset.favorite === favoriteFocus ? 0 : -1;
      node.tabIndex = tabIndex;
      const remove = node.querySelector('.favorite-remove');
      remove.tabIndex = tabIndex;
      remove.disabled = savingFavorites;
    }
    $('favorites-empty').hidden = favoriteOrder.length > 0;
    $('favorites-restore').hidden = !favoriteTiles.some(tile => !existing.has(tile.id) && !favoriteOrder.includes(tile.id));
    $('favorites-restore').disabled = savingFavorites;
    renderFavoritePreview();
  }

  function focusFavorite(id) {
    favoriteFocus = id;
    renderFavorites();
    favoriteNodes.get(id)?.focus({preventScroll: true});
  }
  const announce = text => { $('announce').textContent = text; };
  function moveFavorite(id, to) {
    const from = favoriteOrder.indexOf(id);
    to = Math.max(0, Math.min(favoriteOrder.length - 1, to));
    if (from < 0 || from === to || savingFavorites) return false;
    favoriteOrder.splice(from, 1);
    favoriteOrder.splice(to, 0, id);
    return true;
  }
  const placeText = id => `${tileOf(id).label} moved to ${favoriteOrder.indexOf(id) + 1} of ${favoriteOrder.length}.`;
  function removeFavorite(id) {
    const index = favoriteOrder.indexOf(id);
    if (index < 0 || savingFavorites) return;
    favoriteOrder.splice(index, 1);
    const next = favoriteOrder[Math.min(index, favoriteOrder.length - 1)];
    favoriteFocus = next || '';
    renderFavorites();
    announce(`${tileOf(id).label} removed. ${favoriteOrder.length} ${favoriteOrder.length === 1 ? 'site' : 'sites'} left.`);
    // Focus stays in the grid; with no tile left it goes to the button that puts them back.
    if (next) favoriteNodes.get(next).focus({preventScroll: true});
    else $('favorites-restore').focus({preventScroll: true});
  }
  $('favorites-restore').addEventListener('click', () => {
    if (savingFavorites) return;
    const existing = existingFavorites();
    // Back at the end, in the order the step first showed them.
    const back = favoriteTiles.filter(tile => !existing.has(tile.id) && !favoriteOrder.includes(tile.id)).map(tile => tile.id);
    if (!back.length) return;
    favoriteOrder.push(...back);
    focusFavorite(back[0]);
    announce(`${back.length} ${back.length === 1 ? 'site' : 'sites'} put back.`);
  });

  const favoriteGrid = $('favorites');
  favoriteGrid.addEventListener('click', event => {
    const remove = event.target.closest('.favorite-remove');
    if (remove && !remove.disabled) removeFavorite(remove.closest('.favorite').dataset.favorite);
  });
  // The keys of a grid: arrows move between tiles; with Option (Alt) they move the tile, as a drag does.
  favoriteGrid.addEventListener('keydown', event => {
    const node = event.target.closest('.favorite');
    if (!node || event.target !== node || event.metaKey || event.ctrlKey || favoriteDrag) return;
    const id = node.dataset.favorite;
    const index = favoriteOrder.indexOf(id);
    const columns = getComputedStyle(favoriteGrid).gridTemplateColumns.split(' ').length || 4;
    const step = {ArrowLeft: -1, ArrowRight: 1, ArrowUp: -columns, ArrowDown: columns}[event.key];
    if (event.key === 'Delete' || event.key === 'Backspace') {
      event.preventDefault();
      removeFavorite(id);
    } else if (step && event.altKey) {
      event.preventDefault();
      if (moveFavorite(id, index + step)) {
        focusFavorite(id);
        announce(placeText(id));
      }
    } else if ((step || event.key === 'Home' || event.key === 'End') && !event.altKey) {
      event.preventDefault();
      const to = event.key === 'Home' ? 0 : event.key === 'End' ? favoriteOrder.length - 1 : index + step;
      if (favoriteOrder[to]) focusFavorite(favoriteOrder[to]);
    }
  });

  // Dragging a tile: it follows the pointer and takes the slot of the tile under it while the
  // others close up around it, as in the sidebar's Favorites grid (slots in reading order).
  // Whether a point is over the grid: a tile let go anywhere else goes back where it was.
  function overFavoriteGrid(x, y) {
    const box = favoriteGrid.getBoundingClientRect();
    return x >= box.left && x <= box.right && y >= box.top && y <= box.bottom;
  }
  // The slot under a point in the grid: the tile there, else the nearest one (the point is in a
  // gap); -1 outside the grid. Layout boxes (offset*), not drawn ones, so a tile that is still
  // gliding is measured where it lands.
  function favoriteSlotAt(x, y) {
    if (!overFavoriteGrid(x, y)) return -1;
    const box = favoriteGrid.getBoundingClientRect();
    const px = x - box.left, py = y - box.top;
    let best = -1, distance = Infinity;
    favoriteOrder.forEach((id, i) => {
      const node = favoriteNode(id);
      const cx = node.offsetLeft + node.offsetWidth / 2, cy = node.offsetTop + node.offsetHeight / 2;
      const d = Math.hypot(px - cx, py - cy);
      const inside = Math.abs(px - cx) <= node.offsetWidth / 2 + 3 && Math.abs(py - cy) <= node.offsetHeight / 2 + 3;
      if (inside) { best = i; distance = -1; }
      else if (distance >= 0 && d < distance) { best = i; distance = d; }
    });
    return best;
  }
  function followPointer(event) {
    const {node, grab} = favoriteDrag;
    const box = favoriteGrid.getBoundingClientRect();
    node.style.transform = `translate(${event.clientX - box.left - grab.x - node.offsetLeft}px, ${event.clientY - box.top - grab.y - node.offsetTop}px)`;
  }
  function endFavoriteDrag(cancel) {
    const drag = favoriteDrag;
    favoriteDrag = null;
    if (!drag) return;
    if (favoriteGrid.hasPointerCapture(drag.pointer)) favoriteGrid.releasePointerCapture(drag.pointer);
    if (!drag.moved) return;
    if (cancel) favoriteOrder = drag.from;
    const from = drag.node.getBoundingClientRect();
    delete drag.node.dataset.dragging;
    delete favoriteGrid.dataset.dragging;
    drag.node.style.transform = '';
    layoutFavorites(drag.node);
    // The tile settles into its slot from where it was let go.
    if (!reducedMotion.matches) {
      const to = drag.node.getBoundingClientRect();
      drag.node.animate([{transform: `translate(${from.left - to.left}px, ${from.top - to.top}px)`}, {transform: 'none'}],
                        {duration: 140, easing: 'ease-out'});
    }
    focusFavorite(drag.id);
    const moved = favoriteOrder.indexOf(drag.id) !== drag.from.indexOf(drag.id);
    if (cancel || moved) announce(cancel ? `${tileOf(drag.id).label} put back.` : placeText(drag.id));
  }
  favoriteGrid.addEventListener('pointerdown', event => {
    const node = event.target.closest('.favorite');
    if (!node || event.button !== 0 || savingFavorites || favoriteDrag || event.target.closest('.favorite-remove')) return;
    // No text selection or image drag starts; the tile takes focus as a click would give it.
    event.preventDefault();
    focusFavorite(node.dataset.favorite);
    favoriteDrag = {node, id: node.dataset.favorite, pointer: event.pointerId, x: event.clientX, y: event.clientY,
                    moved: false, from: favoriteOrder.slice()};
    // On the grid, which is never moved: a tile is, and would lose the capture.
    favoriteGrid.setPointerCapture(event.pointerId);
  });
  favoriteGrid.addEventListener('pointermove', event => {
    const drag = favoriteDrag;
    if (!drag || event.pointerId !== drag.pointer) return;
    if (!drag.moved) {
      // A few pixels of slack, so a click with an unsteady hand is not a drag.
      if (Math.hypot(event.clientX - drag.x, event.clientY - drag.y) < 4) return;
      drag.moved = true;
      const box = favoriteGrid.getBoundingClientRect();
      drag.grab = {x: drag.x - box.left - drag.node.offsetLeft, y: drag.y - box.top - drag.node.offsetTop};
      drag.node.getAnimations().forEach(animation => animation.cancel());
      drag.node.dataset.dragging = '';
      favoriteGrid.dataset.dragging = '';
    }
    const slot = favoriteSlotAt(event.clientX, event.clientY);
    if (slot >= 0 && moveFavorite(drag.id, slot)) {
      layoutFavorites(drag.node);
      renderFavoritePreview();
    }
    followPointer(event);
  });
  // Only a release over the grid places the tile; outside it, or when the pointer is taken away, the order goes back.
  favoriteGrid.addEventListener('pointerup', event => {
    if (favoriteDrag?.pointer === event.pointerId) endFavoriteDrag(!overFavoriteGrid(event.clientX, event.clientY));
  });
  favoriteGrid.addEventListener('pointercancel', event => { if (favoriteDrag?.pointer === event.pointerId) endFavoriteDrag(true); });
  favoriteGrid.addEventListener('lostpointercapture', event => { if (favoriteDrag?.pointer === event.pointerId) endFavoriteDrag(true); });
  // Esc while dragging puts the tile back where it was, instead of leaving the step.
  document.addEventListener('keydown', event => {
    if (event.key !== 'Escape' || !favoriteDrag) return;
    event.stopImmediatePropagation();
    event.preventDefault();
    endFavoriteDrag(true);
  }, true);

  async function loadFavorites() {
    // Import may have added Favorites between the initial state and this step.
    const server = await send('getState').catch(() => null);
    if (state.step !== 6) return;
    if (server) state.server = server;
    const applies = await settleFavorites();
    if (state.step !== 6) return;
    if (!applies || !usesFavorites()) return show(7);
    renderFavorites();
  }

  async function saveFavorites(skip = false) {
    if (savingFavorites) return;
    endFavoriteDrag(false);
    savingFavorites = true;
    $('favorites-error').hidden = true;
    renderFavorites();
    // An Arc import may have finished while the step was open: then its Favorites are there and these are not added.
    if (!await settleFavorites()) {
      savingFavorites = false;
      if (state.step === 6) show(7);
      return;
    }
    // Skip adds none but keeps the arrangement, in case the person comes back to it.
    const ids = skip ? [] : favoriteOrder.slice();
    const reply = await send('seedFavorites', ids).catch(() => null);
    savingFavorites = false;
    if (reply?.status === 'ok') favoritesSaved = ids;
    if (state.step !== 6) return;
    renderFavorites();
    if (reply?.status !== 'ok') {
      $('favorites-error').hidden = false;
      return;
    }
    show(7);
  }

  // --- step 7: rules ---
  async function loadRules() {
    renderRules();
    loadDefaultInfo();
    const server = await send('getState').catch(() => null);
    if (server && state.step === 7) {
      state.server = server;
      renderRules();
    }
  }
  function renderRules() {
    const s = state.server;
    if (!s) return;
    $('ads-rule').hidden = s.privacy?.adsAvailable === false || typeof s.privacy?.adsBlocked !== 'boolean';
    $('ads').setAttribute('aria-checked', String(!!s.privacy?.adsBlocked));
    $('ads').disabled = !s.privacy?.adsWritable;
    // The switch writes settings.toml for the whole browser; the note says whose value it is, or why the switch is off (the same words as Settings), only while the row shows.
    $('ads-note').textContent = s.privacy?.adsNote || '';
    $('ads-note').hidden = $('ads-rule').hidden || !s.privacy?.adsNote;
    $('cookies').setAttribute('aria-checked', String(!!s.thirdPartyCookiesBlocked));
    $('cookies').disabled = s.privacy?.cookiesWritable === false;
  }
  // --- Privacy's first switch: "Make Crescent your default browser". ON until the person turns it off; Finish applies it (native setDefaultBrowser: macOS shows its own confirmation). It asks only
  // when the browser says Crescent is not the default already and may be offered; where it cannot be offered the row is not shown, and the look-only window (opened from Settings) has no such row.
  const unknownDefault = {state: 'unknown', detail: 'Crescent Browser couldn’t check your default browser.', offer: false};
  const DEFAULT_SUB = 'Links from Mail, Slack and Messages open in your Spaces. macOS asks you to confirm.';
  const defaultChoice = {on: true, info: null, asked: false};
  const alreadyDefault = info => ['default', 'trial'].includes(info?.state);
  async function loadDefaultInfo() {
    if (!defaultChoice.info && !state.lookOnly) defaultChoice.info = (await send('getDefaultBrowser').catch(() => null)) || unknownDefault;
    renderDefaultRule();
  }
  function renderDefaultRule() {
    const info = defaultChoice.info;
    $('default-rule').hidden = state.lookOnly || !info || !(alreadyDefault(info) || (info.offer !== false && info.state !== 'unknown'));
    $('default-browser').setAttribute('aria-checked', String(defaultChoice.on));
    $('default-browser').disabled = alreadyDefault(info);
    $('default-sub').textContent = alreadyDefault(info) ? 'Crescent is already your default browser.' : DEFAULT_SUB;
  }
  $('default-browser').addEventListener('click', () => {
    defaultChoice.on = !defaultChoice.on;
    renderDefaultRule();
  });
  // Finish: macOS is asked once, and only when the switch is on and Crescent is not the default (or being made so) already.
  async function applyDefaultBrowser() {
    if (state.lookOnly || !defaultChoice.on || defaultChoice.asked) return;
    const info = defaultChoice.info || (await send('getDefaultBrowser').catch(() => null)) || unknownDefault;
    defaultChoice.info = info;
    if (alreadyDefault(info) || info.offer === false || info.waiting || info.state === 'unknown') return;
    defaultChoice.asked = true;
    await send('setDefaultBrowser').catch(() => null);
  }

  const setupMessages = {
    loading: 'Checking account status…',
    guest: '',
    managed: 'This account uses Crescent Cloud, which this accounts server doesn’t offer.',
    choose: '',
    resumeHost: 'This Mac already owns setup. Start its Personal Hub to continue.',
    starting: 'Starting your Personal Hub…',
    recoveryKit: '',
    kitCopied: '',
    host: '',
    releasePending: 'The release is pending. Check your connection, then choose Try again.',
    releaseFailed: 'Crescent Browser couldn’t safely stop this Hub. Check its status and try again.',
    initialized: 'This Mac hosts your Personal Hub. Your other Macs and phones sync with it, so keep Crescent Browser open here. Phone sync and your VPN address are in Settings › Account.',
    waiting: 'Crescent Browser is waiting for your existing Hub.',
    waitingForKit: 'On the other Mac, choose Continue on its Recovery Kit step to start syncing, or choose “I changed my mind — just use this Mac (no sync)” to free the reservation.',
    connecting: 'Crescent Browser is connecting to your existing Hub over Wi-Fi or your tailnet.',
    invitationEnded: 'The invitation expired before this Mac could connect. Check again to request a new invitation.',
    hubOffline: 'Crescent Browser couldn’t reach your Hub to connect this Mac.',
    connected: 'Connected to your existing Hub.',
    conflict: 'Crescent Browser couldn’t match this Mac with your account’s Hub. Check again, or sign out of this account.',
    oldHub: '',
    retireFailed: 'Crescent Browser couldn’t retire the old Hub, so nothing was changed. Check that this Mac’s disk isn’t full or locked, then try again.',
    hostError: 'Crescent Browser couldn’t start the Personal Hub. Check again to retry.',
    clientOnly: 'This browser session can only join an existing Hub.',
    unavailable: 'Crescent Browser couldn’t reach your account. Check your internet connection, then choose Check again.',
    // Only a computer's own sign-in (Apple, Google or Microsoft) can make a Hub; email and password cannot yet. Waiting changes nothing, so there is no Check again.
    computerSession: 'This sign-in can’t set up sync on this Mac yet. Sign out, then sign in with Apple, Google or Microsoft — or choose Just this Mac.',
    changed: 'Your account changed. Check its setup again.',
    rejoinFailed: 'Crescent Browser couldn’t set the old connection aside, so nothing was changed. Check that this Mac’s disk isn’t full or locked, then try again.',
    // The Mac that hosts the account's Hub does not sign out (native: MaySignOut); the same words are in Settings.
    signOutBlocked: 'This computer is your Hub, so it stays signed in: your other devices sync through it. To sign out, first make another computer your Hub in its Settings › Account.',
    moving: 'Your library is moving to another place. Check again once that has finished, or see how it is going in Settings › Account.',
    // While the library moves to or from Crescent Cloud, signing out is done in Settings, which says first what it does to the move.
    signOutMoving: 'Your library is moving. To sign out during the move, open Settings › Account.',
  };
  // Why a Hub could not be claimed. The page is told which: several signed-in Profiles is a rule of the browser,
  // a saved connection to another Hub is something Check again can clear once that Hub is known to be gone.
  const conflictMessages = {
    profiles: 'More than one Profile in this browser is signed in to Crescent Cloud. Sign out of the others, then check again.',
    otherAccount: 'Another Crescent account on this browser is connected to its own Hub from this Mac. A Mac is either a Hub or connects to one, so this account can’t host a Hub on this Mac while that connection exists. Sign out and use the other account, or choose Just this Mac.',
    otherHub: 'This Mac hosts the Hub of another Crescent account on this browser. A Mac is either a Hub or connects to one, so this account can’t connect to its own Hub here while that Hub is on this Mac, and it can’t retire it. Sign out, and sign in to the account whose Hub it is.',
    relationship: 'This Mac is still set up to use another Hub of this account. Check again: if that Hub is gone, Crescent Browser removes the old connection and this Mac can host.',
    revoked: 'Your Hub Mac removed this Mac, so it no longer syncs. Everything on this Mac stays as it is, and nothing more is sent to or taken from your Hub.',
    connection: 'This Mac’s saved connection to your Hub is stopped. Check again; if it stays stopped, sign out of this account.',
    leftover: 'This Mac has leftover sync data from joining a Hub earlier, so it can’t host one. Check again, or choose Just this Mac.',
    other: setupMessages.conflict,
  };
  // Refusals that waiting cannot change: checking again would only repeat them, so only the way out is offered.
  const refusalsWithoutRetry = new Set(['otherAccount', 'otherHub']);
  // Refusals of an account that has no Hub yet (it is this Mac that cannot host one): only these may go on with just this Mac, and they are answered on the "How will you use Crescent?" page.
  const accountsWithoutHub = new Set(['otherAccount', 'leftover']);
  // This Mac holds the Hub setup (the reservation, the Hub running): its Recovery Kit is not confirmed yet ('recoveryKit', 'kitDownloaded' after the file was written, 'kitFileError'), or the Hub is finished ('host').
  const recoveryStates = new Set(['recoveryKit', 'kitDownloaded', 'kitFileError', 'host']);
  const clientStates = new Set(['initialized', 'waiting', 'waitingForKit', 'connecting', 'invitationEnded', 'hubOffline', 'connected', 'managed',
    'cloudWaiting', 'cloudError', 'cloudMoved']);
  const lostHubStates = new Set(['waiting', 'waitingForKit', 'connecting', 'invitationEnded', 'hubOffline', 'connected']);
  const skippableStates = new Set(['waiting', 'waitingForKit', 'connecting', 'invitationEnded', 'hubOffline', 'cloudWaiting', 'cloudError', 'cloudMoved']);
  // This Mac may go on to its own settings (Appearance, Favorites, Privacy) only once its Hub is here.
  // Nothing in those steps is synced yet, so they belong to this Mac, but walking through them while the Hub is
  // still being set up or reached would be busywork: the wait itself offers only Check again and Sign out of this account.
  // A connected Mac asks the Hub for news about once a minute ('connecting' for one poll); that does not take the button away.
  const hubHereStates = new Set(['connected', 'initialized', 'managed']);
  let clientHubHere = false;
  // A Mac that has JOINED its Hub (native `joined`: its first full pull finished, kept on disk) may go on whether or not the Hub answers now. `joinedAnswering` is what the last real
  // answer said (true after 'connected', false after 'hubOffline' or 'waiting'); the routine once-a-minute pull ('connecting') leaves it as it was, so it never flips the page.
  // null: no answer yet since this page opened. It resets when this Mac is not a client.
  let joinedAnswering = null;
  const hostStates = new Set(['choose', 'resumeHost', 'starting', 'hostError', 'clientOnly', 'releasePending', 'releaseFailed', 'oldHub', 'retireFailed']);
  const accountSteps = new Set([1, 9, 10, 11, 13]);
  const emailActions = {signin: 'Sign in', signup: 'Create account', reset: 'Send reset link'};
  const emailProgress = {signin: 'Signing in…', signup: 'Creating your account…', reset: 'Sending reset link…'};
  const emailMessages = {
    verifyEmail: 'Check your inbox for a verification link, then come back here to sign in.',
    resetSent: 'If there’s an account for that email, you’ll receive a reset link. Use it to set a password, then sign in.',
    invalid: 'The email or password didn’t match. Try again, or reset your password.',
    unverified: 'Open the verification link in your email before signing in.',
    rateLimited: 'Too many attempts. Wait a few minutes and try again.',
    offline: 'Crescent Browser couldn’t reach the account service. Check your connection and try again.',
    busy: 'Another account request is in progress. Try again in a moment.',
    failed: 'Crescent Browser couldn’t complete your request. Try again.',
    invalidInput: 'Check the details you entered and try again.',
    existingEmail: 'An account already uses this email. Sign in, or reset your password.',
  };
  const providerNames = {apple: 'Apple', google: 'Google', microsoft: 'Microsoft'};
  const socialMessages = {
    cancelled: 'Sign-in cancelled.',
    unverified: 'Open the verification link in your email, then choose the same sign-in option again.',
    expired: 'The sign-in window expired. Start sign-in again.',
    unavailable: 'This sign-in option is unavailable. Try another option.',
    browserOpenFailed: 'Crescent Browser couldn’t open your default browser. Check your macOS default browser setting and try again.',
    busy: emailMessages.busy,
    offline: emailMessages.offline,
    rateLimited: emailMessages.rateLimited,
    failed: 'Crescent Browser couldn’t complete sign-in. Try again.',
  };
  let setupState = 'loading';
  // Crescent Cloud (native `hosted` and `personalHub`): this Mac syncs through it; the account has a Personal Hub, so it is never sent to pay.
  let setupHosted = false, accountPersonalHub = false;
  // A Mac joining a library that is on Crescent Cloud, and the states in which the Mac that made it finishes on the checklist.
  const cloudJoinStates = new Set(['cloudWaiting', 'cloudError', 'cloudMoved', 'connecting', 'connected', 'hubOffline']);
  const cloudFounderStates = new Set(['cloudKit', 'cloudReady', 'cloudError', 'cloudMoved', 'hubOffline']);
  let setupTimer;
  let activeSetup = null;
  let queuedSetup = null;
  let canReleaseHub = false;
  let canReleaseStart = false;
  let stayOnHubChoices = false;
  // This Mac still holds the Hub it hosted before (native `oldHub`), and "Use this Mac as my Hub" brought that same Hub back for the account (`reusedHub`): said once on the step that follows.
  let oldHubHere = false, hubReusedNote = false, oldHubShown = false;
  // The account has no Hub, but this Mac cannot host one (another account's connection, or leftover sync data): the "How will you use Crescent?" page then offers just this Mac, with the reason.
  let noHubConflict = false, noHubRetry = false, signOutHidden = false;
  // What the "How will you use Crescent?" page shows: 'choose' (the two ways), 'resume' (this Mac already holds the Hub reservation), 'old' (an earlier Hub is on this Mac) or 'wait' (a message and its way out).
  let hubMode = 'choose';
  // The Hub the account had on another Mac went away while this Mac was joining it: said once on the page that asks again.
  let hubWentAway = false;
  // Step 11, under "Your Hub is here.": what this Mac does with the Hub's library (native `macSync`, crescent/mac_sync.h), and the one choice for a Profile that has Spaces or pins of its own.
  const plural = (n, one, many) => `${n} ${n === 1 ? one : many}`;
  const MAC_SYNC_TEXT = {keep: document.querySelector('input[value="keep"][name="mac-sync-choice"]').parentElement.querySelector('.small'),
                         merge: document.querySelector('input[value="merge"][name="mac-sync-choice"]').parentElement.querySelector('b')};
  function renderMacSync(facts, joinedHere) {
    MAC_SYNC_TEXT.merge.textContent = setupHosted ? 'Add this Mac\u2019s Spaces to Crescent Cloud' : 'Add this Mac\u2019s Spaces to my Hub';
    MAC_SYNC_TEXT.keep.textContent = `${setupHosted ? 'Your Crescent Cloud library' : 'Your Hub\u2019s library'} opens in a new Profile. This one stays as it is and does not sync.`;
    const choice = $('mac-sync-choice'), progress = $('mac-sync-progress');
    const mac = joinedHere && facts ? facts : {state: 'off'};
    choice.hidden = mac.state !== 'choose';
    if (mac.state === 'choose') {
      $('mac-sync-merge-text').textContent = `Your ${plural(mac.ownSpaces || 0, 'Space', 'Spaces')} and ${plural(mac.ownPins || 0, 'pin', 'pins')} join the ones ${setupHosted ? 'in Crescent Cloud' : 'on your Hub'} and appear on your other devices. Nothing is removed.`;
    }
    const hub = setupHosted ? 'Crescent Cloud' : mac.hubName || 'your Hub Mac';
    let text = '';
    if (mac.state === 'linking' || mac.state === 'syncing') {
      text = mac.total > 0 && mac.have < mac.total ? `Bringing in your Spaces and pins from ${hub}. ${mac.have} of ${mac.total}.` : `Bringing in your Spaces and pins from ${hub}.`;
    } else if (mac.state === 'upToDate') text = 'Your library is on this Mac.';
    else if (mac.state === 'updateHub') text = `Update Crescent Browser on your ${setupHosted ? 'first' : 'Hub'} Mac to sync this Mac.`;
    else if (mac.state === 'needsWindow') text = 'Your library arrives as soon as a window of this Profile is open.';
    progress.textContent = text;
    progress.hidden = !text;
  }
  // The answer is given with Continue (merge is what is selected until the person changes it), so nothing is decided without the choice having been on the screen.
  function answerMacSyncChoice() {
    if ($('mac-sync-choice').hidden) return;
    const picked = document.querySelector('input[name="mac-sync-choice"]:checked');
    send('macSyncChoice', picked ? picked.value : 'merge').catch(() => {});
  }
  const CLIENT_NOTE = $('client-per-mac-note').textContent, SIGNOUT_HINT = $('client-signout-hint').textContent;
  const JOINED_SILENT_TEXT = 'This Mac has already joined your Hub, so you can go on. It syncs again by itself when your other Mac is awake with Crescent Browser open.';
  // The "starting your Hub" loader shows no buttons while a normal start runs. After this long it
  // offers Try again and Use just this Mac; a start that reports an error offers them at once.
  const HUB_START_PATIENCE_MS = 25000;
  let hubStartPatience = HUB_START_PATIENCE_MS;
  let hubStartTimer = 0;
  let hubStartStuck = false;
  let hubStartProblem = '';
  let hubStartBusy = '';
  // What the page says about a start tried again, and whether the person already left it with "Use just this Mac".
  let hubStartTried = '', hubStartLeft = false;
  let emailOpen = false;
  let emailMode = 'signin';
  let activeEmail = null;
  let activeSocial = null;
  let socialProviders = new Set();
  const authPending = () => !!activeEmail || !!activeSocial;
  // The Recovery Kit file written to the download folder in this visit to step 10 (its name and the folder's name, as native says them), and why a write failed.
  let kitFile = '', kitFolder = '', kitFileStatus = '';
  let routeEdited = false;
  let routeShown = false;

  function setEmailMessage(message, error = false) {
    const status = $('setup-email-status');
    status.textContent = message;
    status.classList.toggle('error', error);
  }

  function setSocialMessage(message, error = false) {
    const status = $('setup-social-status');
    status.textContent = message;
    status.classList.toggle('error', error);
  }

  const socialButtons = [...document.querySelectorAll('[data-social-provider]')];
  function setSocialProviders(providers) {
    if (!state.server?.socialAuthAvailable) return;
    const form = $('setup-email');
    if (!form.hidden && (activeEmail || emailMode !== 'signin' ||
        form.contains(document.activeElement) || [...form.querySelectorAll('input')].some(input => input.value))) {
      emailOpen = true;
    }
    socialProviders = new Set(providers.filter(provider => Object.hasOwn(providerNames, provider)));
    renderAccountOptions();
  }
  listeners.set('social-providers-changed', setSocialProviders);
  listeners.set('social-browser-opened', (browser, unconfirmed) => {
    if (!activeSocial || activeSocial.cancelling) return;
    const provider = providerNames[activeSocial.provider];
    setSocialMessage(unconfirmed
      ? `Check ${browser} for the ${provider} sign-in window. If it didn’t open, cancel and try again.`
      : `Finish signing in with ${provider} in ${browser}.`);
  });
  window.addEventListener('online', () => {
    if (state.step === 1 && setupState === 'guest' && state.server?.socialAuthAvailable) {
      send('refreshSocialProviders').catch(() => {});
    }
  });

  function renderAccountOptions() {
    const guest = setupState === 'guest';
    $('account-intro').hidden = !guest;
    const socialAvailable = socialProviders.size > 0 || !!activeSocial;
    const pending = authPending();
    const creating = emailMode === 'signup';
    const resetting = emailMode === 'reset';
    $('setup-social').hidden = !guest || !socialAvailable || emailOpen;
    for (const button of socialButtons) {
      button.hidden = !socialProviders.has(button.dataset.socialProvider);
      button.disabled = pending || !!activeSetup;
    }
    $('setup-open-email').hidden = !!activeSocial;
    $('setup-open-email').disabled = !!activeSetup;
    $('setup-cancel-social').hidden = !activeSocial;
    $('setup-cancel-social').disabled = !!activeSocial?.cancelling;
    $('setup-email').hidden = !guest || (socialAvailable && !emailOpen);
    $('setup-close-email').hidden = !socialAvailable;
    $('setup-email-fields').disabled = pending || !!activeSetup;
    $('setup-email-fields').setAttribute('aria-label', emailActions[emailMode]);
    $('setup-name-field').hidden = $('setup-name').disabled = !creating;
    $('setup-confirm-field').hidden = $('setup-confirm-password').disabled = !creating;
    $('setup-passwords').hidden = $('setup-password').disabled = resetting;
    $('setup-password-hint').hidden = !creating;
    $('setup-password').autocomplete = creating ? 'new-password' : 'current-password';
    $('setup-signin').textContent = emailActions[emailMode];
    for (const button of document.querySelectorAll('[data-email-mode]')) {
      button.hidden = (emailMode === 'signin') === (button.dataset.emailMode === 'signin');
    }
  }

  function checkHubAfterSignIn() {
    resetEmailForm();
    emailOpen = false;
    setSocialMessage('');
    setupState = 'loading';
    $('setup-message').textContent = 'Checking for your Hub…';
    $('title-1').focus({preventScroll: true});
    updateSetup();
  }

  function showEmailOptions(open) {
    if (state.step !== 1 || setupState !== 'guest' || authPending() || activeSetup) return;
    emailOpen = open;
    setSocialMessage('');
    if (!open) resetEmailForm();
    renderAccountOptions();
    $(open ? 'setup-email-address' : 'setup-open-email').focus({preventScroll: true});
  }

  $('setup-open-email').addEventListener('click', () => showEmailOptions(true));
  $('setup-close-email').addEventListener('click', () => showEmailOptions(false));

  $('setup-social').addEventListener('click', async event => {
    const button = event.target.closest('[data-social-provider]');
    if (!button || button.disabled || state.step !== 1 || setupState !== 'guest' ||
        emailOpen || authPending() || activeSetup) return;
    const provider = button.dataset.socialProvider;
    if (!socialProviders.has(provider)) return;
    const request = {provider, cancelling: false};
    activeSocial = request;
    clearTimeout(setupTimer);
    renderAccountOptions();
    setSocialMessage(`Finish signing in with ${providerNames[provider]} in the window that opens.`);
    $('setup-cancel-social').focus({preventScroll: true});
    const result = await send('socialAuth', provider).catch(() => 'failed');
    if (activeSocial !== request) return;
    activeSocial = null;
    if (result === 'signedIn') {
      checkHubAfterSignIn();
      return;
    }
    renderAccountOptions();
    const message = Object.hasOwn(socialMessages, result) ? socialMessages[result] : socialMessages.failed;
    setSocialMessage(message, result !== 'cancelled');
    (button.hidden ? $('setup-email-address') : button).focus({preventScroll: true});
  });

  async function cancelSocialSignIn() {
    const request = activeSocial;
    if (!request || request.cancelling) return;
    request.cancelling = true;
    renderAccountOptions();
    if (!await send('cancelSocialAuth').catch(() => false) && activeSocial === request) {
      request.cancelling = false;
      renderAccountOptions();
      $('setup-cancel-social').focus({preventScroll: true});
    }
  }
  $('setup-cancel-social').addEventListener('click', cancelSocialSignIn);

  function clearPasswords() {
    $('setup-password').value = '';
    $('setup-confirm-password').value = '';
  }

  function resetEmailForm() {
    activeEmail = null;
    emailMode = 'signin';
    $('setup-email').reset();
    setEmailMessage('');
  }

  function changeEmailMode(mode) {
    emailMode = mode;
    clearPasswords();
    if (mode !== 'signup') $('setup-name').value = '';
    setEmailMessage('');
    renderAccountOptions();
    $(mode === 'signup' ? 'setup-name' : 'setup-email-address').focus({preventScroll: true});
  }

  $('setup-email').addEventListener('click', event => {
    const button = event.target.closest('[data-email-mode]');
    if (button && !authPending() && !activeSetup) changeEmailMode(button.dataset.emailMode);
  });
  $('setup-email').addEventListener('submit', async event => {
    event.preventDefault();
    const form = event.currentTarget;
    if (state.step !== 1 || setupState !== 'guest' || form.hidden || authPending() || activeSetup || !form.reportValidity()) return;
    const mode = emailMode;
    const password = mode === 'reset' ? '' : $('setup-password').value;
    const name = mode === 'signup' ? $('setup-name').value.trim() : '';
    if (mode === 'signup' && !name) {
      setEmailMessage('Enter your name.', true);
      $('setup-name').focus();
      return;
    }
    if (mode === 'signup' && (password.length < 10 || password.length > 128)) {
      setEmailMessage('Use a password with 10–128 characters.', true);
      $('setup-password').focus();
      return;
    }
    if (mode === 'signup' && password !== $('setup-confirm-password').value) {
      setEmailMessage('The passwords don’t match.', true);
      $('setup-confirm-password').focus();
      return;
    }
    const request = {};
    activeEmail = request;
    clearTimeout(setupTimer);
    renderAccountOptions();
    setEmailMessage(emailProgress[mode]);
    const reply = send('emailAuth', mode, $('setup-email-address').value.trim(), password, name);
    clearPasswords();
    const result = await reply.catch(() => 'failed');
    if (activeEmail !== request) return;
    activeEmail = null;
    if (result === 'signedIn') {
      checkHubAfterSignIn();
      return;
    }
    if (result === 'verifyEmail' || result === 'resetSent') {
      changeEmailMode('signin');
      setEmailMessage(emailMessages[result]);
      return;
    }
    renderAccountOptions();
    setEmailMessage(Object.hasOwn(emailMessages, result) ? emailMessages[result] : emailMessages.failed, true);
    $(mode === 'reset' ? 'setup-email-address' : 'setup-password').focus({preventScroll: true});
  });

  function armHubStartTimer() {
    clearTimeout(hubStartTimer);
    hubStartStuck = false;
    hubStartProblem = '';
    renderHubStart();
    hubStartTimer = setTimeout(() => {
      hubStartStuck = true;
      renderHubStart();
    }, hubStartPatience);
  }

  function resetHubStart() {
    clearTimeout(hubStartTimer);
    hubStartStuck = false;
    hubStartProblem = '';
    hubStartBusy = '';
    hubStartTried = '';
    hubStartLeft = false;
    renderHubStart();
  }

  function renderHubStart() {
    const problem = hubStartProblem && !hubStartBusy;
    $('hub-start-actions').hidden = !(hubStartStuck || hubStartProblem);
    $('hub-loader').hidden = !!problem;
    $('title-13').textContent = problem ? 'Your Personal Hub didn’t start.' : 'Starting your Personal Hub…';
    const note = hubStartBusy === 'retry' ? 'Starting your Personal Hub again…'
      : hubStartProblem || (hubStartStuck ? 'This is taking longer than usual.' : '');
    $('hub-start-note').textContent = note;
    $('hub-start-note').hidden = !note;
    // A start tried again says when, so a start that fails the same way again is never mistaken for a press that did nothing.
    $('hub-start-tried').textContent = hubStartTried;
    $('hub-start-tried').hidden = !hubStartTried || !!hubStartBusy;
    $('hub-start-retry').disabled = !!hubStartBusy;
    // "Use just this Mac" is never held back by anything: the person leaves this page, whatever the account service answers (leaveHubStart).
    $('hub-start-local').disabled = false;
  }

  // What the page says when the Hub could not start. macOS refusing the Keychain (the Hub's keys are sealed in it) is the common one, and the way out is a prompt the person answers on the next try.
  const KEYCHAIN_REFUSED = 'macOS didn’t let Crescent use the Keychain. Choose Try again, and when macOS asks, enter your Mac login password and choose Always Allow.';
  function hubStartText(result) {
    return result.hubError === 'SECRETS_UNAVAILABLE' ? KEYCHAIN_REFUSED : result.message || 'Crescent Browser couldn’t start the Personal Hub.';
  }
  // "Use just this Mac" on that page: the person leaves at once, onto the same way on as "Just this Mac" (Import). Giving the Hub reservation back is tried
  // in the background and is never waited for: if it cannot be done (the Keychain that refused the Hub also seals what giving it back reads, or the account service does not answer),
  // the page still goes on, this Mac keeps the unfinished reservation, and Settings › Account shows it later (the Hub's start problem, with its own Try again and Undo).
  const RELEASE_TRIES = 20, RELEASE_WAIT_MS = 500;
  async function giveBackHubInBackground() {
    for (let attempt = 0; attempt < RELEASE_TRIES; attempt++) {
      const result = await send('accountSetup', 'releaseStart').catch(() => ({state: 'unavailable'}));
      // 'busy': an account check or a release is under way; 'choose': the reservation is back with the account (and this Mac may use itself on its own).
      if (result.state === 'choose') {
        await send('accountSetup', 'local').catch(() => null);
        return true;
      }
      if (result.state !== 'busy') return false;
      await new Promise(done => setTimeout(done, RELEASE_WAIT_MS));
    }
    return false;
  }
  function leaveHubStart() {
    if (state.step !== 13 || hubStartLeft) return;
    hubStartLeft = true;
    const release = canReleaseStart;
    clearTimeout(setupTimer);
    queuedSetup = null;
    showSetupPending('');
    goLocal('local');
    if (release) giveBackHubInBackground();
  }
  // Just this Mac (and the account-only ways of it): straight on to Import. There is no checklist in between; Back from Import returns to page 2.
  function goLocal(route) {
    state.route = route;
    state.afterChecklist = false;
    show(2);
  }

  function showSetupPending(message) {
    const pending = $('setup-pending');
    pending.hidden = !message;
    pending.textContent = message;
    if (message) document.querySelector('.step:not([hidden]) .foot').before(pending);
  }

  // --- step 9: How will you use Crescent? ---
  // Two ways. "Just this Mac" goes on at once. "On several devices" opens a slider for how many devices and the plans that fit that many (Free: this Mac keeps them in sync; Crescent
  // Cloud and Cloud Plus: we do, up to what each plan says). Every plan card has its own button; pressing it, or anywhere on its card, goes on.
  const several = {open: false, count: DEVICES_MIN};
  // What page 2 calls each choice. (Crescent Cloud and Crescent Cloud Plus are the products' own names: checkout, the accounts site and Settings keep them.)
  const CHOICE_NAMES = {free: 'Self-host (free)', cloud: 'Cloud', 'cloud-plus': 'Cloud Plus'};
  const choiceName = id => CHOICE_NAMES[id] || CLOUD_PRICING.plans[id]?.name || id;
  const NOT_OFFERED = 'This accounts server doesn’t offer Crescent Cloud.';
  // The icon beside each choice's name (drawn by welcome.css from data-icon).
  const PLAN_ICONS = {free: 'hub', cloud: 'cloud', 'cloud-plus': 'cloud-plus'};
  const FREE_PLAN = {
    name: CHOICE_NAMES.free, button: 'Continue free',
    text: 'Syncs your devices from this Mac, over Wi\u2011Fi or your VPN.',
  };
  // This Mac still holds the Hub it hosted before: continuing free brings that same Hub back for the account (said under the Free plan).
  // This Mac holds the Hub setup (it was claimed here and its Recovery Kit is not done): the Self-host card carries on with it.
  const HUB_HELD_NOTE = 'Your Personal Hub is set up on this Mac. Continue to its Recovery Kit.';
  const OLD_HUB_FREE_NOTE = 'Your earlier Hub is still on this Mac. Continuing free reconnects that same Hub to your account: its paired phones stay, and if you saved its Recovery Kit you won’t be asked for it again.';
  const planIds = () => Object.keys(CLOUD_PRICING.plans);
  const widestPlan = () => Math.max(...Object.values(CLOUD_PRICING.plans).map(plan => plan.devices));
  // The plans that fit this many devices: Free always, each Crescent Cloud plan that covers them (plan.devices is the most it covers).
  function plansFor(count) {
    return ['free', ...Object.entries(CLOUD_PRICING.plans).filter(([, plan]) => count <= plan.devices).map(([id]) => id)];
  }

  function buildPlanCards() {
    const cards = [['free', FREE_PLAN.name]].concat(Object.keys(CLOUD_PRICING.plans).map(id => [id, choiceName(id)]));
    $('plan-cards').replaceChildren(...cards.map(([id, name]) => {
      const free = id === 'free';
      const card = el('div', {class: 'plan-card', role: 'group', 'data-plan-card': id, 'aria-labelledby': `plan-name-${id}`, 'aria-describedby': `plan-line-${id} plan-price-${id} plan-text-${id} plan-note-${id}`},
        el('span', {class: 'choice-icon', 'data-icon': PLAN_ICONS[id] || 'cloud', 'aria-hidden': 'true'}),
        el('h3', {class: 'plan-card-name', id: `plan-name-${id}`, text: name}),
        el('p', {class: 'plan-card-line', id: `plan-line-${id}`}),
        el('p', {class: 'plan-card-price', id: `plan-price-${id}`, 'data-price': ''},
          el('s', {class: 'plan-card-was'}), el('b', {class: 'plan-card-now'}), el('span', {class: 'plan-card-per'}), el('span', {class: 'plan-card-offer'})),
        el('p', {class: 'plan-card-text muted', id: `plan-text-${id}`}),
        el('p', {class: 'plan-card-note small muted', id: `plan-note-${id}`}),
        el('span', {class: 'plan-card-spacer', 'aria-hidden': 'true'}),
        el('button', {type: 'button', class: 'btn btn-ghost plan-go', id: `plan-go-${id}`, 'data-plan-go': id, 'data-account-action': free ? 'claim' : undefined,
                      'aria-describedby': `plan-line-${id} plan-text-${id}`}));
      // The picture follows the card the pointer or the keyboard is on: this Mac in the middle for Free, a cloud in the middle for Crescent Cloud.
      previewOn(card, free ? 'free' : 'cloud');
      return card;
    }));
  }

  // Free and the Crescent Cloud plans, from the plans' own data (CLOUD_PRICING) and the browser's answers: each card says what it is, its price, and what its one button does.
  function renderPlanCards() {
    const fit = plansFor(several.count);
    const open = cloudCheckoutAvailable(), entitled = cloud.entitled, personal = open && accountPersonalHub;
    const ready = setupState === 'choose';
    // This Mac holds the Hub setup: the Self-host card goes back to its Recovery Kit step (no new claim); the Cloud cards wait until it is given back.
    const holdsHub = recoveryStates.has(setupState);
    for (const card of $('plan-cards').children) {
      const id = card.dataset.planCard, free = id === 'free', plan = CLOUD_PRICING.plans[id];
      card.hidden = !fit.includes(id);
      const button = card.querySelector('[data-plan-go]'), note = card.querySelector('.plan-card-note');
      let text = '', line = '', noteText = '', go = '', goDisabled = !ready;
      if (free) {
        text = FREE_PLAN.text;
        noteText = oldHubHere && ready ? OLD_HUB_FREE_NOTE : holdsHub ? HUB_HELD_NOTE : '';
        go = FREE_PLAN.button;
        goDisabled = !ready && !holdsHub;
      } else {
        line = `Up to ${plan.devices} devices · ${plan.storageGb} GB`;
        if (entitled) noteText = `${choiceName(entitled.plan)} is active on your account`;
        else if (personal) noteText = 'To move your Personal Hub here, open Settings › Account on your Hub';
        else if (!open) noteText = NOT_OFFERED;
        // Without hosted sync on this accounts server the card stays, its button off.
        go = personal ? '' : entitled ? 'Continue with Cloud →' : 'See plan →';
        goDisabled = !ready || !open;
        const price = card.querySelector('[data-price]');
        price.querySelector('.plan-card-was').textContent = plan.regularPrice ? money(plan.regularPrice.month) : '';
        price.querySelector('.plan-card-now').textContent = money(plan.price.month);
        price.querySelector('.plan-card-per').textContent = '/ month';
        price.querySelector('.plan-card-offer').textContent = plan.offer || '';
      }
      // "Up to 2 devices · 1 GB": each half kept whole, so a narrow card breaks the line only at the dot.
      card.querySelector('.plan-card-line').replaceChildren(...line.split(' · ').flatMap((part, i) => [
        ...(i ? [' · '] : []), el('span', {class: 'nowrap', text: part})]));
      card.querySelector('.plan-card-line').hidden = !line;
      card.querySelector('[data-price]').hidden = free;
      card.querySelector('.plan-card-text').textContent = text;
      card.querySelector('.plan-card-text').hidden = !text;
      note.textContent = noteText;
      note.hidden = !noteText;
      button.textContent = go;
      button.hidden = !go;
      button.disabled = goDisabled;
    }
    // Above what the Crescent Cloud plans cover, only Free is left, and the page says why.
    const beyond = fit.length === 1;
    $('plan-limit').textContent = `Crescent Cloud plans cover up to ${widestPlan()} devices.`;
    $('plan-limit').hidden = !beyond;
    const names = fit.map(choiceName);
    $('plan-status').textContent = `For ${deviceText(several.count)}: ${names.join(', ')}.`;
    holdPlanAreaHeight();
  }

  // The cards and the limit line keep the height of their tallest layout so far (three cards, at 2 devices). Moving the slider adds and removes cards; without this the page
  // would grow and shrink, and scroll, under the pointer that is dragging it.
  let planAreaHeight = 0;
  function holdPlanAreaHeight() {
    const area = $('plan-area');
    if (!area || !area.offsetHeight) return;  // not shown yet: measured when it opens
    // Measured where the cards are, never by letting the area shrink first: even a moment's shrink makes the window pull its scroll position up.
    const top = area.getBoundingClientRect().top;
    let natural = 0;
    for (const child of area.children) {
      if (child.hidden) continue;
      natural = Math.max(natural, child.getBoundingClientRect().bottom - top + (parseFloat(getComputedStyle(child).marginBottom) || 0));
    }
    planAreaHeight = Math.max(planAreaHeight, Math.ceil(natural));
    area.style.minHeight = planAreaHeight ? `${planAreaHeight}px` : '';
  }

  function renderSeveral() {
    $('use-devices').setAttribute('aria-expanded', String(several.open));
    $('devices-panel').hidden = !several.open || devicesRefused();
    const text = deviceText(several.count);
    $('device-count').value = String(several.count);
    $('device-count').setAttribute('aria-valuetext', text);
    $('device-count-text').textContent = text;
    renderPlanCards();
    if (state.step === 9) renderScene();
  }
  function setSeveralOpen(open) {
    several.open = open;
    renderSeveral();
    // Opened, the option goes to the top of the scroll area so the slider and the cards under it are in view ("Just this Mac" may scroll out above); it is never scrolled past.
    if (open) $('use-devices').scrollIntoView?.({block: 'start', behavior: tourReduced.matches ? 'auto' : 'smooth'});
  }
  $('use-devices').addEventListener('click', () => setSeveralOpen(!several.open));
  $('device-count').addEventListener('input', () => {
    several.count = Math.min(DEVICES_MAX, Math.max(DEVICES_MIN, Math.round(Number($('device-count').value)) || DEVICES_MIN));
    renderSeveral();
  });
  previewOn($('use-local'), 'local');
  previewOn($('use-devices'), 'free');
  $('plan-cards').addEventListener('click', event => {
    // Anywhere on a card is its button (which stays the one thing the keyboard and screen readers meet); a card whose button is off or gone does nothing.
    const button = event.target.closest('[data-plan-card]')?.querySelector('[data-plan-go]');
    if (!button || button.disabled || button.hidden || state.step !== 9) return;
    const id = button.dataset.planGo;
    if (id === 'free') return recoveryStates.has(setupState) ? show(10) : requestSetup(button, 'claim');
    // A Crescent Cloud plan: sign in if needed, open checkout, and go on by themselves (checkCloudAccount).
    if (accountPersonalHub || !cloudCheckoutAvailable() || !CLOUD_PRICING.plans[id]) return;
    cloud.plan = id;
    cloud.auto = true;
    show(15);
  });

  function renderHubChoices(message) {
    const hubClaimed = ['resumeHost', 'starting', 'hostError'].includes(setupState);
    const oldHubChoice = ['oldHub', 'retireFailed'].includes(setupState);
    // This Mac holds the Hub setup and has its Recovery Kit (Back came from that step, or Welcome was reopened on it): the page is the ordinary two ways. Just this Mac gives the setup back first;
    // the Self-host card goes back to the Recovery Kit step without a new claim.
    const holdsHub = recoveryStates.has(setupState);
    // (While the account is looked at again, on the way back to this page, the two ways stay on the screen, not yet pressable.)
    const mode = oldHubChoice ? 'old' : hubClaimed ? 'resume'
      : ['choose', 'clientOnly', 'local', 'loading', 'computerSession'].includes(setupState) || holdsHub || noHubConflict ? 'choose' : 'wait';
    hubMode = mode;
    if (oldHubChoice !== oldHubShown) { oldHubShown = oldHubChoice; renderScene(); }
    $('hub-status').textContent = message || (mode === 'choose' && hubWentAway ? 'The Hub on your other Mac was undone, so this Mac needs a new choice.'
      : holdsHub && !canReleaseHub ? 'Your Personal Hub is already set up on this Mac, so it can’t go back to just this Mac here. Continue with Self-host to keep it.' : '');
    $('use-choices').hidden = mode !== 'choose';
    $('use-devices').hidden = devicesRefused();
    $('hub-resume').hidden = mode !== 'resume';
    $('old-hub').hidden = mode !== 'old';
    const waitTitles = {unavailable: 'Can’t reach your account.', releasePending: 'Undoing your Hub setup.', releaseFailed: 'Your Hub setup needs attention.'};
    $('title-9').textContent = hubClaimed ? 'Start your Personal Hub.' : oldHubChoice ? 'Your Hub is on another Mac now.'
      : mode === 'wait' ? waitTitles[setupState] || 'How will you use Crescent?' : 'How will you use Crescent?';
    // Just this Mac, while this Mac holds an unconfirmed Hub setup: one click gives it back (the existing release) and goes on to Import.
    $('use-local').disabled = !(['choose', 'clientOnly', 'computerSession'].includes(setupState) || noHubConflict || (holdsHub && canReleaseHub));
    $('use-local').dataset.releaseFirst = String(holdsHub);
    renderSeveral();
    // This Mac already holds the reservation but its Hub is not running: start it again.
    $('setup-host').disabled = !['resumeHost', 'hostError'].includes(setupState);
    $('setup-host-label').textContent = 'Start my Personal Hub';
    $('setup-host').toggleAttribute('data-primary', mode === 'resume');
    $('setup-host').dataset.accountAction = 'resumeHost';
    // An earlier Hub on this Mac does not stop just this Mac either (it keeps its notice with Retire).
    $('hub-local').hidden = !oldHubChoice;
    $('hub-local-hint').textContent = 'Your Spaces, pins and Today tabs stay on this Mac. You can add devices later in Settings.';
    $('hub-local-hint').hidden = $('hub-local').hidden;
    // "I changed my mind — just use this Mac (no sync)": where the Hub setup can be given back and there is no Just this Mac card to do it (the Hub is waiting to start, or the last give-back failed).
    $('hub-undo').hidden = !canReleaseHub || mode === 'choose';
    $('hub-undo').textContent = setupState === 'releasePending' ? 'Try again' : UNDO_HUB_TEXT;
    $('hub-retry').hidden = !(['unavailable', 'releaseFailed'].includes(setupState) || (noHubConflict && noHubRetry));
    $('hub-signout').hidden = !devicesRefused() || signOutHidden;
  }
  const UNDO_HUB_TEXT = 'I changed my mind — just use this Mac (no sync)';

  function requestSetup(control, action, ...args) {
    return queueSetup({control, action, args, step: state.step, thenLocal: control.dataset.releaseFirst === 'true'});
  }
  function queueSetup(request) {
    if (authPending()) return;
    if (!activeSetup) {
      queuedSetup = null;
      return updateSetup(request);
    }
    if (!activeSetup.control && !queuedSetup) {
      queuedSetup = request;
      showSetupPending('Waiting for the current account check…');
    }
  }

  function runQueuedSetup() {
    const request = queuedSetup;
    queuedSetup = null;
    if (!request || request.step !== state.step ||
        request.control.disabled || request.control.closest('[hidden], details:not([open])')) return false;
    const action = request.control.dataset.accountAction;
    if (action && action !== request.action) return false;
    updateSetup(request);
    return true;
  }

  // --- Reaching the Hub away from home: the optional VPN route (steps 10 and 11; native side crescent/hub_routes.h) ---
  // Left: one row per way the Macs reach each other (the home network, always; the VPN once the switch is on), the switch, and the provider tiles. Right: the routes drawn, or, while the
  // switch is on and a provider is picked, that provider's guide with a prompt to hand to an AI agent and a Check button. The window never changes size and nothing here moves to a new page.
  // The prompt holds only what this page knows about the route (the provider's name and the Hub's private VPN address): never an account, a token, a Recovery Kit or the network's name.
  const VPN_PROVIDERS = [
    {id: 'tailscale', name: 'Tailscale', logo: 'tailscale.svg', network: 'tailnet',
      install: 'Install Tailscale for Mac and open it.', join: 'Sign in with the same Tailscale account as your Hub Mac.',
      hostJoin: 'Sign in, then install Tailscale on your other Mac and sign in with the same account.', keep: 'Turn on “Launch at login” and leave Tailscale connected.',
      hostDoing: 'Install Tailscale on this Mac and sign me in', doing: 'Install Tailscale on this Mac, sign me in', same: 'to the same tailnet as my Hub Mac'},
    {id: 'zerotier', name: 'ZeroTier', logo: 'zerotier.svg', network: 'ZeroTier network',
      install: 'Install ZeroTier One and open it.', join: 'Join the same network ID as your Hub Mac, then approve this Mac in the network’s admin page.',
      hostJoin: 'Create or pick a network, then join the same network ID on your other Mac and approve both.', keep: 'Leave ZeroTier running.',
      hostDoing: 'Install ZeroTier One on this Mac and join my ZeroTier network', doing: 'Install ZeroTier One on this Mac and join the ZeroTier network', same: 'that my Hub Mac is on (approve this Mac in the network’s admin page)'},
    {id: 'wireguard', name: 'WireGuard', logo: 'wireguard.svg', network: 'WireGuard tunnel', typed: true,
      install: 'Install WireGuard for Mac and open it.', join: 'Add the tunnel for the network your Hub Mac is on and turn it on.',
      hostJoin: 'Turn on the tunnel that joins this Mac and your other Mac, then type this Mac’s address on it below.', keep: 'Leave the tunnel on.',
      hostDoing: 'Turn on the WireGuard tunnel that connects this Mac to my other Mac', doing: 'Install WireGuard on this Mac and turn on the tunnel', same: 'that connects it to my Hub Mac'},
    {id: 'warp', name: 'Cloudflare WARP', logo: 'cloudflare.svg', network: 'WARP network',
      install: 'Install the Cloudflare One Client (WARP) and open it.', join: 'Join the same Cloudflare Zero Trust organization as your Hub Mac.',
      hostJoin: 'Join your Zero Trust organization on both Macs, with private network routing between them allowed.', keep: 'Leave WARP connected.',
      hostDoing: 'Install the Cloudflare One Client (WARP) on this Mac and connect it to my Zero Trust organization', doing: 'Install the Cloudflare One Client (WARP) on this Mac and connect it', same: 'to the same Zero Trust organization as my Hub Mac'},
    {id: 'netbird', name: 'NetBird', logo: 'netbird.svg', network: 'NetBird network',
      install: 'Install NetBird for Mac and open it.', join: 'Sign in to the same NetBird account or network as your Hub Mac.',
      hostJoin: 'Sign in, then install NetBird on your other Mac and join the same network.', keep: 'Leave NetBird connected.',
      hostDoing: 'Install NetBird on this Mac and sign me in', doing: 'Install NetBird on this Mac and sign me in', same: 'to the same NetBird network as my Hub Mac'},
    {id: 'other', name: 'Other', icon: 'network', network: 'VPN', typed: true,
      install: 'Use any VPN that gives both Macs private addresses (10.x, 172.16–31.x, 192.168.x or 100.64–127.x).',
      join: 'Connect this Mac to the same VPN as your Hub Mac.', hostJoin: 'Connect both Macs to the same VPN, then type this Mac’s address on it below.', keep: 'Leave the VPN connected.',
      hostDoing: 'Connect this Mac to the VPN that my other Mac uses', doing: 'Connect this Mac to the VPN', same: 'that my Hub Mac is on'},
  ];
  const vpnProvider = id => VPN_PROVIDERS.find(p => p.id === id);
  // "silent": a route verified earlier whose Hub does not answer now (a Hub Mac whose Hub is not running says "Not running"). It goes back to "ready" by itself when the Hub answers.
  const PILLS = {ready: 'Ready', setUp: 'Set up', checking: 'Checking…', unreachable: 'Unreachable', silent: 'Not answering'};
  // When the Hub last answered, in the person's own clock: the time today, the weekday within the last days, else the date.
  function reachedAt(ms) {
    const when = new Date(ms), now = new Date();
    const time = when.toLocaleTimeString([], {hour: 'numeric', minute: '2-digit'});
    if (when.toDateString() === now.toDateString()) return time;
    const recent = now - when < 6 * 864e5;
    return `${when.toLocaleDateString([], recent ? {weekday: 'short'} : {month: 'short', day: 'numeric'})}, ${time}`;
  }
  const lastReachedText = ms => ms > 0 ? `last reached ${reachedAt(ms)}` : 'verified earlier';
  const route = {
    visit: 0, seq: 0, native: null, on: false, touched: false, provider: '', describing: '', tab: 'guide',
    checking: false, copied: 0, typed: '', copyTimer: 0, autoChecked: new Set(),
    typedInput: el('input', {type: 'text', id: 'route-typed', placeholder: '10.66.66.2', maxlength: 15, autocomplete: 'off', inputmode: 'decimal', spellcheck: 'false'}),
  };
  route.typedInput.addEventListener('input', () => { route.typed = route.typedInput.value; });
  route.typedInput.addEventListener('keydown', event => {
    if (event.key === 'Enter') { event.preventDefault(); event.stopPropagation(); checkRoute(); }
  });

  const routeRole = () => state.step === 10 ? 'host' : 'client';
  // The panel belongs to a Hub that is here: this Mac's own, on its Recovery Kit step, or the one this Mac joined.
  function routeActive() {
    if (state.step === 10) return recoveryStates.has(setupState);
    return state.step === 11 && clientHubHere && !setupHosted && !['initialized', 'managed'].includes(setupState);
  }
  const routeStageShown = () => routeActive() && (state.step === 11 || route.on);

  function lu(name, size = 15, cls = '') {
    const node = svg('svg', {class: ('lu ' + cls).trim(), width: size, height: size, viewBox: '0 0 24 24', 'aria-hidden': 'true', focusable: 'false'});
    node.append(svg('use', {href: '#lu-' + name}));
    return node;
  }
  const routeVpn = () => route.native?.vpn || {};
  const routeSaved = () => !!routeVpn().saved;

  function resetRoute() {
    route.visit++; route.seq++; route.native = null; route.on = false; route.touched = false; route.provider = ''; route.describing = '';
    route.tab = 'guide'; route.checking = false; route.copied = 0; route.typed = ''; route.typedInput.value = '';
    clearTimeout(route.copyTimer);
  }

  function applyRouteAnswer(answer) {
    route.describing = '';
    route.native = answer && answer.role && answer.role !== 'none' ? answer : null;
    const vpn = routeVpn();
    if (!route.touched && route.native) {
      route.on = !!vpn.saved;
      if (vpn.saved && vpn.provider) route.provider = vpn.provider;
    }
    if (vpn.declined) route.on = false;  // Turn off may have happened in Settings.
    // A Mac that joined follows the Hub's own choice of provider: the address on offer is on that VPN.
    if (route.native?.role === 'client' && vpn.saved && vpn.provider) route.provider = vpn.provider;
    renderRoute();
    renderScene();
    autoCheckRoute();
  }

  // A Mac that is already on the VPN checks by itself, once per visit and provider, instead of waiting for Check connection: the Hub Mac when the
  // route is turned on, a provider picked and this Mac's own address on it found (not one the person types, WireGuard and Other); the joining Mac
  // when it is on the VPN and its Hub offers an address there. Only for an enabled, unchecked route: exactly 'none' with "Set up" ("checking"
  // is a probe under way or a route verified earlier, and an answer missing either says nothing); an answer already given stays until the button.
  function autoCheckRoute() {
    if (route.checking || route.describing || !routeActive() || !route.provider || !route.on) return;
    const vpn = routeVpn(), role = routeRole();
    if (vpn.declined || vpn.detail !== 'none' || vpn.pill !== 'setUp') return;
    const onIt = role === 'host' ? !!vpn.thisMac && !vpn.needsTyped : vpn.onVpn === true && !!vpn.address;
    const key = `${route.visit}:${role}:${route.provider}`;
    if (!onIt || route.autoChecked.has(key)) return;
    route.autoChecked.add(key);
    setTimeout(() => { if (route.on && `${route.visit}:${routeRole()}:${route.provider}` === key) checkRoute(); }, 0);
  }

  async function refreshRoute(action = 'describe', ...args) {
    if (!routeActive()) { renderRoute(); return; }
    if (route.checking && action === 'describe') return;  // a check is under way: its answer is the one that counts
    const mine = ++route.seq, visit = route.visit;
    const answer = await send('hubRoutes', action, ...args).catch(() => null);
    if (mine !== route.seq || visit !== route.visit || !routeActive()) return;
    applyRouteAnswer(answer);
  }

  async function checkRoute() {
    if (route.checking || !routeActive() || !route.on || routeVpn().declined || (routeRole() === 'host' && !route.provider)) return;
    const visit = route.visit, role = routeRole(), provider = route.provider;
    // Still the check this page started: the same visit, step, role and provider.
    const current = () => visit === route.visit && routeActive() && routeRole() === role && route.provider === provider;
    route.checking = true;
    renderRoute();
    let answer = null;
    // Before retrying a busy check, read the current native state in case Settings turned the route off during the wait.
    for (let attempt = 0; attempt < 10 && current() && route.on; attempt++) {
      if (attempt > 0) {
        await new Promise(done => setTimeout(done, 700));
        if (!current() || !route.on) break;
        const latest = await send('hubRoutes', 'describe', provider).catch(() => null);
        if (!current() || !route.on || latest?.role !== role) break;
        if (latest.vpn?.declined) {
          answer = latest;
          break;
        }
      }
      answer = await send('hubRoutes', 'check', provider, route.typed).catch(() => null);
      if (!answer?.busy || answer.vpn?.declined) break;
    }
    if (visit !== route.visit) return;
    route.checking = false;
    // The Hub Mac's check records the route. Switched off while it ran, the native side already publishes nothing (setRouteOn sent Turn off, which
    // outranks any check started before it, even once this page has gone: hub_routes.h); this only takes out a record that is still there.
    if (role === 'host' && !route.on && answer?.vpn?.saved) answer = (await send('hubRoutes', 'off').catch(() => null)) || answer;
    route.seq++;
    if (!current() || (answer?.busy && !answer.vpn?.declined)) {
      // Another provider was picked (or the step left) while it ran, or it never got past "busy" (the switch was turned off during a wait): its answer is not
      // shown; the page reads where it is now.
      if (visit === route.visit && routeActive()) refreshRoute('describe', route.provider); else renderRoute();
      return;
    }
    applyRouteAnswer(answer);
    if (routeVpn().pill === 'ready') route.tab = 'diagram';
    renderRoute();
    renderScene();
  }

  async function setRouteOn(on) {
    route.touched = true;
    route.on = on;
    route.tab = 'guide';
    // Off is always said to the native side: a saved route is taken out, a running check (the Hub Mac's would record the route when it returns) is
    // outranked, and with neither, the opt-out is kept, so a route the Hub offers later is not checked by itself without another Turn on.
    if (!on && routeActive()) {
      route.seq++;
      const visit = route.visit;
      const answer = await send('hubRoutes', 'off').catch(() => null);
      if (visit === route.visit) { route.native = answer?.role && answer.role !== 'none' ? answer : route.native; }
    } else if (on) {
      // The last answer can predate a Turn off in Settings. Send the explicit opt-in every time the switch is turned on.
      refreshRoute('on', route.provider);
    }
    renderRoute();
    renderScene();
  }

  function pickProvider(id) {
    if (routeRole() === 'client' && routeSaved() && routeVpn().provider !== id) return;
    route.provider = id;
    route.tab = 'guide';
    // This Mac's own address on that VPN is read at once (from its own network interfaces). When it is there the route is checked by itself (autoCheckRoute). Until that answer arrives the page says it is
    // looking: the answer made before this pick (for another provider, or none) says nothing about this one, and must not be read as "isn’t on it yet".
    route.describing = id;
    renderRoute();
    refreshRoute('describe', id);
  }

  async function copyPrompt() {
    const text = routePrompt();
    let ok = false;
    try { await navigator.clipboard.writeText(text); ok = true; } catch {
      const area = el('textarea', {'aria-hidden': 'true', style: {position: 'fixed', opacity: '0'}});
      area.value = text;
      document.body.append(area);
      area.select();
      try { ok = document.execCommand('copy'); } catch { ok = false; }
      area.remove();
    }
    route.copied = ok ? 1 : -1;
    $('announce').textContent = ok ? 'Prompt copied' : 'Couldn’t copy the prompt';
    renderRoute();
    clearTimeout(route.copyTimer);
    route.copyTimer = setTimeout(() => { route.copied = 0; renderRoute(); }, 1800);
  }

  // What the prompt says: only the provider and the Hub's private VPN address, if this page knows it.
  function routePrompt() {
    const p = vpnProvider(route.provider);
    if (!p) return '';
    const vpn = routeVpn();
    if (routeRole() === 'client') {
      const addr = vpn.address || '';
      return `${p.doing} ${p.same}${addr ? ` (${addr})` : ''}, turn on launch at login if it has that option, then check that this Mac can reach ${addr || 'my Hub Mac'}.`;
    }
    return `${p.hostDoing}, then tell me ${p.typed ? 'this Mac’s IPv4 address on it' : `this Mac’s ${p.name} IPv4 address`}.`;
  }

  // The status line under the guide, from what the native side said (never from what this page assumed).
  function routeStatus() {
    const p = vpnProvider(route.provider), vpn = routeVpn(), role = routeRole();
    const addr = vpn.address || vpn.thisMac || '';
    const name = p?.name || 'the VPN';
    if (route.checking) return {kind: 'wait', text: role === 'client' ? `Testing ${addr || 'your Hub'} from this Mac…` : `Testing ${addr || 'this Mac’s address'}…`};
    if (route.describing) return {kind: 'wait', text: `Looking for this Mac on ${name}…`};
    switch (vpn.detail) {
      case 'ready': return {kind: 'ok', text: role === 'client' ? `This Mac reached your Hub at ${addr}.` : `Your Hub answers on ${addr}. Your other Mac can reach it from anywhere on ${name}.`};
      case 'noRecord': return {kind: 'idle', text: 'Your Hub Mac hasn’t turned on a VPN route yet. Turn it on there first.'};
      case 'notOnVpn': return {kind: 'idle', text: `This Mac isn’t on your ${p?.network || 'VPN'} yet`};
      case 'wentQuiet': return {kind: 'bad', text: `Your Hub didn’t answer just now${vpn.lastReached > 0 ? ` (this Mac last reached it at ${addr}, ${reachedAt(vpn.lastReached)})` : ''}. Check connection to try again; this Mac asks again by itself.`};
      case 'hubNoAnswer': return {kind: 'bad', text: `${name} is on, but your Hub Mac didn’t answer at ${addr}. Is ${name} on there too?`};
      case 'wrongDevice': return {kind: 'bad', text: `Something answered at ${addr}, but it isn’t your Hub, so Crescent didn’t use it.`};
      case 'hubOff': return {kind: 'bad', text: 'Your Hub isn’t running on this Mac right now.'};
      case 'noAddress': return {kind: 'idle', text: `This Mac isn’t on ${name} yet. Finish the steps, then check.`};
      case 'notListening': return {kind: 'bad', text: `This Mac is at ${addr} on ${name}, but the Hub didn’t answer there. A firewall may be blocking it.`};
      case 'badAddress': return {kind: 'bad', text: 'That isn’t an address of this Mac. Use a private one such as 10.x.x.x or 100.x.x.x that this Mac has on the VPN.'};
      default:
        // Found on this Mac's own interfaces, not yet confirmed with the Hub: say where this Mac is, and that Check connection is what confirms it.
        if (role === 'host' && vpn.thisMac) return {kind: 'idle', text: `This Mac is at ${vpn.thisMac}. Check connection to make sure your Hub answers there.`};
        if (role === 'client' && vpn.onVpn === true && vpn.address)
          return {kind: 'idle', text: `This Mac is on your ${p?.network || 'VPN'}${vpn.thisMac ? ` at ${vpn.thisMac}` : ''}. Check connection to reach your Hub at ${vpn.address}.`};
        return {kind: 'idle', text: 'Not checked yet'};
    }
  }

  function routeRow(kind, icon, name, sub, pill, pillText) {
    return el('div', {class: 'route-row', 'data-route': kind},
      el('span', {class: 'route-icon', 'aria-hidden': 'true'}, lu(icon, 15)),
      el('div', {class: 'route-text'}, el('span', {class: 'route-name', text: name}), el('small', {text: sub})),
      el('span', {class: `pill pill-${pill}`, text: pillText || PILLS[pill] || PILLS.setUp}));
  }

  function routeLeft() {
    const role = routeRole(), n = route.native, lan = n?.lan || {}, vpn = routeVpn();
    const out = [];
    // A Hub Mac whose Hub is not running says so (it never keeps saying Ready), and a joining Mac whose Hub is not answering now says "Not answering" with when it last did.
    const hubStopped = role === 'host' && n?.hubRunning === false;
    const lanSub = role === 'host'
      ? (hubStopped ? 'Your Hub isn’t running on this Mac' : lan.address ? `${lan.address} · this Mac hosts your Hub` : 'This Mac hosts your Hub')
      : lan.pill === 'silent' ? `${lan.address ? lan.address + ' · ' : ''}${lastReachedText(lan.lastReached)}`
      : lan.pill === 'ready' && lan.address ? `${lan.address} · verified`
      : lan.pill === 'checking' || !n ? 'Looking for your Hub on this network…' : 'Your Hub isn’t answering on this network';
    out.push(routeRow('lan', 'wifi', lan.label || 'Same Wi-Fi', lanSub, role === 'host' ? (hubStopped ? 'silent' : 'ready') : (lan.pill || 'checking'), hubStopped ? 'Not running' : ''));
    const p = vpnProvider(route.provider);
    if (route.on) {
      const pill = route.checking || route.describing ? 'checking' : (vpn.pill || 'setUp');
      let sub;
      if (!p) sub = 'Pick a provider below';
      else if (route.describing) sub = `Looking for this Mac on ${p.name}…`;
      else if (role === 'client') sub = vpn.address
        ? (pill === 'ready' ? `${vpn.address} · verified` : pill === 'silent' ? `${vpn.address} · ${lastReachedText(vpn.lastReached)}` : pill === 'unreachable' ? `${vpn.address} · ${vpn.detail === 'wrongDevice' ? 'not your Hub' : 'no answer from your Hub Mac'}`
          : vpn.onVpn === true && vpn.thisMac ? `This Mac is at ${vpn.thisMac} · your Hub Mac offers ${vpn.address}` : `Your Hub Mac offers ${vpn.address}`)
        : 'Your Hub Mac hasn’t offered a VPN address';
      else sub = vpn.thisMac ? `This Mac is at ${vpn.thisMac}` : vpn.saved && vpn.address ? vpn.address : `This Mac isn’t on ${p.name} yet`;
      out.push(routeRow('vpn', 'shield-check', p?.name || 'VPN', sub, pill, pill === 'silent' && role === 'host' ? 'Not running' : ''));
    }
    out.push(el('button', {type: 'button', class: 'route-switch', id: `route-switch-${role}`, role: 'switch', 'aria-checked': String(route.on), 'data-rid': 'switch',
        'aria-describedby': `route-hint-${role}`},
      lu('shield-check', 14), el('span', {class: 'route-switch-label', text: role === 'host' ? 'Reach this Hub away from home' : 'Also reach your Hub away from home'}),
      el('span', {class: 'sw', 'aria-hidden': 'true'})));
    if (route.on) {
      const locked = role === 'client' && vpn.saved;
      out.push(el('div', {class: 'route-tiles', role: 'radiogroup', 'aria-label': 'VPN provider'}, ...VPN_PROVIDERS.map(prov =>
        el('button', {type: 'button', class: 'route-tile', role: 'radio', 'data-provider': prov.id, 'data-rid': `tile-${prov.id}`,
            'aria-checked': String(route.provider === prov.id), 'aria-disabled': locked && vpn.provider !== prov.id ? 'true' : undefined},
          el('span', {class: 'tile-logo', 'aria-hidden': 'true'}, prov.logo ? el('img', {src: prov.logo, alt: ''}) : lu(prov.icon, 14)),
          el('span', {class: 'tile-name', text: prov.name})))));
      if (role === 'host' && p?.typed) {
        route.typedInput.value = route.typed;
        route.typedInput.title = 'A private address such as 10.x.x.x or 100.x.x.x that this Mac has on the VPN.';
        out.push(el('label', {class: 'route-typed'}, el('span', {text: `This Mac’s address on ${p.name}`}), route.typedInput));
      }
    }
    out.push(el('p', {class: 'small muted route-hint', id: `route-hint-${role}`,
      text: route.on ? (role === 'host' ? 'Your other Mac needs the same provider. Wi-Fi keeps working either way.' : 'Wi-Fi is tried first at home; the VPN is tried too.')
        : role === 'host' ? 'Optional. Your other Mac syncs over the same Wi-Fi without it.' : 'Optional. Wi-Fi is enough while both Macs are at home.'}));
    return out;
  }

  function routeNode(icon, label) {
    return el('span', {class: 'rd-node'}, lu(icon, 13), label);
  }
  function routeWire(name, ready) {
    return el('span', {class: 'rd-wire', 'data-state': ready ? 'ready' : 'idle'}, name, ready ? lu('check', 11) : lu('circle-dashed', 11));
  }
  function routeDiagram() {
    const role = routeRole(), n = route.native, vpn = routeVpn();
    const wifiReady = role === 'host' ? n?.hubRunning !== false : n?.lan?.pill === 'ready';
    const vpnShown = route.on && !!vpnProvider(route.provider);
    const vpnReady = vpnShown && vpn.pill === 'ready';
    const me = role === 'host' ? routeNode('monitor', 'This Mac · Hub') : routeNode('laptop', 'This Mac');
    const peer = role === 'host' ? routeNode('laptop', 'Your other Mac') : routeNode('monitor', 'Your Hub Mac');
    const lines = [el('div', {class: 'rd-line', 'data-route': 'lan'}, me.cloneNode(true), routeWire('Wi-Fi', wifiReady), peer.cloneNode(true))];
    if (vpnShown) lines.push(el('div', {class: 'rd-line', 'data-route': 'vpn'}, me.cloneNode(true), routeWire(vpnProvider(route.provider).name, vpnReady), peer.cloneNode(true)));
    const both = vpnReady && wifiReady;
    const name = vpnProvider(route.provider)?.name;
    const head = both ? 'Home and away'
      : role === 'host' ? 'This Mac hosts your Hub' : 'Your other Mac hosts the Hub';
    const copy = both
      ? (role === 'host' ? `Your other Mac reaches this Hub on Wi-Fi at home and on ${name} everywhere else.` : `Crescent uses Wi-Fi when both Macs are on it and ${name} everywhere else.`)
      : role === 'host' ? 'Keep Crescent Browser open here. Your other Mac syncs on the same Wi-Fi.'
      : 'Keep Crescent Browser open on your Hub Mac. This Mac syncs on the same Wi-Fi.';
    return el('div', {class: 'route-diagram'}, ...lines, el('h3', {class: 'rd-head', text: head}), el('p', {class: 'rd-copy', text: copy}));
  }

  function routeGuide() {
    const role = routeRole(), p = vpnProvider(route.provider);
    const status = routeStatus();
    const vpn = routeVpn();
    const steps = [p.install, role === 'client' ? p.join : p.hostJoin, p.keep];
    const checkLabel = vpn.pill === 'unreachable' && !route.checking ? 'Check again' : 'Check connection';
    const statusIcon = route.checking ? lu('loader-circle', 14, 'spin') : status.kind === 'ok' ? lu('check', 14) : status.kind === 'bad' ? lu('circle-alert', 14) : lu('circle-dashed', 14);
    return el('div', {class: 'route-guide'},
      el('h3', {class: 'rs-title', text: role === 'client' ? `Put this Mac on your ${p.network}` : `Put this Mac on ${p.id === 'other' ? 'a VPN' : p.name}`}),
      el('ol', {class: 'rs-steps'}, ...steps.map(text => el('li', {text}))),
      el('div', {class: 'rs-agent'}, lu('bot', 13), 'Let your AI agent do it'),
      el('div', {class: 'rs-prompt'},
        el('div', {class: 'rs-prompt-text', id: 'route-prompt', text: routePrompt()}),
        el('button', {type: 'button', class: 'rs-copy', id: 'route-copy', 'data-rid': 'copy', 'data-copied': route.copied > 0 ? '' : undefined,
            'aria-label': route.copied > 0 ? 'Copied' : 'Copy prompt', title: route.copied > 0 ? 'Copied' : route.copied < 0 ? 'Couldn’t copy' : 'Copy prompt'},
          lu(route.copied > 0 ? 'check' : 'copy', 13), route.copied > 0 ? el('span', {class: 'rs-copied', text: 'Copied'}) : null)),
      el('div', {class: `rs-status rs-${status.kind}`},
        el('span', {class: 'rs-icon', 'aria-hidden': 'true'}, statusIcon),
        el('span', {class: 'rs-status-text', id: 'route-result', role: 'status', text: status.text}),
        el('button', {type: 'button', class: 'btn btn-ghost rs-check', id: 'route-check', 'data-rid': 'check', disabled: route.checking ? true : undefined},
          lu('refresh-cw', 12), checkLabel)));
  }

  function routeRight() {
    const p = vpnProvider(route.provider);
    const tabs = route.on && p ? [el('div', {class: 'rs-tabs', role: 'tablist'},
      el('button', {type: 'button', role: 'tab', id: 'route-tab-guide', 'data-rid': 'tab-guide', 'aria-selected': String(route.tab === 'guide'), text: `Set up ${p.name}`}),
      el('button', {type: 'button', role: 'tab', id: 'route-tab-diagram', 'data-rid': 'tab-diagram', 'aria-selected': String(route.tab === 'diagram'), text: 'Diagram'}))] : [];
    const guide = route.on && p && route.tab === 'guide';
    return [...tabs, guide ? routeGuide() : routeDiagram()];
  }

  function renderRoute() {
    const hostPanel = $('route-panel-host'), clientPanel = $('route-panel-client'), stage = $('route-stage');
    const active = routeActive();
    hostPanel.hidden = !(active && state.step === 10);
    clientPanel.hidden = !(active && state.step === 11);
    // A panel that is not showing holds nothing (no stale rows or tiles from the other Mac's role).
    for (const panel of [hostPanel, clientPanel]) if (panel.hidden) panel.replaceChildren();
    const shown = routeStageShown();
    stage.hidden = !shown;
    for (const step of [10, 11]) document.querySelector(`.step[data-step="${step}"]`).dataset.routeOn = String(active && state.step === step && route.on);
    if (!active) return;
    const focused = document.activeElement?.dataset?.rid;
    const caret = document.activeElement === route.typedInput ? [route.typedInput.selectionStart, route.typedInput.selectionEnd] : null;
    (state.step === 10 ? hostPanel : clientPanel).replaceChildren(...routeLeft());
    if (shown) stage.replaceChildren(...routeRight());
    if (caret) { route.typedInput.focus({preventScroll: true}); route.typedInput.setSelectionRange(...caret); }
    else if (focused) document.querySelector(`[data-rid="${CSS.escape(focused)}"]`)?.focus({preventScroll: true});
  }

  document.addEventListener('click', event => {
    const target = event.target.closest?.('[data-rid], [data-provider]');
    if (!target || !routeActive() || target.closest('.step[hidden]')) return;
    const rid = target.dataset.rid || '';
    if (rid === 'switch') setRouteOn(!route.on);
    else if (target.dataset.provider) { if (target.getAttribute('aria-disabled') !== 'true') pickProvider(target.dataset.provider); }
    else if (rid === 'check') checkRoute();
    else if (rid === 'copy') copyPrompt();
    else if (rid === 'tab-guide' || rid === 'tab-diagram') { route.tab = rid === 'tab-guide' ? 'guide' : 'diagram'; renderRoute(); }
  });
  // The tabs and the provider tiles are in the page's right and left panes; the right pane's buttons are not inside a step, so they are checked by what is shown.

  async function updateSetup(request = {action: 'lookup', args: []}) {
    if (activeSetup || authPending() || !accountSteps.has(state.step)) return;
    clearTimeout(setupTimer);
    activeSetup = request;
    if (state.step === 1) renderAccountOptions();
    const {action, args} = request;
    if (state.step === 9 && ['claim', 'resumeHost'].includes(action)) show(13, {load: false});
    if (state.step === 13) {
      showSetupPending('');
      // Try again always shows the start again: the old problem is cleared, and the page says it is starting until the new answer comes.
      if (request.control && action === 'retryStart') {
        hubStartBusy = 'retry';
        hubStartProblem = '';
        hubStartTried = '';
        renderHubStart();
      }
    } else if (request.control) showSetupPending('Updating your account setup…');
    const requestStep = state.step;
    if (requestStep === 10) $('kit-back').disabled = !!request.control;
    const result = await send('accountSetup', action, ...args).catch(() => ({state: 'unavailable'}));
    activeSetup = null;
    if (requestStep === 13) {
      hubStartBusy = '';
      renderHubStart();
    }
    if (requestStep === 10) $('kit-back').disabled = false;
    if (!accountSteps.has(state.step)) return;
    if (requestStep !== state.step) {
      if (!runQueuedSetup()) updateSetup();
      return;
    }
    if (result.state === 'busy') {
      if (requestStep === 13 && request.control && action === 'retryStart') {
        hubStartBusy = 'retry';
        renderHubStart();
      }
      setupTimer = setTimeout(() => {
        if (!runQueuedSetup()) updateSetup(request);
      }, 500);
      return;
    }
    const previousState = setupState;
    setupState = result.state;
    // The kit file was written to the download folder (native 'downloadKit'): it is not confirmed by that.
    if (setupState === 'kitDownloaded' && result.kitFile) { kitFile = result.kitFile; kitFolder = result.kitFolder || ''; kitFileStatus = ''; }
    canReleaseHub = result.canRelease === true;
    canReleaseStart = result.canReleaseStart === true;
    oldHubHere = result.oldHub === true;
    if (result.reusedHub === true) hubReusedNote = true;
    setupHosted = result.hosted === true;
    accountPersonalHub = result.personalHub === true;
    if (['guest', 'changed', 'conflict', 'choose', 'rejoinFailed'].includes(setupState)) {
      hubReusedNote = false;
      if (setupState !== 'choose') hubWentAway = false;
      kitFile = '';
      kitFolder = '';
      kitFileStatus = '';
      routeEdited = false;
      routeShown = false;
      $('hub-endpoint').value = '';
      $('hub-route-options').open = false;
      if (setupState !== 'choose') queuedSetup = null;
    }
    if (request.thenLocal && ['release', 'releaseStart'].includes(action) && setupState === 'choose') {
      // The reservation is free again, so local-only is now valid on this Mac.
      return updateSetup({control: request.control, action: 'local', args: []});
    }
    // Continue on the Recovery Kit step: the kit is in the download folder, so now (and only now) it is confirmed. A kit that was not written is never confirmed: the page stays and says why.
    if (request.thenConfirm && action === 'downloadKit' && setupState === 'kitDownloaded') {
      return updateSetup({control: request.control, action: 'confirmKit', args: []});
    }
    // Just this Mac is settled: on to Import, with no page in between.
    if (setupState === 'local') {
      showSetupPending('');
      document.body.dataset.ready = 'true';
      goLocal('local');
      return;
    }
    // This Mac made (or is making) the account's library on Crescent Cloud: the checklist is where that is finished, with its Recovery Kit.
    // A person who went back from it before the library existed gets the Hub choices again.
    if (setupHosted && result.hostedFounder === true && cloudFounderStates.has(setupState)) {
      if (cloudSetup.letGo && !['cloudKit', 'cloudReady'].includes(setupState)) setupState = 'choose';
      else {
        showSetupPending('');
        document.body.dataset.ready = 'true';
        cloudSetup.token++;
        applyCloudSetup(result);
        openChecklist();
        return;
      }
    }
    let destination = state.step;
    if (['loading', 'guest', 'local', 'changed', 'conflict', 'rejoinFailed'].includes(setupState)) destination = 1;
    else if (setupState === 'starting') destination = 13;
    else if (hostStates.has(setupState) || (requestStep === 13 && setupState === 'unavailable')) destination = 9;
    // This sign-in cannot make a Hub (email and password): Continue free, or a lookup, is answered on "How will you use Crescent?", where just this Mac and Sign out are the way on.
    else if (setupState === 'computerSession' && [1, 9, 13].includes(requestStep)) destination = 9;
    else if (recoveryStates.has(setupState)) destination = stayOnHubChoices ? 9 : 10;
    else if (clientStates.has(setupState)) destination = 11;
    // This Mac's Hub is finished (its Recovery Kit was saved here earlier): Welcome was reopened, or the Hub was started again for it. The
    // person has done the kit step, so Welcome goes on to the step after it and never asks for the kit again. A Mac that is still on its own
    // Recovery Kit step (confirming it now) or on the Hub choices (it came back from the kit) stays where it is.
    const pastKit = setupState === 'host' && !stayOnHubChoices && [1, 13].includes(requestStep);
    if (pastKit) {
      state.route = 'host';
      destination = 2;
    }
    // The same Hub did not start by itself: that is the loader's page (Try again), not the Hub choices (they would ask the person to claim again).
    const finishedStartFailed = setupState === 'hostError' && result.hubFinished === true && !stayOnHubChoices && requestStep !== 13;
    if (finishedStartFailed) destination = 13;
    // This Mac was connecting to (or waiting for) the Hub of another Mac and the account no longer has one: that Mac undid its setup.
    // Go back to waiting for a Hub on the other Mac, from where Back leads to the Hub choices. The native side has already forgotten
    // the old connection by the time it answers 'choose'.
    if (requestStep === 11 && setupState === 'choose' && lostHubStates.has(previousState)) hubWentAway = true;
    // The account has no Hub yet, but this Mac cannot host one (another account's connection here, or leftover sync data): the person is asked how to use Crescent on page 2,
    // where "Just this Mac" is the way on. (The conflict's name alone is not enough: another account's saved pairing is refused whatever this account has, so the lookup's
    // own answer must say there is no Hub. Every other refusal stays on page 1 with Check again and Sign out.)
    noHubConflict = setupState === 'conflict' && accountsWithoutHub.has(result.conflict) && result.accountHasNoHub === true;
    noHubRetry = noHubConflict && !refusalsWithoutRetry.has(result.conflict);
    signOutHidden = result.signOutBlocked === true;
    if (noHubConflict) destination = 9;
    if (stayOnHubChoices && destination === 11 && !['initialized', 'managed'].includes(setupState)) destination = 9;
    if (requestStep === 13) {
      // The loader keeps its two exits when the start fails. A start that was tried again and did not begin (the account answers 'resumeHost': the reservation is held, the Hub is not running)
      // is a failure too, never a silent no-op, and the page does not bounce to the Hub choices.
      if (setupState === 'hostError' || (action === 'retryStart' && setupState === 'resumeHost')) {
        hubStartProblem = hubStartText(result);
        if (action === 'retryStart') hubStartTried = `Tried again at ${new Date().toLocaleTimeString([], {hour: 'numeric', minute: '2-digit'})}.`;
        destination = 13;
      } else {
        hubStartProblem = '';
        hubStartTried = '';
        if (action === 'retryStart' && setupState === 'starting') armHubStartTimer();
      }
    }
    // Signing in from the Crescent Cloud checkout comes back to it, with the plan still chosen.
    // (An account with a Personal Hub goes there too: it is told why there is nothing to pay.)
    if (cloud.resume && requestStep === 1 && (destination === 9 || accountPersonalHub)) destination = 15;
    if (destination !== state.step) {
      // The response already represents this account step (the import step is the exception: it still has to load its sources).
      show(destination, {focus: false, load: pastKit});
      $(`title-${destination}`).focus();
      if (destination === 15) enterCloudCheckout();
    }
    if (finishedStartFailed) {
      hubStartProblem = hubStartText(result);
      renderHubStart();
    }
    if (setupState !== 'loading') document.body.dataset.ready = 'true';
    if (state.step === 13) renderHubStart();
    const paired = result.paired ?? result.routeAvailable;
    const status = setupState === 'hubOffline' && paired
      ? 'This Mac is paired and waiting for a successful sync with your Hub.'
      : setupState === 'conflict' ? conflictMessages[result.conflict] ?? conflictMessages.other : setupMessages[setupState];
    // (These three are worded here, never by whatever message the account view holds.)
    const ownWords = ['releaseFailed', 'releasePending', 'computerSession'].includes(setupState);
    const message = action === 'release' && setupState === 'choose' ? 'Hub reservation released. Either Mac can now host.'
      : ownWords ? status : result.message || status || '';
    $('setup-message').textContent = message;
    // Page 1 only signs in: it never offers a way on without the account. A refusal of an account that has a Hub, or an account that could not be checked, offers Check again and Sign out here.
    // (An account that has no Hub yet but whose Mac cannot host one is answered on page 2: see noHubConflict.)
    $('setup-retry').hidden = !['changed', 'conflict', 'unavailable', 'rejoinFailed', 'signOutBlocked', 'signOutMoving', 'moving'].includes(setupState) || (setupState === 'conflict' && refusalsWithoutRetry.has(result.conflict));
    // Sign out is the way out of every refusal of an account that has a Hub, or could not be checked; the refusals waiting cannot change keep it too (use the other account: its pairing and Hub are untouched).
    // Never where native refuses it: the last Profile signed in to the account that hosts this Mac's Hub (native answers signOutBlocked, which keeps Check again). A second Profile of the same
    // account on the Hub computer may sign out (the other keeps the Hub), so hostsHub alone does not hide the button.
    $('setup-signout').hidden = result.signOutBlocked === true ||
      (!['conflict', 'unavailable', 'changed', 'rejoinFailed'].includes(setupState) && !(setupState === 'conflict' && refusalsWithoutRetry.has(result.conflict)));
    renderAccountOptions();

    renderHubChoices(message);
    $('kit-undo').hidden = !canReleaseHub;
    $('kit-undo').textContent = setupState === 'releasePending' ? 'Try again' : UNDO_HUB_TEXT;
    $('kit-retry').hidden = setupState !== 'unavailable';

    if (setupState === 'kitFileError') kitFileStatus = KIT_FILE_ERROR;
    // A kit that did not get confirmed after it was written: it stays on this step, and the next Continue only confirms it.
    else if (action === 'confirmKit' && !result.recoveryKitSaved && state.step === 10) kitFileStatus = KIT_NOT_CONFIRMED;
    $('kit-status').textContent = result.recoveryKitSaved ? 'Recovery Kit saved.' : kitFileStatus || message;
    renderKitFile();
    $('kit-save').disabled = !result.recoveryKitAvailable;
    $('kit-continue').disabled = setupState === 'unavailable' || (!result.recoveryKitSaved && !result.recoveryKitAvailable);
    $('kit-continue').dataset.saved = String(!!result.recoveryKitSaved);
    if (action === 'confirmKit' && result.recoveryKitSaved && state.step === 10) {
      state.route = 'host';
      show(2);
      return;
    }

    const connected = setupState === 'connected';
    const initialized = setupState === 'initialized';
    const managed = setupState === 'managed';
    // A joined Mac: 'connected' is itself the proof; otherwise the native fact. Only a Mac that is in a client state and has a replica of the Hub can be one.
    const joinedClient = (result.joined === true || connected) && ['connected', 'connecting', 'hubOffline', 'waiting'].includes(setupState);
    if (!clientStates.has(setupState)) joinedAnswering = null;
    else if (connected) joinedAnswering = true;
    else if (joinedClient && setupState !== 'connecting') joinedAnswering = false;
    const answering = connected || (joinedClient && joinedAnswering === true);
    const silent = joinedClient && !answering && joinedAnswering === false;
    const checking = joinedClient && !answering && !silent;
    $('title-11').textContent = answering ? 'Your Hub is here.' : silent ? 'Your Hub isn’t answering.' : checking ? 'Checking your Hub.'
      : initialized ? 'Your Hub is on this Mac.'
      : managed ? 'Your account uses Crescent Cloud.' : setupState === 'connecting' ? 'Connecting to your Hub.'
      : setupState === 'waitingForKit' ? 'Waiting for Hub setup.' : 'Waiting for your Hub.';
    $('eyebrow-11').textContent = initialized ? 'Sync · this Mac' : 'Sync · another Mac';
    $('client-message').textContent = silent ? JOINED_SILENT_TEXT : checking ? 'Crescent Browser is checking that your Hub answers.'
      : joinedClient && answering ? setupMessages.connected : status || message;
    clientHubHere = hubHereStates.has(setupState) || joinedClient || (clientHubHere && setupState === 'connecting');
    if (setupHosted) {
      $('title-11').textContent = setupState === 'cloudWaiting' ? 'Approve this Mac.' : setupState === 'cloudMoved' ? 'Sync is paused.'
        : setupState === 'cloudError' ? 'Crescent Cloud isn\u2019t connected.' : answering ? 'Your library is here.'
        : silent ? 'Crescent Cloud isn\u2019t answering.' : setupState === 'hubOffline' ? 'Waiting for Crescent Cloud.' : 'Connecting to Crescent Cloud.';
      $('eyebrow-11').textContent = 'Crescent Cloud \u00b7 another Mac';
      $('client-message').textContent = setupState === 'cloudWaiting'
        ? `On your first Mac, open Settings \u203a Account and approve this Mac. Check that it shows the code ${result.hostedRequestCode || ''}.`
        : ['cloudError', 'cloudMoved'].includes(setupState) ? result.hostedProblem || 'Crescent Browser couldn\u2019t connect to Crescent Cloud.'
        : answering ? 'Connected to Crescent Cloud.' : silent || setupState === 'hubOffline' ? 'Changes on this Mac wait until Crescent Cloud answers.'
        : 'Crescent Browser is bringing your library to this Mac.';
    }
    $('client-per-mac-note').textContent = setupHosted ? CLIENT_NOTE.replace('your Hub', 'Crescent Cloud') : CLIENT_NOTE;
    $('client-signout-hint').textContent = setupHosted ? SIGNOUT_HINT.replace('your Hub', 'Crescent Cloud') : SIGNOUT_HINT;
    renderMacSync(result.macSync, joinedClient || connected);
    $('client-continue').hidden = !clientHubHere;
    $('client-per-mac-note').hidden = !(clientHubHere && !initialized && !managed);
    $('client-network').hidden = setupHosted || answering || initialized || managed;
    $('client-retry').hidden = answering || initialized || managed;
    // An account that has a Hub: this Mac reaches it to finish Welcome (2026-12-06; there is no way on without it here). While it is still connecting for the first time, or the Hub has not
    // answered yet, the other way forward is signing out of the account, which keeps everything on this Mac and uses it on its own. A Mac that has already joined goes on with its Hub's library, and
    // the Hub syncs again by itself, so it has no need to.
    $('client-signout').hidden = !((skippableStates.has(setupState) && !joinedClient) || (state.step === 11 && setupState === 'unavailable'));
    $('client-signout-hint').hidden = $('client-signout').hidden;
    if (hubHostHere() !== tourHostShown || setupHosted !== tourHostedShown) renderScene();
    const route = $('hub-route-options');
    route.hidden = !result.routeAvailable;
    if (result.routeAvailable && !routeShown) {
      route.open = !connected;
      routeShown = true;
    }
    const verified = !!result.endpoint && ['lan', 'tailscale'].includes(result.routeKind);
    $('verified-route').hidden = !verified;
    $('verified-route').textContent = verified
      ? `Verified ${result.routeKind === 'tailscale' ? 'tailnet address' : 'local network address'}: ${result.endpoint}` : '';
    $('hub-route-controls').hidden = !result.routeAvailable && !verified;
    $('route-verify').disabled = !!result.routeBusy;
    const routeStatus = result.routeBusy ? 'Checking that Hub address…'
      : result.routeAvailable && result.routeError && routeEdited
        ? 'Crescent Browser couldn’t verify that address. Check the host’s private IPv4 address and port.' : '';
    $('route-status').hidden = !routeStatus;
    $('route-status').textContent = routeStatus;
    if (!routeEdited && result.endpoint) $('hub-endpoint').value = result.endpoint;

    if ([10, 11].includes(state.step)) refreshRoute('describe', route.provider);
    if (runQueuedSetup()) return;
    showSetupPending('');
    if ((state.step === 11 && setupState === 'unavailable') || ['loading', 'choose', 'oldHub', 'starting', 'waiting', 'waitingForKit', 'connecting', 'hubOffline', 'connected', 'cloudWaiting', 'cloudError', 'recoveryKit', 'kitCopied', 'kitFileSaved', 'kitFileError', 'host'].includes(setupState)) {
      setupTimer = setTimeout(updateSetup, setupState === 'loading' ? 250 : state.step === 13 ? 1000 : 5000);
    }
  }

  $('setup-host').addEventListener('click', event => {
    const button = event.currentTarget;
    if (button.dataset.accountAction === 'recovery') {
      if (state.step === 9 && recoveryStates.has(setupState)) show(10);
      return;
    }
    requestSetup(button, button.dataset.accountAction);
  });
  const KIT_FILE_ERROR = 'Crescent Browser couldn’t save the Recovery Kit to your download folder. Check that the folder exists and isn’t full or locked, then try again.';
  const KIT_NOT_CONFIRMED = 'The Recovery Kit file is saved, but Crescent Browser couldn’t finish setting up your Hub. Choose Continue to try again.';
  function renderKitFile() {
    $('kit-saved').hidden = !kitFile;
    $('kit-saved-text').textContent = kitFile ? `Saved to ${kitFolder || 'Downloads'} › ${kitFile}` : '';
  }
  // One button writes the kit straight into the download folder (no panel); the file name is one nothing else has. It does not confirm the kit.
  $('kit-save').addEventListener('click', event => requestSetup(event.currentTarget, 'downloadKit'));
  $('kit-show').addEventListener('click', () => { if (kitFile) send('accountSetup', 'showKit').catch(() => {}); });
  // Continue: the kit is downloaded first if it was not in this visit, then confirmed, then Import. The Hub that is finished already (its kit was saved before) just goes on.
  $('kit-continue').addEventListener('click', event => {
    if ($('kit-continue').dataset.saved === 'true') { state.route = 'host'; show(2); return; }
    queueSetup({control: event.currentTarget, action: kitFile ? 'confirmKit' : 'downloadKit', args: [], step: state.step, thenConfirm: !kitFile});
  });
  $('hub-endpoint').addEventListener('input', () => { routeEdited = true; });
  $('hub-route').addEventListener('submit', event => {
    event.preventDefault();
    routeEdited = true;
    requestSetup($('route-verify'), 'verifyRoute', $('hub-endpoint').value.trim());
  });

  // A Mac that hosts the Hub and has moved on (Import, Appearance, ...) keeps looking at its account: if the account service stops naming this Mac as the Hub (its reservation
  // was removed, or another Mac was chosen), a notice says so. It never moves the person off the step they are on and never acts by itself: the Hub on this Mac keeps
  // running, and the person chooses to set it up again, or to carry on.
  const HUB_WATCH_MS = 15000;
  let hubWatchTimer = 0, hubLostShown = '', hubLostDismissed = '';
  const HUB_LOST = {
    choose: ['Your account no longer has a Hub.', 'The account service has no Personal Hub registered for you any more, but the Hub on this Mac is still running. Set it up again to register this Mac as your Hub (nothing on this Mac is lost), or carry on without it.'],
    moved: ['Your Hub is on another Mac now.', 'Your account now names another Mac as its Hub. The Hub on this Mac keeps running, and phones already paired to it keep syncing with it, but your account no longer points to this Mac.'],
  };
  const hubStillHere = new Set(['host', 'initialized', 'recoveryKit', 'kitDownloaded', 'kitFileError', 'resumeHost', 'starting', 'hostError']);
  function showHubLost(kind) {
    if (hubLostDismissed === kind) return;
    hubLostShown = kind;
    $('hub-lost-title').textContent = HUB_LOST[kind][0];
    $('hub-lost-text').textContent = HUB_LOST[kind][1];
    $('hub-lost-again').hidden = kind !== 'choose';
    $('hub-lost-dismiss').textContent = kind === 'choose' ? 'Carry on without it' : 'OK';
    $('hub-lost').hidden = false;
    $('announce').textContent = HUB_LOST[kind][0];
  }
  function hideHubLost() {
    hubLostShown = '';
    $('hub-lost').hidden = true;
  }
  async function watchHub() {
    clearTimeout(hubWatchTimer);
    hubWatchTimer = setTimeout(watchHub, HUB_WATCH_MS);
    if (state.route !== 'host' || accountSteps.has(state.step) || state.finishing || activeSetup || authPending()) return;
    const step = state.step;
    const result = await send('accountSetup', 'lookup').catch(() => null);
    if (!result || state.route !== 'host' || accountSteps.has(state.step) || state.step !== step) return;
    const kind = result.state === 'choose' ? 'choose'
      : clientStates.has(result.state) && !['initialized', 'managed'].includes(result.state) ? 'moved' : '';
    if (kind) showHubLost(kind);
    else if (hubStillHere.has(result.state)) { hubLostDismissed = ''; hideHubLost(); }
  }
  hubWatchTimer = setTimeout(watchHub, HUB_WATCH_MS);
  $('hub-lost-again').addEventListener('click', () => {
    if (hubLostShown !== 'choose' || accountSteps.has(state.step) || state.finishing) return;
    hideHubLost();
    stayOnHubChoices = false;
    show(9);
  });
  $('hub-lost-dismiss').addEventListener('click', () => {
    hubLostDismissed = hubLostShown;
    hideHubLost();
  });

  // --- The first pull: the last screen of a joining Mac's first-run window ---
  // A Mac that joined a Hub ends setup here (docs/plans/onboarding-first-pull.md). The browser tells what each Hub Profile has brought in (native MacSync::PullFacts); pull.js says it in words.
  // Setup is finished only when the browser says the pull is done, or the person chose Open the browser now (which leaves the pull running in the background). Quitting keeps everything: the
  // next start opens on this screen again (`pull` in getState).
  let pullTimer = 0, pullGeneration = 0, pullDetailsOpen = false, pullChoiceSent = false;
  function stopPull() {
    clearTimeout(pullTimer);
    pullTimer = 0;
    pullGeneration++;
  }
  function enterPull() {
    stopPull();
    pollPull(pullGeneration);
  }
  async function pollPull(generation) {
    if (generation !== pullGeneration || state.step !== 14) return;
    const facts = await send('pullFacts').catch(() => null);
    if (generation !== pullGeneration || state.step !== 14) return;
    if (facts) renderPull(facts);
    pullTimer = setTimeout(() => pollPull(generation), 1000);
  }
  function renderPull(facts) {
    const view = window.CrescentPull.describe(facts);
    $('pull-status').textContent = view.status;
    $('pull-route').textContent = view.route;
    $('pull-route').hidden = !view.route;
    const bar = $('pull-bar');
    bar.dataset.indeterminate = String(view.progress < 0);
    bar.setAttribute('aria-valuenow', view.progress < 0 ? '' : String(Math.round(view.progress * 100)));
    $('pull-bar-fill').style.width = view.progress < 0 ? '' : `${Math.round(view.progress * 100)}%`;
    $('pull-rows').replaceChildren(...view.rows.map(row => el('li', {'data-state': row.state},
      el('span', {class: 'pull-row-name'}, ...(row.icon ? [el('span', {class: 'pull-row-icon', 'aria-hidden': 'true', text: row.icon})] : []), row.name),
      el('span', {class: 'pull-row-state small muted', text: row.text}))));
    $('pull-choice').hidden = !(view.block && view.block.choice);
    const listed = $('pull-listed');
    listed.replaceChildren(...view.listed.map(line => el('li', {text: line})));
    listed.hidden = !view.listed.length;
    const slow = $('pull-slow');
    slow.textContent = view.slowNote;
    slow.hidden = !view.slowNote;
    const tryAgain = $('pull-try-again');
    const blockTry = view.block && view.block.action === 'try-again';
    tryAgain.hidden = !(view.buttons.tryAgain || blockTry);
    tryAgain.textContent = blockTry && view.block.label ? view.block.label : 'Try again';
    $('pull-sign-in').hidden = !(view.block && view.block.action === 'sign-in');
    $('pull-diagnostics').hidden = !view.buttons.diagnostics;
    $('pull-open-now').hidden = !view.buttons.openNow;
    const details = $('pull-details');
    details.textContent = view.details;
    details.hidden = !(view.buttons.diagnostics && pullDetailsOpen);
    if (view.done) completePull();
  }
  async function completePull() {
    if (state.finishing) return;
    state.finishing = true;
    stopPull();
    const result = await send('finish').catch(() => false);
    if (result === true) return;  // the first-run flow ends and the window closes
    state.finishing = false;
    const error = $('pull-error');
    error.textContent = 'Crescent Browser couldn’t open the browser. Try again.';
    error.hidden = false;
    pollPull(pullGeneration);
  }


  // --- Crescent Cloud: plans, checkout and the Cloud step (16) ---
  // WHAT THIS PAGE NEEDS FROM THE BROWSER (the design note docs/plans/onboarding-cloud-checkout.md has the contract):
  //   getState             -> cloudCheckoutAvailable: false only when the accounts server has no hosted sync (a local test server): then the Cloud cards stay, their buttons off, with a plain note.
  //   cloudEntitlement     -> {state: 'none' | 'pending' | 'active', plan: 'cloud' | 'cloud-plus', devices, storageBytes}; may also arrive as a pushed event of the same name.
  //   openCloudCheckout    {plan, interval} -> {opened: true} once Stripe's page shows in a window of its own, or {error: 'offline' | 'failed' | 'computerSession' (this
  //                        sign-in cannot set up Cloud: nothing to pay) | 'subscribed' (there is a plan already)}; {manage: true} opens the account page in the default browser
  //   cloudCheckoutEnded   (event) 'paid' | 'cancelled' | 'closed': that window is gone. Only cloudEntitlement says a plan is active.
  // None of these is sent while its flag is off, so a browser without them never receives a message it does not know.

  // Every price and limit on this page lives here. IT MIRRORS the website's pricing page and the Stripe prices of the accounts
  // service, and MUST CHANGE WITH THEM. `price` is what is charged now; `regularPrice` (struck through) is the price after the launch offer.
  // The plan ids, devices and storage agree with packages/cloud/plans.mjs (a test checks it).
  const CLOUD_PRICING = {
    currency: 'USD',
    plans: {
      cloud: {name: 'Crescent Cloud', card: '', devices: 2, storageGb: 1, price: {month: 1.99, year: 19.99}},
      'cloud-plus': {name: 'Crescent Cloud Plus', card: 'Cloud Plus', devices: 6, storageGb: 25, price: {month: 4.89, year: 48.99},
                     regularPrice: {month: 6.99, year: 69.99}, offer: 'Launch offer · 30% off'},
    },
    features: ['Cloud hosting for everywhere', 'End-to-end encrypted'],
    intervals: {month: 'Monthly', year: 'Yearly'},
  };
  const money = amount => '$' + amount.toFixed(2);
  const perInterval = interval => interval === 'year' ? 'year' : 'month';
  const cheapestMonthly = () => Math.min(...Object.values(CLOUD_PRICING.plans).map(plan => plan.price.month));
  const cloudCheckoutAvailable = () => state.server?.cloudCheckoutAvailable === true;

  const cloud = {
    plan: '', interval: 'month',
    resume: false,        // signing in from the checkout: come back to it afterwards
    auto: false,          // a plan's button was pressed: sign in, open checkout and move on by themselves
    opened: false,        // a checkout was opened in this visit: page 2 looks at the subscription again
    entitled: null,       // the active subscription, once seen
  };
  const cloudFlow = {phase: 'checking', error: '', token: 0, poll: 0, entitlement: null, loadingTries: 0,
                     retryCheckout: false, errors: 0, inflight: false, waitStart: 0, announced: '',
                     ended: ''};  // ended: how the checkout window went: 'paid', 'cancelled', 'closed'; 'manage' while the account page is open instead
  const cloudPlan = () => CLOUD_PRICING.plans[cloud.plan];
  const planLine = plan => `${plan.card ? plan.card + ' · ' : ''}${money(plan.price[cloud.interval])} / ${perInterval(cloud.interval)}`;

  // The plans and their intervals are on the checkout step only; page 2 has its own plan cards (renderPlanCards).
  function pricingVisible() {
    // (no plans beside "there is nothing to pay")
    return state.step === 15 && !(cloudFlow.phase === 'error' && cloudFlow.error === 'personalHub');
  }

  function buildPlans() {
    const wrap = $('pricing-plans');
    for (const [id, plan] of Object.entries(CLOUD_PRICING.plans)) {
      wrap.append(el('button', {type: 'button', class: 'plan cloud-radio', role: 'radio', 'aria-checked': 'false', 'data-plan': id, tabindex: '-1'},
        el('span', {class: 'plan-name', text: choiceName(id)}),
        el('span', {class: 'plan-offer', text: plan.offer || ''}),
        el('span', {class: 'plan-price'},
          el('s', {class: 'plan-was'}), el('b', {class: 'plan-now'}), el('span', {class: 'plan-per'})),
        el('span', {class: 'plan-feats'},
          el('span', {text: `${plan.devices} devices`}), el('span', {text: `${plan.storageGb} GB storage`}),
          ...CLOUD_PRICING.features.map(text => el('span', {text})))));
    }
  }
  buildPlans();
  // Page 2's plan cards need the plans' data above, so they are made here, once.
  buildPlanCards();

  function renderPricing() {
    const visible = pricingVisible();
    const panel = $('cloud-pricing');
    panel.hidden = !visible;
    document.querySelector('.right').toggleAttribute('data-pricing', visible);
    // While a payment is waiting the plans only show what is being bought.
    panel.inert = state.step === 15 && ['waiting', 'opening'].includes(cloudFlow.phase);
    for (const button of panel.querySelectorAll('[data-interval]')) {
      const on = button.dataset.interval === cloud.interval;
      button.setAttribute('aria-checked', String(on));
      button.tabIndex = on ? 0 : -1;
    }
    for (const card of panel.querySelectorAll('[data-plan]')) {
      const plan = CLOUD_PRICING.plans[card.dataset.plan];
      const on = card.dataset.plan === cloud.plan;
      card.setAttribute('aria-checked', String(on));
      card.tabIndex = on || (!cloud.plan && card.dataset.plan === Object.keys(CLOUD_PRICING.plans)[0]) ? 0 : -1;
      const was = card.querySelector('.plan-was');
      was.textContent = plan.regularPrice ? money(plan.regularPrice[cloud.interval]) : '';
      card.querySelector('.plan-now').textContent = money(plan.price[cloud.interval]);
      card.querySelector('.plan-per').textContent = '/ ' + perInterval(cloud.interval);
      card.setAttribute('aria-label', [`${choiceName(card.dataset.plan)}, ${money(plan.price[cloud.interval])} per ${perInterval(cloud.interval)}`,
        plan.offer ? `${plan.offer.toLowerCase()}, regular ${money(plan.regularPrice[cloud.interval])}` : '',
        `${plan.devices} devices`, `${plan.storageGb} GB storage`, ...CLOUD_PRICING.features.map(text => text.toLowerCase())].filter(Boolean).join(', '));
    }
    renderPlanCards();
  }

  // On the checkout step the plans (and Monthly or Yearly) are chosen here; Continue to payment follows what is chosen.
  $('cloud-pricing').addEventListener('click', event => {
    const interval = event.target.closest('[data-interval]');
    const card = event.target.closest('[data-plan]');
    if (interval) cloud.interval = interval.dataset.interval;
    if (card) cloud.plan = card.dataset.plan;
    if (!interval && !card) return;
    renderPricing();
    if (state.step === 15) renderCloudCheckout();
  });
  // Page 2 shows again after a checkout was opened: the payment may have gone through meanwhile.
  async function recheckCloud() {
    if (!cloud.opened || !cloudCheckoutAvailable()) return;
    const reply = await readEntitlement();
    if (state.step !== 9 || reply?.state !== 'active') return;
    cloud.entitled = reply;
    renderPlanCards();
  }
  function enterHubChoices() {
    updateSetup();
    recheckCloud();
  }

  // --- the checkout step ---
  const staleCloud = token => token !== cloudFlow.token || state.step !== 15;
  function leaveCloudCheckout() {
    cloudFlow.token++;
    cloudFlow.inflight = false;
    clearTimeout(cloudFlow.poll);
  }
  function setCloudPhase(phase, error = '') {
    const before = cloudFlow.phase;
    cloudFlow.phase = phase;
    cloudFlow.error = error;
    if (phase === 'waiting' && before !== 'waiting') { cloudFlow.waitStart = Date.now(); cloudFlow.errors = 0; }
    // Paid (or already subscribed): straight on to the checklist, whose Cloud row says the Hub is included. No page in between.
    if (phase === 'active') {
      clearTimeout(cloudFlow.poll);
      cloudSetup.state = '';
      cloudSetup.letGo = false;
      return openChecklist();
    }
    renderCloudCheckout();
    if (phase === 'waiting') pollCloud(); else clearTimeout(cloudFlow.poll);
  }
  function enterCloudCheckout() {
    if (!cloudPlan()) return show(9);
    cloudFlow.loadingTries = 0;
    checkCloudAccount();
  }
  // Is the person signed in to their Crescent account, and is there already a subscription?
  async function checkCloudAccount() {
    const token = ++cloudFlow.token;
    clearTimeout(cloudFlow.poll);
    cloudFlow.retryCheckout = false;
    setCloudPhase('checking');
    const account = await send('accountSetup', 'lookup').catch(() => ({state: 'unavailable'}));
    if (staleCloud(token)) return;
    if (account.state === 'loading') {
      if (cloudFlow.loadingTries++ < 8) {
        await new Promise(resolve => setTimeout(resolve, 400));
        return staleCloud(token) ? undefined : checkCloudAccount();
      }
      return setCloudPhase('error', 'offline');
    }
    if (account.state === 'unavailable') return setCloudPhase('error', 'offline');
    if (['guest', 'local'].includes(account.state)) {
      // Pressing the card means "pay": sign in, and this page comes back by itself.
      if (cloud.auto) { cloud.resume = true; show(1); return; }
      return setCloudPhase('signIn');
    }
    // Signed in, but this account cannot take Crescent Cloud as it is (another account's connection here, a changed account, a refusal).
    if (['changed', 'conflict', 'rejoinFailed', 'cloudMoved', 'oldHub'].includes(account.state)) return setCloudPhase('error', 'account');
    // Without hosted sync in this browser nothing is asked of the native side: the plans are only shown.
    if (!cloudCheckoutAvailable()) return setCloudPhase('ready');
    // Decided before anyone pays: an account with a Personal Hub cannot move it yet.
    accountPersonalHub = account.personalHub === true;
    if (accountPersonalHub) return setCloudPhase('error', 'personalHub');
    // The library is on Crescent Cloud already and another Mac made it: this Mac asks to join, on the step that shows its code.
    if (account.hosted === true && account.hostedFounder !== true && cloudJoinStates.has(account.state)) {
      cloud.auto = false;
      cloud.resume = false;
      setupHosted = true;
      setupState = account.state;
      show(11);
      return;
    }
    if (account.hosted !== true && account.hostedAvailable === false) return setCloudPhase('error', 'account');
    const entitlement = await readEntitlement();
    if (staleCloud(token)) return;
    if (entitlement.error) return setCloudPhase('error', 'offline');
    cloudFlow.entitlement = entitlement;
    if (entitlement.state === 'active') { cloud.entitled = entitlement; return setCloudPhase('active'); }
    if (entitlement.state === 'pending') return setCloudPhase('waiting');
    // Nothing yet: the card was pressed to pay, so checkout opens now. A checkout opened before is offered again instead.
    if (cloud.auto && !cloud.opened) return startCheckout();
    setCloudPhase('ready');
  }
  async function readEntitlement() {
    const timeout = new Promise(resolve => setTimeout(() => resolve({error: 'failed'}), 10000));
    return await Promise.race([send('cloudEntitlement').catch(() => ({error: 'failed'})), timeout]) || {error: 'failed'};
  }
  // active: done (also when the person had already subscribed); pending: a payment is being processed; none: nothing yet.
  function applyEntitlement(reply, otherwise) {
    if (reply?.error) return;
    cloudFlow.entitlement = reply;
    if (reply.state === 'active') { cloud.entitled = reply; setCloudPhase('active'); }
    else if (reply.state === 'pending') { if (cloudFlow.phase !== 'waiting') setCloudPhase('waiting'); }
    else if (otherwise && cloudFlow.phase !== 'waiting') setCloudPhase(otherwise);
  }
  listeners.set('cloudEntitlement', reply => {
    if (state.step === 15 && cloudCheckoutAvailable() && !['signIn', 'error', 'checking'].includes(cloudFlow.phase)) applyEntitlement(reply);
  });
  // The checkout window is gone. Paid: look at once, and often again. Otherwise the checks go on quietly (a window closed just after paying), and checkout can be opened again.
  listeners.set('cloudCheckoutEnded', result => {
    if (state.step === 9) return void recheckCloud();  // paid after all, with the plan cards showing
    if (state.step !== 15 || cloudFlow.phase !== 'waiting') return;
    cloudFlow.ended = ['paid', 'cancelled'].includes(result) ? result : 'closed';
    cloudFlow.waitStart = Date.now();
    renderCloudCheckout();
    pollCloud(0);
  });
  // One request at a time. A few failures in a row say offline; after a couple of minutes the checks come less often.
  function pollCloud(soon) {
    clearTimeout(cloudFlow.poll);
    if (state.step !== 15 || cloudFlow.phase !== 'waiting' || document.hidden) return;
    const token = cloudFlow.token;
    const delay = soon ?? (Date.now() - cloudFlow.waitStart > 90000 ? 10000 : cloudFlow.ended === 'paid' ? 1000 : 3000);
    cloudFlow.poll = setTimeout(async () => {
      if (staleCloud(token) || cloudFlow.phase !== 'waiting') return;
      if (cloudFlow.inflight) return pollCloud();
      cloudFlow.inflight = true;
      const reply = await readEntitlement();
      cloudFlow.inflight = false;
      if (staleCloud(token) || cloudFlow.phase !== 'waiting') return;
      if (reply.error) {
        if (++cloudFlow.errors >= 3) { cloudFlow.retryCheckout = false; return setCloudPhase('error', 'offline'); }
      } else {
        cloudFlow.errors = 0;
        applyEntitlement(reply);
      }
      pollCloud();
    }, delay);
  }
  document.addEventListener('visibilitychange', () => {
    if (state.step === 15 && cloudFlow.phase === 'waiting' && !document.hidden) pollCloud();
  });
  async function startCheckout() {
    if (!cloudCheckoutAvailable() || !cloudPlan()) return;
    const token = cloudFlow.token;
    cloudFlow.ended = '';
    setCloudPhase('opening');
    const reply = await send('openCloudCheckout', {plan: cloud.plan, interval: cloud.interval}).catch(() => ({error: 'failed'}));
    if (staleCloud(token)) return;
    cloudFlow.retryCheckout = true;
    if (reply?.opened === true) { cloud.opened = true; setCloudPhase('waiting'); }
    else setCloudPhase('error', ['offline', 'computerSession', 'subscribed'].includes(reply?.error) ? reply.error : 'openFailed');
  }
  // "I prefer free self-hosting": back to page 2 with the several-devices choice open and the Free plan in focus. A payment that went
  // through meanwhile is not lost: page 2 reads the subscription again (recheckCloud) and its Crescent Cloud cards then say so.
  function preferSelfHosting() {
    cloud.auto = false;
    several.open = true;
    show(9);
    requestAnimationFrame(() => {
      if (state.step !== 9) return;
      const free = $('plan-go-free');
      (free && !free.disabled && !free.hidden ? free : $('use-devices')).focus();
    });
  }
  // After a failure, the subscription is read again before checkout is opened again: it may have gone through.
  async function retryCloud() {
    const token = cloudFlow.token;
    setCloudPhase('checking');
    const reply = await readEntitlement();
    if (staleCloud(token)) return;
    if (reply?.error) return setCloudPhase('error', 'offline');
    if (reply.state === 'active' || reply.state === 'pending') return applyEntitlement(reply);
    startCheckout();
  }
  // There is a plan already, but it is not active: its payment needs the account page. This page goes on by itself once it is.
  async function manageCloudPlan() {
    const token = cloudFlow.token;
    await send('openCloudCheckout', {manage: true}).catch(() => null);
    if (staleCloud(token)) return;
    cloudFlow.ended = 'manage';
    setCloudPhase('waiting');
  }
  // Signs out and returns to the account step with the plan kept: after signing in there, checkout is offered again.
  async function signInAgainForCloud() {
    const token = cloudFlow.token;
    await send('accountSetup', 'signOut').catch(() => null);
    if (staleCloud(token)) return;
    cloud.resume = true;
    cloud.auto = true;
    show(1);
  }
  function cloudPrimary() {
    if (state.step !== 15) return;
    const phase = cloudFlow.phase;
    if (phase === 'error' && cloudFlow.error === 'personalHub') return preferSelfHosting();
    if (phase === 'error' && cloudFlow.error === 'computerSession') return signInAgainForCloud();
    if (phase === 'error' && cloudFlow.error === 'subscribed') return manageCloudPlan();
    if (phase === 'signIn') { cloud.resume = true; cloud.auto = true; show(1); }
    else if (phase === 'ready') startCheckout();
    else if (phase === 'error') cloudFlow.retryCheckout && cloudFlow.error !== 'account' ? retryCloud() : checkCloudAccount();
  }

  function renderCloudCheckout() {
    if (state.step !== 15) return;
    const phase = cloudFlow.phase, plan = cloudPlan();
    const open = cloudCheckoutAvailable();
    const copy = {
      checking: ['Checking Crescent Cloud.', ''],
      signIn: ['Crescent Cloud needs an account.', 'Your subscription belongs to your Crescent account, so every one of your devices can find it. Sign in or create an account, then come back here. Your plan stays chosen.'],
      ready: open ? ['Ready for checkout.', 'Check your plan, then pay securely. You choose how to pay on the next page.']
                  : ['Crescent Cloud isn’t available here.', 'This accounts server doesn’t offer Crescent Cloud, so checkout is not open.'],
      opening: ['Opening checkout…', ''],
      waiting: {
        paid: ['Confirming your payment…', 'This takes a few seconds.'],
        cancelled: ['Checkout isn’t finished.', 'You weren’t charged. Open checkout again, or choose another option.'],
        closed: ['Checkout isn’t finished.', 'The checkout window was closed. Open it again, or choose another option. If you did pay, this page goes on by itself.'],
        manage: ['Check your plan.', 'Your account page is open in your web browser. This page goes on as soon as your plan is active.'],
      }[cloudFlow.ended] || ['Finish paying in the checkout window.', 'You’re already signed in there. This page goes on as soon as your payment goes through.'],
      error: {
        offline: ['You’re offline.', 'Crescent Browser couldn’t reach Crescent Cloud. Check your connection and try again.'],
        openFailed: ['Checkout couldn’t open.', 'Crescent Browser couldn’t open the payment page. Try again, or choose another option.'],
        subscribed: ['This account already has a plan.', 'It isn’t active yet, or its payment needs attention. Check it on your account page. You won’t be charged twice.'],
        account: ['This account needs attention first.', 'Crescent Browser can’t use Crescent Cloud with this account as it is. Choose another option, or go back to the account step.'],
        computerSession: ['Sign in another way for Crescent Cloud.', 'This sign-in can’t set up Crescent Cloud, so checkout wasn’t opened. Sign out, then sign in with Apple, Google or Microsoft. Email and password can’t set up Cloud yet.'],
        personalHub: ['You already have a Personal Hub.', 'There is nothing to pay here. To move your Hub to Crescent Cloud, open Settings › Account on the computer that hosts it. You can also keep using it, free.'],
      }[cloudFlow.error] || ['Something went wrong.', 'Try again, or choose another option.'],
    }[phase];
    const [title, lede] = copy;
    $('title-15').textContent = title;
    $('cloud-lede').textContent = lede;
    $('cloud-lede').hidden = !lede;
    // The plan summary names what is being bought.
    const summary = $('cloud-summary');
    const personal = phase === 'error' && cloudFlow.error === 'personalHub';
    summary.hidden = personal || ['checking', 'opening'].includes(phase) || phase === 'error' && cloudFlow.error === 'offline' && !plan;
    if (plan) {
      $('cloud-summary-name').textContent = `${choiceName(cloud.plan)} · ${money(plan.price[cloud.interval])} / ${perInterval(cloud.interval)}`;
      $('cloud-summary-detail').textContent = [`${plan.devices} devices`, `${plan.storageGb} GB storage`, ...CLOUD_PRICING.features.map(text => text.toLowerCase())].join(' · ');
    }
    const waiting = ['checking', 'opening', 'waiting'].includes(phase) && !(phase === 'waiting' && ['cancelled', 'closed'].includes(cloudFlow.ended));
    $('cloud-wait').hidden = !waiting;
    $('cloud-wait-text').textContent = {checking: 'Checking your account…', opening: 'Opening checkout…', waiting: cloudFlow.ended === 'manage' ? 'Waiting for your plan…' : 'Waiting for your payment…'}[phase] || '';
    const notes = {
      ready: open ? 'Checkout opens in its own window. Payments are handled by Stripe.'
        : NOT_OFFERED,
    };
    $('cloud-note').textContent = notes[phase] || '';
    $('cloud-note').hidden = !notes[phase];
    $('cloud-error').hidden = true;
    // Buttons: the primary one depends on the phase.
    const primary = $('cloud-primary');
    const label = {
      signIn: 'Sign in or create an account', ready: 'Continue to payment',
      error: personal ? 'Keep my Personal Hub' : cloudFlow.error === 'computerSession' ? 'Sign out' : cloudFlow.error === 'subscribed' ? 'Open account page' : 'Try again',
    }[phase];
    primary.hidden = !label;
    primary.textContent = label || '';
    primary.disabled = phase === 'ready' && !open;
    primary.dataset.phase = phase;
    $('cloud-foot').dataset.phase = phase;
    $('cloud-back').hidden = ['waiting', 'opening'].includes(phase);
    $('cloud-other').hidden = personal || !['waiting', 'error'].includes(phase);
    $('cloud-reopen').hidden = phase !== 'waiting' || ['paid', 'manage'].includes(cloudFlow.ended);
    $('cloud-self-host').hidden = phase !== 'waiting' || cloudFlow.ended === 'paid';
    if (cloudFlow.announced !== title) { cloudFlow.announced = title; $('announce').textContent = title; }
    displaySlide('cloud');
    renderPricing();
  }

  // --- step 16, the Crescent Cloud step: the encrypted library is made while it shows, and its Recovery Kit saved ---
  // It is only the Cloud route's. Default browser is a switch on Privacy (applied by Finish) and notifications are left to the browser's own ask when a site wants them, so neither is asked here;
  // Just this Mac and the Personal Hub go from their choice straight to Import. `needed` rows are those sync stops working without.
  const CHECK_ROWS = [
    // The library is being made, or its kit is not saved yet; "Your Hub in the cloud" takes the row's place once it is.
    {id: 'cloudKit', icon: 'ck-cloud', name: 'Save your Recovery Kit', needed: true, why: () => cloudKitLine()},
    {id: 'cloudHub', icon: 'ck-cloud', name: 'Your Hub in the cloud', needed: false,
     why: () => 'We host your Hub, so sync keeps going when this Mac is off.'},
    {id: 'login', icon: 'ck-power', name: 'Open at login', needed: false,
     why: () => 'Your Spaces are ready when you open your Mac.'},
  ];
  const checklist = {warned: false, busy: new Set(), token: 0, scene: 'cloudKit', back: 9};
  const SCENES = {
    cloudHub: ['Your Hub keeps syncing', 'Crescent Cloud hosts your encrypted library, so your Mac can be switched off.'],
    cloudKit: ['Only your devices can read it', 'Your library is encrypted before it leaves this Mac. The Recovery Kit opens it if you lose every device.'],
    login: ['Ready when you open your Mac', 'Your Hub is awake and your tabs are waiting.'],
  };
  // --- Crescent Cloud: the library and its Recovery Kit, made while the checklist shows (native accountSetup 'cloud', 'saveKit', 'copyKit', 'confirmKit') ---
  const cloudSetup = {state: '', problem: '', note: '', taken: false, letGo: false, token: 0, timer: 0};
  // The library exists: there is no going back to another choice.
  const cloudCommitted = () => state.step === 16 && ['cloudKit', 'cloudReady'].includes(cloudSetup.state);
  function cloudKitLine() {
    if (cloudSetup.state === 'error') return cloudSetup.problem;
    if (cloudSetup.state === 'cloudKit') return cloudSetup.note || 'Losing every device without it loses your library.';
    return 'Setting up your encrypted library\u2026';
  }
  function applyCloudSetup(result) {
    clearTimeout(cloudSetup.timer);
    if (result.state === 'busy' || result.state === 'loading') {
      cloudSetup.state = 'working';
      const token = cloudSetup.token;
      cloudSetup.timer = setTimeout(() => { if (token === cloudSetup.token) runCloudSetup(); }, 700);
      return;
    }
    // Another computer of the account made the library first: this Mac joins it.
    if (result.hosted === true && result.hostedFounder !== true && cloudJoinStates.has(result.state)) {
      if (state.step !== 16) return;
      setupHosted = true;
      setupState = result.state;
      show(11);
      return;
    }
    cloudSetup.state = ['cloudKit', 'cloudReady'].includes(result.state) ? result.state : 'error';
    cloudSetup.problem = result.hostedProblem || (result.state === 'conflict'
      ? 'Crescent Cloud can\u2019t be set up for this account on this Mac.' : 'Crescent Browser couldn\u2019t reach Crescent Cloud.');
  }
  async function runCloudSetup() {
    const token = ++cloudSetup.token;
    clearTimeout(cloudSetup.timer);
    cloudSetup.state = 'working';
    renderChecklist();
    const result = await send('accountSetup', 'cloud').catch(() => ({state: 'unavailable'}));
    if (token !== cloudSetup.token) return;
    applyCloudSetup(result);
    renderChecklist();
  }
  async function cloudKitAction(action) {
    const result = await send('accountSetup', action).catch(() => ({state: 'unavailable'}));
    if (result.state === 'kitFileSaved' || result.state === 'kitCopied') {
      cloudSetup.taken = true;
      cloudSetup.note = result.state === 'kitFileSaved' ? 'Recovery Kit file saved.' : 'Copied. Save it somewhere private, then continue.';
    } else if (result.state === 'kitFileError') cloudSetup.note = 'Couldn\u2019t save the file. Try again or copy the kit.';
    else if (action === 'confirmKit' && result.state !== 'busy') applyCloudSetup(result);
    // ('recoveryKit' is a save that was cancelled: nothing changes.)
    else if (result.state !== 'recoveryKit') cloudSetup.note = 'That didn\u2019t work. Try again.';
  }
  const checkRows = () => CHECK_ROWS.filter(row => (row.id !== 'cloudKit' || (cloudCheckoutAvailable() && cloudSetup.state !== 'cloudReady')) &&
    (row.id !== 'cloudHub' || !cloudCheckoutAvailable() || cloudSetup.state === 'cloudReady'));

  // `next` is where Continue goes; `back` is the step Back returns to.
  function openChecklist(back) {
    checklist.warned = false;
    checklist.scene = checkRows()[0]?.id || 'cloudHub';
    checklist.back = back || 9;
    show(16);
  }
  function rowStatus(id) {
    const server = state.server;
    if (id === 'cloudHub') return {tone: 'ok', pill: 'Included', ok: true};
    if (id === 'cloudKit') {
      return cloudSetup.state === 'error' ? {tone: 'bad', pill: 'Not set up', ok: false}
        : cloudSetup.state === 'cloudKit' ? {tone: 'warn', pill: 'Not saved', ok: false} : {tone: 'neutral', pill: 'Setting up\u2026', ok: false};
    }
    const login = server?.macSettings?.login;
    if (login === 'enabled') return {tone: 'ok', pill: 'On', ok: true};
    if (login === 'approval') return {tone: 'warn', pill: 'Needs approval', ok: true};
    if (!login || login === 'unavailable') return {tone: 'neutral', pill: 'Not available', ok: true};
    return {tone: 'neutral', pill: 'Off', ok: true};
  }
  // Open at login is a plain on/off setting, so its row carries a switch instead of a status and a button. It keeps its status and button while macOS still has to approve it, or when this Mac cannot offer it.
  function rowSwitch(id) {
    if (id !== 'login') return null;
    const login = state.server?.macSettings?.login;
    return !login || login === 'approval' || login === 'unavailable' ? null : {action: 'toggleLogin', on: login === 'enabled'};
  }
  function rowActions(id, status) {
    if (id === 'cloudKit') {
      if (cloudSetup.state === 'error') return [['Try again', 'retryCloudSetup', 'primary']];
      if (cloudSetup.state !== 'cloudKit') return [];
      const take = [['Save\u2026', 'saveCloudKit', cloudSetup.taken ? 'ghost' : 'primary'], ['Copy', 'copyCloudKit', 'ghost']];
      return cloudSetup.taken ? [['I\u2019ve saved it', 'confirmCloudKit', 'primary'], ...take] : take;
    }
    if (id === 'login') return status.pill === 'Needs approval' ? [['Open Login Items settings', 'openLogin', 'primary']] : [];
    return [];
  }
  const neededProblems = () => checkRows().filter(row => row.needed && !rowStatus(row.id).ok).map(row => row.id);
  const WARNINGS = {
    cloudKit: 'your library isn\u2019t synced yet (Settings \u203a Account finishes it)',
  };

  function checkIcon(name) {
    const icon = svg('svg', {class: 'check-icon', viewBox: '0 0 24 24', 'aria-hidden': 'true', focusable: 'false'});
    icon.append(svg('use', {href: '#' + name}));
    return icon;
  }
  function renderChecklist() {
    if (state.step !== 16) return;
    const rows = checkRows();
    const needed = rows.filter(row => row.needed).map(row => row.name.toLowerCase());
    $('check-lede').textContent = needed.length ? `Needed for sync: ${needed.join(' and ')}.`
      : 'Pick what you like. You can change all of this later in Settings.';
    const list = $('checklist');
    // The rows are built again; the control that had the keyboard keeps it.
    const focused = list.contains(document.activeElement) ? document.activeElement : null;
    const focusedRow = focused?.closest('[data-row]')?.dataset.row;
    list.replaceChildren();
    for (const row of rows) {
      const status = rowStatus(row.id);
      const buttons = rowActions(row.id, status).map(([text, action, kind]) =>
        el('button', {type: 'button', class: `btn check-action ${kind === 'primary' ? 'btn-ghost' : 'btn-quiet'}`,
                      'data-check': action, 'aria-describedby': `check-name-${row.id}`, disabled: checklist.busy.has(action) || undefined, text}));
      const pill = el('span', {class: `pill check-pill tone-${status.tone}`, text: status.pill});
      const kindTag = el('span', {class: 'check-kind' + (row.needed ? ' needed' : ''), text: row.needed ? 'Needed' : 'Optional'});
      // One action sits beside the reason; two get a line of their own under it.
      const own = buttons.length > 1;
      const toggle = rowSwitch(row.id);
      list.append(el('li', {class: 'check-row', 'data-row': row.id, 'data-tone': status.tone, 'data-own-line': own ? 'true' : undefined,
                            'data-switch-row': toggle ? 'true' : undefined},
        checkIcon(row.icon),
        el('span', {class: 'check-name'}, el('span', {id: `check-name-${row.id}`, text: row.name}), kindTag),
        toggle ? el('button', {type: 'button', class: 'check-switch', role: 'switch', 'data-check': toggle.action, 'aria-checked': String(toggle.on),
                               'aria-labelledby': `check-name-${row.id}`, 'aria-describedby': `check-why-${row.id}`}) : pill,
        el('span', {class: 'check-why', id: `check-why-${row.id}`, text: row.why()}),
        el('span', {class: 'check-actions'}, ...buttons)));
    }
    // Needed rows that are off are allowed to stay off, with a plain line about what then does not work.
    const problems = neededProblems();
    $('check-warning').hidden = !(checklist.warned && problems.length);
    $('check-warning').textContent = problems.length
      ? `Without ${problems.length > 1 ? 'these' : 'this'}, ${problems.map(id => WARNINGS[id]).join(', and ')}.` : '';
    if (!problems.length) checklist.warned = false;
    $('check-back').hidden = cloudCommitted();
    // The warning says what the lede said, so it takes the lede's place while it shows.
    $('check-lede').hidden = !$('check-warning').hidden;
    $('check-continue').textContent = checklist.warned && problems.length ? 'Continue anyway' : 'Continue';
    if (focused) (list.querySelector(`[data-check="${focused.dataset.check}"]`) || list.querySelector(`[data-row="${focusedRow}"] [data-check]`))?.focus({preventScroll: true});
    showScene(checklist.scene);
  }
  // The right half: one small picture per row, following the row that is hovered or focused (the first row when none is).
  function showScene(id) {
    const scene = SCENES[id] ? id : checkRows()[0]?.id || 'cloudHub';
    checklist.scene = scene;
    const picture = scene === 'cloudKit' ? 'cloudHub' : scene;
    for (const node of $('showcase').querySelectorAll('.scene')) node.toggleAttribute('data-on', node.dataset.scene === picture);
    $('showcase-title').textContent = SCENES[scene][0];
    $('showcase-line').textContent = SCENES[scene][1];
  }
  $('checklist').addEventListener('pointerover', event => {
    const row = event.target.closest('[data-row]');
    if (row) showScene(row.dataset.row);
  });
  $('checklist').addEventListener('focusin', event => {
    const row = event.target.closest('[data-row]');
    if (row) showScene(row.dataset.row);
  });
  for (const type of ['pointerleave', 'focusout'])
    $('checklist').addEventListener(type, event => {
      if (type === 'focusout' && $('checklist').contains(event.relatedTarget)) return;
      showScene(checkRows()[0]?.id);
    });

  async function refreshChecklist() {
    const token = ++checklist.token;
    const server = await send('getState').catch(() => null);
    if (server) state.server = server;
    if (state.step !== 16 || token !== checklist.token) return;
    renderChecklist();
  }
  function enterChecklist() {
    renderChecklist();
    refreshChecklist();
    if (cloudCheckoutAvailable() && cloudSetup.state === '') runCloudSetup();
  }
  async function checklistAction(action) {
    if (checklist.busy.has(action)) return;
    checklist.busy.add(action);
    // A switch moves at once, in place, so its knob slides; the answer then shows where the setting really stands.
    const toggle = $('checklist').querySelector(`.check-switch[data-check="${action}"]`);
    const on = toggle?.getAttribute('aria-checked') !== 'true';
    if (toggle) toggle.setAttribute('aria-checked', String(on)); else renderChecklist();
    const slid = toggle && new Promise(resolve => setTimeout(resolve, 220));
    try {
      if (action === 'retryCloudSetup') await runCloudSetup();
      else if (action === 'saveCloudKit') await cloudKitAction('saveKit');
      else if (action === 'copyCloudKit') await cloudKitAction('copyKit');
      else if (action === 'confirmCloudKit') await cloudKitAction('confirmKit');
      else if (action === 'openLogin') await send('openLoginSettings').catch(() => {});
      else if (action === 'toggleLogin') {
        const result = await send('setOpenAtLogin', on).catch(() => null);
        if (result?.state) state.server = result.state;
      }
      await slid;
    } finally {
      checklist.busy.delete(action);
    }
    renderChecklist();
  }
  $('checklist').addEventListener('click', event => {
    const button = event.target.closest('[data-check]');
    if (button && !button.disabled) checklistAction(button.dataset.check);
  });
  // Back from System Settings: look again at what the person may have changed there.
  window.addEventListener('focus', () => {
    if (state.step === 16) refreshChecklist();
  });
  function continueChecklist() {
    if (state.step !== 16) return;
    if (neededProblems().length && !checklist.warned) {
      checklist.warned = true;
      renderChecklist();
      return;
    }
    // A Mac that made its library on Crescent Cloud goes on to import (native lets it, MayImportHere).
    state.route = 'local';
    state.afterChecklist = true;
    show(2);
  }

  // --- the all-set moment: after the last step, a short confetti and "You’re all set.", then the window closes itself (the browser does it when it answers 'finish') ---
  // About 1.5 seconds. With reduced motion there is no confetti and no movement: the line alone, for about a second.
  const ALL_SET_MS = 1500, ALL_SET_REDUCED_MS = 1000, CONFETTI_PIECES = 44;
  let allSetTimer = 0;
  function playAllSet() {
    const overlay = $('all-set'), reduced = tourReduced.matches;
    try { $('all-set-mark').src = window.CrescentPrism.markDataURL(192, state.mode); } catch { $('all-set-mark').hidden = true; }
    const confetti = $('all-set-confetti');
    confetti.replaceChildren();
    if (!reduced) {
      // Pieces fall from above the top edge; each has its own place, colour, size, delay and spin (set as variables; the movement is in CSS).
      const colours = state.mode === 'mono' ? ['#f4f4f5', '#a1a1aa', '#71717a', '#d4d4d8'] : ['#ff5f6d', '#ffc371', '#7ee8a8', '#5ec8ff', '#b388ff', '#ff8ad8'];
      for (let i = 0; i < CONFETTI_PIECES; i++) {
        const piece = document.createElement('i');
        piece.style.setProperty('--x', `${Math.round(Math.random() * 100)}%`);
        piece.style.setProperty('--c', colours[i % colours.length]);
        piece.style.setProperty('--d', `${Math.round(Math.random() * 400)}ms`);
        piece.style.setProperty('--w', `${6 + Math.round(Math.random() * 6)}px`);
        piece.style.setProperty('--r', `${Math.round(Math.random() * 720 - 360)}deg`);
        piece.style.setProperty('--drift', `${Math.round(Math.random() * 120 - 60)}px`);
        confetti.append(piece);
      }
    }
    overlay.dataset.motion = reduced ? 'reduced' : 'full';
    overlay.hidden = false;
    frame.inert = true;
    $('announce').textContent = 'You’re all set.';
    $('all-set-title').focus({preventScroll: true});
    return new Promise(done => {
      clearTimeout(allSetTimer);
      allSetTimer = setTimeout(done, reduced ? ALL_SET_REDUCED_MS : ALL_SET_MS);
    });
  }
  // The moment ends without closing the window (setup could not finish, or goes on to the first pull).
  function endAllSet() {
    clearTimeout(allSetTimer);
    $('all-set').hidden = true;
    $('all-set-confetti').replaceChildren();
    frame.inert = false;
  }

  const actions = {
    'pull-try-again': async () => { await send('pullTryAgain').catch(() => false); },
    'pull-sign-in': () => { stopPull(); show(1); },
    'pull-diagnostics': () => { pullDetailsOpen = !pullDetailsOpen; $('pull-details').hidden = !pullDetailsOpen; },
    'pull-open-now': async () => {
      if (state.finishing) return;
      $('pull-error').hidden = true;
      // The pull goes on in the background; setup ends as it always did, and the browser opens at once.
      if (await send('pullOpenNow').catch(() => false)) completePull();
    },
    'pull-choose': async () => {
      if (pullChoiceSent) return;
      pullChoiceSent = true;
      const picked = document.querySelector('input[name="pull-choice"]:checked');
      await send('macSyncChoice', picked ? picked.value : 'merge').catch(() => {});
      pullChoiceSent = false;
    },
    next: async () => {
      if (state.step === 4) return afterImport(4);
      if (state.step === 5) {
        if (state.lookOnly) return actions.finish();
        const applies = await settleFavorites();
        if (state.step !== 5) return;
        // Account storage may still have been loading at the first getState.
        // loadFavorites rechecks native eligibility after import or local setup.
        return show(['local', 'host'].includes(state.route) && applies ? 6 : 7);
      }
      if (state.step === 6) return saveFavorites();
      // The last step: the all-set moment, then the window closes itself.
      if (state.step === 7) return actions.finish();
    },
    back,
    'release-hub': button => {
      if (canReleaseHub && [9, 10].includes(state.step) && !button.hidden) requestSetup(button, 'release');
    },
    'retire-old-hub': button => {
      if (state.step === 9 && ['oldHub', 'retireFailed'].includes(setupState) && !button.hidden) requestSetup(button, 'retireOldHub');
    },
    'hub-start-retry': button => {
      if (state.step === 13 && !hubStartBusy && !button.hidden) requestSetup(button, 'retryStart');
    },
    // Always leaves the page (see leaveHubStart): nothing held back by a busy or failed give-back.
    'hub-start-local': () => leaveHubStart(),
    'cloud-primary': () => cloudPrimary(),
    'cloud-other': () => { if (state.step === 15) show(9); },
    'cloud-reopen': () => { if (state.step === 15) startCheckout(); },
    'cloud-self-host': () => { if (state.step === 15) preferSelfHosting(); },
    'check-continue': () => continueChecklist(),
    'sign-out': button => { if (!button.hidden) requestSetup(button, 'signOut'); },
    retry: button => requestSetup(button, setupState === 'invitationEnded' ? 'retryEnrollment'
      : setupState === 'unavailable' || setupState === 'rejoinFailed' ? 'lookup' : 'retry'),
    'browse-local': button => {
      if (button.dataset.releaseFirst === 'true') {
        if (canReleaseHub && state.step === 9) requestSetup(button, 'release');
        return;
      }
      if (['choose', 'computerSession'].includes(setupState)) return requestSetup(button, 'local');
      // A Mac that goes on without its account's Hub (only an account that has none yet, and cannot host one here) goes on to Import, as everyone does.
      goLocal(['guest', 'local'].includes(setupState) ? 'local' : 'account-local');
    },
    'client-continue': () => {
      if (state.step !== 11 || !clientHubHere) return;
      answerMacSyncChoice();
      // The Hub is on this very Mac: it goes on as the Hub Mac does, and Back leads here.
      if (hubHostHere()) { state.route = 'host'; state.importBack = 11; } else state.route = 'client';
      show(5);
    },
    'skip-import': () => { state.selected.clear(); renderSources(); afterImport(2); },
    'sources-continue': () => importChosen() ? show(3) : afterImport(2),
    'start-import': startImport,
    'skip-favorites': () => saveFavorites(true),
    finish: async () => {
      if (state.finishing) return;
      state.finishing = true;
      const primary = document.querySelector('.step:not([hidden]) [data-primary]');
      if (primary) primary.disabled = true;
      const error = $('setup-finish-error');
      error.hidden = true;
      // Favorites kept earlier are not added after an import that brought its own.
      await settleFavorites();
      await applyDefaultBrowser();
      // The all-set moment comes first: the browser closes this window as soon as it answers 'finish', so nothing could be shown after it. (The Look-only window, opened from
      // Settings, closes with its own Done: no celebration there.)
      if (!state.lookOnly) await playAllSet();
      const result = await send('finish').catch(() => false);
      // A Mac that joined a Hub ends setup with the first pull: setup is not finished until it is (the browser answers 'pull').
      if (result === 'pull') {
        state.finishing = false;
        endAllSet();
        if (primary) primary.disabled = false;
        show(14);
        return;
      }
      if (!result) {
        state.finishing = false;
        endAllSet();
        if (primary) primary.disabled = false;
        const step = document.querySelector('.step:not([hidden])');
        step.querySelector('.foot').before(error);
        error.textContent = 'Crescent Browser couldn’t finish setup. Check your Hub or try again.';
        error.hidden = false;
        primary?.focus();
      }
    },
  };
  document.addEventListener('click', event => {
    const action = event.target.closest('[data-action]');
    if (action && !action.disabled) { actions[action.dataset.action]?.(action); return; }
    const mode = event.target.closest('#modes [data-mode]');
    if (mode && !mode.disabled) return chooseMode(mode.dataset.mode);
    const layout = event.target.closest('[data-layout]');
    if (layout && !layout.disabled) return chooseLayout(layout.dataset.layout);
    const theme = event.target.closest('#themes [data-theme]');
    if (theme && !theme.disabled) return saveTheme(theme.dataset.theme);
  });
  $('ads').addEventListener('click', async () => {
    state.server = await send('setAdsAndTrackers', $('ads').getAttribute('aria-checked') !== 'true').catch(() => state.server);
    renderRules();
  });
  $('cookies').addEventListener('click', async () => {
    state.server = await send('setThirdPartyCookies', $('cookies').getAttribute('aria-checked') !== 'true').catch(() => state.server);
    renderRules();
  });

  // Keyboard: Enter continues, Esc goes back; arrows move within radio groups.
  document.addEventListener('keydown', event => {
    const target = event.target;
    const interactive = target.closest && target.closest('button, a, input, summary, [role="switch"], [role="radio"], [role="checkbox"]');
    // Like a form, Enter on a chosen option (radio or checkbox card) continues;
    // Enter on buttons, switches and links keeps their own action.
    const choice = interactive && ['radio', 'checkbox'].includes(interactive.getAttribute('role')) && !interactive.matches('.route-tile, .cloud-radio');
    if (event.key === 'Enter' && (!interactive || choice) && !event.isComposing) {
      const primary = document.querySelector(`.step[data-step="${state.step}"] [data-primary]`);
      if (primary && !primary.closest('[hidden]') && !primary.matches(':disabled')) {
        event.preventDefault();
        primary.click();
      }
    } else if (event.key === 'Escape') {
      event.preventDefault();
      if (activeSocial) cancelSocialSignIn();
      else if (state.step === 1 && emailOpen) showEmailOptions(false);
      else back();
    } else if (['ArrowDown', 'ArrowUp', 'ArrowLeft', 'ArrowRight'].includes(event.key) && target.getAttribute?.('role') === 'radio') {
      const group = [...target.closest('[role="radiogroup"]').querySelectorAll('[role="radio"]:not([disabled])')];
      const delta = event.key === 'ArrowDown' || event.key === 'ArrowRight' ? 1 : -1;
      const next = group[(group.indexOf(target) + delta + group.length) % group.length];
      event.preventDefault();
      next.focus();
      next.click();
    }
  });

  // --- startup ---
  function enterStandaloneLook() {
    state.lookOnly = true;
    const look = document.querySelector('[data-step="5"]');
    look.querySelector('[data-action="back"]').hidden = true;
    look.querySelector('[data-primary]').textContent = 'Done';
  }

  async function init() {
    state.server = await send('getState').catch(() => null);
    setSocialProviders(state.server?.socialProviders || []);
    root.classList.toggle('mac-standalone', !!state.server?.standalone && navigator.platform.startsWith('Mac'));
    applyMode(state.server?.mode || 'spectrum');
    state.theme = state.server?.theme || 'prism';
    state.themeOptions = state.server?.themeOptions || {};
    // A Profile that already chose a theme keeps it (no import preselection).
    state.themeTouched = state.theme !== 'prism' || !!state.server?.completed;
    renderLayout();
    renderRules();
    renderThemes();
    state.lookOnly = location.hash === '#look';
    if (state.lookOnly) enterStandaloneLook();
    window.addEventListener('hashchange', () => {
      if (location.hash !== '#look') return;
      enterStandaloneLook();
      show(5);
    });
    // A start that finds a pull pending (the browser quit during it) goes straight back to the pull screen.
    show(state.lookOnly ? 5 : state.server?.pull ? 14 : Number(new URLSearchParams(location.search).get('step')) || 1);
    if (state.step !== 1) document.body.dataset.ready = 'true';
  }
  init();

  // Test hook for automated QA (synthetic profiles only): current page state.
  window.crescentWelcome = {
    get step() { return state.step; }, get mode() { return state.mode; },
    get theme() { return state.theme; }, get themeOptions() { return state.themeOptions; },
    get selected() { return selectedIds(); }, get previews() { return state.previews; },
    get server() { return state.server; }, show, get syncRoute() { return state.route; },
    // QA: what the importer journal says about these source Profiles.
    importProgress: tokens => send('getImportProgress', tokens),
    // QA: the Favorites the step would add, in order, and what Continue last sent.
    get favorites() { return favoriteOrder.slice(); }, get favoritesSaved() { return favoritesSaved.slice(); },
    // QA: this import run's sheets, per source, and what the browser recorded for each (saved, closed).
    get importRuns() {
      return [...state.runs].map(([source, run]) => ({source, run, saved: !!state.outcomes.get(run)?.saved,
                                                      closed: !!state.outcomes.get(run)?.closed,
                                                      importedFrom: state.outcomes.get(run)?.source || ''}));
    },
    // QA: what the browser itself records for these run ids (an id no sheet was opened under is not known).
    importRunsFor: runs => send('importRuns', runs),
    // QA: look at the account now instead of at the next poll.
    watchHubNow: () => watchHub(), get hubLost() { return hubLostShown; },
    get route() { return {on: route.on, provider: route.provider, tab: route.tab, checking: route.checking, copied: route.copied, stage: routeStageShown()}; },
    // QA shortens the wait before the first page rotates its highlights.
    set introIntervalMs(ms) { introInterval = ms; scheduleIntro(); },
    get introIntervalMs() { return introInterval; },
    // QA (also the preview tool): open the Cloud step, and read the Crescent Cloud choice.
    openChecklist, get cloud() { return {...cloud, phase: cloudFlow.phase, error: cloudFlow.error}; },
    get checklist() { return {scene: checklist.scene, warned: checklist.warned}; },
    // QA: page 2's plan cards that fit this many devices, and what the page is showing now.
    plansFor, get several() { return {...several}; }, get hubMode() { return hubMode; },
    // QA shortens the wait before the loader offers its exits.
    set hubStartPatience(ms) { hubStartPatience = ms; },
    get hubStartPatience() { return hubStartPatience; },
  };
})();
