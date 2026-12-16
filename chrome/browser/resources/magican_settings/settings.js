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
      state.connected ? 'Magican is connected.' : 'Magican is offline.';
  sharedSettings.disabled = !state.connected;
} catch {
  server.textContent = 'Magican Settings is unavailable.';
}

const syncStatus = document.querySelector('#sync-status');
const syncFreshSet = document.querySelector('#sync-fresh-set');
const syncFreshSetAction = document.querySelector('#sync-fresh-set-action');
const syncFreshSetDismiss = document.querySelector('#sync-fresh-set-dismiss');
const syncPending = document.querySelector('#sync-pending');
const syncRelaunch = document.querySelector('#sync-relaunch');
const syncRelaunchDismiss = document.querySelector('#sync-relaunch-dismiss');
let newProfileRelaunchPending = false;
// Ignore handoff snapshots from requests started before a successful create
// or dismissal in this document.
let relaunchChange = 0;

function paintRelaunch(currentProfilePending) {
  const pending = currentProfilePending || newProfileRelaunchPending;
  syncPending.hidden = !pending;
  syncRelaunch.hidden = !pending;
  syncRelaunchDismiss.hidden = currentProfilePending || !newProfileRelaunchPending;
  syncPending.textContent = currentProfilePending
      ? 'Relaunch Magican to apply this change.'
      : 'Relaunch Magican to start sync in the new browser profile.';
}
const syncRouteNote = document.querySelector('#sync-route-note');
const syncRouteLocal = document.querySelector('#sync-route-local');
const syncRoutePipe = document.querySelector('#sync-route-pipe');
const syncMapped = document.querySelector('#sync-mapped');
const syncMappedLabel = document.querySelector('#sync-mapped-label');
const syncOff = document.querySelector('#sync-off');
const syncChooser = document.querySelector('#sync-chooser');
const syncProfiles = document.querySelector('#sync-profiles');
const syncCreate = document.querySelector('#sync-create');
const syncLabel = document.querySelector('#sync-label');
const syncNewBrowser = document.querySelector('#sync-new-browser');
const syncBrowserName = document.querySelector('#sync-browser-name');
const syncNewBrowserCancel = document.querySelector('#sync-new-browser-cancel');
const syncCode = document.querySelector('#sync-code');
const syncCodeNote = document.querySelector('#sync-code-note');
const syncCodeValue = document.querySelector('#sync-code-value');
const syncShowCode = document.querySelector('#sync-show-code');
const syncCreateCode = document.querySelector('#sync-create-code');
const syncCodeInput = document.querySelector('#sync-code-input');
const syncJoinCode = document.querySelector('#sync-join-code');
const syncBookmarks = document.querySelector('#sync-bookmarks');
const syncTabs = document.querySelector('#sync-tabs');
const syncPreferences = document.querySelector('#sync-preferences');
const syncDevicesNote = document.querySelector('#sync-devices-note');
const syncDevices = document.querySelector('#sync-devices');
const syncError = document.querySelector('#sync-error');

let syncState = null;
let syncPainting = false;
let syncBusy = false;
let newBrowserProfileId = '';

function showSyncError(message) {
  syncError.textContent = message || 'Sync is unavailable.';
  syncError.hidden = !message;
}

function routeChosen() {
  if (syncState?.on && syncState.route) {
    return syncState.route;
  }
  if (syncRouteLocal.checked) {
    return 'local';
  }
  if (syncRoutePipe.checked) {
    return 'pipe';
  }
  return '';
}

function occupantName(profileId) {
  const occupant = syncState?.occupants?.find(item => item.profile_id === profileId);
  return occupant ? occupant.name : '';
}

