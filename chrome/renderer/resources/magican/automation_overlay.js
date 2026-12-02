// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

(() => {
  'use strict';

  const states = {
    running: 'Working…',
    paused: 'Execution paused',
    waitingForInput: 'Input needed in Magician',
    waitingForChildren: 'Waiting for delegated work',
    escalated: 'Agent needs help',
    loopDetected: 'Agent stuck in a loop',
    succeeded: 'Completed',
    failed: 'Execution failed',
    cancelled: 'Cancelled',
  };
  const actionLabels = {
    pointer: 'Using the pointer',
    move: 'Moving',
    click: 'Clicking',
    drag: 'Dragging',
    scroll: 'Scrolling',
    type: 'Typing',
    key: 'Pressing a key',
    navigate: 'Navigating',
    screenshot: 'Taking a screenshot',
  };
  const terminalStates = new Set(['succeeded', 'failed', 'cancelled']);

  const style = new CSSStyleSheet();
  style.replaceSync(`
    :host {
      all: initial;
      color-scheme: light;
      direction: ltr;
      font: 13px system-ui, sans-serif;
    }
    [hidden] { display: none !important; }
    .cursor, .spotlight, .panel {
      position: absolute;
      pointer-events: none !important;
    }
    .cursor {
      width: 17px;
      height: 21px;
      filter: drop-shadow(0 0 1px #111);
      transition: transform 80ms ease-out;
      left: 0;
      top: 0;
    }
    /* Driver colours (magican_driver_colors.h): agent violet while acting,
       done blue when complete. A failure is not a driver state, so it uses
       the paper error colour (Sorbet --color-error), never a driver red. */
    .spotlight {
      border: 2px solid #8f72ff;
      border-radius: 7px;
      box-shadow: 0 0 0 4px #8f72ff3b, 0 0 0 200vmax #0002;
      box-sizing: border-box;
      min-height: 20px;
      min-width: 20px;
    }
    .spotlight[data-phase="complete"] { border-color: #5aa9ff; }
    .spotlight[data-phase="failed"] { border-color: #d9404f; }
    .panel {
      bottom: 20px;
      right: 20px;
      display: flex;
      flex-wrap: wrap;
      align-items: center;
      gap: 10px;
      max-width: min(420px, calc(100vw - 40px));
      padding: 10px 12px;
      background: #faf9ff;
      color: #242135;
      border: 1px solid #dcd8f5;
      border-radius: 12px;
      box-shadow: 0 4px 18px #21174933;
    }
    @media (prefers-reduced-motion: reduce) {
      .cursor { transition: none; }
    }
  `);

  let view;
  let state;
  let effectsEnabled = true;
  let clearTimer;
  let effectTimer;

  function mount() {
    if (view?.host.isConnected) {
      return view;
    }
    const host = document.createElement('div');
    host.setAttribute('data-magican-automation-overlay', '');
    for (const [property, value] of Object.entries({
           display: 'block',
           position: 'fixed',
           inset: '0',
           'z-index': '2147483647',
           'pointer-events': 'none',
           overflow: 'clip',
         })) {
      host.style.setProperty(property, value, 'important');
    }
    const root = host.attachShadow({mode: 'closed'});
    root.adoptedStyleSheets = [style];

    const cursor = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
    cursor.classList.add('cursor');
    cursor.setAttribute('viewBox', '0 0 24 24');
    cursor.setAttribute('aria-hidden', 'true');
    const pointer = document.createElementNS('http://www.w3.org/2000/svg', 'path');
    pointer.setAttribute(
        'd', 'M3.8 5.4 Q3.2 3.2 5.4 3.8 L15.5 5.4 Q17.7 5.8 16 7.4 ' +
            'L11.2 11.3 L8 17 Q6.8 19 6.2 16.8 Z');
    pointer.setAttribute('fill', '#29233d');
    pointer.setAttribute('stroke', 'white');
    cursor.append(pointer);

    const spotlight = document.createElement('div');
    spotlight.className = 'spotlight';
    spotlight.setAttribute('aria-hidden', 'true');
    const panel = document.createElement('div');
    panel.className = 'panel';
    const status = document.createElement('span');
    status.setAttribute('role', 'status');
    panel.append(status);
    root.append(spotlight, cursor, panel);
    view = {host, cursor, spotlight, status};
    hideEffects();
    document.documentElement.append(host);
    return view;
  }

  function hideEffects() {
    clearTimeout(effectTimer);
    if (view) {
      view.cursor.setAttribute('hidden', '');
      view.spotlight.hidden = true;
    }
  }

  function clear() {
    clearTimeout(clearTimer);
    hideEffects();
    view?.host.remove();
    view = undefined;
    state = undefined;
  }

  function update(nextState, showEffects) {
    const label = states[nextState];
    if (!document.documentElement || !label) {
      return;
    }
    clearTimeout(clearTimer);
    const previousView = view;
    const layer = mount();
    effectsEnabled = showEffects;
    if (state !== nextState || previousView !== layer) {
      layer.status.textContent = label;
    }
    state = nextState;
    if (!effectsEnabled || state !== 'running') {
      hideEffects();
    }
    if (terminalStates.has(state)) {
      clearTimer = setTimeout(clear, 1100);
    }
  }

  function effect({action, phase, rect}) {
    if (!view?.host.isConnected || state !== 'running' || !effectsEnabled) {
      return;
    }
    const label = phase === 'failed' ? 'Browser action failed' :
        actionLabels[action];
    if (label && view.status.textContent !== label) {
      view.status.textContent = label;
    }
    if (!rect) {
      hideEffects();
      return;
    }
    const x = Math.max(0, Math.min(rect.x, innerWidth));
    const y = Math.max(0, Math.min(rect.y, innerHeight));
    const {cursor, spotlight} = view;
    cursor.removeAttribute('hidden');
    cursor.style.transform = `translate(${x}px, ${y}px)`;
    spotlight.hidden = action === 'move';
    spotlight.dataset.phase = phase;
    spotlight.style.left = `${x - (rect.width ? 0 : 10)}px`;
    spotlight.style.top = `${y - (rect.height ? 0 : 10)}px`;
    spotlight.style.width = `${Math.min(rect.width, innerWidth - x)}px`;
    spotlight.style.height = `${Math.min(rect.height, innerHeight - y)}px`;
    clearTimeout(effectTimer);
    effectTimer = setTimeout(hideEffects, 600);
  }

  window.addEventListener('pagehide', clear);
  globalThis.magicanAutomationOverlay = Object.freeze({update, effect, clear});
})();
