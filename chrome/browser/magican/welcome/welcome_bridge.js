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

// This mirrors the standalone desktop-welcome SetupClient. The bundled preview
// can keep using its fixture until the authenticated API is available.
const setup = Object.freeze({
  getSnapshot: () => invoke('getSnapshot'),
  plan: request => invoke('plan', request),
  command: request => invoke('command', request),
  continueStep: request => invoke('continueStep', request),
  watch(setupId, after, onSnapshot, onReset) {
    const subscription = crypto.randomUUID();
    let active = true;
    const listener = addWebUiListener('magican-welcome-setup-event', event => {
      if (!active || event?.setup_id !== setupId ||
          event.subscription_id !== subscription) {
        return;
      }
      if (event.reset) {
        onReset();
      } else if (event.snapshot) {
        onSnapshot(event.snapshot);
      }
    });

    const dispose = () => {
      if (active) {
        active = false;
        removeWebUiListener(listener);
      }
    };
    invoke('watch', {setup_id: setupId, after, subscription_id: subscription})
        .catch(() => {
          if (active) {
            dispose();
            onReset();
          }
        });
    return () => {
      dispose();
      void invoke('unwatch', {subscription_id: subscription}).catch(() => {});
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

Object.defineProperty(window, 'magicanWelcome', {
  value: Object.freeze({
    setup,
    speech,
    getAppearance: () => invoke('getAppearance'),
    observeSystemAppearance(onChange) {
      const listener = addWebUiListener(
          'magican-welcome-system-appearance', onChange);
      return () => removeWebUiListener(listener);
    },
    setAppearance: (theme, autoFamily) =>
        invoke('setAppearance', {theme, autoFamily}),
    getSystemChecks: async () => (await setup.getSnapshot()).host,
    beginSignIn: request => setup.continueStep({...request, step_id: 'account'}),
    previewVoice: request => invoke('previewVoice', request),
    requestPermission: request => invoke('requestPermission', request),
  }),
});
