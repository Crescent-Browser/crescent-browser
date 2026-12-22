// Copyright 2026 Crescent Authors. MIT License.
// A very small DOM, just enough to run chromium/crescent/onboarding/welcome.js against welcome.html under node:vm, so tests can press the page's own buttons and read what it shows.
// It is not a browser: no layout, no CSS (so nothing is "visible" except through the hidden attribute), no real focus rules beyond disabled and hidden. The page's messages to the
// browser (chrome.send) are answered by the test, and time is a virtual clock the test moves (advance), so a test of an animation never waits for it.
import {readFileSync} from 'node:fs';
import {dirname, join} from 'node:path';
import {fileURLToPath} from 'node:url';
import vm from 'node:vm';

const here = dirname(fileURLToPath(import.meta.url));
export const onboardingDir = join(here, '..', '..', 'chromium', 'crescent', 'onboarding');

const VOID = new Set(['area', 'base', 'br', 'col', 'embed', 'hr', 'img', 'input', 'link', 'meta', 'source', 'track', 'wbr']);
const RAW = new Set(['script', 'style']);
const ENTITIES = {amp: '&', lt: '<', gt: '>', quot: '"', '#39': "'"};
const camel = name => name.replace(/-([a-z])/g, (_, c) => c.toUpperCase());
const kebab = name => name.replace(/[A-Z]/g, c => '-' + c.toLowerCase());

// ---- selectors: tag, #id, .class, [attr], [attr=value], :not(), :checked, :disabled, and the descendant, child and sibling combinators, in comma lists ----
function splitTop(text, separator) {
  const parts = [];
  let depth = 0, quote = '', start = 0;
  for (let i = 0; i < text.length; i++) {
    const c = text[i];
    if (quote) { if (c === quote) quote = ''; continue; }
    if (c === '"' || c === "'") quote = c;
    else if (c === '(' || c === '[') depth++;
    else if (c === ')' || c === ']') depth--;
    else if (c === separator && depth === 0) { parts.push(text.slice(start, i)); start = i + 1; }
  }
  parts.push(text.slice(start));
  return parts.map(part => part.trim()).filter(Boolean);
}

function parseCompound(text) {
  const compound = {tag: '', id: '', classes: [], attrs: [], pseudos: []};
  let i = 0;
  const ident = () => { const m = /^[\w-]+/.exec(text.slice(i)); if (!m) throw new Error(`selector ${text}`); i += m[0].length; return m[0]; };
  if (text[0] === '*') i++;
  else if (/[\w]/.test(text[0] || '')) compound.tag = ident().toLowerCase();
  while (i < text.length) {
    const c = text[i];
    if (c === '#') { i++; compound.id = ident(); }
    else if (c === '.') { i++; compound.classes.push(ident()); }
    else if (c === '[') {
      const end = text.indexOf(']', i);
      const body = text.slice(i + 1, end);
      const m = /^([\w-]+)(?:=(?:"([^"]*)"|'([^']*)'|(.*)))?$/.exec(body);
      if (!m) throw new Error(`selector ${text}`);
      compound.attrs.push({name: m[1], value: m[2] ?? m[3] ?? m[4]});
      i = end + 1;
    } else if (c === ':') {
      i++;
      const name = ident();
      if (text[i] === '(') {
        let depth = 0, j = i;
        for (; j < text.length; j++) { if (text[j] === '(') depth++; else if (text[j] === ')' && --depth === 0) break; }
        const inner = text.slice(i + 1, j);
        i = j + 1;
        if (name !== 'not') throw new Error(`pseudo ${name}`);
        compound.pseudos.push({name, list: parseList(inner)});
      } else compound.pseudos.push({name});
    } else throw new Error(`selector ${text} at ${i}`);
  }
  return compound;
}

