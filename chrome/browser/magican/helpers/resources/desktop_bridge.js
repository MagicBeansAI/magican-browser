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
  let ambientVisible = false;
  const pauseStyle = document.createElement("style");
  pauseStyle.textContent = `
    :root[data-magican-ambient="paused"] *,
    :root[data-magican-ambient="paused"] *::before,
    :root[data-magican-ambient="paused"] *::after {
      animation-play-state: paused !important;
    }
  `;

  function applyAmbientVisibility() {
    const root = document.documentElement;
    if (!root) return false;
    root.dataset.magicanAmbient = ambientVisible ? "running" : "paused";
    // These isolated helper documents do not all load the main app stylesheet.
    if (!pauseStyle.isConnected) (document.head ?? root).appendChild(pauseStyle);
    return true;
  }
  if (!applyAmbientVisibility()) {
    const rootObserver = new MutationObserver(() => {
      if (applyAmbientVisibility()) rootObserver.disconnect();
    });
    rootObserver.observe(document, {childList: true});
  }

  const invoke = async (cmd, args = {}) => {
    if (label === "draw-overlay" && cmd === "set_draw_overlay_control_regions") {
      const rect = args.testMeRect;
      const installId = args.testMeInstallId;
      const matrix = document.querySelector("svg.draw-layer")?.getScreenCTM();
      if (!rect || !matrix || typeof installId !== "string" || !installId) {
        return native.postMessage({cmd: "set_tutor_test_me_control", args: {}});
      }
      // The overlay publishes SVG units. AppKit hit-tests in view points.
      const start = matrix.transformPoint({x: rect.x, y: rect.y});
      const end = matrix.transformPoint({
        x: rect.x + rect.width,
        y: rect.y + rect.height,
      });
      return native.postMessage({
        cmd: "set_tutor_test_me_control",
        args: {
          installId,
          rect: {x: start.x, y: start.y, width: end.x - start.x, height: end.y - start.y},
        },
      });
    }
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

  if (label === 'draw-overlay') {
    const tutorCoach = {
      setCardRect(rect) {
        const usable = rect && Number.isFinite(rect.x) &&
            Number.isFinite(rect.y) && Number.isFinite(rect.width) &&
            Number.isFinite(rect.height) && rect.width > 0 && rect.height > 0;
        const args = usable
            ? {x: rect.x, y: rect.y, width: rect.width, height: rect.height}
            : {};
        void invoke('set_coach_card_rect', args).catch(() => {});
      },
      setDepthRects(rects) {
        void invoke('set_tutor_depth_rects', {rects}).catch(() => {});
      },
      performStep() {
        return Promise.resolve({ok: false, error: 'Copilot step execution is not connected in this host.'});
      },
      async skipStep(request) {
        if (!navigator.userActivation?.isActive) return {ok: false, error: 'Click the coach card to continue.'};
        return invoke('tutor_coach_skip_step', {request});
      },
      async stopLesson(request) {
        if (!navigator.userActivation?.isActive) return {ok: false, error: 'Click the coach card to continue.'};
        return invoke('tutor_coach_stop_lesson', {request});
      },
      notifyShowMe(request) {
        return invoke('tutor_coach_notify_show_me', {request});
      },
    };
    const existing = window.magicanHost;
    if (existing && typeof existing === 'object') {
      try {
        existing.tutorCoach = tutorCoach;
      } catch {
      }
    } else {
      Object.defineProperty(window, 'magicanHost', {
        value: {tutorCoach},
        configurable: true,
      });
    }

    // The Draw panel is click-through and does not take keys. A trusted click
    // on an editable field on the card (the Test me answer) borrows keyboard
    // focus. A finished click anywhere else, or the field going away, returns
    // it. Tab to Check or another control on the card keeps it, so Enter
    // still answers. Tab or Shift+Tab off the card returns it once focus
    // settles there. While a pointer is down the click decides instead:
    // releasing on mousedown would reorder the panel mid-click.
    const isTextField = target => target instanceof HTMLTextAreaElement ||
        (target instanceof HTMLInputElement && target.type === 'text');
    let editingField = null;
    let editingCard = null;
    let pointerDown = false;
    // Focus left the card during a press that may end without a click.
    let leftDuringPress = false;
    const setTextInput = field => {
      editingField = field;
      editingCard = field ? (field.closest('.inline-check') ?? field.form ??
                             field.parentElement) :
                            null;
      void invoke('set_draw_text_input', {editing: field !== null})
          .catch(() => {});
    };
    const onCard = node => node instanceof Node && editingCard !== null &&
        editingCard.contains(node);
    const releaseIfFocusLeftCard = () => {
      if (editingField && !pointerDown && !onCard(document.activeElement)) {
        setTextInput(null);
      }
    };
    document.addEventListener('pointerdown', event => {
      if (event.isTrusted) {
        pointerDown = true;
      }
    }, {capture: true});
    const pointerFinished = () => {
      if (!pointerDown) {
        return;
      }
      // The click, if any, is delivered before this runs.
      setTimeout(() => {
        pointerDown = false;
        if (leftDuringPress) {
          leftDuringPress = false;
          releaseIfFocusLeftCard();
        }
      }, 0);
    };
    document.addEventListener('pointerup', pointerFinished, {capture: true});
    document.addEventListener(
        'pointercancel', pointerFinished, {capture: true});
    // A panel hidden mid-press may never see the pointer come up.
    window.addEventListener('blur', pointerFinished);
    document.addEventListener('focusout', event => {
      if (!editingField || !onCard(event.target) ||
          onCard(event.relatedTarget)) {
        return;
      }
      if (pointerDown) {
        leftDuringPress = true;
      } else if (event.relatedTarget instanceof Node) {
        setTextInput(null);
      } else {
        // Focus may be between elements. Decide once it settles.
        setTimeout(releaseIfFocusLeftCard, 0);
      }
    }, {capture: true});
    document.addEventListener('click', event => {
      if (event.isTrusted) {
        const target = event.target;
        leftDuringPress = false;
        setTextInput(
            isTextField(target) && !target.disabled && !target.readOnly ?
                target :
                null);
      }
    }, {capture: true});
    new MutationObserver(() => {
      if (editingField &&
          (!editingField.isConnected || editingField.disabled)) {
        setTextInput(null);
      }
    }).observe(document, {
      subtree: true,
      childList: true,
      attributes: true,
      attributeFilter: ['disabled'],
    });
  }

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
    __magicanDesktopSetAmbientVisibility: {
      value(visible) {
        ambientVisible = visible === true;
        applyAmbientVisibility();
      },
    },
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
        if (event === 'overlay-coach-step') {
          window.dispatchEvent(new CustomEvent('magican:coach-step', {detail: payload}));
        }
        for (const [id, name] of listeners) {
          if (name === event) {
            callbacks.get(id)?.({event, id, payload});
          }
        }
      },
    },
  });
})();
