import assert from 'node:assert/strict';
import {webcrypto} from 'node:crypto';
import {readFileSync} from 'node:fs';
import test from 'node:test';
import vm from 'node:vm';

const source = readFileSync(new URL('../assets/ewv-dom.js', import.meta.url), 'utf8');

function page(origin = 'https://app.test') {
  const location = {origin, href: origin + '/work'};
  const rect = {x: 1, y: 1, width: 30, height: 20};
  const document = {title: 'App', querySelectorAll: () => [button]};
  const button = {
    ownerDocument: document, isConnected: true, localName: 'button',
    textContent: 'Open record A', value: 'secret', clicked: 0,
    click() { this.clicked++; },
    getAttribute() { return null; },
    matches(selectors) {
      return selectors.split(',').includes(this.localName) ||
        this.isContentEditable && selectors.includes('[contenteditable]');
    },
    getClientRects() { return [rect]; },
    getBoundingClientRect() { return rect; }
  };
  const window = new EventTarget();
  Object.assign(window, {top: window, innerWidth: 100, innerHeight: 80, scrollBy() {},
                         getComputedStyle: () => ({visibility: 'visible', opacity: '1'})});
  const context = vm.createContext({window, document, location, crypto: webcrypto});
  const call = (operation, params = {}, revision = 0) =>
    vm.runInContext(source, context)('https://app.test', operation, params, revision);
  return {call, button, location, window};
}

test('observe then act on a single-use snapshot without field values', () => {
  const {call, button} = page();
  const {value} = call('inspect');
  assert.equal(value.items[0].index, 1);
  assert.equal(value.items[0].label, 'Open record A');
  assert.equal(value.viewport.width, 100);
  assert.ok(!JSON.stringify(value).includes('secret'));
  assert.equal(call('click', {snapshot: value.snapshot, index: 1}).value, true);
  assert.equal(call('click', {snapshot: value.snapshot, index: 1}).code, 'stale_snapshot');
  assert.equal(button.clicked, 1);
});

test('replaced snapshots, recycled controls, and client-side routes reject old targets', () => {
  const {call, button, location} = page();
  const target = () => ({snapshot: call('inspect').value.snapshot, index: 1});
  const first = target();
  const second = target();
  assert.equal(call('click', first).code, 'stale_snapshot');
  button.textContent = 'Open record B';
  assert.equal(call('click', second).code, 'stale_element');
  const third = target();
  location.href += '#other';
  assert.equal(call('click', third).code, 'stale_snapshot');
  assert.equal(button.clicked, 0);
});

test('pagehide and a different origin invalidate page observations', () => {
  const {call, window} = page();
  const {snapshot} = call('inspect').value;
  window.dispatchEvent(new Event('pagehide'));
  assert.equal(call('click', {snapshot, index: 1}).code, 'stale_snapshot');
  assert.equal(page('https://external.test').call('inspect').code, 'outside_origin');
});

test('returning to the same route does not revive a prior observation', () => {
  const {call, window} = page();
  const first = call('inspect').value.snapshot;
  assert.equal(call('click', {snapshot: first, index: 1}, 2).code, 'stale_snapshot');
  const second = call('inspect', {}, 2).value.snapshot;
  window.dispatchEvent(new Event('popstate'));
  assert.equal(call('click', {snapshot: second, index: 1}, 2).code, 'stale_snapshot');
});

test('changing the destination of a stable form control requires a new observation', () => {
  const {call, button} = page();
  button.form = {action: 'https://app.test/save', method: 'post'};
  const {snapshot} = call('inspect').value;
  button.form.action = 'https://app.test/submit';
  assert.equal(call('click', {snapshot, index: 1}).code, 'stale_element');
  assert.equal(button.clicked, 0);
});

test('editable contents are omitted even when they are stored in the DOM as text', () => {
  const {call, button} = page();
  button.isContentEditable = true;
  button.textContent = 'private document body';
  assert.equal(call('inspect').value.items[0].label, '');
  button.localName = 'textarea';
  button.isContentEditable = false;
  assert.equal(call('inspect').value.items[0].label, '');
});
