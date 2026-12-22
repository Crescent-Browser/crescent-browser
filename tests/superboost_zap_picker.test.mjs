// Copyright 2026 Crescent Authors. MIT License.
// Zap's picker (chromium/crescent/superboost/extension/zap.js), run as the browser runs it: the text of the file, against a stub DOM with the few things it uses. The stub's
// querySelectorAll reads the grammar the core accepts, so a selector the picker returns is checked against the page it came from.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';
import vm from 'node:vm';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const source = readFileSync(resolve(root, 'chromium/crescent/superboost/extension/zap.js'), 'utf8');

// A stub page: build(el('div', {id: 'x'}, [...])), then pick(element) does what a person does.
function page() {
  class EventTarget {
    addEventListener(type, handler) { (this.listeners ??= new Map()).set(type, [...(this.listeners.get(type) ?? []), handler]); }
    removeEventListener(type, handler) { this.listeners?.set(type, (this.listeners.get(type) ?? []).filter(h => h !== handler)); }
  }
  class Node extends EventTarget {
    get parentElement() { return this.parent ?? null; }
    get isConnected() { for (let node = this; node; node = node.parent) if (node.tag === 'html') return true; return false; }
    appendChild(child) { child.parent = this; this.kids.push(child); return child; }
  }
  class Element extends Node {
    constructor(tag = 'div', attributes = {}, children = []) {
      super();
      this.tag = tag;
      this.attributes = {...attributes};
      this.kids = [];
      this.styles = {};
      this.style = {setProperty: (name, value) => { this.styles[name] = value; }};
      for (const child of children) this.appendChild(child);
    }
    get localName() { return this.tag; }
    get children() { return this.kids.slice(); }
    getAttribute(name) {
      if (name === 'style') return Object.entries(this.styles).map(([key, value]) => key + ': ' + value).join('; ');
      return name in this.attributes ? this.attributes[name] : null;
    }
    matches(selector) { return selector === ':popover-open' && this.popoverOpen === true; }
    setAttribute(name, value) { this.attributes[name] = String(value); }
    remove() { if (this.parent) this.parent.kids = this.parent.kids.filter(k => k !== this); this.parent = null; }
    getBoundingClientRect() { return this.rect ?? {left: 0, top: 0, width: 100, height: 100}; }
  }
  class HTMLElement extends Element {
    blur() { this.blurred = true; }
    showPopover() { this.popoverOpen = true; }
  }
  const html = new HTMLElement('html');
  const body = html.appendChild(new HTMLElement('body'));
  const walk = node => [node, ...node.kids.flatMap(walk)];

  const unescape = text => text.replace(/\\([0-9a-fA-F]{1,6}) ?|\\(.)/g, (_, hex, plain) => hex ? String.fromCodePoint(parseInt(hex, 16)) : plain);
  const IDENT = String.raw`(?:\\[0-9a-fA-F]{1,6} ?|\\.|[^\\#.\[\]:> ])+`;
  const SIMPLE = new RegExp(String.raw`^(?:#(${IDENT})|\.(${IDENT})|\[([a-z-]+)="((?:\\.|[^"\\])*)"\]|:nth-of-type\((\d+)\))`);
  // The stub's own matching reads its fields directly, not the properties a test puts over them.
  const read = (element, name) => name in element.attributes ? element.attributes[name] : null;
  function compound(element, text) {
    const type = /^[A-Za-z][A-Za-z0-9-]*/.exec(text);
    if (type && element.tag !== type[0]) return false;
    let rest = text.slice(type?.[0].length ?? 0);
    while (rest) {
      const m = SIMPLE.exec(rest);
      if (!m) throw new Error('not in the grammar: ' + text);
      const [all, id, cls, attr, value, nth] = m;
      if (id !== undefined && read(element, 'id') !== unescape(id)) return false;
      if (cls !== undefined && !(read(element, 'class') ?? '').split(/\s+/).includes(unescape(cls))) return false;
      if (attr !== undefined && read(element, attr) !== unescape(value)) return false;
      if (nth !== undefined) {
        const same = (element.parent?.kids ?? [element]).filter(k => k.tag === element.tag);
        if (same.indexOf(element) + 1 !== Number(nth)) return false;
      }
      rest = rest.slice(all.length);
    }
    return true;
  }
  function matches(element, selector) {
    const parts = selector.split(' > ');
    let node = element;
    for (let i = parts.length - 1; i >= 0; i--, node = node.parent) {
      if (!node || !compound(node, parts[i])) return false;
    }
    return true;
  }
  let hit = null;
  class Document extends Node {
    get documentElement() { return html; }
    get activeElement() { return this.focused ?? body; }
    createElement(tag) { return new HTMLElement(tag); }
    querySelectorAll(selector) { return walk(html).filter(e => matches(e, selector)); }
    elementFromPoint() { return hit; }
  }
  const document = new Document();
  const context = vm.createContext({EventTarget, Node, Element, HTMLElement, Document, TextEncoder,
    CSS: {escape: text => text.replace(/^(-?)(\d)/, (_, dash, d) => `${dash}\\3${d} `).replace(/[^-_a-zA-Z0-9\\ \u0080-\uffff]/g, '\\$&')}});
  context.document = document;
  // As the browser runs it: the file's function, called with the line of where the Zap hides things.
  const run = (line = 'Hidden on all of example.com') => vm.runInContext(source + '(' + JSON.stringify(line) + ')', context);
  const listeners = type => context.listeners?.get(type) ?? [];
  const fire = (type, target, extra = {}) => {
    const event = {type, target, isTrusted: true, button: 0, shiftKey: false, clientX: 1, clientY: 1, prevented: false, stopped: false,
      preventDefault() { this.prevented = true; }, stopImmediatePropagation() { this.stopped = true; }, ...extra};
    for (const handler of listeners(type)) handler(event);
    return event;
  };
  // The person moves the pointer onto the element, then presses.
  const press = (element, extra) => {
    fire('pointermove', element, extra);
    return fire('pointerdown', element, extra);
  };
  const el = (tag, attributes, children) => new HTMLElement(tag, attributes, children);
  return {html, body, el, run, fire, press, listeners, document, context, setHit: element => { hit = element; },
    add: (...children) => children.map(child => body.appendChild(child)),
    layer: () => html.kids.find(k => k !== body)};
}