async function refreshSyncProfiles() {
  syncProfiles.replaceChildren();
  const route = routeChosen();
  if (!route || syncState?.on) {
    return;
  }
  let reply;
  try {
    reply = await magicanHost.syncListProfiles(route);
  } catch (error) {
    showSyncError(error.message);
    return;
  }
  if (!reply.ok) {
    showSyncError(reply.error);
    return;
  }
  for (const profile of reply.profiles || []) {
    const item = document.createElement('li');
    const usedBy = occupantName(profile.id);
    const title = document.createElement('span');
    title.textContent = profile.label || profile.id;
    item.append(title);
    if (usedBy) {
      const note = document.createElement('span');
      note.textContent = ` Used by ${usedBy}.`;
      item.append(note);
    }
    const use = document.createElement('button');
    use.type = 'button';
    use.textContent = 'Use this profile';
    use.disabled = syncBusy || syncState?.occupants_unreadable || Boolean(usedBy);
    use.addEventListener('click', async () => {
      if (syncBusy) {
        return;
      }
      syncBusy = true;
      showSyncError('');
      try {
        await mapSyncProfile(profile.id);
      } catch (error) {
        showSyncError(error.message);
      } finally {
        syncBusy = false;
        await refreshSync();
      }
    });
    const created = document.createElement('button');
    created.type = 'button';
    created.textContent = 'New browser profile';
    const creationOff = syncState?.profile_creation_allowed === false;
    created.hidden = creationOff;
    created.disabled = creationOff || syncBusy || syncState?.occupants_unreadable || Boolean(usedBy);
    created.addEventListener('click', () => {
      newBrowserProfileId = profile.id;
      syncNewBrowser.hidden = false;
      syncBrowserName.focus();
    });
    item.append(use, created);
    syncProfiles.append(item);
  }
  if (syncState?.occupants_unreadable) {
    showSyncError(
        'Another profile\'s sync settings could not be read, so this Mac will not join a sync profile.');
  }
}

async function refreshSync() {
  const relaunchChangeAtRequest = relaunchChange;
  let reply;
  try {
    reply = await magicanHost.syncGetState();
  } catch (error) {
    syncStatus.textContent = 'Sync is unavailable.';
    showSyncError(error.message);
    return;
  }
  if (!reply.ok) {
    syncStatus.textContent = 'Sync is unavailable.';
    showSyncError(reply.error);
    return;
  }
  syncState = reply;
  syncPainting = true;
  const statusLabel = reply.message ||
      (reply.on ? (reply.status === 'ok' ? 'Sync is on.' :
                   reply.status === 'paused' ? 'Sync is paused.' :
                   reply.status === 'unreachable' ? 'Sync cannot reach the Magician.' :
                   'Sync is starting.')
                : 'Sync is off for this profile.');
  syncStatus.textContent = statusLabel;
  if (relaunchChangeAtRequest === relaunchChange) {
    newProfileRelaunchPending = reply.new_profile_relaunch_pending === true;
  }
  paintRelaunch(reply.pending_relaunch);
  // The signed-out prompt stays (design profile.html §AU1.profile.PR48);
  // only the next owed recovery action is offered, from facts already in
  // this reply: `role` reports whether this Mac holds the sync profile's
  // key, and `pending_relaunch` whether the staged identity still owes a
  // relaunch. Key setup (making or joining a code) is distinct from signing
  // in to sites.
  const freshSetPending = reply.fresh_set_apply_pending === true;
  syncFreshSet.hidden = !freshSetPending;
  syncFreshSetDismiss.hidden = !freshSetPending;
  syncFreshSetAction.hidden = true;
  if (freshSetPending) {
    if (reply.role === '') {
      syncFreshSetAction.textContent =
          'Next: make or join a sync code below to finish signing in.';
      syncFreshSetAction.hidden = false;
    } else if (reply.pending_relaunch) {
      syncFreshSetAction.textContent =
          'Next: relaunch Magican to finish applying.';
      syncFreshSetAction.hidden = false;
    }
    // Key present and the relaunch already applied: nothing left to ask;
    // the passphrase glue drops the pref once it confirms the apply.
  }
  syncRouteLocal.checked = reply.route === 'local';
  syncRoutePipe.checked = reply.route === 'pipe';
  syncRouteLocal.disabled = reply.on || !reply.local_available;
  syncRoutePipe.disabled = reply.on || !reply.pipe_available;
  const notes = [];
  if (!reply.local_available) {
    notes.push('The Magician on this Mac is not connected.');
  }
  if (!reply.pipe_available) {
    notes.push('The device pipe is not connected.');
  }
  syncRouteNote.textContent = notes.join(' ');
  syncMapped.hidden = !reply.on;
  syncChooser.hidden = reply.on;
  syncMappedLabel.textContent = reply.on ? `Sync profile ${reply.profile_id}` : '';
  syncCode.hidden = !reply.on;
  syncShowCode.hidden = reply.role !== 'created';
  syncCreateCode.hidden = reply.role !== '';
  const joining = reply.role !== 'created';
  document.querySelector('#sync-join-warning').hidden = !reply.on || !joining;
  document.querySelector('#sync-code-entry').hidden = !joining;
  syncJoinCode.hidden = !joining;
  syncCodeNote.textContent = reply.role === 'joined'
      ? 'This Mac joined with a sync code.'
      : reply.role === 'created'
          ? 'This Mac created the sync code.'
          : 'Create a sync code on this Mac, or enter the code from the Mac that created the profile.';
  if (reply.role === 'created') {
    syncCodeValue.textContent = '';
  }
  syncBookmarks.checked = reply.bookmarks === true;
  syncTabs.checked = reply.tabs === true;
  syncPreferences.checked = reply.preferences === true;
  syncDevices.replaceChildren();
  if (reply.devices) {
    syncDevicesNote.textContent = reply.devices.length ? '' : 'No other devices yet.';
    for (const device of reply.devices) {
      const item = document.createElement('li');
      item.textContent = device.this_device ? `${device.name} (this device)` : device.name;
      syncDevices.append(item);
    }
  } else {
    syncDevicesNote.textContent = reply.devices_note || '';
  }
  syncPainting = false;
  if (!reply.on) {
    await refreshSyncProfiles();
  }
}

