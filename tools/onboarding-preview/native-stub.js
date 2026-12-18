// Copyright 2026 Crescent Authors. MIT License.
// Stands in for the browser side of chrome://crescent-welcome when the page is opened from disk (see preview.mjs).
// welcome.js sends chrome.send(message, [callbackId, ...args]) and waits for cr.webUIResponse(callbackId, ok, value);
// this answers from the scenario table below, which a test or the preview script edits through window.__scenario.
(() => {
  const scenario = window.__scenario = {
    // What getState answers. cloudCheckoutAvailable, localNetworkStatusAvailable and defaultBrowserTrialAvailable are the page's capability flags.
    server: {
      completed: false, mode: 'spectrum', theme: 'prism', themeOptions: {}, layout: 'sidebar', standalone: false,
      socialProviders: [], notifications: {optedIn: false, system: true}, thirdPartyCookiesBlocked: true,
      privacy: {adsAvailable: true, adsBlocked: false, adsWritable: true, cookiesWritable: true},
      macSettings: {login: 'disabled', dockAvailable: false},
      cloudCheckoutAvailable: false, localNetworkStatusAvailable: true, defaultBrowserTrialAvailable: true,
    },
    account: 'choose',                       // accountSetup's state: 'guest' is signed out, 'choose' signed in with no Hub yet
    accountExtra: {},                        // more of accountSetup's answer: hosted, hostedFounder, personalHub, hostedRequestCode, hostedProblem
    // Crescent Cloud on the Mac that makes the library: what each action answers (the browser makes the vault, saves or copies the kit).
    cloudSetup: {cloud: 'cloudKit', saveKit: 'kitFileSaved', copyKit: 'kitCopied', confirmKit: 'cloudReady'},
    entitlement: {state: 'none'},            // cloudEntitlement's reply
    checkout: {opened: true},                // openCloudCheckout's reply
    localNetwork: 'denied',                  // localNetworkStatus's state
    defaultBrowser: {state: 'other', detail: '', offer: true},
    calls: [],                               // [message, ...args], in order
  };
  const handlers = {
    getState: () => scenario.server,
    accountSetup: (action) => {
      const answer = {state: scenario.account, canRelease: false, canReleaseStart: false, accountHasNoHub: true,
                      hostsHub: false, oldHub: false, reusedHub: false, recoveryKitSaved: false};
      const cloud = scenario.cloudSetup[action];
      return cloud ? {...answer, state: cloud, hosted: true, hostedFounder: true, ...scenario.accountExtra} : {...answer, ...scenario.accountExtra};
    },
    cloudEntitlement: () => scenario.entitlement,
    openCloudCheckout: () => scenario.checkout,
    localNetworkStatus: () => ({state: scenario.localNetwork}),
    getDefaultBrowser: () => scenario.defaultBrowser,
    // {mode: 'trial', days} starts a trial; any other call (no argument, or {mode: 'always'}) makes Crescent the default.
    setDefaultBrowser: (options) => (scenario.defaultBrowser = options?.mode === 'trial'
      ? {state: 'trial', daysLeft: options.days, detail: '', offer: true} : {state: 'default', detail: '', offer: false}),
    setOpenAtLogin: (enabled) => {
      scenario.server.macSettings.login = enabled ? 'enabled' : 'disabled';
      return {state: scenario.server, loginResult: 'applied'};
    },
    setNotifications: (on) => {
      scenario.server.notifications.optedIn = !!on;
      return scenario.server;
    },
    openLocalNetworkSettings: () => null,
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
