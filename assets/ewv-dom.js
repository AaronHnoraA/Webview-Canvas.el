((origin, operation, params, revision) => {
  'use strict';
  const failure = (code, error) => ({code, error});
  if (window.top !== window || location.origin !== origin) {
    return failure('outside_origin', 'View left its authorized origin');
  }

  const key = Symbol.for('ewv.dom.observation');
  if (!window[key]) {
    window[key] = {current: null};
    const clear = () => { window[key].current = null; };
    window.addEventListener('pagehide', clear);
    window.addEventListener('popstate', clear);
    window.addEventListener('hashchange', clear);
    window.navigation?.addEventListener('currententrychange', clear);
  }
  const state = window[key];
  const visible = node => {
    if (node.hidden || node.closest?.('[inert],[aria-hidden="true"]') || !node.getClientRects().length) return false;
    const style = window.getComputedStyle(node);
    return style.visibility === 'visible' && Number(style.opacity) > 0;
  };
  const describe = node => {
    const tag = node.localName;
    const role = node.getAttribute('role');
    const field = node.isContentEditable === true || ['input', 'textarea', 'select'].includes(tag);
    const labelIds = node.getAttribute('aria-labelledby')?.trim().split(/\s+/) ?? [];
    const namedBy = labelIds.map(id => document.getElementById(id)).filter(label => label && label !== node)
      .map(label => label.textContent).join(' ');
    const label = namedBy || node.getAttribute('aria-label') || node.labels?.[0]?.textContent ||
                  node.getAttribute('title') || node.getAttribute('placeholder') ||
                  (field ? '' : node.textContent) || '';
    return {
      tag, role, label: label.trim().replace(/\s+/g, ' ').slice(0, 120),
      disabled: node.matches?.(':disabled') || node.disabled === true || node.getAttribute('aria-disabled') === 'true',
      editable: (node.isContentEditable === true || typeof node.setRangeText === 'function' &&
                 node.selectionStart != null) && !node.readOnly
    };
  };
  const signature = (node, description) => JSON.stringify([
    description, node.getAttribute('id'), node.getAttribute('name'),
    node.getAttribute('type'), node.href, node.target,
    node.getAttribute('formaction'), node.getAttribute('formmethod'),
    node.getAttribute('formtarget'), node.getAttribute('formenctype'),
    node.form?.action, node.form?.method, node.form?.target, node.form?.enctype
  ]);

  try {
    let element = params.selector ? document.querySelector(params.selector) : document.activeElement;
    if (params.selector && !element) return failure('invalid_target', 'Element not found');
    if (operation === 'inspect') {
      const root = params.selector ? element : document;
      const nodes = root.querySelectorAll('a[href],button,input:not([type=hidden]),textarea,select,summary,[role],[tabindex],[contenteditable]');
      const token = Array.from(crypto.getRandomValues(new Uint8Array(16)),
                               byte => byte.toString(16).padStart(2, '0')).join('');
      const observation = {token, url: location.href, revision, refs: []};
      const items = [];
      for (const node of nodes) {
        if (items.length === 80) break;
        if (!visible(node)) continue;
        const bounds = node.getBoundingClientRect();
        const description = describe(node);
        if (!description.label && !description.role &&
            !node.matches?.('a,button,input,textarea,select,summary,[tabindex],[contenteditable]')) continue;
        observation.refs.push({node, form: node.form, signature: signature(node, description)});
        items.push({
          index: items.length + 1,
          ...description,
          rect: {x: bounds.x, y: bounds.y, width: bounds.width, height: bounds.height}
        });
      }
      state.current = observation;
      return {value: {snapshot: token, title: document.title.slice(0, 300), url: location.href,
                      viewport: {width: window.innerWidth, height: window.innerHeight}, items}};
    }

    const indexed = 'snapshot' in params || 'index' in params;
    if (indexed) {
      const observation = state.current;
      if (!observation || observation.token !== params.snapshot ||
          observation.url !== location.href || observation.revision !== revision) {
        return failure('stale_snapshot', 'Inspect the view again');
      }
      const ref = Number.isInteger(params.index) && observation.refs[params.index - 1];
      if (!ref || params.selector) return failure('invalid_target', 'Index does not identify an element');
      element = ref.node;
      if (!element.isConnected || element.ownerDocument !== document || element.form !== ref.form ||
          !visible(element) || ref.signature !== signature(element, describe(element))) {
        state.current = null;
        return failure('stale_element', 'Element changed. Inspect the view again');
      }
    }

    if (operation === 'scroll') {
      const x = Number.isFinite(params.x) ? params.x : 0;
      const y = Number.isFinite(params.y) ? params.y : 0;
      state.current = null;
      (indexed || params.selector ? element : window).scrollBy({left: x, top: y, behavior: 'instant'});
      return {value: true};
    }

    if (!element) return failure('invalid_target', 'Element not found');
    if (indexed && describe(element).disabled) return failure('not_interactable', 'Element is disabled');
    if (operation === 'click') {
      if (typeof element.click !== 'function') return failure('not_interactable', 'Element cannot be clicked');
      state.current = null;
      element.click();
      return {value: true};
    }
    if (operation === 'press') {
      if (typeof params.key !== 'string' || !params.key) return failure('invalid_params', 'Missing key');
      const options = {key: params.key, code: params.code || '', bubbles: true, cancelable: true,
                       ctrlKey: params.ctrl === true, altKey: params.alt === true,
                       metaKey: params.meta === true, shiftKey: params.shift === true};
      state.current = null;
      const handled = !element.dispatchEvent(new KeyboardEvent('keydown', options));
      element.dispatchEvent(new KeyboardEvent('keyup', options));
      return {value: {dispatched: true, preventedDefault: handled}};
    }
    if (operation === 'type') {
      if (typeof params.text !== 'string') return failure('invalid_params', 'Missing text');
      if (!describe(element).editable || element.disabled) return failure('not_interactable', 'Element is not editable');
      state.current = null;
      if (element.isContentEditable) {
        element.focus();
        if (!document.execCommand('insertText', false, params.text)) {
          return failure('not_interactable', 'Cannot insert text');
        }
      } else {
        element.setRangeText(params.text, element.selectionStart, element.selectionEnd, 'end');
        element.dispatchEvent(new InputEvent('input', {bubbles: true, inputType: 'insertText', data: params.text}));
      }
      return {value: true};
    }
    return failure('invalid_operation', 'Unknown view operation');
  } catch {
    return failure('operation_failed', 'WebView DOM operation failed');
  }
})
