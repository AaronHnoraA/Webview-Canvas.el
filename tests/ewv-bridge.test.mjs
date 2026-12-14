import assert from 'node:assert/strict';
import { webcrypto } from 'node:crypto';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import vm from 'node:vm';

const source = readFileSync(new URL('../assets/ewv-bridge.js', import.meta.url), 'utf8');

function page(origin, {frame = false} = {}) {
  const window = new EventTarget();
  const sent = [];
  window.top = frame ? {} : window;
  window.__egfxBridge = { send(value) { sent.push(JSON.parse(value)); return true; } };
  const location = {origin};
  const properties = new Map();
  const document = {documentElement: {style: {setProperty(name, value) { properties.set(name, value); }}}};
  const install = vm.runInNewContext(source, {window, location, crypto: webcrypto, setTimeout,
                                              clearTimeout, AbortController, Event, document});
  return {window, location, sent, install, properties};
}

test('only the authorized top-level page can install the bridge', () => {
  const outside = page('https://evil.test');
  assert.equal(outside.install('https://example.test'), null);
  assert.equal(outside.window.emacs, undefined);
  const child = page('https://example.test', {frame: true});
  assert.equal(child.install('https://example.test'), null);
});

test('page calls use the current credential and reject failed or cancelled requests', async () => {
  const {window, sent, install, location} = page('https://example.test');
  const token = install(location.origin);
  assert.match(token, /^[\da-f]{64}$/);
  window.__ewvReceive('incorrect', {kind: 'ready'});
  assert.equal(window.emacs, undefined);
  window.__ewvReceive(token, {kind: 'ready'});
  const reply = window.emacs.call('app.read', {file: 'work.md'});
  assert.deepEqual(sent.at(-1), {kind: 'request', ewv: token, id: 1, method: 'app.read',
                                 params: {file: 'work.md'}});
  window.__ewvReceive(token, {kind: 'reply', id: 1, error: 'Forbidden'});
  await assert.rejects(reply, /Forbidden/);
  const controller = new AbortController();
  const waiting = window.emacs.call('app.read', null, {signal: controller.signal});
  controller.abort();
  await assert.rejects(waiting, /aborted/i);
  assert.deepEqual(sent.at(-1), {kind: 'cancel', ewv: token, id: 2});
  location.origin = 'https://external.test';
  window.__ewvReceive(token, {kind: 'request', id: 3, method: 'app.read'});
  assert.equal(sent.at(-1).id, 2);
});

test('page methods support asynchronous replies and host cancellation', async () => {
  const {window, sent, install, location} = page('https://example.test');
  const token = install(location.origin);
  window.__ewvReceive(token, {kind: 'ready'});
  window.emacs.register('echo', async (value) => value);
  window.__ewvReceive(token, {kind: 'request', id: 1, method: 'echo', params: 42});
  await new Promise(resolve => setImmediate(resolve));
  assert.deepEqual(sent.at(-1), {kind: 'reply', ewv: token, id: 1, value: 42});
  let aborted = false;
  window.emacs.register('slow', (_, signal) =>
    new Promise(resolve => signal.addEventListener('abort', () => { aborted = true; resolve(12); })));
  window.__ewvReceive(token, {kind: 'request', id: 2, method: 'slow'});
  window.__ewvReceive(token, {kind: 'cancel', id: 2});
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(aborted, true);
  assert.equal(sent.length, 1);
});

test('a theme event sets Emacs color and typography variables', () => {
  const {window, location, install, properties} = page('https://example.test');
  const token = install(location.origin);
  window.__ewvReceive(token, {kind: 'ready'});
  window.__ewvReceive(token, {kind: 'notify', event: 'theme.changed',
                             payload: {background: '#111111', fontPoints: 13, lineHeight: 22}});
  assert.equal(properties.get('--emacs-background'), '#111111');
  assert.equal(properties.get('--emacs-font-size'), '13pt');
  assert.equal(properties.get('--emacs-line-height'), '22px');
});

test('invalidating a live document aborts its calls and requested work', async () => {
  const {window, sent, install, location} = page('https://example.test');
  const token = install(location.origin);
  window.__ewvReceive(token, {kind: 'ready'});
  const client = window.emacs;
  let aborted = false;
  client.register('slow', (_, signal) =>
    new Promise(resolve => signal.addEventListener('abort', () => { aborted = true; resolve(); })));
  const waiting = assert.rejects(client.call('app.read'), /document changed/i);
  window.__ewvReceive(token, {kind: 'request', id: 5, method: 'slow'});
  window.__ewvReceive(token, {kind: 'invalidate'});
  await waiting;
  assert.equal(aborted, true);
  await assert.rejects(client.call('app.read'), /bridge unavailable/i);
  assert.equal(sent.length, 1);
});

test('the JS API exposes lifecycle state and keeps registrations through a restored document', async () => {
  const {window, location, sent, install} = page('https://example.test');
  const token = install(location.origin);
  window.__ewvReceive(token, {kind: 'ready', state: {visible: true, generation: 3}});
  const client = window.emacs;
  const states = [];
  client.on('view.lifecycle', (state) => states.push(state.visible));
  client.register('echo', value => value);
  assert.equal(client.state.visible, true);
  window.__ewvReceive(token, {kind: 'notify', event: 'view.lifecycle', payload: {visible: false}});
  assert.equal(client.state.visible, false);
  assert.deepEqual(states, [false]);

  window.dispatchEvent(new Event('pagehide'));
  await assert.rejects(client.call('echo'), /bridge unavailable/i);
  window.dispatchEvent(Object.assign(new Event('pageshow'), {persisted: true}));
  assert.equal(sent.at(-1).kind, 'resume');

  const restored = install(location.origin);
  assert.notEqual(restored, token);
  window.__ewvReceive(restored, {kind: 'ready', state: {visible: true, generation: 4}});
  assert.equal(window.emacs, client);
  assert.equal(client.state.generation, 4);
  window.__ewvReceive(token, {kind: 'request', id: 1, method: 'echo', params: 'stale'});
  window.__ewvReceive(restored, {kind: 'request', id: 2, method: 'echo', params: 'current'});
  await new Promise(resolve => setImmediate(resolve));
  assert.deepEqual(sent.at(-1), {kind: 'reply', ewv: restored, id: 2, value: 'current'});
  assert.equal(sent.length, 2);
});
