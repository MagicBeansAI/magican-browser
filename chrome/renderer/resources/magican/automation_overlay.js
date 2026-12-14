// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

(() => {
  'use strict';

  // Localized status text in the design's voice (actor, state, why), from
  // generated_resources.grd. AutomationOverlayAgent::EnsureScript hands it
  // over through setStrings() right after this script runs; until then
  // update() shows nothing.
  let strings = {states: {}, actions: {}, stepFailed: '', cursorTag: ''};
  let cursorName = '';

  function cursorLabel() {
    return cursorName ? `${strings.cursorTag} · ${cursorName}` :
                        strings.cursorTag;
  }

  // Driver colours: violet means an agent is acting, blue means done. They
  // are magican::theme::kDriverAgent and kDriverDone
  // (chrome/browser/magican/theme/magican_driver_colors.h, served to Views as
  // kColorMagicanDriver*). A renderer resource can't read the browser's
  // colour provider, so the hex values are repeated here, and
  // magican_overlay_colors_unittest.cc fails if they drift.
  const DRIVER = Object.freeze({
    agent: '#8f72ff',
    agentDim: 'rgb(143 114 255 / 16%)',
    done: '#5aa9ff',
  });
  const terminalStates = new Set(['succeeded', 'failed', 'cancelled']);

  const style = new CSSStyleSheet();
  style.replaceSync(`
    :host {
      all: initial;
      color-scheme: light dark;
      direction: ltr;
      font: 13px system-ui, sans-serif;
    }
    [hidden] { display: none !important; }
    .cursor, .spotlight, .panel {
      position: absolute;
      pointer-events: none !important;
    }
    .cursor {
      left: 0;
      top: 0;
      transition: transform 80ms ease-out;
    }
    .cursor svg {
      display: block;
      width: 17px;
      height: 21px;
      filter: drop-shadow(0 1px 2px rgb(0 0 0 / 35%));
    }
    /* Agent cursors always carry a name tag (design: Cursors & marks). */
    .tag {
      position: absolute;
      left: 14px;
      top: 16px;
      padding: 4px 7px;
      border-radius: 999px;
      background: ${DRIVER.agent};
      color: #fff;
      font: 700 10px/1 system-ui, sans-serif;
      white-space: nowrap;
      box-shadow: 0 1px 3px rgb(0 0 0 / 25%);
    }
    .tag:empty { display: none; }
    /* Driver colours (magican_driver_colors.h): agent violet while acting,
       done blue when complete. Marks the target only: no full-page dim, the
       page stays readable. */
    .spotlight {
      border: 2px solid ${DRIVER.agent};
      border-radius: 7px;
      box-shadow: 0 0 0 4px ${DRIVER.agentDim};
      box-sizing: border-box;
      min-height: 20px;
      min-width: 20px;
    }
    .spotlight[data-phase="complete"] {
      border-color: ${DRIVER.done};
      box-shadow: 0 0 0 4px rgb(90 169 255 / 15%);
    }
    /* A failure is not a driver state, so it uses the paper error colour
       (Sorbet --color-error), never a driver red. */
    .spotlight[data-phase="failed"] {
      border-color: #d9404f;
      box-shadow: none;
    }
    /* Design: Cursors & marks — one ring in the driver hue at the click
       point, growing and fading once (640ms, the shared settle curve).
       Marks only: pointer-events stay off, the page never changes. */
    .ovl-ring {
      position: absolute;
      width: 34px;
      height: 34px;
      margin: -17px 0 0 -17px;
      border-radius: 50%;
      border: 2px solid ${DRIVER.agent};
      z-index: 2;
      pointer-events: none !important;
      animation: ovl-ring 640ms cubic-bezier(0.22, 1, 0.36, 1) forwards;
    }
    @keyframes ovl-ring {
      from { transform: scale(0.3); opacity: 1; }
      to { transform: scale(1.5); opacity: 0; }
    }
    @media (prefers-reduced-motion: reduce) {
      .ovl-ring { display: none; }
    }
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
    @media (prefers-color-scheme: dark) {
      .panel {
        background: #1f1c2b;
        color: #ecebf4;
        border-color: #3a3550;
        box-shadow: 0 4px 18px rgb(0 0 0 / 45%);
      }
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

    const cursor = document.createElement('div');
    cursor.className = 'cursor';
    cursor.setAttribute('aria-hidden', 'true');
    const arrow = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
    arrow.setAttribute('viewBox', '0 0 24 24');
    const pointer = document.createElementNS('http://www.w3.org/2000/svg', 'path');
    pointer.setAttribute(
        'd', 'M3.8 5.4 Q3.2 3.2 5.4 3.8 L15.5 5.4 Q17.7 5.8 16 7.4 ' +
            'L11.2 11.3 L8 17 Q6.8 19 6.2 16.8 Z');
    pointer.setAttribute('fill', DRIVER.agent);
    pointer.setAttribute('stroke', 'white');
    pointer.setAttribute('stroke-width', '1.5');
    pointer.setAttribute('stroke-linejoin', 'round');
    arrow.append(pointer);
    const tag = document.createElement('span');
    tag.className = 'tag';
    tag.textContent = cursorLabel();
    cursor.append(arrow, tag);

    const spotlight = document.createElement('div');
    spotlight.className = 'spotlight';
    spotlight.setAttribute('aria-hidden', 'true');
    const panel = document.createElement('div');
    panel.className = 'panel';
    const status = document.createElement('span');
    status.setAttribute('role', 'status');
    panel.append(status);
    root.append(spotlight, cursor, panel);
    view = {host, root, cursor, tag, spotlight, status};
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
    cursorName = '';
  }

  function setStrings(next) {
    strings = {
      states: {...next?.states},
      actions: {...next?.actions},
      stepFailed: String(next?.stepFailed ?? ''),
      cursorTag: String(next?.cursorTag ?? ''),
    };
    if (view) {
      view.tag.textContent = cursorLabel();
    }
  }

  function setCursorName(name) {
    cursorName = String(name ?? '').trim();
    if (view) {
      view.tag.textContent = cursorLabel();
    }
  }

  function update(nextState, showEffects) {
    const label = strings.states[nextState];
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
    const label =
        phase === 'failed' ? strings.stepFailed : strings.actions[action];
    if (label && view.status.textContent !== label) {
      view.status.textContent = label;
    }
    if (!rect) {
      hideEffects();
      return;
    }
    const x = Math.max(0, Math.min(rect.x, innerWidth));
    const y = Math.max(0, Math.min(rect.y, innerHeight));
    const {cursor, spotlight, root} = view;
    cursor.removeAttribute('hidden');
    cursor.style.transform = `translate(${x}px, ${y}px)`;
    spotlight.hidden = action === 'move';
    if (action === 'click') {
      // One ring per click, centred on the point, inside the styled
      // shadow root; removed on its own animationend, with a timeout
      // fallback if frames are dropped.
      const ring = document.createElement('div');
      ring.className = 'ovl-ring';
      ring.style.left = `${x}px`;
      ring.style.top = `${y}px`;
      ring.addEventListener('animationend', () => ring.remove());
      root.append(ring);
      setTimeout(() => ring.remove(), 700);
    }
    spotlight.dataset.phase = phase;
    spotlight.style.left = `${x - (rect.width ? 0 : 10)}px`;
    spotlight.style.top = `${y - (rect.height ? 0 : 10)}px`;
    spotlight.style.width = `${Math.min(rect.width, innerWidth - x)}px`;
    spotlight.style.height = `${Math.min(rect.height, innerHeight - y)}px`;
    clearTimeout(effectTimer);
    effectTimer = setTimeout(hideEffects, 600);
  }

  window.addEventListener('pagehide', clear);
  globalThis.magicanAutomationOverlay =
      Object.freeze({setStrings, setCursorName, update, effect, clear});
})();
