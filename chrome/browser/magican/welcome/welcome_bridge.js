// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

import {
  addWebUiListener,
  removeWebUiListener,
  sendWithPromise,
} from 'chrome://resources/js/cr.js';

async function invoke(operation, args = {}) {
  const reply = await sendWithPromise('magicanWelcomeInvoke', operation, args);
  if (!reply?.ok) {
    throw Object.assign(
        new Error(reply?.error?.message ?? 'Welcome is unavailable.'),
        {code: reply?.error?.code ?? 'unavailable'});
  }
  return reply.value;
}

let snapshotRequest;
function getSnapshot(options) {
  if (options?.fresh && snapshotRequest) {
    // The in-flight read predates this scope check. Wait for it to drain and
    // use a read started after the request for fresh authority.
    return snapshotRequest.catch(() => {}).then(() => getSnapshot());
  }
  snapshotRequest ??= invoke('getSnapshot').finally(() => {
    snapshotRequest = undefined;
  });
  return snapshotRequest;
}

// Native snapshots are used for polling. The server also provides SSE for
// clients with an authenticated streaming transport.
const setup = Object.freeze({
  getSnapshot,
  plan: request => invoke('plan', request),
  command: request => invoke('command', request),
  continueStep: request => invoke('continueStep', request),
  enableReach: request => invoke('enableReach', request),
  readRegistrarZone: request => invoke('readRegistrarZone', request),
  verifySecondaryProviderKey: request => invoke('verifySecondaryProviderKey', request),
  watch(setupId, after, onSnapshot, onReset) {
    let active = true;
    let timer;
    let cursor = after;
    let scope;
    let creditState;
    const schedule = () => { timer = setTimeout(poll, 2000); };
    async function poll() {
      try {
        const snapshot = await setup.getSnapshot();
        if (!active) {
          return;
        }
        if (snapshot.setup_id !== setupId ||
            !Number.isSafeInteger(snapshot.event_sequence) ||
            snapshot.event_sequence < cursor) {
          active = false;
          onReset();
          return;
        }
        const nextCreditState = `${snapshot.credit_status}:${snapshot.credit_approval?.approval_code ?? ''}:${snapshot.credit_restart_required}:${snapshot.credit_restart_failed}`;
        if (snapshot.event_sequence > cursor || snapshot.assistant_scope_id !== scope ||
            creditState !== nextCreditState) {
          creditState = nextCreditState;
          cursor = snapshot.event_sequence;
          scope = snapshot.assistant_scope_id;
          onSnapshot(snapshot);
        }
      } catch (error) {
        if (!active) {
          return;
        }
        if (error.code !== 'setup_busy') {
          active = false;
          onReset();
          return;
        }
      }
      if (active) {
        schedule();
      }
    }
    schedule();
    return () => {
      active = false;
      clearTimeout(timer);
    };
  },
});

const speech = Object.freeze({
  connect(onEvent) {
    const targetId = crypto.randomUUID();
    const listener = addWebUiListener('magican-welcome-speech-event', event => {
      if (event?.targetId === targetId) {
        onEvent(event);
      }
    });
    return Object.freeze({
      ready: invoke('speechAttach', {targetId}),
      start: () => invoke('speechStart', {targetId}),
      release: captureId => invoke('speechRelease', {targetId, captureId}),
      cancel: captureId => invoke('speechCancel', {targetId, captureId}),
      disconnect() {
        removeWebUiListener(listener);
        void invoke('speechDetach', {targetId}).catch(() => {});
      },
    });
  },
});

const voicePreview = Object.freeze({
  connect(onEvent) {
    const targetId = crypto.randomUUID();
    const listener = addWebUiListener('magican-welcome-speech-event', event => {
      if (event?.targetId === targetId && !event.captureId) {
        onEvent(event);
      }
    });
    const disable = () => invoke('voicePreviewDisable', {targetId});
    return Object.freeze({
      enable: () => invoke('voicePreviewEnable', {targetId}),
      play: (requestId, text, voiceId) =>
          invoke('voicePreviewPlay', {targetId, requestId, text, voiceId}),
      stop: requestId => invoke('voicePreviewStop', {targetId, requestId}),
      disable,
      disconnect() {
        removeWebUiListener(listener);
        void disable().catch(() => {});
      },
    });
  },
});

Object.defineProperty(window, 'magicanWelcome', {
  value: Object.freeze({
    setup,
    join: Object.freeze({
      findEngine: () => invoke('findJoinEngine'),
      checkApproval: () => invoke('checkJoinApproval'),
    }),
    speech,
    voicePreview,
    pairedSyncBinding: Object.freeze({
      read: () => invoke('readPairedSyncOffer'),
      confirm: offerId => invoke('confirmPairedSyncOffer', {offerId}),
      verifyCode: (offerId, code) => invoke('verifyPairedSyncCode', {offerId, code}),
      applyBookmarks: (offerId, choice) =>
        invoke('applyPairedBookmarks', {offerId, choice}),
      restartSync: offerId => invoke('restartPairedSync', {offerId}),
    }),
    getAppearance: () => invoke('getAppearance'),
    observeAppearance(onChange) {
      const listener = addWebUiListener(
          'magican-welcome-appearance', onChange);
      return () => removeWebUiListener(listener);
    },
    setAppearance: (theme, autoFamily) =>
        invoke('setAppearance', {theme, autoFamily}),
    getSystemChecks: async () => (await setup.getSnapshot()).host,
    beginSignIn: request => setup.continueStep({...request, step_id: 'account'}),
    requestPermission: request => invoke('requestPermission', request),
    openStorageSettings: () => invoke('openStorageSettings'),
    getPermissionStatus: () => invoke('getPermissionStatus'),
    autoCheckPermissions: Object.freeze(['mic', 'disk']),
    restartCuaDriver: () => invoke('restartCuaDriver'),
    openPermissionSettings: permission => invoke('openPermissionSettings', {permission}),
    checkPermission: permission => invoke('checkPermission', {permission}),
  }),
});
