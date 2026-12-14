(origin => {
  'use strict';

  if (window.top !== window || location.origin !== origin) return null;
  const random = crypto.getRandomValues(new Uint8Array(32));
  const token = Array.from(random, byte => byte.toString(16).padStart(2, '0')).join('');
  const pending = new Map();
  const running = new Map();
  const send = window.__egfxBridge?.send?.bind(window.__egfxBridge);
  let nextId = 0;
  let active = false;
  let revoked = false;

  if (!send) return null;
  const key = Symbol.for('ewv.bridge.document');
  const session = window[key] ??= {handlers: new Map(), events: new Map()};
  const {handlers, events} = session;
  session.dispose?.();
  session.state = null;

  function post(kind, packet) {
    return send(JSON.stringify({ewv: token, kind, ...packet}));
  }

  function finish(id) {
    const request = pending.get(id);
    if (!request) return null;
    pending.delete(id);
    clearTimeout(request.timer);
    request.signal?.removeEventListener('abort', request.cancel);
    return request;
  }

  function call(method, params, {signal, timeout = 5000} = {}) {
    return new Promise((resolve, reject) => {
      if (!active) return reject(new Error('Emacs bridge unavailable'));
      if (signal?.aborted) return reject(signal.reason);
      const id = ++nextId;
      const cancel = () => {
        if (!finish(id)) return;
        reject(signal?.reason ?? new Error('Emacs request timed out'));
        try { post('cancel', {id}); } catch { /* document is leaving */ }
      };
      pending.set(id, {resolve, reject, signal, cancel, timer: setTimeout(cancel, timeout)});
      signal?.addEventListener('abort', cancel, {once: true});
      try {
        if (!post('request', {id, method, params})) throw new Error('Emacs bridge unavailable');
      } catch (error) {
        finish(id);
        reject(error);
      }
    });
  }

  function invalidate() {
    active = false;
    revoked = true;
    for (const id of pending.keys()) finish(id)?.reject(new Error('WebView document changed'));
    for (const controller of running.values()) controller.abort();
    running.clear();
    session.state = null;
  }
  function restore(event) {
    if (event.persisted && revoked && location.origin === origin) post('resume');
  }
  window.addEventListener('pagehide', invalidate);
  window.addEventListener('pageshow', restore);
  session.dispose = () => {
    window.removeEventListener('pagehide', invalidate);
    window.removeEventListener('pageshow', restore);
    invalidate();
  };

  function on(event, listener) {
    let listeners = events.get(event);
    if (!listeners) events.set(event, listeners = new Set());
    listeners.add(listener);
    return () => listeners.delete(listener);
  }

  session.call = call;
  session.notify = (event, payload) => active && post('notify', {event, payload});
  session.api ??= Object.freeze({
    get state() { return session.state; },
    call: (...args) => session.call(...args),
    notify: (...args) => session.notify(...args),
    on,
    register(method, handler) {
      if (typeof method !== 'string' || typeof handler !== 'function') throw new TypeError('Invalid page method');
      handlers.set(method, handler);
      return () => { if (handlers.get(method) === handler) handlers.delete(method); };
    }
  });

  async function invoke({id, method, params}) {
    if (running.has(id)) return;
    const controller = new AbortController();
    running.set(id, controller);
    try {
      const handler = handlers.get(method);
      if (!handler) throw new Error('Unknown page method');
      const value = await handler(params, controller.signal);
      if (!controller.signal.aborted) post('reply', {id, value: value ?? null});
    } catch (error) {
      if (!controller.signal.aborted) post('reply', {id, error: String(error?.message ?? error)});
    } finally {
      running.delete(id);
    }
  }

  window.__ewvReceive = (credential, packet) => {
    if (revoked || credential !== token || location.origin !== origin) return;
    if (packet.kind === 'invalidate') {
      invalidate();
      return;
    }
    if (packet.kind === 'ready' && !active) {
      active = true;
      session.state = Object.freeze({...packet.state});
      window.emacs = session.api;
      window.dispatchEvent(new Event('ewv-ready'));
      return;
    }
    if (!active) return;
    switch (packet.kind) {
      case 'request': void invoke(packet); break;
      case 'cancel': running.get(packet.id)?.abort(); break;
      case 'notify':
        if (packet.event === 'view.lifecycle') session.state = Object.freeze({...packet.payload});
        if (packet.event === 'theme.changed') {
          const {foreground, background, mode, fontFamily, fontPoints, lineHeight} = packet.payload ?? {};
          const style = document.documentElement.style;
          if (foreground) style.setProperty('--emacs-foreground', foreground);
          if (background) style.setProperty('--emacs-background', background);
          if (mode) style.setProperty('--emacs-color-scheme', mode);
          if (fontFamily) style.setProperty('--emacs-font-family', fontFamily);
          if (fontPoints) style.setProperty('--emacs-font-size', `${fontPoints}pt`);
          if (lineHeight) style.setProperty('--emacs-line-height', `${lineHeight}px`);
        }
        for (const listener of events.get(packet.event) ?? []) listener(packet.payload);
        break;
      case 'reply': {
        const request = finish(packet.id);
        if (!request) break;
        if (packet.error != null) request.reject(new Error(packet.error));
        else request.resolve(packet.value);
        break;
      }
    }
  };
  return token;
})
