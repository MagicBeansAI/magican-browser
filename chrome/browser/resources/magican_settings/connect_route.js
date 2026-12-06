// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

import {sendWithPromise} from 'chrome://resources/js/cr.js';

const byId = id => document.getElementById(id);
const backend = byId('backend');
const remoteUrl = byId('remote-url');
const refresh = byId('refresh');
const apply = byId('apply');
const progress = byId('progress');
const error = byId('error');
let routeStatus;
let busy = false;

function updateControls() {
  const remote = backend.value === 'remote';
  byId('remote-origin').hidden = !remote;
  remoteUrl.required = remote;
  remoteUrl.disabled = busy || !remote || !routeStatus?.management_available;
  backend.disabled = busy || !routeStatus?.management_available;
  refresh.disabled = busy;
  apply.disabled = backend.disabled || (remote && !remoteUrl.value.trim());
}

function showStatus(status, selectSavedRoute) {
  routeStatus = status;
  byId('route-status').hidden = false;
  byId('public-origin').textContent = status.public_origin;
  const saved = Array.from(backend.options).find(
      option => option.value === status.selected_backend);
  byId('selected-backend').textContent = saved?.textContent ?? 'Unconfigured';
  byId('local-health').textContent = status.local_health;
  byId('container-health').textContent = status.container_health;
  byId('remote-health').textContent = status.remote_health;
  byId('management-status').textContent = status.management_message;
  if (selectSavedRoute) {
    backend.value = saved?.value ?? 'local';
    remoteUrl.value = status.remote_url ?? '';
  }
}

async function request(command, args = {}, selectSavedRoute = false) {
  if (busy) {
    return;
  }
  busy = true;
  updateControls();
  error.textContent = '';
  progress.textContent = command === 'switch' ? 'Verifying and switching…' :
                                                'Checking the route…';
  try {
    const response = await sendWithPromise('magicanConnectRoute', command, args);
    if (!response?.ok) {
      error.textContent = response?.error ?? 'The route settings are unavailable.';
      progress.textContent = '';
      return;
    }
    showStatus(response.value, selectSavedRoute);
    progress.textContent = command === 'switch' ? 'Public route switched.' : '';
  } catch {
    error.textContent = 'Could not reach the browser runtime settings.';
    progress.textContent = '';
  } finally {
    busy = false;
    updateControls();
  }
}

backend.addEventListener('change', updateControls);
remoteUrl.addEventListener('input', updateControls);
refresh.addEventListener('click', () => {
  void request('status', {}, !routeStatus);
});
byId('route-form').addEventListener('submit', event => {
  event.preventDefault();
  if (apply.disabled) {
    return;
  }
  void request('switch', {
    backend: backend.value,
    remoteUrl: backend.value === 'remote' ? remoteUrl.value.trim() : '',
  }, true);
});
void request('status', {}, true);
