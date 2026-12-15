// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

import {addWebUiListener, removeWebUiListener, sendWithPromise} from 'chrome://resources/js/cr.js';

export function noAiSites(...args) {
  return sendWithPromise('magicanNoAiSites', ...args);
}

export function connectRoute(command, args) {
  return sendWithPromise('magicanConnectRoute', command, args);
}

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

function applyLook(value) {
  document.documentElement.dataset.look =
      value.look === 'terminal' ? 'terminal' : 'standard';
  return value;
}

export const profileAppearance = Object.freeze({
  getAppearance: () => appearance('appearanceGet').then(applyLook),
  setAppearance: (theme, autoFamily) =>
      appearance('appearanceSet', {theme, autoFamily}),
  setLook: look => appearance('appearanceSetLook', {look}).then(applyLook),
  observeAppearance(onChange) {
    const listener = addWebUiListener(
        'magican-settings-appearance', value => onChange(applyLook(value)));
    return () => removeWebUiListener(listener);
  },
});

async function everydayMagic(command, args) {
  const reply = await invoke(command, args);
  if (!reply?.ok || typeof reply.value !== 'boolean') {
    throw new Error(reply?.error ?? 'Everyday Magic is unavailable.');
  }
  return reply.value;
}

// The Browser tab's switch. The value is the profile pref. New tabs and
// panel opens read it; an open Feed or panel keeps its current page.
export const everydayMagicSwitch = Object.freeze({
  getEnabled: () => everydayMagic('everydayMagicGet'),
  setEnabled: enabled => everydayMagic('everydayMagicSet', {enabled}),
});

// This Mac's runtime controls (parity lane D, D2): stop, restart, apply the
// saved settings, and uninstall with its review. The bundled This Mac page
// imports this export; it is not installed on window, as the settings
// command dispatcher's bridge is. The page has its own handler and
// allowlist in the browser (fork lifecycle_commands.h, kThisMacCommands),
// reached on its own message. Tauri's convention, as the setup pages' shim
// has it: the promise resolves with the command's value and rejects with
// its error text.
function runtimeInvoke(command, args = {}) {
  return sendWithPromise('magicanRuntimeInvoke', command, args);
}

// uninstall sends only what the dialog has (Settings.svelte:1347-1351). A
// missing word or review is left out, never sent as null.
function uninstallArgs(mode, confirmation, approvedDataPaths) {
  return {
    mode,
    ...(confirmation === undefined ? {} : {confirmation}),
    ...(approvedDataPaths === undefined ? {} : {approvedDataPaths})
  };
}

export const magicanRuntime = Object.freeze({
  getStatus: () => runtimeInvoke('get_status'),
  stopContainer: () => runtimeInvoke('stop_container'),
  restartContainer: () => runtimeInvoke('restart_container'),
  restartWithNewConfig: config =>
    runtimeInvoke('restart_with_new_config', {config}),
  getUninstallDataPaths: () => runtimeInvoke('get_uninstall_data_paths'),
  uninstall: (mode, confirmation, approvedDataPaths) => runtimeInvoke(
      'uninstall', uninstallArgs(mode, confirmation, approvedDataPaths)),
  // Updates (parity lane R, s8). A check reads. Install sends the verified
  // offer the card showed (version, url, size, sha256). A typed app or all
  // update sends that offer too. The card does not call performUpdate.
  checkForUpdates: () => runtimeInvoke('check_for_updates'),
  performUpdate: (updateType, offer) => runtimeInvoke(
      'perform_update', offer ? {updateType, ...offer} : {updateType}),
  performAppUpdate: offer => runtimeInvoke('perform_app_update', {...offer}),
  // `port-conflict`, as a restart_with_new_config reports it when a port is
  // taken (PortCheckToValue). Freeing ports is Run Magician on this Mac's.
  onPortConflict: callback => addWebUiListener('port-conflict', callback),
});

export const magicanHost = Object.freeze({
  settingsGet: () => invoke('settingsGet'),
  settingsSet: document => invoke('settingsSet', {document}),
  credentialStatus: () => invoke('credentialStatus'),
  credentialAuthorize: item => invoke('credentialAuthorize', {item}),
  setupTokenSave: (origin, token) => invoke('setupTokenSave', {origin, token}),
  setupTokenClear: origin => invoke('setupTokenClear', {origin}),
  cuaDriverInstall: origin => invoke('cuaDriverInstall', {origin}),
  cuaDriverGrant: origin => invoke('cuaDriverGrant', {origin}),
  cuaDriverCheck: origin => invoke('cuaDriverCheck', {origin}),
  macosPairingStatus: () => invoke('macosPairingStatus'),
  macosPairingBegin: () => invoke('macosPairingBegin'),
  macosPairingApprove: request => invoke('macosPairingApprove', request),
  macosPairingRevoke: () => invoke('macosPairingRevoke'),
  macosPairingReset: request => invoke('macosPairingReset', request),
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
  setTutorAudioFocus: active => invoke('setTutorAudioFocus', {active}),
  setShortcutRecording: recording =>
      invoke('setShortcutRecording', {recording}),
  getHotkeyMapping: () => invoke('getHotkeyMapping'),
  runVoiceRecordingTest: () => invoke('runVoiceRecordingTest'),
  pairedOwnerApprovalList: () => invoke('pairedOwnerApprovalList'),
  pairedOwnerApprovalDecide: args => invoke('pairedOwnerApprovalDecide', args),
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
  syncDismissFreshSetApply: () => invoke('syncDismissFreshSetApply'),
  syncRelaunch: () => invoke('syncRelaunch'),
  openSharedSettings: section => openSettings('openSharedSettings', section),
  openThisMacSettings: section => openSettings('openThisMacSettings', section),
  openSkillsEnvironment: () => openSettings('openSkillsEnvironment'),
});

Object.defineProperty(window, 'magicanHost', {value: magicanHost});
// The bundled This Mac page imports this module after load stop. Native
// bindings announce the same event when they install the global.
window.dispatchEvent(new Event('magicanhostready'));
