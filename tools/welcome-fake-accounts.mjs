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
import {createServer} from 'node:http';

export const FAKE_ACCOUNT = {
  email: 'welcome-qa@example.invalid', password: 'synthetic-welcome-qa-password', token: 'sessionTokenWelcomeQa1234567890',
  id: 'acct-welcome-qa', name: 'Welcome QA',
};

// `link`: a function that gives a Hub's pairing code. With it the account's library is on that Hub: a computer that asks to join (POST /api/link) is handed the code (GET /api/link/<id>).
export async function startFakeAccounts({providers = [], link} = {}) {
  const account = FAKE_ACCOUNT;
  const hub = {role: 'none', initialized: false, ready: false, relationship: randomUUID(), hosting: 'personal'};
  const row = () => hub.role === 'none' ? {role: 'none', initialized: false, ready: false}
    : {role: hub.role, initialized: hub.initialized, ready: hub.ready, relationship: hub.relationship, hosting: hub.hosting,
       canRelease: hub.role === 'host' && !hub.ready && !hub.initialized};
  const state = {origin: '', hubActions: [], signIns: 0, signOuts: 0, failure: undefined, requests: []};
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
      const known = req.headers.authorization === 'Bearer ' + account.token;
      if (path === '/api/config') return json({providers, nativeOAuthLoopback: false});
      if (path === '/api/auth/sign-in/email') {
        assert.equal(body.email, account.email, 'Unknown synthetic account');
        state.signIns++;
        return json({token: account.token, user: {id: account.id, email: account.email, emailVerified: true, name: account.name}});
      }
      if (path === '/api/auth/get-session') {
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
