// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

(() => {
  "use strict";
  const label = __WINDOW_LABEL__;
  const native = window.webkit.messageHandlers.desktopSurface;
  const callbacks = new Map();
  const listeners = new Map();
  let nextId = 0;

  const invoke = async (cmd, args = {}) => {
    if (cmd !== "plugin:event|listen") {
      return native.postMessage({cmd, args});
    }
    const id = args.handler;
    listeners.set(id, args.event);
    try {
      return await native.postMessage({cmd, args});
    } catch (error) {
      callbacks.delete(id);
      listeners.delete(id);
      throw error;
    }
  };

  if (label === 'contextual-assist') {
    const isTextField = target => target instanceof HTMLTextAreaElement ||
        (target instanceof HTMLInputElement && target.type === 'text');
    const setTextInput = editing => {
      void invoke('set_contextual_assist_text_input', {editing})
          .catch(() => {});
    };
    document.addEventListener('click', event => {
      if (event.isTrusted) {
        const target = event.target;
        setTextInput(
            isTextField(target) && !target.disabled && !target.readOnly);
      }
    }, {capture: true});
    document.addEventListener('focusout', event => {
      if (isTextField(event.target) && !isTextField(event.relatedTarget)) {
        setTextInput(false);
      }
    }, {capture: true});
  }

  Object.defineProperties(window, {
    isTauri: {value: true},
    __TAURI_INTERNALS__: {
      value: Object.freeze({
        metadata: Object.freeze({currentWindow: Object.freeze({label})}),
        invoke,
        transformCallback(callback, once = false) {
          const id = ++nextId;
          callbacks.set(id, value => {
            if (once) callbacks.delete(id);
            callback(value);
          });
          return id;
        },
      }),
    },
    __TAURI_EVENT_PLUGIN_INTERNALS__: {
      value: Object.freeze({
        unregisterListener(event, id) {
          if (listeners.get(id) === event) {
            callbacks.delete(id);
            listeners.delete(id);
          }
        },
      }),
    },
    __magicanDesktopSurfaceEvent: {
      value(event, payload) {
        let delivered = false;
        for (const [id, name] of listeners) {
          const callback = name === event ? callbacks.get(id) : undefined;
          if (callback) {
            callback({event, id, payload});
            delivered = true;
          }
        }
        return delivered;
      },
    },
  });
})();
