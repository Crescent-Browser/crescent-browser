// Copyright 2026 Crescent Authors. MIT License.
// Zap's picker (v0.2 step 6, PR 7). The browser runs this text in the SuperBoost extension's own isolated world of one page, and only after the person asked for it
// (crescent/superboost_zap.cc), as this function called with the line that says where the Zap will hide things. Its value is a promise of the next thing the person did:
// {kind: "picked", selector}, {kind: "unchoosable"}, {kind: "spoiled"} (the page removed or changed the outline: nothing is picked) or {kind: "stopped"}. Run again it
// gives the next one; the picker is installed once.
//
// The page cannot reach this world. It can still change its own DOM, and a form or an image with a name can stand in for a property of `document`, `window` or a form, so
// every property of the page's elements is read through the prototypes of this world. Only events a person made (isTrusted) count. The selector is chosen here, ends in an
// element type, and is tested against the page in the same task as the press; the browser takes it only when its own parser writes it the same way
// (native/core/config/zap_css.h).
((line) => {
  'use strict';
  const KEY = '__crescentZap';
  const global = globalThis;
  const installed = Object.getOwnPropertyDescriptor(global, KEY);
  if (!installed) Object.defineProperty(global, KEY, {value: make(), configurable: true});
  return global[KEY].next();

  function make() {
    const doc = global.document;
    const getter = (type, name) => Object.getOwnPropertyDescriptor(global[type].prototype, name).get;
    const localNameOf = getter('Element', 'localName');
    const parentOf = getter('Node', 'parentElement');
    const childrenOf = getter('Element', 'children');
    const rootOf = getter('Document', 'documentElement');
    const activeOf = getter('Document', 'activeElement');
    const connectedOf = getter('Node', 'isConnected');
    const boxOf = element => global.Element.prototype.getBoundingClientRect.call(element);
    const attributeOf = (element, name) => global.Element.prototype.getAttribute.call(element, name);
    const matching = selector => global.Document.prototype.querySelectorAll.call(doc, selector);
    const listen = (target, method, type, handler) => global.EventTarget.prototype[method].call(target, type, handler, {capture: true, passive: false});
    const important = (element, name, value) => element.style.setProperty(name, value, 'important');
    const MAX_BYTES = 512;
    const MAX_PARTS = 8;
    // What the browser would refuse, so it is not put in a selector at all.
    const REFUSED = /[\u0000-\u001f\u007f-\u009f{};@\u2028\u2029\u200e\u200f\u202a-\u202e\u2066-\u2069]|\/\*|\*\/|\p{Surrogate}/u;
    const usable = text => typeof text === 'string' && text.length > 0 && text.length <= 100 && !REFUSED.test(text);

    // A name a build tool made: it changes with the next release of the site.
    const generated = name => (name.length >= 6 && /[a-z]/.test(name) && /[A-Z]/.test(name) && /\d/.test(name)) ||
        /(?:^|[-_])(?=[0-9a-f]*\d)[0-9a-f]{5,}$/i.test(name) || /^(?:css|sc|jsx|emotion)-[a-z0-9]{4,}$/i.test(name) || /\d{4,}/.test(name) || /^[:«][rR][0-9a-z]+[:»]$/.test(name);
    const stable = name => usable(name) && !generated(name);

    const tagOf = element => localNameOf.call(element);
    const pickable = element => !!element && element !== rootOf.call(doc) && !['html', 'head', 'body'].includes(tagOf(element).toLowerCase());
    const fits = selector => selector.split(' > ').length <= MAX_PARTS && new TextEncoder().encode(selector).length <= MAX_BYTES;
    const only = (selector, element) => {
      if (!selector || !fits(selector)) return false;
      try {
        const found = matching(selector);
        return found.length === 1 && found[0] === element;
      } catch {
        return false;
      }
    };

    const idPart = element => {
      const id = attributeOf(element, 'id');
      return id !== null && stable(id) ? '#' + CSS.escape(id) : '';
    };
    const quoted = value => '"' + value.replace(/\\/g, '\\\\').replace(/"/g, '\\"') + '"';
    const classesOf = element => (attributeOf(element, 'class') || '').split(/[ \t\n\f\r]+/).filter(stable).slice(0, 4);

    // The element's type as a selector writes it; empty when it cannot be written, and then nothing names the element.
    const typeOf = element => /^[A-Za-z][A-Za-z0-9-]*$/.test(tagOf(element)) ? tagOf(element) : '';

    // One part of a chain: the type and the classes, and the place among the siblings of its type when that says more. Empty when nothing can name it.
    const part = (element, withPlace) => {
      const tag = typeOf(element);
      if (!tag) return '';
      let text = tag;
      for (const name of classesOf(element)) text += '.' + CSS.escape(name);
      const parent = parentOf.call(element);
      if (withPlace && parent) {
        const same = Array.from(childrenOf.call(parent)).filter(child => tagOf(child) === tag);
        if (same.length > 1) text += ':nth-of-type(' + (same.indexOf(element) + 1) + ')';
      }
      return text;
    };

    // The child chain of `depth` parts that ends at `element`. An ancestor with a stable id starts it.
    const chain = (element, depth, withPlace) => {
      const parts = [];
      for (let node = element; node && parts.length < depth; node = parentOf.call(node)) {
        const anchor = node === element ? '' : idPart(node);
        const text = anchor || part(node, withPlace);
        if (!text) return '';
        parts.unshift(text);
        if (anchor || tagOf(node) === 'body') break;
      }
      return parts.join(' > ');
    };

    // The selector that is this element and no other, in the order of the design: a stable id, a stable attribute, a chain of classes of at most four parts, and only then
    // places among siblings. Null when none is.
    const selectorFor = element => {
      const type = typeOf(element);
      if (!type) return null;
      const id = idPart(element);
      const tries = id ? [type + id] : [];
      for (const name of ['data-testid', 'data-test', 'aria-label']) {
        const value = attributeOf(element, name);
        if (value === null || !usable(value)) continue;
        const attribute = '[' + name + '=' + quoted(value) + ']';
        tries.push(type + attribute);
        const role = attributeOf(element, 'role');
        if (name === 'aria-label' && role !== null && usable(role)) tries.push(type + '[role=' + quoted(role) + ']' + attribute);
      }
      for (const selector of tries) if (only(selector, element)) return selector;
      for (let depth = 1; depth <= 4; depth++) {
        const selector = chain(element, depth, false);
        if (only(selector, element)) return selector;
      }
      for (let depth = 1; depth <= MAX_PARTS; depth++) {
        const selector = chain(element, depth, true);
        if (only(selector, element)) return selector;
      }
      return null;
    };

    // "Zap similar": the element's siblings of the same type and classes, and nothing else. Null when there is no such other.
    const similarFor = element => {
      const parent = parentOf.call(element);
      const self = part(element, false);
      if (!parent || !self) return null;
      const above = tagOf(parent) === 'body' ? 'body' : selectorFor(parent);
      if (!above) return null;
      const selector = above + ' > ' + self;
      if (!fits(selector)) return null;
      try {
        const found = Array.from(matching(selector));
        return found.length > 1 && found.includes(element) && found.every(other => parentOf.call(other) === parent) ? selector : null;
      } catch {
        return null;
      }
    };

    const create = () => global.Document.prototype.createElement.call(doc, 'div');
    const append = (parent, child) => global.Node.prototype.appendChild.call(parent, child);
    // A layer over the page takes the pointer: a frame, a disabled button and the page's own handlers never get it.
    const layer = create();
    global.Element.prototype.setAttribute.call(layer, 'popover', 'manual');
    for (const [name, value] of Object.entries({position: 'fixed', inset: '0', width: '100vw', height: '100vh', 'max-width': 'none', 'max-height': 'none', margin: '0', padding: '0',
      border: '0', overflow: 'hidden', background: 'transparent', display: 'block', opacity: '1', visibility: 'visible', 'pointer-events': 'auto', cursor: 'crosshair',
      'z-index': '2147483647'})) important(layer, name, value);
    const box = create();
    const hint = create();
    for (const element of [box, hint]) {
      important(element, 'position', 'fixed');
      important(element, 'pointer-events', 'none');
      important(element, 'box-sizing', 'border-box');
    }
    for (const [name, value] of Object.entries({display: 'none', border: '2px solid #e5387a', background: 'rgba(229, 56, 122, 0.18)', 'border-radius': '2px'})) important(box, name, value);
    for (const [name, value] of Object.entries({left: '50%', bottom: '16px', transform: 'translateX(-50%)', width: 'max-content', 'max-width': '92vw', padding: '8px 14px',
      'border-radius': '8px', background: '#1d1b20', color: '#ffffff', font: '13px system-ui, sans-serif', 'text-align': 'center'})) important(hint, name, value);
    hint.textContent = 'Press an element to hide it. ' + line + '. Shift+press hides similar ones. Esc ends.';
    append(layer, box);
    append(layer, hint);
    append(rootOf.call(doc), layer);
    let onTop = false;
    try {
      global.HTMLElement.prototype.showPopover.call(layer);
      onTop = true;
    } catch {
      // The layer still covers the page without the top layer.
    }
    // A frame with the keyboard would get the Escape key, not the browser's handler for this page.
    const active = activeOf.call(doc);
    if (active && ['iframe', 'frame'].includes(tagOf(active))) global.HTMLElement.prototype.blur.call(active);

    let outlined = null;
    // The layer and the outline as this script last left them. A page that removes or restyles either could hide what is about to be picked.
    const looks = () => attributeOf(layer, 'style') + '\n' + attributeOf(box, 'style');
    let left = looks();
    const intact = () => parentOf.call(layer) === rootOf.call(doc) && parentOf.call(box) === layer && looks() === left &&
        (!onTop || global.Element.prototype.matches.call(layer, ':popover-open'));
    let waiting = null;
    const queue = [];

    const emit = result => {
      if (waiting) {
        waiting(result);
        waiting = null;
      } else if (queue.length < 16) {
        queue.push(result);
      }
    };

    const outline = element => {
      outlined = element;
      if (!element) {
        important(box, 'display', 'none');
        left = looks();
        return;
      }
      const rect = boxOf(element);
      important(box, 'left', rect.left + 'px');
      important(box, 'top', rect.top + 'px');
      important(box, 'width', rect.width + 'px');
      important(box, 'height', rect.height + 'px');
      important(box, 'display', 'block');
      left = looks();
    };

    // What the pointer is over: the page's element under the layer, or, where a modal dialog keeps the layer from the pointer, the event's own target.
    const under = event => {
      let element = event.target;
      if (element === layer || element === box || element === hint) {
        important(layer, 'pointer-events', 'none');
        element = global.Document.prototype.elementFromPoint.call(doc, event.clientX, event.clientY);
        important(layer, 'pointer-events', 'auto');
      }
      if (!pickable(element) || element === layer || !connectedOf.call(element)) return null;
      // Only an element whose box is under the pointer: a press on a dialog's or a popover's backdrop is reported on the dialog, and hits nothing.
      const rect = boxOf(element);
      const inside = event.clientX >= rect.left && event.clientX <= rect.left + rect.width && event.clientY >= rect.top && event.clientY <= rect.top + rect.height;
      return inside ? element : null;
    };

    const press = event => {
      const element = under(event);
      // Only what is outlined is hidden. Where the outlined element has moved away or left the page it is dropped, and what is there now is outlined first.
      if (!element || element !== outlined) {
        outline(element);
        return;
      }
      outline(null);
      const selector = selectorFor(element);
      if (!selector) {
        emit({kind: 'unchoosable'});
        return;
      }
      emit({kind: 'picked', selector: (event.shiftKey && similarFor(element)) || selector});
    };

    const onEvent = event => {
      // A page's own script cannot make a pick: its events are not trusted.
      if (!event.isTrusted) return;
      event.preventDefault();
      event.stopImmediatePropagation();
      if ((event.type === 'pointermove' || event.type === 'pointerdown') && !intact()) {
        outlined = null;
        emit({kind: 'spoiled'});
      } else if (event.type === 'pointermove') outline(under(event));
      else if (event.type === 'pointerdown' && event.button === 0) press(event);
    };
    // The browser takes Escape before the page. This is for a picker it can no longer reach (the extension having gone): the page is not left covered.
    const onKey = event => {
      if (event.isTrusted && event.key === 'Escape') api.stop();
    };
    const onScroll = () => {
      // Looked at first: writing the outline's style would take a page's change for this script's own.
      if (intact()) outline(null);
    };
    const TYPES = ['pointermove', 'pointerdown', 'pointerup', 'mousedown', 'mouseup', 'click', 'dblclick', 'auxclick', 'contextmenu'];
    for (const type of TYPES) listen(global, 'addEventListener', type, onEvent);
    listen(global, 'addEventListener', 'scroll', onScroll);
    listen(global, 'addEventListener', 'keydown', onKey);

    const api = {
      next() {
        if (queue.length) return Promise.resolve(queue.shift());
        return new Promise(resolve => {
          if (waiting) waiting({kind: 'replaced'});
          waiting = resolve;
        });
      },
      stop() {
        for (const type of TYPES) listen(global, 'removeEventListener', type, onEvent);
        listen(global, 'removeEventListener', 'scroll', onScroll);
        listen(global, 'removeEventListener', 'keydown', onKey);
        global.Element.prototype.remove.call(layer);
        queue.length = 0;
        emit({kind: 'stopped'});
        queue.length = 0;
        delete global[KEY];
      },
    };
    return api;
  }
})
