// Copyright 2026 Crescent Authors. MIT License.
// Runs the fixed functions that the verbs that act call in a page (native/core/control/page_act.cc) against a stub of a page, with Node: what they call a secret
// field, what they say is over a point, what `select` chooses and what `find` matches. Usage: node act_functions_test.cjs <functions.json>
'use strict';
const fs = require('fs');

const sources = JSON.parse(fs.readFileSync(process.argv[2], 'utf8'));
let checks = 0;
let failures = 0;
function equal(got, want, what) {
  ++checks;
  if (JSON.stringify(got) !== JSON.stringify(want)) {
    ++failures;
    console.error('FAIL ' + what + ': got ' + JSON.stringify(got) + ', want ' + JSON.stringify(want));
  }
}

// ---- A stub of a page ----

globalThis.performance = { now: () => 0 };
globalThis.innerWidth = 800;
globalThis.innerHeight = 600;
globalThis.Event = class {
  constructor(type) {
    this.type = type;
  }
};

class El {
  constructor(tag, attrs = {}, children = [], more = {}) {
    this.nodeType = 1;
    this.tagName = tag.toUpperCase();
    this.attrs = attrs;
    this.type = attrs.type || (tag === 'input' ? 'text' : undefined);
    this.value = attrs.value || '';
    this.style = { display: 'inline', visibility: 'visible', webkitTextSecurity: 'none' };
    this.rects = [{ left: 10, right: 110, top: 10, bottom: 30 }];
    this.ownerDocument = document;
    this.isConnected = true;
    this.parentNode = null;
    this.kids = [];
    this.childNodes = [];
    this.events = [];
    Object.assign(this, more);
    for (const child of children) this.add(typeof child === 'string' ? new Text_(child) : child);
  }
  add(child) {
    child.parentNode = this;
    const last = this.childNodes[this.childNodes.length - 1];
    if (last) last.nextSibling = child;
    else this.firstChild = child;
    this.childNodes.push(child);
    if (child.nodeType === 1) this.kids.push(child);
    return this;
  }
  get children() {
    return this.kids;
  }
  get textContent() {
    return this.childNodes.map((n) => (n.nodeType === 3 ? n.nodeValue : n.textContent)).join('');
  }
  getAttribute(name) {
    return Object.prototype.hasOwnProperty.call(this.attrs, name) ? this.attrs[name] : null;
  }
  hasAttribute(name) {
    return this.getAttribute(name) !== null;
  }
  matches(selector) {
    return selector === ':disabled' && 'disabled' in this.attrs;
  }
  closest(selector) {
    for (let n = this; n && n.nodeType === 1; n = n.parentNode) {
      if (selector === '[aria-disabled="true"]' && n.getAttribute('aria-disabled') === 'true') return n;
    }
    return null;
  }
  getClientRects() {
    return this.rects;
  }
  getRootNode() {
    return document;
  }
  contains(other) {
    for (let n = other; n; n = n.parentNode) if (n === this) return true;
    return false;
  }
  dispatchEvent(event) {
    this.events.push(event.type);
  }
}
class Text_ {
  constructor(text) {
    this.nodeType = 3;
    this.nodeValue = text;
    this.parentNode = null;
  }
}
let under = null;
const document = {
  children: [],
  body: null,
  activeElement: null,
  elementFromPoint: () => under,
  getElementById: () => null,
};
globalThis.document = document;
globalThis.getComputedStyle = (e) => e.style;

const run = (name, self, ...args) => eval('(' + sources['act.' + name] + ')').apply(self, args);
const el = (tag, attrs, children, more) => new El(tag, attrs, children, more);
const at = (x, y) => ({ x, y, dx: x, dy: y });

// ---- What is a secret field ----

const secret = (tag, attrs, more) => run('probe', el(tag, attrs, [], more)).secret;
for (const attrs of [
  { type: 'password' },
  { type: 'hidden' },
  { autocomplete: 'current-password' },
  { autocomplete: 'new-password' },
  { autocomplete: 'one-time-code' },
  { autocomplete: 'cc-number' },
  { autocomplete: 'billing cc-csc' },
  { autocomplete: 'section-a transaction-amount' },
  { autocomplete: 'username webauthn' },
  { name: 'user_password' },
  { id: 'cvv' },
  { placeholder: 'Card number' },
  { 'aria-label': 'Security code' },
  { name: 'pin' },
  { name: 'api_token' },
  { name: 'otp' },
  { id: 'iban' },
]) {
  equal(secret('input', attrs), true, 'secret ' + JSON.stringify(attrs));
}
for (const attrs of [{}, { type: 'email' }, { name: 'q' }, { name: 'shipping' }, { placeholder: 'Search' }, { autocomplete: 'username' }, { name: 'postcode' }, { id: 'spinner' }]) {
  equal(secret('input', attrs), false, 'not secret ' + JSON.stringify(attrs));
}
equal(secret('input', {}, { style: { display: 'inline', webkitTextSecurity: 'disc' } }), true, 'a field the page masks is secret');

