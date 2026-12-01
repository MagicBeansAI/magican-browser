// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

import {sendWithPromise} from 'chrome://resources/js/cr.js';

function invoke(command, args = {}) {
  return sendWithPromise('magicanInvoke', command, args);
}

async function openSettings(command, section) {
  const reply = await invoke(command, section === undefined ? {} : {section});
  if (!reply.ok) {
    throw new Error(reply.error);
  }
}

export const magicanHost = Object.freeze({
  settingsGet: () => invoke('settingsGet'),
  settingsSet: document => invoke('settingsSet', {document}),
  credentialStatus: () => invoke('credentialStatus'),
  credentialAuthorize: item => invoke('credentialAuthorize', {item}),
  credentialFetch: request => invoke('credentialFetch', request),
  getSelectedEngineState: () => invoke('getSelectedEngineState'),
  getEdgeClientStatus: () => invoke('getEdgeClientStatus'),
  enrollEdgeClient: () => invoke('enrollEdgeClient'),
  revokeEdgeClient: () => invoke('revokeEdgeClient'),
  retryEdgeClient: () => invoke('retryEdgeClient'),
  openSharedSettings: section => openSettings('openSharedSettings', section),
  openThisMacSettings: section => openSettings('openThisMacSettings', section),
});

Object.defineProperty(window, 'magicanHost', {value: magicanHost});