function parseComplex(text) {
  const parts = [];
  let buffer = '', combinator = ' ', depth = 0, quote = '';
  const flush = () => { if (buffer) { parts.push({combinator, compound: parseCompound(buffer)}); buffer = ''; combinator = ' '; } };
  for (const c of text) {
    if (quote) { buffer += c; if (c === quote) quote = ''; continue; }
    if (c === '"' || c === "'") { quote = c; buffer += c; continue; }
    if (c === '(' || c === '[') depth++;
    if (c === ')' || c === ']') depth--;
    if (depth === 0 && /\s/.test(c)) { flush(); continue; }
    if (depth === 0 && '>+~'.includes(c)) { flush(); combinator = c; continue; }
    buffer += c;
  }
  flush();
  return parts;
}
const parseList = text => splitTop(text, ',').map(parseComplex);

function matchCompound(node, c) {
  if (!(node instanceof Element)) return false;
  if (c.tag && node.localName !== c.tag) return false;
  if (c.id && node.id !== c.id) return false;
  for (const name of c.classes) if (!node.classList.contains(name)) return false;
  for (const {name, value} of c.attrs) {
    if (!node.hasAttribute(name)) return false;
    if (value !== undefined && node.getAttribute(name) !== value) return false;
  }
  for (const p of c.pseudos) {
    if (p.name === 'not') { if (p.list.some(complex => matchComplex(node, complex))) return false; }
    else if (p.name === 'checked') { if (!node.checked) return false; }
    else if (p.name === 'disabled') { if (!node.disabled) return false; }
    else if (p.name === 'enabled') { if (node.disabled) return false; }
    else if (['focus-visible', 'hover', 'focus', 'active'].includes(p.name)) return false;
    else throw new Error(`pseudo :${p.name}`);
  }
  return true;
}
function matchComplex(node, parts, index = parts.length - 1) {
  if (!matchCompound(node, parts[index].compound)) return false;
  if (index === 0) return true;
  const {combinator} = parts[index];
  if (combinator === '>') return !!node.parentNode && matchComplex(node.parentNode, parts, index - 1);
  if (combinator === ' ') { for (let a = node.parentNode; a; a = a.parentNode) if (matchComplex(a, parts, index - 1)) return true; return false; }
  const siblings = node.parentNode ? node.parentNode.childNodes.filter(n => n instanceof Element) : [];
  const at = siblings.indexOf(node);
  if (combinator === '+') return at > 0 && matchComplex(siblings[at - 1], parts, index - 1);
  return siblings.slice(0, at).some(s => matchComplex(s, parts, index - 1));
}
const matchesList = (node, list) => list.some(complex => matchComplex(node, complex));

// ---- nodes ----
export class Event {
  constructor(type, init = {}) { Object.assign(this, {bubbles: true, key: '', detail: 0, isComposing: false}, init, {type}); this.defaultPrevented = false; this.stopped = false; }
  preventDefault() { this.defaultPrevented = true; }
  stopPropagation() { this.stopped = true; }
}