async function mapSyncProfile(id) {
  const route = routeChosen();
  if (!route) {
    showSyncError('Choose where this profile syncs.');
    return;
  }
  const reply = await magicanHost.syncUseProfile(id, route);
  if (!reply.ok) {
    throw new Error(reply.error);
  }
  if (reply.message) {
    syncStatus.textContent = reply.message;
  }
}

for (const radio of [syncRouteLocal, syncRoutePipe]) {
  radio.addEventListener('change', () => {
    if (!syncPainting) {
      showSyncError('');
      void refreshSyncProfiles();
    }
  });
}

syncCreate.addEventListener('submit', async event => {
  event.preventDefault();
  if (syncBusy) {
    return;
  }
  const route = routeChosen();
  if (!route) {
    showSyncError('Choose where this profile syncs.');
    return;
  }
  syncBusy = true;
  showSyncError('');
  try {
    const reply = await magicanHost.syncCreateProfile(syncLabel.value, route);
    if (!reply.ok) {
      throw new Error(reply.error);
    }
    syncLabel.value = '';
    if (reply.id) {
      await mapSyncProfile(reply.id);
    }
  } catch (error) {
    showSyncError(error.message);
  } finally {
    syncBusy = false;
    await refreshSync();
  }
});

syncNewBrowser.addEventListener('submit', async event => {
  event.preventDefault();
  if (syncBusy || !newBrowserProfileId) {
    return;
  }
  if (syncState?.profile_creation_allowed === false) {
    showSyncError('New browser profiles are turned off.');
    return;
  }
  const route = routeChosen();
  if (!route) {
    showSyncError('Choose where this profile syncs.');
    return;
  }
  syncBusy = true;
  showSyncError('');
  try {
    const reply = await magicanHost.syncNewBrowserProfile(
        newBrowserProfileId, syncBrowserName.value, route);
    if (!reply.ok) {
      throw new Error(reply.error);
    }
    syncBrowserName.value = '';
    syncNewBrowser.hidden = true;
    newBrowserProfileId = '';
    if (reply.new_profile_relaunch_pending) {
      ++relaunchChange;
      newProfileRelaunchPending = true;
      paintRelaunch(syncState?.pending_relaunch);
    }
  } catch (error) {
    showSyncError(error.message);
  } finally {
    syncBusy = false;
    await refreshSync();
  }
});

syncNewBrowserCancel.addEventListener('click', () => {
  syncNewBrowser.hidden = true;
  newBrowserProfileId = '';
});

syncOff.addEventListener('click', async () => {
  if (syncBusy) {
    return;
  }
  syncBusy = true;
  showSyncError('');
  syncCodeValue.textContent = '';
  try {
    const reply = await magicanHost.syncTurnOff();
    if (!reply.ok) {
      throw new Error(reply.error);
    }
    if (reply.message) {
      syncStatus.textContent = reply.message;
    }
  } catch (error) {
    showSyncError(error.message);
  } finally {
    syncBusy = false;
    await refreshSync();
  }
});