// ---- What probe says ----

const probe = (element) => run('probe', element);
equal(probe(el('input', {})).text, true, 'a text input takes text');
equal(probe(el('textarea', {})).multiline, true, 'a textarea takes lines');
equal(probe(el('input', { type: 'date' })).text, false, 'a date field is not typed into');
equal(probe(el('input', { type: 'file' })).file, true, 'a file input');
equal(probe(el('iframe', {})).frame, true, 'a frame');
equal(probe(el('input', {}, [], { readOnly: true })).readonly, true, 'read only');
equal(probe(el('input', { disabled: '' })).disabled, true, 'disabled');
equal(probe(el('input', { type: 'checkbox' }, [], { checked: true })).checked, true, 'a ticked box');
equal(probe(el('div', { role: 'switch', 'aria-checked': 'false' })).checkable, true, 'a switch is checkable');
equal(probe(el('input', {}, [], { isConnected: false })), { stale: true }, 'a node that left the page is stale');
equal(probe(el('input', {}, [], { ownerDocument: {} })), { stale: true }, 'a node of another document is stale');

// ---- Where to press ----

const button = el('button', {}, [el('span', {}, ['Go'])]);
under = button.kids[0];
equal(run('point', button), at(60, 20), 'the middle, and what is inside the element reaches it');
under = el('div');
equal(run('point', button), { covered: true }, 'another element over it');
equal(run('recheck', button, 60, 20), { covered: true }, 'looked at again, still covered');
under = null;
equal(run('point', button), { covered: true }, 'nothing there at all');
under = el('iframe');
equal(run('point', button), { frame: true }, 'a frame over it');
const link = el('a', { href: '#' });
link.add(el('input', { type: 'file' }));
under = link.kids[0];
equal(run('point', link), { file: true }, 'a file input under the point is not pressed');
const file = el('input', { type: 'file' });
const label = el('label', {}, ['Upload'], { control: file });
under = label;
equal(run('point', label), { file: true }, 'nor the label of one');
const inner = el('button');
const fileLabel = el('label', {}, [inner], { control: file });
under = inner;
equal(run('point', fileLabel), { file: true }, 'nor what is inside that label');
const list = el('select');
under = list;
equal(run('point', list), { popup: true }, 'a list opens a menu of the browser');
const box = el('input', { type: 'checkbox' });
under = el('label', {}, [], { control: box });
equal(run('point', box), at(60, 20), 'the label of a box presses it');
const off = el('button', { disabled: '' });
under = off;
equal(run('point', off), { disabled: true }, 'disabled when it is pressed');
under = button;
equal(run('point', el('button', {}, [], { rects: [] })), { hidden: true }, 'no box');
equal(run('point', el('button', {}, [], { rects: [{ left: 900, right: 990, top: 10, bottom: 30 }] })), { hidden: true }, 'off the screen');
equal(run('point', el('button', {}, [], { style: { visibility: 'hidden' } })), { hidden: true }, 'not visible');
const half = el('button', {}, [], { rects: [{ left: -50, right: 50, top: 590, bottom: 700 }] });
under = half;
equal(run('point', half), at(25, 595), 'the part that is on the screen');

// ---- The keyboard ----

const field = el('input', {});
document.activeElement = field;
equal(run('focus_check', field), { same: true, secret: false }, 'the keyboard is in the field');
document.activeElement = el('input', {});
equal(run('focus_check', field), { same: false, secret: false }, 'it went to another');
document.activeElement = el('input', { type: 'password' });
equal(run('focus_check', field), { same: false, secret: true }, 'it went to a password');
document.activeElement = document.body = el('body');
equal(run('focused', null), {}, 'nothing has the keyboard');
document.activeElement = el('input', { type: 'password' });
equal(run('focused', null).secret, true, 'a password has it');
document.activeElement = el('div', {}, [], { shadowRoot: { activeElement: el('input', { type: 'password' }) } });
equal(run('focused', null).secret, true, 'down through a shadow root');
document.activeElement = el('my-field');
equal(run('focused', null).hidden, true, 'a part that cannot be seen into');