class Node {
  constructor() { this.parentNode = null; this.childNodes = []; this.listeners = new Map(); }
  addEventListener(type, fn) { if (!this.listeners.has(type)) this.listeners.set(type, []); this.listeners.get(type).push(fn); }
  removeEventListener(type, fn) { const list = this.listeners.get(type); if (list) this.listeners.set(type, list.filter(f => f !== fn)); }
  dispatchEvent(event) {
    event.target ||= this;
    for (let node = this; node && !event.stopped; node = node.parentNode || (node === node.ownerDocument?.documentElement ? node.ownerDocument : null)) {
      event.currentTarget = node;
      for (const fn of [...(node.listeners.get(event.type) || [])]) fn.call(node, event);
      if (!event.bubbles) break;
    }
    return !event.defaultPrevented;
  }
  get parentElement() { return this.parentNode instanceof Element ? this.parentNode : null; }
  get firstChild() { return this.childNodes[0] || null; }
  get nextSibling() { const list = this.parentNode?.childNodes; return list ? list[list.indexOf(this) + 1] || null : null; }
  contains(other) { for (let n = other; n; n = n.parentNode) if (n === this) return true; return false; }
  remove() { if (this.parentNode) { this.parentNode.childNodes.splice(this.parentNode.childNodes.indexOf(this), 1); this.parentNode = null; } }
  _adopt(child) {
    if (typeof child === 'string' || typeof child === 'number') child = new Text(String(child));
    if (child.parentNode) child.remove();
    child.parentNode = this;
    return child;
  }
  append(...children) { for (const child of children) this.childNodes.push(this._adopt(child)); }
  prepend(...children) { this.childNodes.unshift(...children.map(c => this._adopt(c))); }
  appendChild(child) { this.append(child); return child; }
  insertBefore(child, ref) { const node = this._adopt(child); this.childNodes.splice(ref ? this.childNodes.indexOf(ref) : this.childNodes.length, 0, node); return node; }
  replaceChildren(...children) { for (const c of this.childNodes) c.parentNode = null; this.childNodes = []; this.append(...children); }
  before(...nodes) { const parent = this.parentNode; for (const n of nodes) parent.insertBefore(n, this); }
  after(...nodes) { const parent = this.parentNode; const ref = this.nextSibling; for (const n of nodes) parent.insertBefore(n, ref); }
  get children() { return this.childNodes.filter(n => n instanceof Element); }
  get firstElementChild() { return this.children[0] || null; }
  get textContent() { return this.childNodes.map(n => n.textContent).join(''); }
  set textContent(value) { String(value ?? '') === '' ? this.replaceChildren() : this.replaceChildren(String(value)); }
  *descendants() { for (const c of this.childNodes) { if (c instanceof Element) { yield c; yield* c.descendants(); } } }
  querySelectorAll(selector) { const list = parseList(selector); return [...this.descendants()].filter(n => matchesList(n, list)); }
  querySelector(selector) { return this.querySelectorAll(selector)[0] || null; }
}

class Text extends Node {
  constructor(data) { super(); this.data = data; }
  get textContent() { return this.data; }
  set textContent(value) { this.data = String(value); }
}

const BOOLEAN = ['hidden', 'disabled', 'inert', 'open', 'required', 'selected', 'multiple', 'readonly'];
const STRING = ['id', 'name', 'title', 'type', 'src', 'href', 'alt', 'placeholder', 'autocomplete', 'inputMode', 'role', 'min', 'max', 'step', 'for', 'htmlFor'];

