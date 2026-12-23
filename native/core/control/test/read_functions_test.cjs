// Copyright 2026 Crescent Authors. MIT License.
// Runs the fixed functions that Crescent calls in a page (native/core/control/page_read.cc) against a stub of a page, with Node. The stub has just what they use:
// elements with a tag, attributes and children, a document, a tree walker, the style of a node and a clock. Usage: node read_functions_test.cjs <functions.json>
'use strict';
const fs = require('fs');

const sources = JSON.parse(fs.readFileSync(process.argv[2], 'utf8'));
let checks = 0;
let failures = 0;
function check(ok, what) {
  ++checks;
  if (!ok) {
    ++failures;
    console.error('FAIL ' + what);
  }
}
function equal(got, want, what) {
  check(JSON.stringify(got) === JSON.stringify(want), what + ': got ' + JSON.stringify(got) + ', want ' + JSON.stringify(want));
}

// ---- A stub of a page ----

let clock = 0;
let clockStep = 0;
globalThis.performance = { now: () => (clock += clockStep) };

class Node_ {
  constructor(type) {
    this.nodeType = type;
    this.firstChild = null;
    this.nextSibling = null;
    this.parent = null;
  }
}
class Text_ extends Node_ {
  constructor(text) {
    super(3);
    this.nodeValue = text;
  }
}
class El extends Node_ {
  constructor(tag, options = {}) {
    super(1);
    this.tagName = tag.toUpperCase();
    this.attrs = options.attrs || {};
    this.display = options.display || 'inline';
    this.isContentEditable = !!options.editable;
    this.ownerDocument = options.doc || theDocument;
    this.type = options.type;
    this.value = options.value;
    this.checked = options.checked;
    this.kids = [];
    for (const child of options.children || []) this.add(child);
  }
  add(child) {
    child.parent = this;
    const last = this.kids[this.kids.length - 1];
    if (last) last.nextSibling = child;
    else this.firstChild = child;
    this.kids.push(child);
    return this;
  }
  getAttribute(name) {
    name = String(name).toLowerCase();  // as an HTML element does
    return Object.prototype.hasOwnProperty.call(this.attrs, name) ? this.attrs[name] : null;
  }
  hasAttribute(name) {
    return Object.prototype.hasOwnProperty.call(this.attrs, name);
  }
  matches(selector) {
    if (selector === '!!bad') throw new SyntaxError('bad selector');
    return selector === this.tagName.toLowerCase() || selector === '*';
  }
  getBoundingClientRect() {
    return { x: 1.4, y: 2.6, width: 30, height: 40 };
  }
}
const theDocument = {
  readyState: 'complete',
  body: null,
  documentElement: null,
  createTreeWalker(root) {
    const order = [];
    const visit = (node) => {
      if (node.nodeType === 1) order.push(node);
      for (let child = node.firstChild; child; child = child.nextSibling) visit(child);
    };
    visit(root.documentElement);
    let at = -1;
    return {
      get currentNode() {
        return order[at];
      },
      nextNode() {
        return ++at < order.length ? order[at] : null;
      },
    };
  },
};
theDocument.documentElement = new El('html');
globalThis.document = theDocument;
globalThis.getComputedStyle = (node) => ({ display: node.display, visibility: 'visible' });
const otherDocument = { readyState: 'complete' };

// A function by its name, called on an element (or on nothing), with arguments.
function fn(name) {
  return (0, eval)('(' + sources[name] + ')');
}
function call(name, on, ...args) {
  return fn(name).apply(on, args);
}
function field(tag, options = {}) {
  return new El(tag, options);
}

// ---- The set of functions ----

equal(Object.keys(sources).filter((name) => !name.startsWith('act.')).sort(), ['attr', 'body_has_text', 'box', 'checked', 'count', 'count_nodes', 'enabled', 'find_one', 'ready_state', 'text', 'value', 'visible'], 'the functions');

// ---- get value: an allow-list of controls ----

for (const type of ['text', 'search', 'email', 'url', 'tel', 'number', 'range', 'date', 'time', 'datetime-local', 'month', 'week', 'color']) {
  equal(call('value', field('input', { type, value: 'v', attrs: { name: 'q' } })), { value: 'v' }, 'an input of type ' + type + ' is read');
}
for (const type of ['password', 'hidden', 'checkbox', 'radio', 'file', 'submit', 'button', 'image', 'reset', 'PASSWORD', 'Hidden', '']) {
  equal(call('value', field('input', { type, value: 'v', attrs: { name: 'q' } })), { secret: true }, 'an input of type "' + type + '" is not read');
}
equal(call('value', field('textarea', { value: 'long text', attrs: { name: 'bio' } })), { value: 'long text' }, 'a textarea is read');
equal(call('value', field('select', { value: 'b', type: 'select-one', attrs: { name: 'size' } })), { value: 'b' }, 'a select is read');
equal(call('value', field('div')), { value: null }, 'a div has no value');
equal(call('value', field('div', { editable: true })), { secret: true }, 'a contenteditable is not read');
equal(call('value', field('p', { attrs: { contenteditable: '' } })), { secret: true }, 'a contenteditable by its attribute is not read');
equal(call('value', field('input', { type: 'text', value: 'x', attrs: { contenteditable: 'false' } })), { value: 'x' }, 'contenteditable=false is not');