// The next thing the picker reports, as a plain object of this realm.
const next = async promise => JSON.parse(JSON.stringify(await promise));

// What the picker picks for `target` on the page `build` makes.
async function picked(build, extra) {
  const p = page();
  const target = build(p);
  const answer = p.run();
  p.press(target, extra);
  const result = await next(answer);
  assert.equal(result.kind, 'picked');
  assert.deepEqual(p.document.querySelectorAll(result.selector).includes(target), true, 'the selector matches what was pressed');
  if (!extra?.shiftKey) assert.equal(p.document.querySelectorAll(result.selector).length, 1, 'and nothing else');
  return result.selector;
}

test('a stable id, then a stable attribute', async () => {
  assert.equal(await picked(p => p.add(p.el('div', {id: 'sidebar'}))[0]), 'div#sidebar');
  assert.equal(await picked(p => p.add(p.el('div', {id: 'ember12345', 'data-testid': 'meet-sidebar'}))[0]), 'div[data-testid="meet-sidebar"]');
  assert.equal(await picked(p => p.add(p.el('div', {id: ':r1:', 'data-test': 'banner'}))[0]), 'div[data-test="banner"]');
  assert.equal(await picked(p => p.add(p.el('button', {id: 'x', 'aria-label': 'Close "it"'}), p.el('button', {id: 'x'}))[0]), 'button[aria-label="Close \\"it\\""]');
  // The same label twice: the type, then the role, tells them apart.
  assert.equal(await picked(p => p.add(p.el('button', {'aria-label': 'Menu'}), p.el('a', {'aria-label': 'Menu'}))[1]), 'a[aria-label="Menu"]');
  assert.equal(await picked(p => p.add(p.el('div', {role: 'dialog', 'aria-label': 'x'}), p.el('div', {role: 'alert', 'aria-label': 'x'}))[0]), 'div[role="dialog"][aria-label="x"]');
});

test('a chain of classes, without the ones a build tool made', async () => {
  assert.equal(await picked(p => p.add(p.el('div', {class: 'ad css-1a2b3c sc-aX9fQ2 Kx9aPq2 btn_3f9a1c'}))[0]), 'div.ad');
  assert.equal(await picked(p => {
    const inside = p.el('p', {class: 'note'});
    p.add(p.el('section', {class: 'a'}, [p.el('p', {class: 'note'})]), p.el('section', {class: 'b'}, [inside]));
    return inside;
  }), 'section.b > p.note');
  assert.equal(await picked(p => {
    const inside = p.el('span');
    p.add(p.el('div', {id: 'news'}, [p.el('div', {}, [inside])]), p.el('div', {}, [p.el('div', {}, [p.el('span')])]));
    return inside;
  }), '#news > div > span');
});