export class Element extends Node {
  constructor(document, tag, namespace = '') {
    super();
    this.ownerDocument = document;
    this.localName = namespace ? tag : tag.toLowerCase();
    this.tagName = namespace ? tag : tag.toUpperCase();
    this.attrs = new Map();
    this.style = {setProperty(key, value) { this[key] = value; }, getPropertyValue(key) { return this[key] ?? ''; }, removeProperty(key) { delete this[key]; }};
    this._value = undefined;
    this._checked = undefined;
    this.scrollTop = 0;
    this.clientWidth = 320;
    const element = this;
    this.classList = {
      list() { return (element.getAttribute('class') || '').split(/\s+/).filter(Boolean); },
      contains(name) { return this.list().includes(name); },
      add(...names) { element.setAttribute('class', [...new Set([...this.list(), ...names])].join(' ')); },
      remove(...names) { element.setAttribute('class', this.list().filter(n => !names.includes(n)).join(' ')); },
      toggle(name, force) { const on = force ?? !this.contains(name); on ? this.add(name) : this.remove(name); return on; },
    };
    this.dataset = new Proxy({}, {
      get: (_, key) => (typeof key === 'string' && this.attrs.has('data-' + kebab(key)) ? this.attrs.get('data-' + kebab(key)) : undefined),
      set: (_, key, value) => { this.attrs.set('data-' + kebab(key), String(value)); return true; },
      has: (_, key) => this.attrs.has('data-' + kebab(String(key))),
      deleteProperty: (_, key) => { this.attrs.delete('data-' + kebab(String(key))); return true; },
    });
  }
  getAttribute(name) { return this.attrs.has(name) ? this.attrs.get(name) : null; }
  setAttribute(name, value) { this.attrs.set(name, String(value)); }
  removeAttribute(name) { this.attrs.delete(name); }
  hasAttribute(name) { return this.attrs.has(name); }
  toggleAttribute(name, force) { const on = force ?? !this.attrs.has(name); on ? this.attrs.set(name, '') : this.attrs.delete(name); return on; }
  get className() { return this.getAttribute('class') || ''; }
  set className(value) { this.setAttribute('class', value); }
  get tabIndex() { return this.hasAttribute('tabindex') ? Number(this.getAttribute('tabindex')) : (['button', 'input', 'a', 'select', 'textarea'].includes(this.localName) ? 0 : -1); }
  set tabIndex(value) { this.setAttribute('tabindex', value); }
  get value() {
    if (this._value !== undefined) return this._value;
    return this.getAttribute('value') ?? '';
  }
  set value(value) { this._value = String(value); }
  get checked() { return this._checked ?? this.hasAttribute('checked'); }
  set checked(value) { this._checked = !!value; }
  get form() { for (let n = this.parentNode; n; n = n.parentNode) if (n.localName === 'form') return n; return null; }
  cloneNode(deep = false) {
    const copy = new Element(this.ownerDocument, this.tagName, this.localName === this.tagName ? this.localName : '');
    for (const [name, value] of this.attrs) copy.attrs.set(name, value);
    if (deep) for (const child of this.childNodes) copy.append(child instanceof Element ? child.cloneNode(true) : new Text(child.data));
    return copy;
  }
  matches(selector) { return matchesList(this, parseList(selector)); }
  closest(selector) { const list = parseList(selector); for (let n = this; n instanceof Element; n = n.parentNode) if (matchesList(n, list)) return n; return null; }
  focus() {
    if (this.disabled || this.closest('[hidden]') || this.inert) return;
    const document = this.ownerDocument;
    if (document.activeElement === this) return;
    const before = document.activeElement;
    document.activeElement = this;
    before?.dispatchEvent(new Event('focusout'));
    this.dispatchEvent(new Event('focusin'));
  }
  blur() { if (this.ownerDocument.activeElement === this) { this.ownerDocument.activeElement = this.ownerDocument.body; this.dispatchEvent(new Event('focusout')); } }
  click() { if (this.disabled) return; this.dispatchEvent(new Event('click')); }
  getBoundingClientRect() { return {left: 0, top: 0, width: 0, height: 0, right: 0, bottom: 0}; }
  animate() { return {cancel() {}, finished: Promise.resolve()}; }
  // Recorded, not performed (no layout here): the test reads page.scrolls to see what the page asked to be brought into view, and how.
  scrollIntoView(options) { (this.ownerDocument.scrolls ||= []).push({id: this.id, options}); }
  setSelectionRange() {}
  select() {}
  reset() { for (const input of this.querySelectorAll('input')) input._value = undefined; }
  reportValidity() { return true; }
  getContext() { return null; }
  get offsetLeft() { return 0; }
  get offsetTop() { return 0; }
  get offsetWidth() { return 0; }
  get offsetHeight() { return 0; }
}
for (const name of BOOLEAN) {
  Object.defineProperty(Element.prototype, name, {get() { return this.hasAttribute(name); }, set(value) { this.toggleAttribute(name, !!value); }, configurable: true});
}
for (const name of STRING) {
  const attribute = name === 'htmlFor' ? 'for' : kebab(name);
  Object.defineProperty(Element.prototype, name, {get() { return this.getAttribute(attribute) ?? ''; }, set(value) { this.setAttribute(attribute, value); }, configurable: true});
}