async function setSyncTypes() {
  if (syncPainting || syncBusy) {
    return;
  }
  syncBusy = true;
  showSyncError('');
  try {
    const reply = await magicanHost.syncSetTypes({
      bookmarks: syncBookmarks.checked,
      tabs: syncTabs.checked,
      preferences: syncPreferences.checked,
    });
    if (!reply.ok) {
      throw new Error(reply.error);
    }
  } catch (error) {
    showSyncError(error.message);
  } finally {
    syncBusy = false;
  }
}

for (const box of [syncBookmarks, syncTabs, syncPreferences]) {
  box.addEventListener('change', () => {
    void setSyncTypes();
  });
}

syncShowCode.addEventListener('click', async () => {
  showSyncError('');
  try {
    const reply = await magicanHost.syncShowCode();
    if (!reply.ok) {
      throw new Error(reply.error);
    }
    syncCodeValue.textContent = reply.code || '';
  } catch (error) {
    showSyncError(error.message);
  }
});

syncCreateCode.addEventListener('click', async () => {
  if (syncBusy) {
    return;
  }
  syncBusy = true;
  showSyncError('');
  try {
    const reply = await magicanHost.syncCreateCode();
    if (!reply.ok) {
      throw new Error(reply.error);
    }
    // Refresh hides the entry field once the role is created, and clears the
    // value. Put the code back so the creator can copy it.
    await refreshSync();
    syncCodeValue.textContent = reply.code || '';
  } catch (error) {
    showSyncError(error.message);
  } finally {
    syncBusy = false;
  }
});

syncJoinCode.addEventListener('click', async () => {
  if (syncBusy) {
    return;
  }
  const code = syncCodeInput.value;
  if (code.length > 128) {
    showSyncError('Enter the sync code from the other Mac.');
    return;
  }
  syncBusy = true;
  showSyncError('');
  try {
    const reply = await magicanHost.syncJoinCode(code);
    if (!reply.ok) {
      throw new Error(reply.error);
    }
    syncCodeInput.value = '';
    await refreshSync();
  } catch (error) {
    showSyncError(error.message);
  } finally {
    syncBusy = false;
  }
});

syncRelaunchDismiss.addEventListener('click', async () => {
  if (syncBusy) {
    return;
  }
  syncBusy = true;
  syncRelaunchDismiss.disabled = true;
  try {
    const reply = await magicanHost.syncDismissNewProfileRelaunch();
    if (!reply.ok) {
      throw new Error(reply.error);
    }
    ++relaunchChange;
    newProfileRelaunchPending = false;
    paintRelaunch(syncState?.pending_relaunch);
  } catch (error) {
    showSyncError(error.message);
  } finally {
    syncRelaunchDismiss.disabled = false;
    syncBusy = false;
  }
});

syncFreshSetDismiss.addEventListener('click', async () => {
  if (syncBusy) {
    return;
  }
  syncBusy = true;
  syncFreshSetDismiss.disabled = true;
  try {
    const reply = await magicanHost.syncDismissFreshSetApply();
    if (!reply.ok) {
      throw new Error(reply.error);
    }
    syncFreshSet.hidden = true;
    syncFreshSetAction.hidden = true;
    syncFreshSetDismiss.hidden = true;
  } catch (error) {
    showSyncError(error.message);
  } finally {
    syncFreshSetDismiss.disabled = false;
    syncBusy = false;
  }
});

syncRelaunch.addEventListener('click', async () => {
  syncRelaunch.disabled = true;
  try {
    const reply = await magicanHost.syncRelaunch();
    if (!reply.ok) {
      throw new Error(reply.error);
    }
  } catch (error) {
    syncRelaunch.disabled = false;
    showSyncError(error.message);
  }
});

if (location.pathname === '/sync') {
  document.title = 'Sync · Magican Settings';
  document.querySelector('#sync').scrollIntoView();
}

void refreshSync();


