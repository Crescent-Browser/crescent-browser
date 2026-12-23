#!/usr/bin/env node
// Renders every Crescent Prism icon asset from the approved mesh
// (design/prism-engine.js) through tools/prism-icon-render.html in a headless
// browser with a temporary synthetic profile, then builds app.icns (iconutil)
// and Assets.car (Chromium's tools/mac/icons/compile_car.py, Xcode actool).
//
// Usage: node tools/render-prism-icons.mjs [--browser <binary>] [--install]
//   Always writes previews to research/design/prism-apply/icons/.
//   --install also writes the branding assets into .cache/chromium/src
//   (chrome/app/theme/chromium/...); export them with
//   python3 tools/export-chromium-patches.py (0005 brand-assets patch).
//   --windows makes only the Windows icons (chrome/app/theme/chromium/win) and
//   writes them into the checkout (patch 0021). It runs on any system, with any
//   Chromium browser, and leaves every macOS and Linux asset alone.
import {spawn, spawnSync} from 'node:child_process';
import {mkdtemp, mkdir, readFile, rm, writeFile, readdir, copyFile} from 'node:fs/promises';
import {existsSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join, resolve, dirname} from 'node:path';
import {fileURLToPath, pathToFileURL} from 'node:url';
import {connectCDP} from './chromium-cdp-client.mjs';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const args = process.argv.slice(2);
const install = args.includes('--install');
const windows = args.includes('--windows');
const browserArg = args.includes('--browser') ? args[args.indexOf('--browser') + 1] : null;
const browser = browserArg || [
  'build/qa-parity-17/Crescent Browser.app/Contents/MacOS/Crescent Browser',
  '.cache/chromium/src/out/Crescent/Crescent Browser.app/Contents/MacOS/Crescent Browser',
  '.cache/chromium/src/out/Crescent/chrome.exe',
].map(p => join(root, p)).concat('C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe').find(existsSync);
if (!browser) throw new Error('No Crescent browser binary found; pass --browser');

const preview = join(root, 'research/design/prism-apply/icons');
const theme = join(root, '.cache/chromium/src/chrome/app/theme');
const sleep = ms => new Promise(r => setTimeout(r, ms));

const profile = await mkdtemp(join(tmpdir(), 'crescent-icons-'));
const child = spawn(browser, [
  '--headless=new', '--disable-gpu', '--use-mock-keychain', '--disable-features=SystemNotifications',
  '--force-prefers-reduced-motion', '--allow-file-access-from-files', '--force-device-scale-factor=1',
  '--no-first-run', '--no-default-browser-check', '--disable-background-networking',
  `--user-data-dir=${profile}`, '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1',
  'about:blank'], {stdio: 'ignore', detached: true});

async function cdpPage() {
  let port;
  for (let i = 0; i < 100 && !port; i++) {
    try { port = (await readFile(join(profile, 'DevToolsActivePort'), 'utf8')).split('\n')[0]; } catch { await sleep(150); }
  }
  if (!port) throw new Error('Debugger did not start');
  const targets = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
  const page = targets.find(t => t.type === 'page');
  const cdp = await connectCDP(page.webSocketDebuggerUrl);
  await cdp.send('Page.enable');
  await cdp.send('Page.navigate', {url: pathToFileURL(join(root, 'tools/prism-icon-render.html')).href});
  for (let i = 0; i < 100; i++) {
    const {result} = await cdp.send('Runtime.evaluate', {expression: 'window.ready === true', returnByValue: true});
    if (result.value) return cdp;
    await sleep(100);
  }
  throw new Error('Renderer page did not load');
}