class Document extends Node {
  constructor() { super(); this.ownerDocument = this; this.activeElement = null; this.hidden = false; this.documentElement = null; this.body = null; }
  createElement(tag) { return new Element(this, tag); }
  createElementNS(namespace, tag) { return new Element(this, tag, namespace); }
  createTextNode(text) { return new Text(String(text)); }
  getElementById(id) { return [...this.documentElement.descendants()].find(n => n.id === id) || null; }
  querySelectorAll(selector) { return this.documentElement.querySelectorAll(selector); }
  querySelector(selector) { return this.documentElement.querySelector(selector); }
  execCommand() { return false; }
}

// ---- the HTML text of welcome.html, parsed into that tree ----
export function parseHtml(html, document) {
  const root = new Element(document, 'html');
  const stack = [root];
  const current = () => stack[stack.length - 1];
  let i = 0;
  html = html.replace(/<!DOCTYPE[^>]*>/i, '');
  while (i < html.length) {
    if (html.startsWith('<!--', i)) { i = html.indexOf('-->', i) + 3; continue; }
    if (html[i] === '<' && html[i + 1] === '/') {
      const end = html.indexOf('>', i);
      const name = html.slice(i + 2, end).trim().toLowerCase();
      for (let k = stack.length - 1; k > 0; k--) if (stack[k].localName === name) { stack.length = k; break; }
      i = end + 1;
      continue;
    }
    if (html[i] === '<' && /[a-zA-Z]/.test(html[i + 1])) {
      let j = i + 1, quote = '';
      for (; j < html.length; j++) {
        const c = html[j];
        if (quote) { if (c === quote) quote = ''; } else if (c === '"' || c === "'") quote = c; else if (c === '>') break;
      }
      const body = html.slice(i + 1, j);
      const selfClosing = body.endsWith('/');
      const m = /^([^\s/>]+)([\s\S]*)$/.exec(selfClosing ? body.slice(0, -1) : body);
      const tag = m[1];
      const node = new Element(document, tag);
      const attrRe = /([^\s=]+)(?:\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s"'>]+)))?/g;
      for (let a; (a = attrRe.exec(m[2]));) node.attrs.set(a[1], a[2] ?? a[3] ?? a[4] ?? '');
      current().append(node);
      i = j + 1;
      const lower = tag.toLowerCase();
      if (RAW.has(lower)) { i = html.indexOf(`</${lower}`, i); i = html.indexOf('>', i) + 1; continue; }
      if (!VOID.has(lower) && !selfClosing) stack.push(node);
      continue;
    }
    const next = html.indexOf('<', i + 1);
    const end = next < 0 ? html.length : next;
    // One pass, so that "&amp;lt;" reads "&lt;" and is never unescaped twice.
    const text = html.slice(i, end).replace(/&(amp|lt|gt|quot|#39);/g, (_, name) => ENTITIES[name]);
    if (text.trim() || current().localName !== 'html') current().append(new Text(text));
    i = end;
  }
  return root;
}

// ---- the page, loaded ----
// options: server (what getState answers), answers (message name -> value or function(args) -> value), search, hash, reducedMotion.
export async function loadWelcome(options = {}) {
  const document = new Document();
  const htmlText = readFileSync(join(onboardingDir, 'welcome.html'), 'utf8');
  document.documentElement = parseHtml(htmlText, document);
  document.documentElement.ownerDocument = document;
  document.body = document.documentElement.querySelector('body');
  document.activeElement = document.body;

  // Virtual time.
  const timers = [];
  let now = 0, nextTimer = 1;
  const timer = (fn, ms = 0, repeat = false) => { const id = nextTimer++; timers.push({id, at: now + Math.max(0, ms), fn, repeat, ms: Math.max(1, ms)}); return id; };
  const clear = id => { const at = timers.findIndex(t => t.id === id); if (at >= 0) timers.splice(at, 1); };
  const flush = () => new Promise(done => setImmediate(done));

  const sent = [];
  const observers = [];
  const answers = {getState: options.server ?? {importAvailable: true, mode: 'spectrum', theme: 'prism', socialProviders: []}, ...(options.answers || {})};
  const pendingAnswers = new Map();
  const window = {};
  window.window = window;
  window.document = document;
  const context = vm.createContext(window);
  Object.assign(window, {
    console, URLSearchParams, URL,
    setTimeout: (fn, ms) => timer(fn, ms), clearTimeout: clear, setInterval: (fn, ms) => timer(fn, ms, true), clearInterval: clear,
    requestAnimationFrame: fn => timer(fn, 16), cancelAnimationFrame: clear,
    location: {hash: options.hash || '', search: options.search || ''},
    navigator: {platform: options.platform || 'MacIntel', clipboard: {writeText: async () => {}}},
    matchMedia: query => ({matches: !!options.reducedMotion && /reduce/.test(query), addEventListener() {}, removeEventListener() {}}),
    ResizeObserver: class { observe() {} disconnect() {} },
    // Nothing is delivered by itself: a test that cares calls mutated().
    MutationObserver: class { constructor(report) { this.report = report; } observe() { observers.push(this.report); } disconnect() {} },
    CSS: {escape: value => String(value)},
    crypto: {randomUUID: () => 'id-' + nextTimer},
    scrollTo() {},
    addEventListener() {},
    dispatchEvent() {},
    // The shared logo engine draws on a canvas: here it only has to answer.
    CrescentPrism: {mountMark: () => ({redraw() {}, destroy() {}}), markDataURL: () => 'data:image/png;base64,AA==', renderStatic() {}, mountField: () => ({redraw() {}, destroy() {}}), PALETTES: {}},
    Event,
  });
  window.chrome = {
    send(message, args) {
      const [id, ...rest] = args;
      sent.push({message, args: rest});
      const answer = Object.hasOwn(answers, message) ? answers[message] : undefined;
      // The answer arrives later, like the browser's: after the page's own code has gone on.
      Promise.resolve().then(async () => {
        try {
          const value = typeof answer === 'function' ? await answer(rest, sent) : answer;
          if (value === HOLD) { pendingAnswers.set(id, true); return; }
          window.cr.webUIResponse(id, true, value);
        } catch (error) { window.cr.webUIResponse(id, false, error); }
      });
    },
  };
  vm.runInContext(readFileSync(join(onboardingDir, 'pull.js'), 'utf8'), context, {filename: 'pull.js'});
  vm.runInContext(readFileSync(join(onboardingDir, 'welcome.js'), 'utf8'), context, {filename: 'welcome.js'});

  const page = {
    window, document, sent,
    $: id => document.getElementById(id),
    page: window.crescentWelcome,
    // Let every promise chain run, then the timers that are due now.
    async settle() { for (let i = 0; i < 4; i++) await flush(); },
    // Tells the page's observers that everything under the body may have changed.
    mutated() { for (const report of observers) report([{type: 'childList', addedNodes: [document.body]}]); },
    // Move the virtual clock, running each timer in its time and letting the page's promises settle after each.
    async advance(ms) {
      const target = now + ms;
      await this.settle();
      for (;;) {
        const due = timers.filter(t => t.at <= target).sort((a, b) => a.at - b.at || a.id - b.id)[0];
        if (!due) break;
        now = Math.max(now, due.at);
        if (due.repeat) due.at = now + due.ms; else clear(due.id);
        due.fn();
        await this.settle();
      }
      now = target;
    },
    get now() { return now; },
    get scrolls() { return JSON.parse(JSON.stringify(document.scrolls || [])); },
    messages: name => sent.filter(m => m.message === name),
    // Change what the browser answers from now on.
    answer(name, value) { answers[name] = value; },
    // The browser pushes an event to the page (cr.webUIListenerCallback).
    push(event, ...args) { window.cr.webUIListenerCallback(event, ...args); },
    click(id) { const node = document.getElementById(id); if (!node) throw new Error(`no #${id}`); node.click(); },
    get step() { return window.crescentWelcome.step; },
    visible: id => { const node = document.getElementById(id); return !!node && !node.closest('[hidden]'); },
  };
  await page.advance(0);
  return page;
}
export const HOLD = Symbol('hold');