function mountPairedOwnerApproval() {
  const card = document.querySelector('#paired-owner-approval');
  const refresh = document.querySelector('#paired-owner-refresh');
  const status = document.querySelector('#paired-owner-status');
  const list = document.querySelector('#paired-owner-requests');
  if (!card || !refresh || !status || !list) {
    return;
  }
  card.hidden = false;
  let busy = false;
  let visibleEpoch = 0;

  function addAction(parent, text, type = 'button') {
    const button = document.createElement('button');
    button.type = type;
    button.textContent = text;
    parent.append(button);
    return button;
  }

  async function update(decision) {
    if (busy || document.visibilityState !== 'visible') {
      return;
    }
    const epoch = visibleEpoch;
    const sameView = () => epoch === visibleEpoch &&
        document.visibilityState === 'visible';
    busy = true;
    refresh.disabled = true;
    list.replaceChildren();
    status.textContent = decision ? 'Checking your decision…' : 'Checking requests…';
    try {
      let notice = '';
      if (decision) {
        const receipt = await magicanHost.pairedOwnerApprovalDecide(decision);
        if (!sameView()) {
          return;
        }
        notice = receipt.ok ? 'Decision recorded. ' :
                              'Decision could not be confirmed. ';
      }
      const reply = await magicanHost.pairedOwnerApprovalList();
      if (!sameView()) {
        return;
      }
      if (!reply.ok || !Array.isArray(reply.requests)) {
        status.textContent = notice + (reply.error || 'Requests are unavailable.');
        return;
      }
      const rows = [...reply.requests].sort(
          (a, b) => Number(b.state === 'pending') - Number(a.state === 'pending'));
      for (const row of rows) {
        list.append(renderRequest(row));
      }
      status.textContent = notice + (rows.length ? '' : 'No window requests.');
    } catch {
      if (sameView()) {
        status.textContent = 'Requests are unavailable. Refresh to try again.';
      }
    } finally {
      busy = false;
      refresh.disabled = false;
    }
  }

  function renderRequest(row) {
    const item = document.createElement('li');
    const description = document.createElement('p');
    const device = document.createElement('bdi');
    const workspace = document.createElement('bdi');
    device.textContent = row.deviceLabel || 'Paired Mac';
    workspace.textContent = row.workspaceLabel || 'Workspace';
    description.append(device, ' · ', workspace);
    const chatWrite = row.chatWrite === true;
    const access = document.createElement('p');
    access.textContent = chatWrite ?
        'Includes sending Chat messages and uploading attachments.' :
        'Does not include sending Chat messages or uploading attachments.';
    const comparison = document.createElement('p');
    const code = document.createElement('code');
    code.textContent = row.comparisonCode;
    comparison.append('Comparison code ', code);
    item.append(description, access, comparison);

    const send = (decision, comparisonCode) => {
      void update({
        requestId: row.requestId,
        decision,
        ...(comparisonCode === undefined ? {} : {comparisonCode}),
      });
    };

    if (row.state === 'pending') {
      const form = document.createElement('form');
      const label = document.createElement('label');
      const input = document.createElement('input');
      input.autocomplete = 'off';
      input.maxLength = 8;
      input.spellcheck = false;
      label.append('Enter the code from the other Mac ', input);
      form.append(label);
      const approve = addAction(
          form, chatWrite ? 'Approve Chat writes' : 'Approve window', 'submit');
      approve.disabled = true;
      const matches = () => input.value.trim().toUpperCase() === row.comparisonCode;
      input.addEventListener('input', () => {
        approve.disabled = !matches();
      });
      form.addEventListener('submit', event => {
        event.preventDefault();
        if (matches()) {
          send(chatWrite ? 'approve_chat_write' : 'approve',
               input.value.trim().toUpperCase());
        }
      });
      addAction(form, 'Decline').addEventListener('click', () => send('deny'));
      item.append(form);
    } else if (row.state === 'approved') {
      addAction(item, 'Revoke window access').addEventListener(
          'click', () => send('revoke'));
    } else {
      item.append(row.state === 'denied' ? 'Declined' : 'Revoked');
    }
    return item;
  }

  refresh.addEventListener('click', () => void update());
  document.addEventListener('visibilitychange', () => {
    visibleEpoch += 1;
    if (document.visibilityState !== 'visible') {
      list.replaceChildren();
      status.textContent = 'Refresh requests to review current access.';
    }
  });
  void update();
}

if (location.pathname === '/sync') {
  mountPairedOwnerApproval();
}