// A Windows .ico: uncompressed 32-bit frames, and the 256 px one as PNG (as Chromium's own icons are).
function icoFile(frames) {
  const header = Buffer.alloc(6 + 16 * frames.length);
  header.writeUInt16LE(1, 2);
  header.writeUInt16LE(frames.length, 4);
  let offset = header.length;
  const bodies = frames.map(({size, rgba, png}, index) => {
    let body = png;
    if (!body) {
      const maskRow = Math.ceil(size / 32) * 4;
      body = Buffer.alloc(40 + size * size * 4 + maskRow * size);
      body.writeUInt32LE(40, 0);
      body.writeInt32LE(size, 4);
      body.writeInt32LE(size * 2, 8);  // The colors and the mask below them.
      body.writeUInt16LE(1, 12);
      body.writeUInt16LE(32, 14);
      body.writeUInt32LE(size * size * 4 + maskRow * size, 20);
      for (let y = 0; y < size; y++) for (let x = 0; x < size; x++) {
        const from = (y * size + x) * 4, row = size - 1 - y, to = 40 + (row * size + x) * 4;
        body[to] = rgba[from + 2]; body[to + 1] = rgba[from + 1]; body[to + 2] = rgba[from]; body[to + 3] = rgba[from + 3];
        if (!rgba[from + 3]) body[40 + size * size * 4 + row * maskRow + (x >> 3)] |= 0x80 >> (x & 7);
      }
    }
    const at = 6 + 16 * index;
    header[at] = header[at + 1] = size === 256 ? 0 : size;
    header.writeUInt16LE(1, at + 4);
    header.writeUInt16LE(32, at + 6);
    header.writeUInt32LE(body.length, at + 8);
    header.writeUInt32LE(offset, at + 12);
    offset += body.length;
    return body;
  });
  return Buffer.concat([header, ...bodies]);
}

