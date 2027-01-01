// Copyright 2026 Crescent Authors. MIT License.
// The first page that used WebRTC had Windows ask the owner whether "public and private networks" may reach the browser (2027-01-01): Chromium opens the mDNS port then. Crescent does not on Windows.
// This holds the patch to it; tools/windows-mdns-port-qa.mjs looks at a browser.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import test from 'node:test';

const patch = readFileSync(new URL('../chromium/patches/0020-windows.patch', import.meta.url), 'utf8');
const added = file => {
  const section = patch.split(/^diff --git /m).find(part => part.startsWith(`a/${file} `));
  assert.ok(section, `${file} is not in the patch`);
  return section.split('\n').filter(line => line.startsWith('+')).map(line => line.slice(1)).join('\n');
};

test('a page that uses WebRTC opens no mDNS port on Windows', () => {
  const responder = added('services/network/mdns_responder.cc');
  // Names still stand in for the addresses, so the responder counts as started, without a socket. Tests bring a socket factory of their own.
  assert.match(responder, /#if BUILDFLAG\(IS_WIN\)[\s\S]*if \(owned_socket_factory_\) \{\s+start_result_ = SocketHandlerStartResult::ALL_SUCCESS;\s+return;/);
  // The other side's name is looked up by Windows.
  assert.match(added('services/network/p2p/socket_manager.cc'), /#if BUILDFLAG\(IS_WIN\)[\s\S]*HostResolverSource::SYSTEM;\n#elif BUILDFLAG\(ENABLE_MDNS\)/);
});
