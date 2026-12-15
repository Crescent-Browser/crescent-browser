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
const browserArg = args.includes('--browser') ? args[args.indexOf('--browser') + 1] : null;
const browser = browserArg || [
  'build/qa-parity-17/Crescent Browser.app/Contents/MacOS/Crescent Browser',
  '.cache/chromium/src/out/Crescent/Crescent Browser.app/Contents/MacOS/Crescent Browser',
].map(p => join(root, p)).find(existsSync);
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
  cdp.close();
} finally {
  try { process.kill(-child.pid, 'SIGTERM'); } catch {}
  await sleep(800);
  await rm(profile, {recursive: true, force: true}).catch(() => {});
}
console.log(JSON.stringify({browser: browser.replace(root + '/', ''), install,
  written: written.map(p => p.replace(root + '/', ''))}, null, 2));