for (const autocomplete of ['on', 'off', 'email', 'url', 'tel', 'tel-national', 'name', 'given-name', 'family-name', 'country', 'country-name', 'address-line1', 'address-level2',
                            'organization', 'language', 'bday', 'bday-day', 'sex', 'EMAIL', 'off  on', '']) {
  equal(call('value', field('input', { type: 'text', value: 'v', attrs: { name: 'q', autocomplete } })), { value: 'v' }, 'autocomplete "' + autocomplete + '" is read');
}
for (const autocomplete of ['username', 'current-password', 'new-password', 'one-time-code', 'cc-number', 'cc-exp', 'cc-csc', 'cc-name', 'transaction-amount', 'webauthn', 'shipping name',
                            'section-a name', 'billing email', 'home tel', 'work email', 'nickname', 'organization-title', 'street-address', 'impp', 'photo', 'name username',
                            'bogus', 'on bogus', 'tel-area-code', 'postal-code']) {
  equal(call('value', field('input', { type: 'text', value: 'v', attrs: { name: 'q', autocomplete } })), { secret: true }, 'autocomplete "' + autocomplete + '" is not read');
}
for (const word of ['pass', 'password', 'Password', 'pwd', 'pin', 'PIN', 'otp', 'code', 'postcode', 'token', 'secret', 'key', 'apikey', 'auth', 'oauth', 'card', 'cc', 'cvv', 'cvc', 'iban', 'ssn',
                    'account', 'myaccount']) {
  equal(call('value', field('input', { type: 'text', value: 'v', attrs: { name: word } })), { secret: true }, 'a name that has "' + word + '" is not read');
  equal(call('value', field('input', { type: 'text', value: 'v', attrs: { id: 'f-' + word } })), { secret: true }, 'an id that has "' + word + '" is not read');
  equal(call('value', field('textarea', { value: 'v', attrs: { name: word } })), { secret: true }, 'a textarea named "' + word + '" is not read');
  equal(call('value', field('select', { value: 'v', type: 'select-one', attrs: { name: word } })), { secret: true }, 'a select named "' + word + '" is not read');
}
equal(call('value', field('input', { type: 'text', value: 'v', attrs: { name: 'city', id: 'city', autocomplete: 'name' } })), { value: 'v' }, 'a plain name is read');
equal(call('value', field('input', { type: 'text', value: 'v', attrs: { name: 'q' } })).value, 'v', 'and so is a search');
check(call('value', field('input', { type: 'text', value: 'x'.repeat(2000000), attrs: { name: 'q' } })).value.length === 1048576, 'a value is cut at 1 MiB');
equal(call('value', field('input', { type: 'text', value: 'v', doc: otherDocument })), { stale: true }, 'a node of another document is stale');

// ---- get attr: one list for every element ----

const readable = ['id', 'class', 'name', 'type', 'role', 'href', 'src', 'alt', 'title', 'lang', 'dir', 'for', 'target', 'rel', 'width', 'height', 'colspan', 'rowspan', 'placeholder', 'disabled', 'checked',
                  'required', 'readonly', 'hidden', 'tabindex', 'aria-label', 'aria-expanded', 'aria-checked', 'aria-labelledby', 'ARIA-LABEL', 'HREF'];
for (const tag of ['a', 'input', 'textarea', 'select', 'div', 'img']) {
  for (const name of readable) {
    equal(call('attr', field(tag, { attrs: { [name.toLowerCase()]: 'v' } }), name), { value: 'v' }, tag + ' ' + name + ' is read');
  }
  for (const name of ['value', 'VALUE', 'srcdoc', 'formaction', 'data-x', 'style', 'onclick', 'onerror', 'aria-valuenow', 'aria-valuetext', 'aria-describedby', 'ARIA-DESCRIBEDBY', 'aria-', 'autocomplete',
                      'list', 'pattern', 'min', 'max', 'step', 'content', 'action', 'poster', 'srcset', 'ping', 'accept']) {
    equal(call('attr', field(tag, { attrs: { [name.toLowerCase()]: 'v' } }), name), { refused: true }, tag + ' ' + name + ' is refused');
  }
}
equal(call('attr', field('a'), 'href'), { value: null }, 'an attribute that is not there is null');
equal(call('attr', field('a', { attrs: { href: 'v' }, doc: otherDocument }), 'href'), { stale: true }, 'a node of another document is stale');

