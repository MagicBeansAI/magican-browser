// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

(() => {
  'use strict';

  const states = {
    running: ['Working…', [['Stop', 'stop']]],
    paused: ['Execution paused', [['Resume', 'resume'], ['Cancel', 'cancel']]],
    waitingForInput: ['Input needed in Magician', [['Cancel', 'cancel']]],
    waitingForChildren: ['Waiting for delegated work', [['Cancel', 'cancel']]],
    escalated: ['Agent needs help', [['Done', 'done'],
      ['Keep Trying', 'keep_trying'], ['Cancel', 'cancel']]],
    loopDetected: ['Agent stuck in a loop', [['Done', 'done'],
      ['Keep Trying', 'keep_trying'], ['Cancel', 'cancel']]],
    succeeded: ['Completed', []],
    failed: ['Execution failed', []],
    cancelled: ['Cancelled', []],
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
    .cursor, .spotlight, .panel { position: absolute; }
    .cursor {
      width: 17px;
      height: 21px;
      filter: drop-shadow(0 0 1px #111);
      transition: transform 80ms ease-out;
      left: 0;
      top: 0;
    }
    .spotlight {
      border: 2px solid #6558df;
      border-radius: 7px;
      box-shadow: 0 0 0 4px #6558df3b, 0 0 0 200vmax #0002;
      box-sizing: border-box;
      min-height: 20px;
      min-width: 20px;
    }
    .spotlight[data-phase="complete"] { border-color: #138446; }
    .spotlight[data-phase="failed"] { border-color: #c93636; }
    .panel {
      bottom: 20px;
      right: 20px;
      display: flex;
      pointer-events: auto;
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
    .actions { display: flex; flex-wrap: wrap; gap: 5px; }
    button {
      font: inherit;
      background: #ece9fc;
      color: #545067;
      border: 1px solid #dbd5f5;
      border-radius: 6px;
      padding: 4px 8px;
    }
    @media (prefers-reduced-motion: reduce) {
      .cursor { transition: none; }
    }
  `);

  let view;
  let state;
  let stateControlsEnabled = false;
  let stateActionPending = false;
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
    const actions = document.createElement('div');
    actions.className = 'actions';
    panel.append(status, actions);
    root.append(spotlight, cursor, panel);
    view = {host, cursor, spotlight, status, actions};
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
    stateControlsEnabled = false;
    stateActionPending = false;
  }

  function update(nextState, showEffects, controlsAvailable, actionPending,
                   revision) {
    const presentation = states[nextState];
    if (!document.documentElement || !presentation) {
      return;
    }
    clearTimeout(clearTimer);
    const previousView = view;
    const layer = mount();
    effectsEnabled = showEffects;
    controlsAvailable = controlsAvailable && !terminalStates.has(nextState);
    const [label, buttons] = presentation;
    if (state !== nextState || previousView !== layer ||
        stateControlsEnabled !== controlsAvailable ||
        stateActionPending !== actionPending) {
      layer.status.textContent = label;
      layer.actions.replaceChildren(...buttons.map(([text, action]) => {
        const button = document.createElement('button');
        const buttonRevision = revision;
        button.type = 'button';
        button.textContent = text;
        button.dataset.action = action;
        button.disabled = !controlsAvailable || actionPending;
        button.addEventListener('click', event => {
          if (!event.isTrusted || button.disabled ||
              typeof globalThis.magicanAutomationOverlayRequestAction !==
                  'function') {
            return;
          }
          for (const control of layer.actions.querySelectorAll('button')) {
            control.disabled = true;
          }
          stateActionPending = true;
          globalThis.magicanAutomationOverlayRequestAction(action,
                                                            event.isTrusted,
                                                            buttonRevision);
        });
        return button;
      }));
    }
    stateControlsEnabled = controlsAvailable;
    stateActionPending = actionPending;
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