test('places among siblings only when nothing else tells them apart, and escaped class names', async () => {
  assert.equal(await picked(p => p.add(p.el('div'), p.el('div'), p.el('div'))[1]), 'body > div:nth-of-type(2)');
  assert.equal(await picked(p => p.add(p.el('div', {class: 'sm:block'}))[0]), 'div.sm\\:block');
});

test('Zap similar takes the siblings of the same shape and no others', async () => {
  const p = page();
  const cards = [p.el('div', {class: 'card'}), p.el('div', {class: 'card'}), p.el('div', {class: 'card'})];
  p.add(p.el('main', {id: 'feed'}, [...cards, p.el('div', {class: 'other'})]), p.el('aside', {}, [p.el('div', {class: 'card'})]));
  const answer = p.run();
  p.press(cards[1], {shiftKey: true});
  const {selector} = await next(answer);
  assert.equal(selector, 'main#feed > div.card');
  assert.deepEqual(p.document.querySelectorAll(selector), cards);
  // Alone, Shift picks the one element.
  assert.equal(await picked(q => q.add(q.el('div', {id: 'only'}))[0], {shiftKey: true}), 'div#only');
});

test('what the browser would refuse is never in a selector', async () => {
  const selector = await picked(p => p.add(p.el('div', {id: 'a{b}', class: 'x;y ok @md:flex', 'aria-label': 'a;b', 'data-testid': 'a/*b', 'data-test': 'a\u202eb'}))[0]);
  assert.equal(selector, 'div.ok');
});

test('a page that stands in for DOM properties changes nothing', async () => {
  const p = page();
  const target = p.el('div', {class: 'ad'});
  p.add(p.el('form', {}, [target]));
  const answer = p.run();
  // What a form's named fields and a page's scripts can put over an element or the document.
  for (const [object, name] of [[target, 'parentElement'], [target, 'localName'], [target, 'children'], [target.parentElement, 'children'], [p.document, 'documentElement']])
    Object.defineProperty(object, name, {get: () => ({evil: true}), configurable: true});
  target.getAttribute = () => 'password';
  p.document.querySelectorAll = () => [];
  p.press(target);
  assert.deepEqual(await next(answer), {kind: 'picked', selector: 'div.ad'});
});

test('only a person\'s events count, and only the outlined element is hidden', async () => {
  const p = page();
  const [a, b] = p.add(p.el('div', {id: 'a'}), p.el('div', {id: 'b'}));
  let answered = false;
  const answer = p.run().then(value => { answered = true; return value; });
  p.press(a, {isTrusted: false});
  // Outlined a, then something else is under the pointer at the press: it is shown, not hidden.
  p.fire('pointermove', a);
  p.fire('pointerdown', b);
  p.press(p.body);
  p.press(p.html);
  p.fire('pointerdown', b, {button: 2});
  await new Promise(r => setImmediate(r));
  assert.equal(answered, false);
  p.fire('pointerdown', b);
  p.fire('pointerdown', b);
  p.fire('pointerdown', b);
  assert.deepEqual(await next(answer), {kind: 'picked', selector: 'div#b'});
});

test('the page\'s clicks are swallowed, and the layer is asked what is under it', async () => {
  const p = page();
  const [target] = p.add(p.el('a', {id: 'link'}));
  const answer = p.run();
  const layer = p.layer();
  assert.ok(layer.popoverOpen, 'in the top layer');
  p.setHit(target);
  p.press(layer);
  assert.deepEqual(await next(answer), {kind: 'picked', selector: 'a#link'});
  for (const type of ['pointerdown', 'pointerup', 'mousedown', 'mouseup', 'click', 'auxclick', 'contextmenu', 'dblclick']) {
    const event = p.fire(type, layer);
    assert.ok(event.prevented && event.stopped, type);
  }
});

