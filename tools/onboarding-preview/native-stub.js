// Copyright 2026 Crescent Authors. MIT License.
// Stands in for the browser side of chrome://crescent-welcome when the page is opened from disk (see preview.mjs).
// welcome.js sends chrome.send(message, [callbackId, ...args]) and waits for cr.webUIResponse(callbackId, ok, value);
// this answers from the scenario table below, which a test or the preview script edits through window.__scenario.
(() => {
  const scenario = window.__scenario = {
    // What getState answers. cloudCheckoutAvailable is the page's capability flag (false: this accounts server has no hosted sync).
    server: {
      completed: false, mode: 'spectrum', theme: 'prism', themeOptions: {}, layout: 'sidebar', standalone: false,
      socialProviders: [], thirdPartyCookiesBlocked: true,
      privacy: {adsAvailable: true, adsBlocked: false, adsWritable: true, cookiesWritable: true},
      macSettings: {login: 'disabled', dockAvailable: false},
      cloudCheckoutAvailable: false,
    },
    account: 'choose',                       // accountSetup's state: 'guest' is signed out, 'choose' signed in with no Hub yet
    accountExtra: {},                        // more of accountSetup's answer: hosted, hostedFounder, personalHub, hostedRequestCode, hostedProblem
    // Crescent Cloud on the Mac that makes the library: what each action answers (the browser makes the vault, saves or copies the kit).
    cloudSetup: {cloud: 'cloudKit', saveKit: 'kitFileSaved', copyKit: 'kitCopied', confirmKit: 'cloudReady'},
    // A Mac that made the Hub and shows its Recovery Kit step (set hostKit to true): Download Recovery Kit answers kitDownloaded (or kitFileError when kit.fail is set), Show in Finder the same,
    // Continue's confirmKit makes the Hub (host), "I changed my mind" releases it (release, then local). Nothing is written anywhere.
    hostKit: false,
    kit: {fail: false, file: 'Crescent Recovery Kit.txt', folder: 'Downloads', canRelease: true},
    entitlement: {state: 'none'},            // cloudEntitlement's reply
    checkout: {opened: true},                // openCloudCheckout's reply
    defaultBrowser: {state: 'not-default', daysLeft: 0, detail: '', offer: true, waiting: false},
    sources: [],                             // detectSources' answer: [{id, name, found, letter, color, ...}]; set server.importAvailable too
    finish: true,                            // finish's reply (the real browser closes the window right after answering true; 'pull' is a joined Mac)
    calls: [],                               // [message, ...args], in order
  };
  const handlers = {
    getState: () => scenario.server,
    accountSetup: (action) => {
      const answer = {state: scenario.account, canRelease: false, canReleaseStart: false, accountHasNoHub: true,
                      hostsHub: false, oldHub: false, reusedHub: false, recoveryKitSaved: false};
      if (action === 'local') { scenario.account = 'local'; return {...answer, state: 'local'}; }
      if (scenario.hostKit) {
        const held = {...answer, state: 'recoveryKit', recoveryKitAvailable: true, canRelease: scenario.kit.canRelease, ...scenario.accountExtra};
        const written = {...held, state: 'kitDownloaded', kitFile: scenario.kit.file, kitFolder: scenario.kit.folder};
        if (action === 'downloadKit') return scenario.kit.fail ? {...held, state: 'kitFileError'} : written;
        if (action === 'showKit') return written;
        if (action === 'confirmKit') { scenario.hostKit = false; scenario.account = 'host'; return {...answer, state: 'host', recoveryKitSaved: true}; }
        if (action === 'release') { scenario.hostKit = false; scenario.account = 'choose'; return {...answer, state: 'choose'}; }
        return held;
      }
      const cloud = scenario.cloudSetup[action];
      return cloud ? {...answer, state: cloud, hosted: true, hostedFounder: true, ...scenario.accountExtra} : {...answer, ...scenario.accountExtra};
    },
    detectSources: () => scenario.sources,
    previewSources: () => [],
    finish: () => scenario.finish,
    cloudEntitlement: () => scenario.entitlement,
    openCloudCheckout: () => scenario.checkout,
    getDefaultBrowser: () => scenario.defaultBrowser,
    // Finish sends this once, when Privacy's first switch is on and Crescent is not the default already; macOS shows its own confirmation in the real browser.
    setDefaultBrowser: () => (scenario.defaultBrowser = {state: 'default', daysLeft: 0, detail: '', offer: false, waiting: false}),
    setOpenAtLogin: (enabled) => {
      scenario.server.macSettings.login = enabled ? 'enabled' : 'disabled';
      return {state: scenario.server, loginResult: 'applied'};
    },
    openLoginSettings: () => null,
  };
  window.chrome = window.chrome || {};
  window.chrome.send = (message, args) => {
    const [id, ...rest] = args;
    scenario.calls.push([message, ...rest]);
    const reply = handlers[message] ? handlers[message](...rest) : null;
    setTimeout(() => window.cr.webUIResponse(id, true, reply === undefined ? null : reply), 0);
  };
})();
