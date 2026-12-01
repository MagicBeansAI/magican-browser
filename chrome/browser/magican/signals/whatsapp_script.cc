// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/signals/whatsapp_script.h"

namespace magican::signals {

namespace {

// whatsapp_call_watch.js:1-246 verbatim, then its API without the in-page
// banner and browser-bar functions (:248-331), which the call infobar
// replaces. Then whatsapp_call_page.js with only its runtime pieces swapped:
// - notify (:19-32) calls magican.whatsappRing(report) instead of
//   chrome.runtime.sendMessage({type: 'whatsapp_call_ring', ...});
// - local:ignore (:59-62) calls magican.whatsappIgnore();
// - the 'show' and 'hide' effects and showBanner (:34-42, :53-54) are gone;
// - pollServer (:119-134) and the browser-bar sync (:158-168) are gone: the
//   browser applies Magician's ring view itself;
// - the chrome.runtime.onMessage listener (:171-215) becomes
//   globalThis.magicanWhatsAppApply(decision), which keeps the
//   whatsapp_call_apply branch (:201-211); the snapshot and browser-bar
//   messages have no native counterpart (design-P1signals §2, §7);
// - the first scan that finds a call calls magican.whatsappReady(). Until
//   then the browser keeps a decision made while the page loaded (the
//   extension re-sent it after re-injecting, background.js:1329-1347): an
//   earlier one would meet a clear page, which reduceRing keeps as it is;
// - the page counts the calls it sees (`occurrence`, from 1) and puts the
//   count on every report and on magican.whatsappIgnore(). A decision names
//   the call it is for and is dropped unless that is still the call shown,
//   so a decision for a call that ended never acts on the next one
//   (swap-codex-P1signals-r2 #1, #2);
// - a hang-up seen by the surface latch retires the call: the reducer,
//   controls and latch start over, so a later call in the same document is
//   offered again (r2 #7). The extension kept `joined`/`listening` and
//   never reported the next ring;
// - globalThis.magicanWhatsAppRestart() starts over the same way and scans,
//   for the browser taking the watch back from an extension (r2 #8) and for
//   a back/forward cache restore.
constexpr std::string_view kWhatsAppScript = R"JS(
(function installWhatsAppCallWatch(globalObject) {
  'use strict';

  // Exact accessible names, plus "Answer voice call" / "Decline call" style
  // labels. "Voice call" and "Video call" are the in-chat place buttons and
  // must not count as a ring. "Calls" is the sidebar tab.
  const ACCEPT_NAMES = new Set(['accept', 'answer', 'accept call', 'answer call']);
  const DECLINE_NAMES = new Set(['decline', 'reject', 'decline call', 'reject call']);
  const BANNER_ID = 'magician-whatsapp-call-banner';

  function normalizeName(value) {
    return String(value || '').replace(/\s+/g, ' ').trim().toLowerCase();
  }

  function isAcceptName(name) {
    const normalized = normalizeName(name);
    if (!normalized || normalized.includes('video')) return false;
    if (ACCEPT_NAMES.has(normalized)) return true;
    return normalized.startsWith('accept ') || normalized.startsWith('answer ');
  }

  function isDeclineName(name) {
    const normalized = normalizeName(name);
    if (!normalized) return false;
    if (DECLINE_NAMES.has(normalized)) return true;
    return normalized.startsWith('decline ') || normalized.startsWith('reject ');
  }

  function controlName(element) {
    if (!element || typeof element.getAttribute !== 'function') return '';
    const aria = element.getAttribute('aria-label');
    if (aria && String(aria).trim()) return String(aria).replace(/\s+/g, ' ').trim();
    const raw = element.innerText || element.textContent || '';
    const flat = String(raw).replace(/\s+/g, ' ').trim();
    if (flat && flat.length <= 40) return flat;
    return '';
  }

  function isShown(element) {
    if (!element) return false;
    if (typeof element.getAttribute === 'function' && element.getAttribute('aria-hidden') === 'true') {
      return false;
    }
    if (typeof element.getBoundingClientRect === 'function') {
      const rect = element.getBoundingClientRect();
      if (!rect || (rect.width === 0 && rect.height === 0)) return false;
    }
    return true;
  }

  function collectCallControls(root) {
    if (!root || typeof root.querySelectorAll !== 'function') return [];
    const nodes = root.querySelectorAll('button, [role="button"]');
    const controls = [];
    for (const element of nodes) {
      if (!isShown(element)) continue;
      if (element.closest && element.closest('#' + BANNER_ID)) continue;
      const name = controlName(element);
      if (!name) continue;
      controls.push({ name, element });
    }
    return controls;
  }

  const END_NAMES = new Set(['end call', 'hang up', 'leave call', 'leave the call']);

  function isEndCallName(name) {
    const normalized = normalizeName(name);
    if (!normalized || normalized.includes('video')) return false;
    if (END_NAMES.has(normalized)) return true;
    return normalized.startsWith('end call')
      || normalized.startsWith('hang up')
      || normalized.startsWith('leave call');
  }

  function callIsUp(controls) {
    return (controls || []).some((control) => isEndCallName(control && control.name));
  }

  // Armed after Join or Listen. Ended only after End call was seen and then left.
  // Accept and Decline disappearing is the call connecting, not a hangup.
  function noteCallSurface(latch, callUp) {
    const armed = Boolean(latch && latch.armed);
    const seenUp = Boolean(latch && latch.seenUp);
    if (!armed) return { armed: false, seenUp: false, ended: false };
    if (callUp) return { armed: true, seenUp: true, ended: false };
    if (seenUp) return { armed: false, seenUp: false, ended: true };
    return { armed: true, seenUp: false, ended: false };
  }

  function classifyCallControls(controls) {
    let accept = null;
    let decline = null;
    for (const control of controls || []) {
      if (!accept && isAcceptName(control.name)) accept = control;
      if (!decline && isDeclineName(control.name)) decline = control;
    }
    if (accept && decline) return { kind: 'incoming', accept, decline };
    return { kind: 'idle' };
  }

  const CALLER_CHROME = new Set([
    'chats', 'calls', 'status', 'search', 'menu', 'archived', 'communities',
    'channels', 'updates', 'settings', 'mute', 'video', 'camera', 'speaker',
    'voice', 'ringing', 'calling', 'whatsapp', 'whatsapp call', 'voice call',
    'video call', 'incoming voice call', 'incoming video call',
    'ongoing voice call', 'ongoing video call'
  ]);

  // The unread page title is "(161) WhatsApp". A caller is the person or the
  // phone number on the call card, including a name that is not Latin letters.
  function callerFromLines(lines) {
    for (const line of lines || []) {
      const flat = String(line || '').replace(/\s+/g, ' ').trim();
      if (!flat || flat.length > 80) continue;
      const lower = flat.toLowerCase();
      const letters = flat.replace(/[^\p{L}]/gu, '').toLowerCase();
      if (letters === 'whatsapp') continue;
      if (CALLER_CHROME.has(lower)) continue;
      if (isAcceptName(flat) || isDeclineName(flat) || isEndCallName(flat)) continue;
      if (lower.includes('incoming') && lower.includes('call')) continue;
      if (lower.includes('end-to-end')) continue;
      const digits = flat.replace(/\D/g, '');
      const phone = digits.length >= 8 && digits.length <= 15
        && /^[+()\d][\d\s().+-]*$/.test(flat);
      if (!letters && !phone) continue;
      return flat;
    }
    return '';
  }

  function callerIn(node, exclude) {
    if (!node || typeof node.querySelectorAll !== 'function') return '';
    const nodes = node.querySelectorAll('span[title], img[alt], h1, h2, h3, [dir="auto"]');
    const lines = [];
    for (const child of nodes) {
      if (exclude && (child === exclude || (exclude.contains && exclude.contains(child)))) continue;
      if (child.closest && child.closest('button, [role="button"], #' + BANNER_ID)) continue;
      if (child.closest && child.closest(
        '[data-testid="cell-frame-title"], [data-testid="chatlist-header"], #pane-side, #side'
      )) continue;
      const title = typeof child.getAttribute === 'function'
        ? (child.getAttribute('title') || child.getAttribute('alt') || '')
        : '';
      if (title) lines.push(title);
      const text = child.innerText || child.textContent || '';
      if (String(text).trim() && String(text).trim() !== String(title).trim()) lines.push(text);
    }
    return callerFromLines(lines);
  }

  // The closest name outside the Accept button. Walking only until a name
  // appears keeps the open chat and the chat list from winning.
  function callerNear(element) {
    let node = element;
    let previous = null;
    for (let depth = 0; node && depth < 12; depth += 1) {
      const caller = callerIn(node, previous);
      if (caller) return caller;
      previous = node;
      node = node.parentElement;
    }
    return '';
  }

  function initialRingState() {
    return { status: 'clear', caller: '' };
  }

  function keep(state, caller) {
    return {
      status: state && state.status ? state.status : 'clear',
      effects: [],
      caller: caller || (state && state.caller) || ''
    };
  }

  // One prompt per ring. Ignore hides the buttons and does not decline.
  // Join clicks Accept and starts voice. Listen clicks Accept only while the
  // call is still ringing. Cancel hangs up the WhatsApp call and tells
  // Magician to leave, including after Join or Listen.
  function reduceRing(state, event, caller) {
    const status = state && state.status ? state.status : 'clear';
    const nextCaller = callerFromLines([caller]) || (state && state.caller) || '';
    if (event === 'incoming') {
      if (status === 'joined' || status === 'listening' || status === 'ignored' || status === 'cancelled') {
        return keep(state, nextCaller);
      }
      if (status === 'prompting') {
        if ((state.caller || '') === nextCaller) return keep(state, nextCaller);
        return { status: 'prompting', effects: ['show', 'notify:incoming'], caller: nextCaller };
      }
      return { status: 'prompting', effects: ['show', 'notify:incoming'], caller: nextCaller };
    }
    if (event === 'ongoing') {
      if (status === 'joined' || status === 'listening' || status === 'ignored' || status === 'cancelled') {
        return keep(state, nextCaller);
      }
      if (status === 'ongoing' && (state.caller || '') === nextCaller) return keep(state, nextCaller);
      return { status: 'ongoing', effects: ['show', 'notify:ongoing'], caller: nextCaller };
    }
    if (event === 'gone') {
      if (status === 'joined' || status === 'listening') return keep(state, state && state.caller);
      if (status === 'clear') return { status: 'clear', effects: [], caller: '' };
      return { status: 'clear', effects: ['hide', 'notify:cleared'], caller: '' };
    }
    if (event === 'join' || event === 'approve') {
      if (status !== 'prompting') return keep(state, nextCaller);
      return { status: 'joined', effects: ['clickAccept', 'hide', 'notify:join'], caller: nextCaller };
    }
    if (event === 'listen') {
      if (status === 'prompting') {
        return { status: 'listening', effects: ['clickAccept', 'hide', 'notify:listen'], caller: nextCaller };
      }
      if (status === 'ongoing') {
        return { status: 'listening', effects: ['hide', 'notify:listen'], caller: nextCaller };
      }
      return keep(state, nextCaller);
    }
    if (event === 'ignore') {
      if (status !== 'prompting' && status !== 'ongoing') return keep(state, nextCaller);
      return { status: 'ignored', effects: ['hide', 'local:ignore'], caller: nextCaller };
    }
    if (event === 'cancel') {
      // Ignored, joined, and listening still have the call. Cancel hangs up
      // there too, and Magician drops its side when the notice arrives.
      if (
        status !== 'prompting'
        && status !== 'ongoing'
        && status !== 'ignored'
        && status !== 'joined'
        && status !== 'listening'
      ) {
        return keep(state, nextCaller);
      }
      return { status: 'cancelled', effects: ['clickHangup', 'hide', 'notify:cancel'], caller: nextCaller };
    }
    if (event === 'leave') {
      // Observe Leave and Stop listening hang up the call that is up.
      if (status !== 'joined' && status !== 'listening' && status !== 'ongoing' && status !== 'prompting') {
        return keep(state, nextCaller);
      }
      return { status: 'clear', effects: ['clickHangup', 'hide', 'notify:ended'], caller: nextCaller };
    }
    return keep(state, nextCaller);
  }

  const api = Object.freeze({
    isAcceptName,
    isDeclineName,
    controlName,
    collectCallControls,
    classifyCallControls,
    isEndCallName,
    callIsUp,
    noteCallSurface,
    callerFromLines,
    callerNear,
    initialRingState,
    reduceRing
  });
  globalObject.MagicianWhatsAppCall = api;
})(typeof globalThis !== 'undefined' ? globalThis : this);

(function installWhatsAppCallPage() {
  'use strict';

  if (window.top !== window) return;
  const watch = globalThis.MagicianWhatsAppCall;
  if (!watch || location.hostname !== 'web.whatsapp.com') return;
  // A revived injection must not start a second watcher beside this one.
  if (globalThis.__magicianWhatsAppPageInstalled) return;
  globalThis.__magicianWhatsAppPageInstalled = true;

  let state = watch.initialRingState();
  let acceptEl = null;
  let declineEl = null;
  let endEl = null;
  let timer = 0;
  let surface = { armed: false, seenUp: false };
  let scanned = false;
  let readySent = false;
  // Which call the page shows: bumped each time a new one starts.
  let occurrence = 0;

  function notify(decision, fromStatus, caller) {
    try {
      magican.whatsappRing({
        decision,
        url: location.href,
        title: document.title || '',
        caller: (caller === undefined ? state.caller : caller) || '',
        surface: fromStatus === 'ongoing' ? 'ongoing' : '',
        occurrence
      });
    } catch (_) {
      // The browser may have dropped this page's binding.
    }
  }

  // A new call: a ring where none was ringing (a first ring, or a call
  // waiting during another), a call found up with nothing before it, or
  // another caller on the same surface.
  function startsCall(from, next) {
    const renotify = next.effects.indexOf('notify:incoming') >= 0
      || next.effects.indexOf('notify:ongoing') >= 0;
    if (!renotify) return false;
    if (next.status === 'prompting' && from.status !== 'prompting') return true;
    if (from.status === 'clear') return true;
    return next.status === from.status && (next.caller || '') !== (from.caller || '');
  }

  // Forget the call: reducer, controls and the hang-up latch.
  function retireCall() {
    state = watch.initialRingState();
    acceptEl = null;
    declineEl = null;
    endEl = null;
    surface = { armed: false, seenUp: false };
  }

  function apply(event, caller) {
    const fromStatus = state.status;
    const next = watch.reduceRing(state, event, caller || state.caller);
    if (startsCall(state, next)) occurrence += 1;
    if (next.status === 'prompting' && state.status !== 'prompting' && !surface.seenUp) {
      surface = { armed: false, seenUp: false };
    }
    if (next.status === 'joined' || next.status === 'listening') surface.armed = true;
    state = { status: next.status, caller: next.caller || '' };
    for (const effect of next.effects) {
      // 'show' and 'hide' were the in-page banner; the browser's call
      // infobar follows the reports instead.
      if (effect === 'clickAccept' && acceptEl && typeof acceptEl.click === 'function') {
        try { acceptEl.click(); } catch (_) {}
      } else if (effect === 'clickHangup') {
        clickHangup();
      } else if (effect === 'local:ignore') {
        try {
          magican.whatsappIgnore(occurrence);
        } catch (_) {}
      } else if (effect.indexOf('notify:') === 0) {
        notify(effect.slice('notify:'.length), fromStatus);
      }
    }
  }

  function scan() {
    try {
      scanControls();
    } finally {
      scanned = true;
    }
    noteReady();
  }

  // The page shows a call a decision can act on: the browser sends what it
  // kept while this page loaded, and every decision from now on.
  function noteReady() {
    if (readySent || state.status === 'clear') return;
    readySent = true;
    try {
      magican.whatsappReady();
    } catch (_) {}
  }

  function hangupElement() {
    const controls = watch.collectCallControls(document);
    const end = controls.find((control) => watch.isEndCallName(control.name));
    if (end && end.element) return end.element;
    const decline = controls.find((control) => watch.isDeclineName(control.name));
    if (decline && decline.element) return decline.element;
    return endEl || declineEl;
  }

  function clickHangup() {
    const element = hangupElement();
    if (element && typeof element.click === 'function') {
      try { element.click(); } catch (_) {}
    }
  }

  function scanControls() {
    const controls = watch.collectCallControls(document);
    const view = watch.classifyCallControls(controls);
    const up = watch.callIsUp(controls);
    if (view.kind === 'incoming') {
      acceptEl = view.accept.element;
      declineEl = view.decline.element;
      endEl = null;
      apply('incoming', watch.callerNear(view.accept.element));
    } else if (up) {
      const end = controls.find((control) => watch.isEndCallName(control.name));
      acceptEl = null;
      declineEl = null;
      endEl = end && end.element;
      apply('ongoing', watch.callerNear(endEl));
    } else {
      acceptEl = null;
      declineEl = null;
      endEl = null;
      apply('gone');
    }
    const noted = watch.noteCallSurface(surface, up);
    surface = { armed: noted.armed, seenUp: noted.seenUp };
    if (noted.ended) {
      // The call that was up is gone (the other side hung up). Report it
      // for its own occurrence, then start over, so the next ring in this
      // document is a new call the reducer offers again.
      const caller = state.caller;
      retireCall();
      notify('ended', '', caller);
      // A ring already on screen was reduced against the joined call above
      // and kept; scan again so it is seen as the new call it is, even if
      // the page does not change again.
      schedule();
    }
  }

  function schedule() {
    if (timer) return;
    timer = setTimeout(() => {
      timer = 0;
      scan();
    }, 200);
  }

  function start() {
    if (!document.body) {
      document.addEventListener('DOMContentLoaded', start, { once: true });
      return;
    }
    const observer = new MutationObserver(schedule);
    observer.observe(document.body, {
      subtree: true,
      childList: true,
      attributes: true,
      attributeFilter: ['aria-label', 'aria-hidden', 'role']
    });
    schedule();
  }

  // The browser applies the infobar's choices and the ring view Magician
  // pushes (the whatsapp_call_apply message). The snapshot and browser-bar
  // messages have no native counterpart.
  // `forCall` is the occurrence the browser's decision is for. Anything for
  // another call, including one this page has since replaced, is dropped
  // right before the DOM is touched.
  globalThis.magicanWhatsAppApply = function (raw, forCall) {
    const decision = raw === 'approve' ? 'join' : raw;
    if (
      decision === 'join' || decision === 'listen' || decision === 'ignore'
      || decision === 'cancel' || decision === 'leave' || decision === 'ended'
    ) {
      if (forCall !== occurrence || occurrence < 1) return;
      // A page that has not scanned yet must find Accept, Decline, or End
      // call before the click, or it is skipped.
      if (state.status === 'clear' && decision !== 'ignore') scanControls();
      // The scan may have found another call.
      if (forCall !== occurrence) return;
      apply(decision === 'ended' ? 'leave' : decision);
    }
  };

  globalThis.magicanWhatsAppRestart = function () {
    retireCall();
    schedule();
  };

  start();
})();
)JS";

}  // namespace

std::string_view WhatsAppScript() {
  return kWhatsAppScript;
}

}  // namespace magican::signals