test('one picker: run again gives the next pick, and stopping takes it all away', async () => {
  const p = page();
  const [a, b] = p.add(p.el('div', {id: 'a'}), p.el('div', {id: 'b'}));
  const first = p.run();
  p.press(a);
  assert.equal((await next(first)).selector, 'div#a');
  // A press before the browser asked again is kept.
  p.press(b);
  assert.equal((await next(p.run())).selector, 'div#b');
  assert.equal(p.listeners('pointerdown').length, 1);
  assert.equal(p.html.kids.length, 2);
  const waiting = p.run();
  vm.runInContext('globalThis.__crescentZap.stop()', p.context);
  assert.deepEqual(await next(waiting), {kind: 'stopped'});
  assert.equal(p.listeners('pointerdown').length, 0);
  assert.equal(p.listeners('click').length, 0);
  assert.equal(p.html.kids.length, 1, 'the layer is gone');
  assert.equal(vm.runInContext('Object.getOwnPropertyDescriptor(globalThis, "__crescentZap")', p.context), undefined);
});

test('a frame that holds the keyboard gives it up', () => {
  const p = page();
  const frame = p.el('iframe');
  p.add(frame);
  p.document.focused = frame;
  p.run();
  assert.ok(frame.blurred);
});

// Waits for what has been reported, or says that nothing has.
const reported = async answer => Promise.race([next(answer), new Promise(r => setImmediate(() => r(null)))]);

test('the line says where the Zap hides things', () => {
  const p = page();
  p.run('Hidden on all of mail.example');
  assert.match(p.layer().kids.map(k => k.textContent ?? '').join(' '), /Hidden on all of mail\.example\./);
});

test('a selector ends in an element type, and an element whose type cannot be written is not named', async () => {
  const p = page();
  const [odd] = p.add(p.el('my.tag', {id: 'x', class: 'y'}));
  const answer = p.run();
  p.press(odd);
  assert.deepEqual(await next(answer), {kind: 'unchoosable'});
});

test('a press on a backdrop, outside the box of what is reported, hits nothing', async () => {
  const p = page();
  const [dialog] = p.add(p.el('dialog', {id: 'modal'}));
  dialog.rect = {left: 200, top: 200, width: 100, height: 100};
  const answer = p.run();
  // The dialog is above the layer: the backdrop's events come to the dialog itself.
  p.press(dialog, {clientX: 10, clientY: 10});
  p.press(dialog, {clientX: 10, clientY: 10});
  assert.equal(await reported(answer), null);
  p.press(dialog, {clientX: 250, clientY: 250});
  assert.deepEqual(await reported(answer), {kind: 'picked', selector: 'dialog#modal'});
});

test('the outlined element is dropped when it moves away from the pointer or leaves the page', async () => {
  for (const lose of [a => { a.rect = {left: 500, top: 500, width: 1, height: 1}; }, a => a.remove()]) {
    const p = page();
    const [a] = p.add(p.el('div', {id: 'a'}));
    const answer = p.run();
    p.fire('pointermove', a);
    const parent = a.parent;
    lose(a);
    p.fire('pointerdown', a);
    // Back where it was: the press that follows outlines it again, and hides nothing.
    a.rect = undefined;
    if (!a.parent) parent.appendChild(a);
    p.fire('pointerdown', a);
    assert.equal(await reported(answer), null);
    p.fire('pointerdown', a);
    assert.deepEqual(await reported(answer), {kind: 'picked', selector: 'div#a'});
  }
});

test('a press hides nothing once the page has removed or changed the outline', async () => {
  const spoil = [
    layer => layer.remove(),
    layer => layer.kids[0].remove(),
    layer => layer.style.setProperty('opacity', '0'),
    layer => layer.kids[0].style.setProperty('visibility', 'hidden'),
    layer => { layer.popoverOpen = false; },
  ];
  for (const [index, change] of spoil.entries()) {
    for (const before of ['press', 'move', 'scroll']) {
      const p = page();
      const [a] = p.add(p.el('div', {id: 'a'}));
      const answer = p.run();
      const layer = p.layer();
      p.setHit(a);
      p.fire('pointermove', a);
      change(layer);
      if (before === 'move') p.fire('pointermove', a);
      if (before === 'scroll') p.fire('scroll', a);
      p.fire('pointerdown', a);
      assert.deepEqual(await reported(answer), {kind: 'spoiled'}, index + ' ' + before);
    }
  }
});

test('Escape that reaches the page takes the picker away', async () => {
  const p = page();
  const answer = p.run();
  p.fire('keydown', p.body, {key: 'Escape', isTrusted: false});
  assert.equal(p.html.kids.length, 2);
  p.fire('keydown', p.body, {key: 'Escape'});
  assert.deepEqual(await next(answer), {kind: 'stopped'});
  assert.equal(p.html.kids.length, 1);
  assert.equal(p.listeners('pointerdown').length + p.listeners('keydown').length, 0);
});