// ---- select ----

const option = (value, text, attrs = {}) => el('option', attrs, [text], { value, label: text, text, selected: false });
const options = [option('a', 'Apple'), option('b', 'Banana'), option('c', 'Cherry', { disabled: '' })];
const choose = el('select', {}, options, { options, selectedOptions: [] });
equal(run('select_option', choose, 'b'), { changed: true }, 'by value');
equal([choose.selectedIndex, choose.events], [1, ['input', 'change']], 'chooses it and says so');
equal(run('select_option', choose, 'Apple'), { changed: true }, 'by its text');
equal(run('select_option', choose, 'c'), { disabled: true }, 'a disabled option');
equal(run('select_option', choose, 'z'), { none: true }, 'no such option');
options[1].selected = true;
choose.selectedOptions = [options[1]];
choose.events = [];
equal([run('select_option', choose, 'b'), choose.events], [{ changed: false }, []], 'chosen already: nothing is said');

// ---- find ----

const save = el('button', {}, ['Save']);
const saveAll = el('button', {}, ['Save all']);
const hiddenSave = el('button', {}, ['Save'], { rects: [] });
const home = el('a', { href: '/' }, ['Home']);
const name = el('input', { placeholder: 'Your name', 'data-testid': 'name' });
const nameLabel = el('label', {}, ['Full name'], { control: name });
const note = el('textarea', {}, ['secret words']);
const panel = el('div', {}, [el('p', {}, ['Welcome ', el('b', {}, ['back'])])]);
document.children = [el('body', {}, [save, saveAll, hiddenSave, home, nameLabel, name, note, panel])];
const count = (by, q, n = '', exact = false) => run('find_count', null, by, q, n, exact).n;
const one = (by, q, n = '', exact = false) => run('find_element', null, by, q, n, exact);
equal(count('role', 'button'), 2, 'the buttons that show');
equal(one('role', 'button', 'save', false), null, 'two names hold the word');
equal(one('role', 'button', 'Save', true) === save, true, 'the whole name');
equal(one('role', 'link') === home, true, 'a link');
equal(one('role', 'textbox', 'Full name') === name, true, 'a field by its label');
equal(one('label', 'full') === name, true, 'by label');
equal(one('placeholder', 'your') === name, true, 'by placeholder');
equal(one('testid', 'name') === name, true, 'by test id');
equal(one('testid', 'nam'), null, 'a test id is whole');
equal(one('text', 'welcome back') === panel.kids[0], true, 'the deepest element with the text');
equal(count('text', 'secret words'), 0, 'what a person typed is not text');
equal(count('text', 'Save', true && '', true), 1, 'exact text');


// ---- A page's own names do not answer for a property ----

// A form answers `form.tagName` with its control of that name; here an own property does the same over an accessor of the interface.
const clobber = (node, names) => {
  for (const [key, value] of Object.entries(names)) Object.defineProperty(node, key, { value, configurable: true });
  return node;
};
class Frame_ extends El {}
for (const key of ['tagName', 'parentNode', 'ownerDocument', 'isConnected']) {
  Object.defineProperty(Frame_.prototype, key, {
    get() {
      return this['real_' + key];
    },
    set(value) {
      this['real_' + key] = value;
    },
    configurable: true,
  });
}
const framed = new Frame_('iframe');
clobber(framed, { tagName: 'DIV' });
equal(run('probe', framed).frame, true, 'what a form says its tag is does not count');
const wrapper = new Frame_('object');
const innerButton = new Frame_('button');
wrapper.add(innerButton);
clobber(innerButton, { parentNode: null });
equal(run('under', innerButton, null), { frame: true }, 'nor what it says is above it');
const realDocument = { get activeElement() { return el('input', { type: 'password' }); } };
Object.setPrototypeOf(document, realDocument);
document.body = null;
clobber(document, { activeElement: el('input', {}) });
equal(run('focused', null).secret, true, 'nor what the document says has the keyboard');
delete document.activeElement;
Object.setPrototypeOf(document, Object.prototype);
const host = { nodeType: 11, host: null };
equal(run('focused', null) && true, true, 'still runs');

// ---- What is under a point ----

