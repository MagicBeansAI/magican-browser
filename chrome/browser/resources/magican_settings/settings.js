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

try {
  const state = await magicanHost.getSelectedEngineState();
  server.textContent =
      state.connected ? 'Magician is connected.' : 'Magician is offline.';
  sharedSettings.disabled = !state.connected;
} catch {
  server.textContent = 'Magican Settings is unavailable.';
}
