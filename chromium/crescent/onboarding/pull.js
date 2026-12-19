// Copyright 2026 Crescent Authors. MIT License.
// What the first-pull screen says (docs/plans/onboarding-first-pull.md, A1-A4). Pure: it turns the facts the browser gives (MacSync::PullFacts: states, counts, names and codes) into the words, rows
// and buttons of the last screen of a joining Mac's Welcome window. welcome.js draws what this returns; tests/first_pull_screen.test.mjs checks it without a browser.
(function (root, factory) {
  root.CrescentPull = factory();
})(typeof globalThis !== 'undefined' ? globalThis : this, function () {
  'use strict';

  const plural = (n, one, many) => `${n} ${n === 1 ? one : many}`;
  // (`cloud`: the library is on Crescent Cloud, not on a Hub Mac)
  const hubName = facts => (facts.cloud ? 'Crescent Cloud' : facts.hubName || 'your Hub Mac');

  // The words for what the pull is stuck on. Each one has the way forward the screen offers (first_pull_policy.h: WayForward).
  const BLOCKS = {
    choose: facts => ({
      text: `This Mac already has ${plural(facts.ownSpaces || 0, 'Space', 'Spaces')} and ${plural(facts.ownPins || 0, 'pin', 'pins')} of its own. Add them to ${facts.cloud ? 'Crescent Cloud' : 'your Hub'}, or keep them on this Mac only?`,
      action: 'choose',
    }),
    updateHub: facts => ({
      text: `Update Crescent Browser on ${facts.cloud ? 'your first Mac' : hubName(facts)} to bring your library to this Mac. Then check again.`,
      action: 'try-again', label: 'Check again',
    }),
    offline: facts => ({
      text: facts.cloud ? 'Crescent Cloud isn’t answering. Check this Mac’s internet connection.'
        : `Your Hub on ${hubName(facts)} isn’t answering. Make sure it’s awake and on the same network or Tailscale.`,
      action: 'try-again', label: 'Try again',
    }),
    signedOut: () => ({
      text: 'This Mac is signed out of your account. Sign in again to bring in your library.',
      action: 'sign-in', label: 'Sign in again',
    }),
    restricted: facts => ({
      text: `This Mac’s settings don’t let Crescent Browser open a window for ${(facts.restricted || []).filter(name => typeof name === 'string' && name).join(', ') || 'one of your Profiles'} right now, so it can’t be filled yet. Check that private browsing isn’t forced and that no policy blocks browser windows, then try again.`,
      action: 'try-again', label: 'Try again',
    }),
    error: facts => ({
      text: `Crescent Browser couldn’t bring in your library${facts.details && facts.details.error ? ` (${facts.details.error})` : ''}. Try again.`,
      action: 'try-again', label: 'Try again',
    }),
  };

  const ROW_TEXT = {
    waiting: () => 'Waiting',
    bringing: row => (row.total > 0 ? `${Math.min(row.have, row.total)} of ${row.total}` : 'Bringing in…'),
    done: () => 'Done',
  };

  // The line for something that was refused, could not be placed, or waits for the person: listed, never waited on.
  function listedLine(item) {
    const who = item.profile || 'A Profile';
    if (item.kind === 'unplaced') return `${who}: ${plural(item.count || 0, 'page', 'pages')} couldn’t be placed here yet.`;
    if (item.kind === 'held') return `${who}: removing ${plural(item.count || 0, 'item', 'items')} waits for your answer in Settings.`;
    return `${who}: a change was refused and will be tried again.`;
  }

  // Everything the screen shows for one set of facts.
  function describe(facts) {
    const f = facts || {};
    const block = f.block && f.block !== 'none' ? BLOCKS[f.block] && BLOCKS[f.block](f) : null;
    const rows = (f.rows || []).map(row => ({
      name: row.name || 'Hub Profile',
      state: row.state === 'done' || row.state === 'bringing' ? row.state : 'waiting',
      hub: !!row.hub,
      icon: typeof row.icon === 'string' ? row.icon : '',   // the Profile's first Space's icon on the Hub (an emoji or a name of the Space icons), "" when it has none
      text: (ROW_TEXT[row.state] || ROW_TEXT.waiting)(row),
      have: row.have || 0, total: row.total || 0,
    }));
    const total = f.total || 0, have = Math.min(f.have || 0, total || f.have || 0);
    const doneRows = rows.filter(row => row.state === 'done').length;
    let status;
    if (block) status = block.text;
    else if (f.state === 'none' || !rows.length) status = `Connecting to ${hubName(f)}…`;
    else if (doneRows === rows.length) status = 'Your library is on this Mac.';
    else if (total > 0) status = `Bringing in your Spaces and pins from ${hubName(f)}. ${have} of ${total}.`;
    else status = `Bringing in your Spaces and pins from ${hubName(f)}.`;
    return {
      title: 'Bringing in your library',
      status,
      // How this Mac reaches the Hub: the same network, or the Hub's VPN (Tailscale, or another).
      route: routeLine(f),
      rows,
      // The total bar: items brought in of items on the Hub (indeterminate until the Hub's count is known).
      progress: total > 0 ? Math.max(0, Math.min(1, have / total)) : -1,
      // The way forward out of a block, drawn under the status.
      block: block ? {kind: f.block, action: block.action, label: block.label || '', choice: block.action === 'choose'} : null,
      slow: !!(f.tryAgain || f.diagnostics || f.openNow),
      // Buttons that appear together after two minutes without progress (first_pull_policy.h: kEscapeAfterMs).
      buttons: {
        tryAgain: !!f.tryAgain,
        diagnostics: !!f.diagnostics,
        openNow: !!f.openNow,
      },
      slowNote: f.openNow ? 'This is taking longer than expected. You can open the browser now: your library keeps arriving in the background.' : '',
      listed: (f.listed || []).map(listedLine),
      // The page goes on to finish setup when the browser says so.
      done: !!f.done,
      details: f.diagnostics ? diagnosticsText(f) : '',
    };
  }

  function routeLine(facts) {
    if (facts.cloud) return '';  // (Crescent Cloud is on the internet: there is no network or VPN to name)
    if (facts.route === 'vpn') return `Through ${facts.routeName || 'your VPN'}`;
    if (facts.route === 'network') return 'On the same network';
    return '';
  }

  // Codes and numbers only: nothing secret, no page titles (MacSync::PullFacts).
  function diagnosticsText(facts) {
    const d = facts.details || {};
    return [
      `state ${facts.state}`, `sync ${d.phase || facts.phase || 'unknown'}`, d.error ? `error ${d.error}` : '',
      `snapshot ${d.snapshot}`, `profiles ${d.linked || 0} linked of ${d.expected || 0}, ${d.mapped || 0} made`,
      `marker ${d.marker ? 'written' : 'not written'}`, `actions left ${d.actionsLeft || 0}`,
    ].filter(Boolean).join('\n');
  }

  // What the page does with one answer of the browser: stay, show, or finish setup. `hasScreen`: the pull screen is up.
  function nextStep(facts, hasScreen) {
    if (!facts || !facts.state) return hasScreen ? 'stay' : 'none';
    if (facts.done || (facts.state === 'done' && hasScreen)) return 'finish';
    if (facts.state === 'pending') return 'show';
    return hasScreen ? 'stay' : 'none';
  }

  return {describe, nextStep, listedLine, diagnosticsText};
});
