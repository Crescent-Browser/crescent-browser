// Copyright 2026 Crescent Authors. MIT License.
// A fixture accounts service for the QA scripts that drive Welcome: it answers on 127.0.0.1 only, knows one synthetic account, and keeps that account's Hub row in memory.
// A browser started with --crescent-accounts-origin=<origin> signs in to it with the email form of Welcome's first page, and the account's first lookup answers "no Hub yet", so
// Welcome goes on to page 2 ("How will you use Crescent?") on its own, through the browser's real account code. No real account, Hub or service of anyone's is reached.
//
//   const accounts = await startFakeAccounts({providers: ['apple', 'google', 'microsoft']});
//   ... spawn the browser with '--crescent-accounts-origin=' + accounts.origin ...
//   accounts.hubActions  // what the browser asked of hub-setup, in order: 'lookup', 'claim', ...
//   await accounts.close();
import assert from 'node:assert/strict';
import {randomUUID} from 'node:crypto';
import {existsSync} from 'node:fs';
import {readFile, stat} from 'node:fs/promises';
import {createServer} from 'node:http';
import {join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {connectCDP} from './chromium-cdp-client.mjs';
import {launchTestBrowser} from './chromium-test-process.mjs';

export const FAKE_ACCOUNT = {
  email: 'welcome-qa@example.invalid', password: 'synthetic-welcome-qa-password', token: 'sessionTokenWelcomeQa1234567890',
  id: 'acct-welcome-qa', name: 'Welcome QA',
};

// `link`: a function that gives a Hub's pairing code. With it the account's library is on that Hub: a computer that asks to join (POST /api/link) is handed the code (GET /api/link/<id>).
// `ended`: tokens put in it are sessions that have ended (get-session answers null, as for one that was revoked). `ownTokens`: each sign-in gets a token of its own.
export async function startFakeAccounts({providers = [], link, account = FAKE_ACCOUNT, ownTokens = false} = {}) {
  const hub = {role: 'none', initialized: false, ready: false, relationship: randomUUID(), hosting: 'personal'};
  const row = () => hub.role === 'none' ? {role: 'none', initialized: false, ready: false}
    : {role: hub.role, initialized: hub.initialized, ready: hub.ready, relationship: hub.relationship, hosting: hub.hosting,
       canRelease: hub.role === 'host' && !hub.ready && !hub.initialized};
  const state = {origin: '', hubActions: [], signIns: 0, signOuts: 0, failure: undefined, requests: [], tokens: [account.token], ended: new Set()};
  const server = createServer(async (req, res) => {
    const json = (body, status = 200) => {
      res.writeHead(status, {'Content-Type': 'application/json', 'Cache-Control': 'no-store'});
      res.end(JSON.stringify(body));
    };
    try {
      const path = new URL(req.url, state.origin).pathname;
      const chunks = [];
      for await (const chunk of req) chunks.push(chunk);
      const body = chunks.length ? JSON.parse(Buffer.concat(chunks)) : {};
      state.requests.push(path);
      const token = String(req.headers.authorization ?? '').replace('Bearer ', '');
      const known = state.tokens.includes(token) && !state.ended.has(token);
      if (path === '/api/config') return json({providers, nativeOAuthLoopback: false});
      if (path === '/api/auth/sign-in/email') {
        assert.equal(body.email, account.email, 'Unknown synthetic account');
        state.signIns++;
        const own = ownTokens && state.signIns > 1 ? `${account.token}${state.signIns}` : account.token;
        if (!state.tokens.includes(own)) state.tokens.push(own);
        return json({token: own, user: {id: account.id, email: account.email, emailVerified: true, name: account.name}});
      }
      if (path === '/api/auth/get-session') {
        if (state.ended.has(token)) return json(null);
        assert.ok(known, 'get-session with an unknown token');
        return json({session: {id: 'qa'}, user: {id: account.id, name: account.name, email: account.email, emailVerified: true}});
      }
      if (path === '/api/hub-setup') {
        assert.ok(known, 'hub-setup with an unknown token');
        state.hubActions.push(body.action);
        if (body.action === 'claim' && hub.role === 'none') hub.role = 'host';
        else if (body.action === 'ready' && hub.role === 'host') hub.ready = true;
        else if (body.action === 'initialized' && hub.role === 'host') hub.initialized = hub.ready = true;
        else if (!['lookup', 'claim', 'ready', 'initialized'].includes(body.action)) return json({}, 400);
        return json(row());
      }
      if (link && path === '/api/link') {
        assert.ok(known, 'link with an unknown token');
        return req.method === 'POST' ? json({id: 'link-request-welcome-qa'}, 201) : json({requests: []});
      }
      if (link && path === '/api/link/link-request-welcome-qa') return json({code: await link()});
      if (path === '/api/auth/sign-out') { state.signOuts++; return json({success: true}); }
      return json({}, 404);
    } catch (error) {
      state.failure = error;
      json({}, 500);
    }
  });
  await new Promise((ok, fail) => server.once('error', fail).listen(0, '127.0.0.1', ok));
  state.origin = 'http://127.0.0.1:' + server.address().port;
  state.account = account;
  state.hub = hub;
  state.close = async () => {
    server.closeAllConnections();
    await new Promise(done => server.close(done));
  };
  return state;
}

// The name of a Profile's saved session, in its "Crescent Cloud" folder: a build may keep the session of an accounts service on this computer in a file of its own (cloud_session_store.cc).
export const sessionName = profileDir => existsSync(join(profileDir, 'Crescent Cloud', 'session-local')) ? 'session-local' : 'session';

// The saved session of a sign-in at `service`, made by a throwaway browser of its own in `dir` (a new folder): the path of its file. A test puts it in another Profile's folder to have that Profile signed in: every
// test browser has the same test keychain.
// (On Windows each data folder has a key of its own: the caller puts the key of the folder the file is for in `dir`'s Local State first.) `extra`: more switches.
export async function savedSession(binary, dir, service, extra = []) {
  const until = async (check, why) => { for (let i = 0; i < 120; i++) { const v = await Promise.resolve().then(check).catch(() => null); if (v) return v; await pause(500); } throw Error('Timed out: ' + why); };
  const b = launchTestBrowser(binary, dir, null, 'Default', [`--crescent-accounts-origin=${service.origin}`, '--headless=new', '--crescent-allow-welcome-tab', '--disable-features=SystemNotifications,MacAppCodeSignClone', ...extra]);
  try {
    const port = await until(async () => (await readFile(join(dir, 'DevToolsActivePort'), 'utf8')).split('\n')[0], 'the browser that signs in');
    const version = await until(async () => (await fetch(`http://127.0.0.1:${port}/json/version`)).json(), 'its debugger');
    const cdp = await connectCDP(version.webSocketDebuggerUrl);
    const {targetId} = await cdp.send('Target.createTarget', {url: 'chrome://crescent-welcome/'});
    const {sessionId} = await cdp.send('Target.attachToTarget', {targetId, flatten: true});
    const ask = async e => (await cdp.send('Runtime.evaluate', {expression: e, returnByValue: true, userGesture: true}, sessionId)).result.value;
    await until(() => ask(`!!document.getElementById('setup-email-address')`), 'Welcome');
    await ask(`document.getElementById('setup-open-email')?.click()`);
    await pause(800);
    await ask(`(() => { document.getElementById('setup-email-address').value = ${JSON.stringify(service.account.email)}; document.getElementById('setup-password').value = ${JSON.stringify(service.account.password)}; document.getElementById('setup-email').requestSubmit(); })()`);
    const profileFolder = join(dir, 'Default'), path = () => join(profileFolder, 'Crescent Cloud', sessionName(profileFolder));
    await until(() => stat(path()).then(() => true), 'the sign-in');
    const file = path();
    await pause(3000);
    cdp.close();
    return file;
  } finally { await b.stop(); }
}
