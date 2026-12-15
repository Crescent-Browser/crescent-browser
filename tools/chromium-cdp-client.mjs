// Loopback test-client utility. Callers create their own synthetic Profile.
export async function connectCDP(url, {signal, onEvent} = {}) {
  const parsed = new URL(url);
  if (parsed.protocol !== 'ws:' || parsed.hostname !== '127.0.0.1')
    throw new Error('Only a loopback QA debugger is allowed');
  signal?.throwIfAborted();
  const socket = new WebSocket(url);
  let timer;
  let abort;
  try {
    await new Promise((resolve, reject) => {
      timer = setTimeout(() => reject(new Error('CDP connection timed out')), 5000);
      abort = () => reject(signal.reason);
      signal?.addEventListener('abort', abort, {once:true});
      socket.addEventListener('open', resolve, {once:true});
      socket.addEventListener('error', () => reject(new Error('CDP connection failed: ' + url)), {once:true});
    });
  } catch (error) {
    socket.close();
    throw error;
  } finally {
    clearTimeout(timer);
    signal?.removeEventListener('abort', abort);
  }
  let id = 0;
  const pending = new Map();
  function clear() {
    for (const request of pending.values()) {
      clearTimeout(request.timer);
      request.reject(new Error('QA debugger closed'));
    }
    pending.clear();
  }
  socket.addEventListener('close', clear);
  socket.addEventListener('message', event => {
    const message = JSON.parse(event.data);
    if (message.method) onEvent?.(message);
    const request = pending.get(message.id);
    if (!request) return;
    pending.delete(message.id);
    clearTimeout(request.timer);
    message.error ? request.reject(new Error(JSON.stringify(message.error))) : request.resolve(message.result);
  });
  return {
    send(method, params = {}, sessionId) {
      return new Promise((resolve, reject) => {
        const key = ++id;
        const timer = setTimeout(() => {pending.delete(key); reject(new Error(`${method} timed out`));}, 15000);
        pending.set(key, {resolve, reject, timer});
        socket.send(JSON.stringify({id:key, method, params, sessionId}));
      });
    },
    close() {clear(); socket.close();},
  };
}