// ---- get text ----

const page = new El('div', { display: 'block', children: [
  new Text_('Hello '),
  new El('input', { value: 'typed-1' }),
  new El('textarea', { children: [new Text_('typed-2')] }),
  new El('div', { editable: true, display: 'block', children: [new Text_('typed-3')] }),
  new El('select', { children: [new El('option', { children: [new Text_('typed-4')] })] }),
  new El('span', { children: [new Text_('world')] }),
  new El('script', { children: [new Text_('var x')] }),
  new El('p', { display: 'none', children: [new Text_('hidden')] }),
] });
equal(call('text', page), { text: 'Hello world', cut: false }, 'the text of a page leaves out what was typed, scripts and what is not shown');
equal(call('text', new El('input', { value: 'typed' })), { text: '', cut: false }, 'the text of a field is nothing');
equal(call('text', new El('div', { editable: true, children: [new Text_('typed')] })), { text: '', cut: false }, 'nor is that of an editable region');
equal(call('text', new El('div', { doc: otherDocument })), { stale: true }, 'a node of another document is stale');
theDocument.body = page;
equal(call('body_has_text', null, 'world'), true, 'the page has text');
equal(call('body_has_text', null, 'typed-1'), false, 'but not what was typed');
equal(call('body_has_text', null, 'typed-3'), false, 'nor what is in an editable region');
theDocument.body = null;

// The work is counted in nodes visited, and in time.
function wide(count) {
  const root = new El('div', { display: 'block' });
  for (let i = 0; i < count; ++i) root.add(new Text_('x'));
  return root;
}
clockStep = 0;
{
  const result = call('text', wide(60000));
  equal([result.cut, result.text.length < 60000], [true, true], 'a page of more than 50,000 nodes is cut, though it holds almost no text');
  const small = call('text', wide(40000));
  equal(small.cut, false, 'one of fewer is not');
}
clockStep = 100;  // each look at the clock is 100 ms later: the third look is past the budget
{
  const result = call('text', wide(5000));
  equal(result.cut, true, 'a page that takes more than 250 ms is cut');
}
clockStep = 0;
theDocument.body = wide(60000);
equal(typeof call('body_has_text', null, 'zzz'), 'boolean', 'and so is a wait for text');
theDocument.body = null;

// ---- count_nodes and count: bounded at the producer ----

function document_of(count, tag = 'p') {
  const root = new El('html');
  for (let i = 0; i < count; ++i) root.add(new El(tag));
  theDocument.documentElement = root;
}
document_of(100);
equal(call('count_nodes', null), { n: 101, over: false }, 'the elements of a small page');
document_of(19999);
equal(call('count_nodes', null).over, false, 'a page of 20,000 elements is not over');
document_of(20000);
equal(call('count_nodes', null), { n: 20001, over: true }, 'a page of more is over, and the count stops one past');
document_of(100);
clockStep = 100;
equal(call('count_nodes', null).over, false, 'a page that is quick is not over');
document_of(1000);
equal(call('count_nodes', null).over, true, 'a page that takes more than 250 ms is over');
clockStep = 0;

document_of(50);
equal(call('count', null, 'p'), { n: 50, more: false }, 'a count');
equal(call('count', null, 'li'), { n: 0, more: false }, 'a count of none');
document_of(10001);
equal(call('count', null, 'p'), { n: 10000, more: true }, 'a count stops at 10,000');
document_of(10);
let threw = false;
try {
  call('count', null, '!!bad');
} catch (e) {
  threw = true;
}
check(threw, 'a selector that is not one throws, though the page has elements');
document_of(60000);
{
  const result = call('count', null, 'li');
  equal([result.n, result.more], [0, true], 'a count that looks at more than 50,000 nodes stops, and says it did');
}
theDocument.documentElement = new El('html');

// ---- On an element of the page's own document, and no other ----

const own = new El('a', { attrs: { 'aria-checked': 'true' } });
const foreign = new El('a', { doc: otherDocument });
for (const name of ['box', 'visible', 'enabled', 'checked']) {
  equal(call(name, foreign), { stale: true }, name + ' of a node of another document is stale');
  check(call(name, own).stale === undefined, name + ' of one of the page\'s own is not');
}
equal(call('box', own), { x: 1, y: 3, width: 30, height: 40 }, 'a box is rounded');
equal(call('checked', own), { v: true }, 'aria-checked');
equal(call('checked', new El('input', { type: 'checkbox', checked: true })), { v: true }, 'a checkbox');
equal(call('checked', new El('p')), { none: true }, 'something that is not checked');

console.log(checks + ' checks, ' + failures + ' failures');
process.exit(failures === 0 ? 0 : 1);
