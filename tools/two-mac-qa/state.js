// Evaluated in chrome://crescent-welcome by cdp.mjs (state): which step is showing, its heading and status line, and which Hub buttons are visible
// ("SHOWN", "-" hidden, "none" not in the page). Read-only.
(() => {
  const visibility = id => {
    const element = document.getElementById(id);
    return !element ? 'none' : (element.hidden || element.closest('[hidden]')) ? '-' : 'SHOWN';
  };
  const step = document.querySelector('.step:not([hidden])');
  return {
    step: crescentWelcome.step,
    title: step?.querySelector('h1, h2')?.textContent,
    message: (step?.querySelector('[role=status]')?.textContent || '').slice(0, 140),
    hostLabel: document.getElementById('setup-host-label')?.textContent,
    hubUndo: visibility('hub-undo'),
    // The Recovery Kit step: Download Recovery Kit, where the file went (Show in Finder), and "I changed my mind — just use this Mac (no sync)".
    kitSave: visibility('kit-save'),
    kitSaved: visibility('kit-saved'),
    kitUndo: visibility('kit-undo'),
    hubLocal: visibility('hub-local'),
    // Page 2 (How will you use Crescent?): the two ways, and Self-host (free)'s button.
    useLocal: visibility('use-local'),
    useDevices: visibility('use-devices'),
    continueFree: visibility('plan-go-free'),
    clientContinue: visibility('client-continue'),
    clientSignOut: visibility('client-signout'),
    clientRetry: visibility('client-retry'),
  };
})()