const target = el('button');
const label2 = el('span');
target.add(label2);
equal(run('under', label2, target), {}, 'inside the element reaches it');
equal(run('under', el('div'), target), { covered: true }, 'another element');
equal(run('under', label2, null), {}, 'the wheel, over no frame');
const closedFrame = el('iframe');
const shadowOwner = el('div');
host.host = shadowOwner;
closedFrame.parentNode = host;
equal(run('under', closedFrame, shadowOwner), { frame: true }, 'a frame in a closed shadow root');
const closedFile = el('input', { type: 'file' });
closedFile.parentNode = host;
equal(run('under', closedFile, shadowOwner), { file: true }, 'a file input there');
equal(run('under', closedFile, null), {}, 'which the wheel may turn over');
const inFrame = el('div');
el('object').add(inFrame);
equal(run('under', inFrame, null), { frame: true }, 'the whole chain is looked at, not only the hit');
const hidden = el('span');
hidden.parentNode = host;
equal(run('under', hidden, shadowOwner), {}, 'else it reaches the host');

// The browser's hit test can give a `::before` itself, which says what it belongs to in `element` and has no parent.
equal(run('under', { element: label2 }, target), {}, 'a pseudo element reaches through its element');

// ---- What cannot be looked into ----

for (const tag of ['div', 'span', 'section', 'my-field']) {
  document.activeElement = el(tag);
  equal(run('focused', null).hidden, true, 'a ' + tag + ' may hide what has the keyboard');
}
document.activeElement = el('div', {}, [], { isContentEditable: true });
equal(run('focused', null).hidden, false, 'an editable one is a field');
document.activeElement = el('button');
equal(run('focused', null).hidden, false, 'a button holds nothing');
class Within extends El {
  matches(selector) {
    return selector === ':focus';
  }
}
document.body = new Within('body');
document.activeElement = document.body;
equal(run('focused', null), { hidden: true }, 'focus inside a closed root of the body');
const editor = el('div', {}, [], { isContentEditable: true });
for (const [tag, what] of [['iframe', 'a frame'], ['my-field', 'a part that cannot be seen into']]) {
  const child = el(tag, {}, [], { isContentEditable: true });
  editor.add(child);
  document.activeElement = child;
  equal(run('focus_check', editor).same, false, what + ' inside an editable field is not the field');
}
const bold = el('b', {}, [], { isContentEditable: true });
editor.add(bold);
document.activeElement = bold;
let caret = bold;
globalThis.getSelection = () => ({ anchorNode: caret });
equal(run('focus_check', editor).same, true, 'plain inner text is');
equal(run('focused', null).text, true, 'and takes text');
caret = el('div');
equal(run('focus_check', editor).same, false, 'the keyboard is there, and the selection is not');
equal(run('focused', null).text, false, 'so no text is put in');
delete globalThis.getSelection;
for (const [tag, attrs, text] of [['input', {}, true], ['textarea', {}, true], ['input', { type: 'checkbox' }, false], ['button', {}, false]]) {
  document.activeElement = el(tag, attrs);
  equal(run('focused', null).text, text, 'text goes into ' + tag + ' ' + (attrs.type || '') + ': ' + text);
}

// ---- One budget ----

const many = Array.from({ length: 200001 }, (_, k) => option('v' + k, 't'));
equal(run('select_option', el('select', {}, [], { options: many, selectedOptions: [] }), 'none'), { over: true }, 'a list that is too long is not searched to the end');
let styles = 0;
const plainStyle = globalThis.getComputedStyle;
globalThis.getComputedStyle = (e) => {
  ++styles;
  return e.style;
};
let deep = el('p', {}, ['needle']);
for (let k = 0; k < 1000; ++k) deep = el('div', {}, [deep]);
document.children = [el('body', {}, [deep])];
equal(run('find_count', null, 'text', 'needle', '', false), { n: 1, over: false }, 'the innermost of a thousand');
equal(styles < 3000, true, 'each element is looked at once or twice, not once for each above it: ' + styles);
globalThis.getComputedStyle = plainStyle;
let steps = 0;
globalThis.performance = { now: () => (++steps > 1 ? 5000 : 0) };
document.children = [el('body', {}, Array.from({ length: 600 }, () => el('p', {}, ['x'])))];
equal(run('find_count', null, 'text', 'x', '', false).over, true, 'and a search that takes too long stops');
globalThis.performance = { now: () => 0 };

console.log(checks + ' checks, ' + failures + ' failures');
process.exit(failures ? 1 : 0);