const written = [];
try {
  const cdp = await cdpPage();
  const render = async spec => {
    const {result, exceptionDetails} = await cdp.send('Runtime.evaluate', {
      expression: `window.renderAsset(${JSON.stringify(spec)})`, returnByValue: true});
    if (exceptionDetails) throw new Error(JSON.stringify(exceptionDetails));
    return result.value;
  };
  const png = async (spec, ...targets) => {
    const data = Buffer.from((await render(spec)).split(',')[1], 'base64');
    for (const target of targets) {
      await mkdir(dirname(target), {recursive: true});
      await writeFile(target, data);
      written.push(target);
    }
    return data;
  };

  if (windows) {
    const win = join(theme, 'chromium/win');
    const ico = async (kind, name) => {
      const frames = [];
      for (const size of [16, 20, 24, 32, 40, 48, 64]) frames.push({size, rgba: Buffer.from(await render({kind: 'pixels', of: kind, size}), 'base64')});
      frames.push({size: 256, png: Buffer.from((await render({kind, size: 256})).split(',')[1], 'base64')});
      await writeFile(join(win, name), icoFile(frames));
      written.push(join(win, name));
    };
    await ico('tile', 'chromium.ico');
    await ico('document', 'chromium_doc.ico');
    await ico('pdf', 'chromium_pdf.ico');
    await png({kind: 'starttile', size: 600}, join(win, 'tiles/Logo.png'));
    await png({kind: 'starttile', size: 176}, join(win, 'tiles/SmallLogo.png'));
  } else {
  // Previews (both modes).
  await mkdir(preview, {recursive: true});
  for (const mode of ['spectrum', 'mono']) {
    await png({kind: 'appicon', size: 1024, mode}, join(preview, `appicon-${mode}-1024.png`));
    await png({kind: 'iconlayer', size: 1024, mode}, join(preview, `mark-${mode}-1024.png`));
    await png({kind: 'tile', size: 256, mode}, join(preview, `tile-${mode}-256.png`));
    for (const size of [16, 32, 64]) await png({kind: 'favicon', size, mode}, join(preview, `favicon-${mode}-${size}.png`));
  }
  await writeFile(join(preview, 'product_logo-spectrum.svg'), await render({kind: 'svg', mode: 'spectrum'}));
  await writeFile(join(preview, 'product_logo-mono.svg'), await render({kind: 'svg', mode: 'mono'}));

  // macOS iconsets (both modes) for app.icns via iconutil.
  const iconsets = {};
  for (const mode of ['spectrum', 'mono']) {
    const set = join(profile, `AppIcon-${mode}.iconset`);
    await mkdir(set, {recursive: true});
    for (const size of [16, 32, 128, 256, 512]) {
      await png({kind: 'appicon', size, mode}, join(set, `icon_${size}x${size}.png`));
      await png({kind: 'appicon', size: size * 2, mode}, join(set, `icon_${size}x${size}@2x.png`));
    }
    const icns = join(preview, `app-${mode}.icns`);
    const result = spawnSync('iconutil', ['-c', 'icns', set, '-o', icns], {encoding: 'utf8'});
    if (result.status) throw new Error(`iconutil failed: ${result.stderr}`);
    iconsets[mode] = icns;
    written.push(icns);
  }

  if (install) {
    const c = p => join(theme, p);
    for (const size of [16, 24, 48, 64, 128, 256]) await png({kind: 'tile', size}, c(`chromium/product_logo_${size}.png`));
    for (const size of [24, 48, 64, 128, 256]) await png({kind: 'tile', size}, c(`chromium/linux/product_logo_${size}.png`));
    await writeFile(c('chromium/linux/product_logo_32.xpm'), await render({kind: 'xpm', size: 32}));
    await png({kind: 'template', size: 22}, c('chromium/product_logo_22_mono.png'));
    await png({kind: 'favicon', size: 16}, c('default_100_percent/chromium/product_logo_16.png'));
    await png({kind: 'favicon', size: 32}, c('default_100_percent/chromium/product_logo_32.png'));
    await png({kind: 'favicon', size: 32}, c('default_200_percent/chromium/product_logo_16.png'));
    await png({kind: 'favicon', size: 64}, c('default_200_percent/chromium/product_logo_32.png'));
    await png({kind: 'wordmark', width: 97, height: 22, ink: '#15161c'}, c('default_100_percent/chromium/product_logo_name_22.png'));
    await png({kind: 'wordmark', width: 97, height: 22, ink: '#ffffff'}, c('default_100_percent/chromium/product_logo_name_22_white.png'));
    await png({kind: 'wordmark', width: 194, height: 44, ink: '#15161c'}, c('default_200_percent/chromium/product_logo_name_22.png'));
    await png({kind: 'wordmark', width: 194, height: 44, ink: '#ffffff'}, c('default_200_percent/chromium/product_logo_name_22_white.png'));
    const vector = await render({kind: 'svg', mode: 'spectrum'});
    await writeFile(c('chromium/product_logo.svg'), vector);
    await writeFile(c('chromium/product_logo_animation.svg'), vector);
    // Asset catalog: pre-macOS 26 bitmaps, document badge, and the macOS 26
    // Icon Composer document (dark fill + mark layer).
    const mac = c('chromium/mac');
    for (const size of [16, 32, 64, 128, 256, 512, 1024]) await png({kind: 'appicon', size}, join(mac, `Assets.xcassets/AppIcon.appiconset/appicon_${size}.png`));
    await png({kind: 'mark', size: 256}, join(mac, 'Assets.xcassets/Icon.iconset/icon_256x256.png'));
    await png({kind: 'mark', size: 512}, join(mac, 'Assets.xcassets/Icon.iconset/icon_256x256@2x.png'));
    const icon = join(mac, 'AppIcon.icon');
    for (const name of await readdir(join(icon, 'Assets'))) await rm(join(icon, 'Assets', name));
    await png({kind: 'iconlayer', size: 1024}, join(icon, 'Assets/crescent-prism.png'));
    await writeFile(join(icon, 'icon.json'), JSON.stringify({
      fill: {solid: 'srgb:0.04314,0.05098,0.07843,1.00000'},
      groups: [{
        layers: [{'image-name': 'crescent-prism.png', name: 'crescent-prism', glass: false}],
        shadow: {kind: 'neutral', opacity: 0.5},
        specular: false,
        translucency: {enabled: false, value: 0.5},
      }],
      'supported-platforms': {squares: 'shared'},
    }, null, 2) + '\n');
    await copyFile(iconsets.spectrum, join(mac, 'app.icns'));
    written.push(join(mac, 'app.icns'));
    const car = spawnSync('python3', ['tools/mac/icons/compile_car.py', '-v', 'chrome/app/theme/chromium/mac/Assets.xcassets'], {
      cwd: join(root, '.cache/chromium/src'), encoding: 'utf8',
      env: {...process.env, DEVELOPER_DIR: '/Applications/Xcode.app/Contents/Developer'}});
    if (car.status) throw new Error(`compile_car.py failed:\n${car.stdout}\n${car.stderr}`);
    process.stderr.write(car.stderr || '');
    // compile_car may emit a compatibility .icns; the iconutil one is canonical.
    await copyFile(iconsets.spectrum, join(mac, 'app.icns'));
    written.push(join(mac, 'Assets.car'));
  }
  }
  cdp.close();
} finally {
  // Windows has no process groups: the browser itself is stopped, and its helpers go with it.
  try { process.platform === 'win32' ? child.kill() : process.kill(-child.pid, 'SIGTERM'); } catch {}
  await sleep(800);
  await rm(profile, {recursive: true, force: true}).catch(() => {});
}
console.log(JSON.stringify({browser: browser.replace(root + '/', ''), install,
  written: written.map(p => p.replace(root + '/', ''))}, null, 2));
