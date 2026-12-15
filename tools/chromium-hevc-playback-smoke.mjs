// macOS playback gate. Run with Node 22 on a Mac that can decode HEVC.
import {randomUUID} from 'node:crypto';
import {mkdtemp, readFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {
  findTestBrowser,
  launchTestBrowser,
  ONLY_LOCAL_HOSTS,
  removeAfterExit,
} from './chromium-test-process.mjs';

const [executable, fixtureDirectory] = process.argv.slice(2);
if (process.platform !== 'darwin' || process.argv.length !== 4) {
  console.error('On macOS: node tools/chromium-hevc-playback-smoke.mjs <browser executable> <Chromium media/test/data>');
  process.exit(2);
}
const app = await findTestBrowser(executable);
const fixtures = {
  'vp9.mp4': await readFile(join(fixtureDirectory, 'bear-320x240-v_frag-vp9.mp4')),
  'hevc.mp4': await readFile(join(fixtureDirectory, 'bear-1280x720-hevc-no-audio.mp4')),
};

const startupTimeout = 180_000;
const fixtureTimeout = 8000;
const playbackTimeout = 2 * fixtureTimeout + 9000;

async function probe(url, timeout) {
  const video = document.createElement('video');
  video.muted = true;
  video.playsInline = true;
  document.body.append(video);
  const sample = () => {
    const {totalVideoFrames, droppedVideoFrames} = video.getVideoPlaybackQuality();
    return {seconds: video.currentTime, frames: totalVideoFrames, droppedFrames: droppedVideoFrames};
  };
  const observations = [];
  const initialTime = video.currentTime;
  let timer;
  let callback;
  try {
    const deadline = new Promise((_, reject) => {
      timer = setTimeout(() => reject(new Error('Timed out waiting for advancing video frames')), timeout);
    });
    video.src = url;
    await Promise.race([video.play(), deadline]);
    const presented = new Promise((resolve, reject) => {
      video.addEventListener('error', () => reject(new Error('Media error during playback')), {once: true});
      video.addEventListener('ended', () => reject(new Error('Playback ended before two advancing frames')), {once: true});
      const observe = (_, {mediaTime}) => {
        const currentTime = video.currentTime;
        // Ignore frames presented at the initial position and while paused.
        if (!video.paused && !video.seeking && !video.ended && currentTime > initialTime) {
          const first = observations[0];
          if (!first && mediaTime > initialTime) {
            observations.push({mediaTime, currentTime});
          } else if (first && mediaTime > first.mediaTime && currentTime - initialTime >= 0.2) {
            observations.push({mediaTime, currentTime});
            resolve();
            return;
          }
        }
        callback = video.requestVideoFrameCallback(observe);
      };
      callback = video.requestVideoFrameCallback(observe);
    });
    await Promise.race([presented, deadline]);
    return {
      pass: !video.error && video.videoWidth > 0 && video.videoHeight > 0,
      ...sample(),
      observations,
      width: video.videoWidth,
      height: video.videoHeight,
      mediaError: video.error?.code ?? null,
    };
  } catch (error) {
    return {pass: false, ...sample(), observations, error: String(error), mediaError: video.error?.code ?? null};
  } finally {
    clearTimeout(timer);
    if (callback !== undefined) video.cancelVideoFrameCallback(callback);
    video.pause();
    video.removeAttribute('src');
    video.load();
    video.remove();
  }
}

const route = '/' + randomUUID();
const page = `<!doctype html><meta charset="utf-8"><title>HEVC playback smoke test</title>
<body><script type="module">
const probe = ${probe.toString()};
const ready = await fetch(${JSON.stringify(route + '/ready')}, {method: 'POST'});
if (!ready.ok) throw new Error('Playback page readiness was not acknowledged');
const vp9 = await probe(${JSON.stringify(route + '/vp9.mp4')}, ${fixtureTimeout});
const hevc = await probe(${JSON.stringify(route + '/hevc.mp4')}, ${fixtureTimeout});
await fetch(${JSON.stringify(route + '/result')}, {
  method: 'POST',
  body: JSON.stringify({pass: vp9.pass && hevc.pass, vp9, hevc}),
});
</script>`;

let markReady;
const ready = new Promise(resolve => { markReady = resolve; });
let deliver;
const result = new Promise(resolve => { deliver = resolve; });
const server = createServer(async (request, response) => {
  const filename = request.url?.slice(route.length + 1);
  if (request.method === 'GET' && request.url === route) {
    response.writeHead(200, {'content-type': 'text/html'}).end(page);
  } else if (request.method === 'GET' && request.url?.startsWith(route + '/') &&
             Object.hasOwn(fixtures, filename)) {
    const bytes = fixtures[filename];
    response.writeHead(200, {'content-type': 'video/mp4', 'content-length': bytes.length}).end(bytes);
  } else if (request.method === 'POST' && request.url === route + '/ready') {
    response.writeHead(204).end();
    markReady({ready: true});
  } else if (request.method === 'POST' && request.url === route + '/result') {
    try {
      request.setEncoding('utf8');
      let body = '';
      for await (const chunk of request) {
        body += chunk;
        if (body.length > 4096) throw new Error('Oversized browser result');
      }
      deliver(JSON.parse(body));
      response.writeHead(204).end();
    } catch {
      deliver({pass: false, error: 'Invalid browser result'});
      response.writeHead(400).end();
    }
  } else {
    response.writeHead(404).end();
  }
});

const directory = await mkdtemp(join(tmpdir(), 'crescent-hevc-'));
let browser;
let report;
let cleanup;
async function waitFor(promise, timeout, error) {
  let timer;
  try {
    return await Promise.race([promise, browser.exited, new Promise(resolve => {
      timer = setTimeout(() => resolve({pass: false, error}), timeout);
    })]);
  } finally {
    clearTimeout(timer);
  }
}
try {
  await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(0, '127.0.0.1', resolve);
  });
  const url = `http://127.0.0.1:${server.address().port}${route}`;
  browser = launchTestBrowser(app, directory, null, 'Default', [ONLY_LOCAL_HOSTS], [url]);
  // A cold macOS component build can take over a minute in dyld before the page loads.
  const startup = await waitFor(ready, startupTimeout, 'Timed out waiting for the playback page to be ready');
  report = startup.ready
    ? await waitFor(result, playbackTimeout, 'Timed out waiting for the fixtures and playback report')
    : startup;
} finally {
  server.closeAllConnections();
  server.close();
  await browser?.stop();
  cleanup = await removeAfterExit(directory);
}
console.log(JSON.stringify({...report, profileRemoved: cleanup.removed,
  ...(cleanup.error ? {cleanupError: cleanup.error, directory} : {})}, null, 2));
if (report.pass !== true || !cleanup.removed) process.exitCode = 1;
