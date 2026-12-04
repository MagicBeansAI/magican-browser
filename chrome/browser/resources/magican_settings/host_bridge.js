// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

import {addWebUiListener, removeWebUiListener, sendWithPromise} from 'chrome://resources/js/cr.js';

function invoke(command, args = {}) {
  return sendWithPromise('magicanInvoke', command, args);
}

async function openSettings(command, section) {
  const reply = await invoke(command, section === undefined ? {} : {section});
  if (!reply.ok) {
    throw new Error(reply.error);
  }
}

async function patchProgress(key, patch) {
  const scopedKey = {...key};
  const changes = {...patch};
  const current = await invoke('onboardingProgressGet', {key: scopedKey});
  if (!current.ok) {
    return current;
  }
  return invoke('onboardingProgressPatch', {
    key,
    patch,
    expectedRevision: current.revision,
  });
}

async function appearance(command, args) {
  const reply = await invoke(command, args);
  if (!reply?.ok) {
    throw new Error(reply?.error ?? 'This Mac appearance is unavailable.');
  }
  return reply.value;
}

export const profileAppearance = Object.freeze({
  getAppearance: () => appearance('appearanceGet'),
  setAppearance: (theme, autoFamily) =>
      appearance('appearanceSet', {theme, autoFamily}),
  observeAppearance(onChange) {
    const listener = addWebUiListener('magican-settings-appearance', onChange);
    return () => removeWebUiListener(listener);
  },
});

export const magicanHost = Object.freeze({
  settingsGet: () => invoke('settingsGet'),
  settingsSet: document => invoke('settingsSet', {document}),
  credentialStatus: () => invoke('credentialStatus'),
  credentialAuthorize: item => invoke('credentialAuthorize', {item}),
  onboardingProgressGet: key => invoke('onboardingProgressGet', {key}),
  onboardingProgressPatch: patchProgress,
  desktopConversationGet: key => invoke('desktopConversationGet', {key}),
  desktopConversationSelect: (key, sessionId, change) =>
      invoke('desktopConversationSelect', {key, sessionId, change}),
  credentialFetch: request => invoke('credentialFetch', request),
  getSelectedEngineState: () => invoke('getSelectedEngineState'),
  getEdgeClientStatus: () => invoke('getEdgeClientStatus'),
  enrollEdgeClient: () => invoke('enrollEdgeClient'),
  revokeEdgeClient: () => invoke('revokeEdgeClient'),
  retryEdgeClient: () => invoke('retryEdgeClient'),
  setEdgeBrowserControl: allowed => invoke('setEdgeBrowserControl', {allowed}),
  syncGetState: () => invoke('syncGetState'),
  syncListProfiles: route => invoke('syncListProfiles', {route}),
  syncCreateProfile: (label, route) => invoke('syncCreateProfile', {label, route}),
  syncUseProfile: (id, route) => invoke('syncUseProfile', {id, route}),
  syncNewBrowserProfile: (id, name, route) =>
      invoke('syncNewBrowserProfile', {id, name, route}),
  syncTurnOff: () => invoke('syncTurnOff'),
  syncCreateCode: () => invoke('syncCreateCode'),
  syncJoinCode: code => invoke('syncJoinCode', {code}),
  syncShowCode: () => invoke('syncShowCode'),
  syncSetTypes: types => invoke('syncSetTypes', types),
  syncDismissNewProfileRelaunch: () => invoke('syncDismissNewProfileRelaunch'),
  syncRelaunch: () => invoke('syncRelaunch'),
  openSharedSettings: section => openSettings('openSharedSettings', section),
  openThisMacSettings: section => openSettings('openThisMacSettings', section),
});

Object.defineProperty(window, 'magicanHost', {value: magicanHost});
// The bundled This Mac page imports this module after load stop. Native
// bindings announce the same event when they install the global.
window.dispatchEvent(new Event('magicanhostready'));
