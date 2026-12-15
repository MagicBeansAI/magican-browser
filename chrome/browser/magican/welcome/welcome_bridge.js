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
  updatePlanPiece: request => invoke('updatePlanPiece', request),
  // Reset is the engine's two steps: request stages a token and changes
  // nothing; confirm with that token resets the plan.
  requestPlanReset: request => invoke('requestPlanReset', request),
  confirmPlanReset: request => invoke('confirmPlanReset', request),
  planSecondaryProvider: true,
  command: request => invoke('command', request),
  continueStep: request => invoke('continueStep', request),
  cancelAccountApproval: request => invoke('cancelAccountApproval', request),
  reclaimCache: request => invoke('reclaimCache', request),
  enableReach: request => invoke('enableReach', request),
  setOwnReachOff: request => invoke('setOwnReachOff', request),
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

// Only the three scope fields cross the bridge. The engine verifies the
// opaque scope_id against the browser's setup session.
function dropScope(scope) {
  return {
    engine_id: scope?.engine_id,
    setup_id: scope?.setup_id,
    scope_id: scope?.scope_id,
  };
}

// Tab offer ids come from `status`. The browser binds each chosen id to its
// exact tab document before any page data reaches the engine.
const firstDrop = Object.freeze({
  status: (scope, requestId) => invoke(
      'firstDropStatus',
      requestId === undefined ?
          {scope: dropScope(scope)} :
          {scope: dropScope(scope), request_id: requestId}),
  submit(request) {
    const args = {
      scope: dropScope(request?.scope),
      request_id: request?.request_id,
      text: request?.text,
    };
    if (Array.isArray(request?.page_offer_ids)) {
      args.page_offer_ids = [...request.page_offer_ids];
    } else if (request?.page_offer_id !== undefined) {
      args.page_offer_id = request.page_offer_id;
    }
    return invoke('firstDropSubmit', args);
  },
  async open(receipt) {
    await invoke('firstDropOpen', {
      scope: dropScope(receipt?.scope),
      request_id: receipt?.request_id,
      task_id: receipt?.task_id,
    });
  },
  connectedApps: scope =>
      invoke('firstDropConnectedApps', {scope: dropScope(scope)}),
});

// Finish records Welcome completion on the engine for the Drop scope. The
// page keeps one request id per Finish; `task_id` is present only after a
// Drop. Each call takes a click, and the browser never retries it.
function finishArgs(request) {
  const args = {
    scope: dropScope(request?.scope),
    request_id: request?.request_id,
  };
  if (request?.task_id !== undefined) {
    args.task_id = request.task_id;
  }
  return args;
}

const finishWelcome = Object.freeze({
  complete: request => invoke('finishWelcomeComplete', finishArgs(request)),
  reconcile: request => invoke('finishWelcomeReconcile', finishArgs(request)),
});

// The Join your Magican host (designs/profile.html §5). The packaged Welcome
// page reads window.magicanWelcome.join through the isJoinHost gate; the
// standalone /join route reads window.magicanHost.join and waits for
// magicanhostready. Both names get the same frozen host. The sync code goes
// to submitCode and nowhere else: the bridge maps a wrong_code refusal to the
// contract's 'wrong' result and drops the code after the invoke.
const joinHost = Object.freeze({
  findEngine: () => invoke('findJoinEngine'),
  checkApproval: () => invoke('checkJoinApproval'),
  readSyncBinding: set => invoke('readJoinSyncBinding', {set}),
  confirmSyncBinding: binding => invoke('confirmJoinSyncBinding', {binding}),
  submitCode: async (set, profileId, code) => {
    try {
      await invoke('submitJoinCode', {set, profileId, code});
      return 'ok';
    } catch (error) {
      if (error?.code === 'wrong_code') {
        return 'wrong';
      }
      throw error;
    }
  },
  loadWorkspaces: () => invoke('loadJoinWorkspaces'),
  pairWorkspace: workspaceId => invoke('pairJoinWorkspace', {workspaceId}),
  bookmarkSets: sets => invoke('bookmarkJoinSets', {sets}),
  bookmarkChoice: async (set, choice) => {
    try {
      await invoke('bookmarkJoinChoice', {set, choice});
      return {ok: true};
    } catch (error) {
      return {ok: false, error: error?.message ?? 'Bookmark choice failed.'};
    }
  },
  finish: workspaceIds => invoke('finishJoin', {workspaceIds}),
  setUpNew: () => invoke('setUpNew'),
});

Object.defineProperty(window, 'magicanWelcome', {
  value: Object.freeze({
    setup,
    brandUpdateAdmitted: () => sendWithPromise('magicanBrandUpdateCheck'),
    claimBrandLaunchReveal: () =>
      sendWithPromise('magicanBrandLaunchRevealClaim'),
    join: joinHost,
    speech,
    voicePreview,
    firstDrop,
    finishWelcome,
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

// The standalone /join route (unified-ui) discovers its host on
// window.magicanHost and re-checks on magicanhostready. Only the join port is
// admitted here; every other magicanHost capability stays absent.
Object.defineProperty(window, 'magicanHost', {
  value: Object.freeze({join: joinHost}),
  configurable: true,
});
window.dispatchEvent(new Event('magicanhostready'));
