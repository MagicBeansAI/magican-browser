// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

import {magicanHost} from './host_bridge.js';

const server = document.querySelector('#server');
const sharedSettings = document.querySelector('#shared-settings');

sharedSettings.addEventListener('click', async () => {
  try {
    await magicanHost.openSharedSettings();
  } catch (error) {
    server.textContent = error.message;
  }
});

const permissions = document.querySelector('#permissions');
magicanHost.credentialStatus().then(reply => {
  const labels = {
    microphone: 'Microphone',
    accessibility: 'Accessibility',
    screen_recording: 'Screen recording',
    full_disk_access: 'Full disk access',
  };
  for (const [name, label] of Object.entries(labels)) {
    const item = document.createElement('li');
    item.textContent = `${label}: ${reply.permissions?.[name] ?? 'unknown'}`;
    permissions.append(item);
  }
});

const edgeStatus = document.querySelector('#edge-status');
const edgeOrigin = document.querySelector('#edge-origin');
const edgeError = document.querySelector('#edge-error');
const edgeEnroll = document.querySelector('#edge-enroll');
const edgeRetry = document.querySelector('#edge-retry');
const edgeRevoke = document.querySelector('#edge-revoke');
const edgeBrowserControlRow = document.querySelector('#edge-browser-control-row');
const edgeBrowserControl = document.querySelector('#edge-browser-control');
const edgeConfirmation = document.querySelector('#edge-confirmation');
const edgeConfirmRevoke = document.querySelector('#edge-confirm-revoke');
const edgeCancelRevoke = document.querySelector('#edge-cancel-revoke');
edgeRevoke.addEventListener('click', () => {
  edgeConfirmation.hidden = false;
  edgeConfirmRevoke.focus();
});
edgeCancelRevoke.addEventListener('click', () => {
  edgeConfirmation.hidden = true;
  edgeRevoke.focus();
});
const edgeActions = [
  [edgeEnroll, magicanHost.enrollEdgeClient],
  [edgeRetry, magicanHost.retryEdgeClient],
  [edgeConfirmRevoke, magicanHost.revokeEdgeClient],
];
let edgeBusy = false;
let edgeChecking = false;
let lastEdgeOrigin = '';

edgeBrowserControl.addEventListener('change', async () => {
  edgeBusy = true;
  edgeBrowserControl.disabled = true;
  try {
    const result = await magicanHost.setEdgeBrowserControl(edgeBrowserControl.checked);
    if (!result.ok) {
      throw new Error(result.error);
    }
  } catch (error) {
    edgeStatus.textContent = error.message;
  } finally {
    edgeBusy = false;
    await refreshEdge();
  }
});

async function refreshEdge() {
  if (edgeChecking) {
    return;
  }
  edgeChecking = true;
  try {
    const state = await magicanHost.getEdgeClientStatus();
    if (!state.ok) {
      throw new Error(state.error);
    }
    if (lastEdgeOrigin !== state.origin || !state.owner || !state.enrolled) {
      edgeConfirmation.hidden = true;
    }
    lastEdgeOrigin = state.origin;
    edgeOrigin.textContent = state.origin;
    edgeOrigin.hidden = !state.origin;
    const label = state.message ||
        (state.connected    ? 'Connected' :
             state.enrolled ? 'Enrolled. Waiting for connection.' :
             state.working  ? 'Checking Edge…' :
             state.owner    ? 'Ready to enroll' :
             state.browserSelected ?
                           'Select a signed-in HTTPS server for Edge.' :
                           'Edge is managed by Magican Desktop.');
    if (edgeStatus.textContent !== label) {
      edgeStatus.textContent = label;
    }
    edgeEnroll.hidden = !state.owner || state.enrolled || state.pending;
    edgeRetry.hidden = !state.owner || state.connected || state.pending;
    edgeRetry.textContent =
        state.enrolled ? 'Retry connection' : 'Retry Keychain access';
    edgeRevoke.hidden = !state.owner || !state.enrolled || state.pending;
    edgeRevoke.disabled = edgeBusy || state.working;
    edgeBrowserControlRow.hidden = !state.owner || !state.enrolled || state.pending;
    edgeBrowserControl.disabled = edgeBusy || state.working;
    edgeBrowserControl.checked = state.remoteBrowserControlAllowed === true;
    for (const [button] of edgeActions) {
      button.disabled = edgeBusy || state.working;
    }
  } catch {
    edgeStatus.textContent = 'Edge status is unavailable.';
    edgeRevoke.hidden = true;
    edgeBrowserControlRow.hidden = true;
    edgeConfirmation.hidden = true;
    for (const [button] of edgeActions) {
      button.hidden = true;
    }
  } finally {
    edgeChecking = false;
  }
}

for (const [button, action] of edgeActions) {
  button.addEventListener('click', async () => {
    if (edgeBusy) {
      return;
    }
    edgeConfirmation.hidden = true;
    edgeBusy = true;
    edgeError.hidden = true;
    try {
      const reply = await action();
      if (!reply.ok) {
        throw new Error(reply.error);
      }
    } catch (error) {
      edgeError.textContent = error.message;
      edgeError.hidden = false;
    } finally {
      edgeBusy = false;
      void refreshEdge();
    }
  });
}

void refreshEdge();
window.setInterval(refreshEdge, 2000);

try {
  const state = await magicanHost.getSelectedEngineState();
  server.textContent =
      state.connected ? 'Magician is connected.' : 'Magician is offline.';
  sharedSettings.disabled = !state.connected;
} catch {
  server.textContent = 'Magican Settings is unavailable.';
}
