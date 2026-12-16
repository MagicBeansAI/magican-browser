// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/renderer/magican_settings_bindings.h"

#include <array>
#include <string>
#include <utility>

#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "build/build_config.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_feed_first_url.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/renderer/magican_feed_first_bindings.h"
#include "content/public/renderer/render_frame.h"
#include "gin/arguments.h"
#include "gin/converter.h"
#include "gin/function_template.h"
#include "mojo/public/cpp/bindings/callback_helpers.h"
#include "third_party/blink/public/platform/browser_interface_broker_proxy.h"
#include "third_party/blink/public/platform/scheduler/web_agent_group_scheduler.h"
#include "third_party/blink/public/web/web_document.h"
#include "third_party/blink/public/web/web_local_frame.h"
#include "url/gurl.h"
#include "v8/include/v8-microtask-queue.h"
#include "v8/include/v8.h"

namespace magican {
namespace {

constexpr char kUnavailable[] =
    R"({"ok":false,"error":"Magican Settings is unavailable"})";
constexpr size_t kMaxArguments = 6 * 1024 * 1024;

#if BUILDFLAG(IS_LINUX)
bool IsLinuxStudioTerminalUrl(const GURL& url) {
  return base::FeatureList::IsEnabled(
             chrome::features::kMagicanVibeDevTerminalKeys) &&
         chrome::IsPackagedMagicanUiUrl(url) && url.path() == "/vibe";
}
#endif

// The native function is captured by the public methods. The privileged
// browser checks the document and command independently on every invocation.
constexpr char kCreateBridge[] = R"js(
  (invoke, dropLite, feedFirst, authRetirement, workspaceCandidate, workspaceMenu, welcomeCandidate, welcomeResumeOnly, terminalHost, terminalOnly, voiceOnly, hasVoiceInventory, workspaceIdentityOnly, panelSearch, packagedIdentity, linuxPackage, hostedWorkspaceProduct) => {
    if (globalThis.location.protocol === 'chrome-untrusted:' &&
        globalThis.location.hostname === 'magican-app' &&
        globalThis.location.pathname === '/tape-keep-sheet') {
      return Object.freeze({
        workspaceIdentity: () => invoke('workspaceIdentity', {}),
        attachTapeKeepSheet: () => invoke('attachTapeKeepSheet', {})
          .then(reply => reply.ok ? reply.channel : null),
      });
    }
    const tapeKeepSheet = workspaceCandidate ? Object.freeze({
      begin: (ticket, task, execution) =>
        invoke('beginTapeSheet', {ticket, task, execution}).then(reply => reply.ok === true),
      present: (ticket, task, execution) =>
        invoke('presentTapeSheet', {ticket, task, execution})
          .then(reply => reply.ok ? reply.channel : null),
      waitForClose: (ticket, task, execution) =>
        invoke('waitForTapeSheetClose', {ticket, task, execution}).then(() => {}),
      end: (ticket, task, execution) =>
        invoke('endTapeSheet', {ticket, task, execution}).then(() => {}),
    }) : null;
    const getWakeModelInventory = () => invoke('getWakeModelInventory', {});
    const installWakeModel = () => invoke('installWakeModel', {});
    const uninstallWakeModel = () => invoke('uninstallWakeModel', {});
    const whisperModel = Object.freeze({
      getInventory: () => invoke('getWhisperModelInventory', {}),
      download: () => invoke('downloadWhisperModel', {}).then(reply => {
        if (!reply?.ok) throw new Error(reply?.error || 'Whisper download failed');
      }),
      remove: () => invoke('removeWhisperModel', {}).then(reply => {
        if (!reply?.ok) throw new Error(reply?.error || 'Whisper model removal failed');
        return reply.removed === true;
      }),
    });
    const confirmWorkspaceSpend = approval =>
      invoke('confirmWorkspaceSpend', {approval});
    const openLinuxWorkspaceWindow = request =>
      invoke('openLinuxWorkspaceWindow', request).then(reply => reply.ok === true);
    if (hostedWorkspaceProduct) {
      return Object.freeze({
        workspaceIdentity: () => invoke('workspaceIdentity', {}),
        workspaceFetch: request => invoke('workspaceFetch', request),
        workspacePairedProductStatus: () => invoke('workspacePairedProductStatus', {}),
        workspacePairedProductRead: (operation, input) =>
          invoke('workspacePairedProductRead', {operation, input}),
        workspacePairedProductEvents: (selector, after) =>
          invoke('workspacePairedProductEvents', after === undefined ? {selector} : {selector, after}),
      });
    }
    if (workspaceIdentityOnly) {
      const host = {workspaceIdentity: () => invoke('workspaceIdentity', {})};
      if (linuxPackage) host.openLinuxWorkspaceWindow = openLinuxWorkspaceWindow;
      if (workspaceCandidate) host.confirmWorkspaceSpend = confirmWorkspaceSpend;
      if (tapeKeepSheet) host.tapeKeepSheet = tapeKeepSheet;
      if (hasVoiceInventory) {
        host.getWakeModelInventory = getWakeModelInventory;
        host.installWakeModel = installWakeModel;
        host.uninstallWakeModel = uninstallWakeModel;
        host.whisperModel = whisperModel;
      }
      return Object.freeze(host);
    }
    if (voiceOnly) {
      return Object.freeze({
        getWakeModelInventory, installWakeModel, uninstallWakeModel,
        whisperModel,
      });
    }
    if (welcomeResumeOnly) {
      return Object.freeze({
        openSetupWindow: () => invoke('openSetupWindow', {}),
        workspaceIdentity: () => invoke('workspaceIdentity', {}),
      });
    }
    if (workspaceMenu) {
      return Object.freeze({
        workspaceIdentity: () => invoke('workspaceIdentity', {}),
        workspaceMenuSnapshot: () => invoke('workspaceMenuSnapshot', {}),
        workspaceMenuCircle: () => invoke('workspaceMenuCircle', {}),
        workspaceMenuForgetMac: request => invoke('workspaceMenuForgetMac', request),
        workspaceMenuTakeWheel: request => invoke('workspaceMenuTakeWheel', request),
        workspaceMenuHandoffDesktops: () => invoke('workspaceMenuHandoffDesktops', {}),
        workspaceMenuSendHandoff: request => invoke('workspaceMenuSendHandoff', request),
        workspaceMenuHandoffInviteState: request => invoke('workspaceMenuHandoffInviteState', request),
        workspaceMenuSheet: visible => invoke('workspaceMenuSheet', {visible}),
        workspaceMenuAction: request => invoke('workspaceMenuAction', request),
        workspaceMenuCreate: request => invoke('workspaceMenuCreate', request),
      });
    }
    if (panelSearch) {
      return Object.freeze({
        selectSearchConversation: (kind, id) =>
          invoke('searchSelectConversation', {kind, id}).then(reply => reply.ok === true),
        workspaceIdentity: () => invoke('workspaceIdentity', {}),
      });
    }
    const vibeTerminalFocus = focused => invoke('vibeTerminalFocus', {focused});
    const readVibeDevLocalPreview =
        project => invoke('readVibeDevLocalPreview', {project});
    const readVibeDevPreviewFrame =
        project => invoke('readVibeDevPreviewFrame', {project});
    if (terminalOnly) {
      if (linuxPackage) return Object.freeze({
        vibeTerminalFocus, readVibeDevPreviewFrame,
        workspaceIdentity: () => invoke('workspaceIdentity', {}),
        workspaceFetch: request => invoke('workspaceFetch', request),
      });
      if (dropLite) return Object.freeze({vibeTerminalFocus});
      return Object.freeze({
        vibeTerminalFocus, readVibeDevLocalPreview, readVibeDevPreviewFrame,
        workspaceIdentity: () => invoke('workspaceIdentity', {}),
      });
    }
    function withStartup(host) {
      if (tapeKeepSheet) host.tapeKeepSheet = tapeKeepSheet;
      if (hasVoiceInventory) {
        host.getWakeModelInventory = getWakeModelInventory;
        host.installWakeModel = installWakeModel;
        host.uninstallWakeModel = uninstallWakeModel;
        host.whisperModel = whisperModel;
      }
      if (packagedIdentity) host.workspaceIdentity = () => invoke('workspaceIdentity', {});
      if (linuxPackage) {
        host.workspaceFetch = request => invoke('workspaceFetch', request);
        host.openLinuxWorkspaceWindow = openLinuxWorkspaceWindow;
      }
      if (terminalHost) {
        host.vibeTerminalFocus = vibeTerminalFocus;
        host.readVibeDevLocalPreview = readVibeDevLocalPreview;
        host.readVibeDevPreviewFrame = readVibeDevPreviewFrame;
      }
      if (authRetirement) host.authRetirement = authRetirement;
      if (feedFirst) host.feedFirst = feedFirst;
      if (welcomeCandidate) host.openSetupWindow = () => invoke('openSetupWindow', {});
      if (welcomeCandidate) {
        host.focusBar = (context = {}) =>
          invoke('focusBar', context).then(reply => reply.ok === true);
        host.feedQuickStart = mode =>
          invoke('feedQuickStart', {mode}).then(reply => reply.ok === true);
        host.feedOpenDraft = (text, mode = 'do') =>
          invoke('feedOpenDraft', {text, mode}).then(reply => reply.ok === true);
        // Its presence explicitly admits mode-aware drafts. Older hosts have
        // only the one-argument Do path and must refuse a Teach handoff.
        host.feedOpenDraftWithMode = (text, mode) =>
          invoke('feedOpenDraft', {text, mode}).then(reply => reply.ok === true);
        host.feedComposeRequest = () =>
          invoke('feedComposeRequest', {}).then(reply => reply.ok === true);
      }
      if (welcomeCandidate || workspaceCandidate) {
        host.openLoomRoom = (session, thread) => {
          const args = {};
          if (typeof session === 'string' && session) args.session = session;
          if (typeof thread === 'string' && thread) args.thread = thread;
          return invoke('openLoomRoom', args).then(reply => reply.ok === true);
        };
        host.feedReplyConversation = sessionId =>
          invoke('feedReplyConversation', {sessionId}).then(reply => reply.ok === true);
        host.feedOpenComposerMode = mode =>
          invoke('feedOpenComposerMode', {mode}).then(reply => reply.ok === true);
      }
      if (workspaceCandidate && globalThis.location.pathname === '/loom' &&
          globalThis.location.search === '?left-loom=1') {
        host.focusBar = (context = {}) =>
          invoke('focusBar', context).then(reply => reply.ok === true);
        host.loomSelectConversation = (kind, id) =>
          invoke('loomSelectConversation', {kind, id}).then(reply => reply.ok === true);
      }
      if (workspaceCandidate) {
        host.profileRecoveryAvailable = () => invoke('profileRecoveryAvailable', {});
        host.openProfileRecovery = () => invoke('openProfileRecovery', {});
        host.workspaceMetadataChanged = workspace =>
          invoke('workspaceMetadataChanged', {workspace});
        host.workspaceFetch = request => invoke('workspaceFetch', request);
        if (!linuxPackage) {
          host.workspaceShellUpdates = cursor =>
            invoke('workspaceShellUpdates', cursor ? {cursor} : {});
          host.workspaceShellClose = () => invoke('workspaceShellClose', {});
        }
        host.workspacePickTurnAttachment = (sessionId, turnId) =>
          invoke('workspacePickTurnAttachment', {sessionId, turnId});
        host.workspaceQueueTurn = request =>
          invoke('workspaceQueueTurn', request);
        if (!linuxPackage) {
          host.workspaceStopFeedRun = (taskId, executionId) =>
            invoke('workspaceStopFeedRun', {taskId, executionId}).then(reply => reply.ok === true);
          host.workspaceKeepFeedResult = (taskId, executionId) =>
            invoke('workspaceKeepFeedResult', {taskId, executionId}).then(reply => reply.ok === true);
          host.workspacePairedProductAvailable = () =>
            invoke('workspacePairedProductAvailable', {}).then(reply => reply.ok === true);
          host.workspacePairedProductOpen = () =>
            invoke('workspacePairedProductOpen', {}).then(reply => reply.ok === true);
          host.workspacePairedProductOpenForChat = () =>
            invoke('workspacePairedProductOpen', {chatWrite: true}).then(reply => reply.ok === true);
          host.workspacePairedProductPickAttachment = (sessionId, turnId) =>
            invoke('workspacePairedProductPickAttachment', {sessionId, turnId});
          host.workspacePairedProductSend = (sessionId, turnId, text, attachments) =>
            invoke('workspacePairedProductSend', {sessionId, turnId, text, attachments});
          host.workspacePairedProductStatus = () => invoke('workspacePairedProductStatus', {});
          host.workspacePairedProductCreateChat = () =>
            invoke('workspacePairedProductCreateChat', {});
          host.workspacePairedProductRead = (operation, input) =>
            invoke('workspacePairedProductRead', {operation, input});
          host.workspacePairedProductEvents = (selector, after) =>
            invoke('workspacePairedProductEvents', after === undefined ? {selector} : {selector, after});
        }
        host.sync = Object.freeze({
          async currentSet() {
            const reply = await invoke('workspaceSyncCurrentSet', {});
            return reply.ok ? reply.set : null;
          },
          async currentDevice() {
            const reply = await invoke('workspaceSyncCurrentSet', {});
            if (!reply.ok) throw new Error(reply.error);
            return reply.currentDevice ?? null;
          },
          async status(set) {
            const reply = await invoke('workspaceSyncStatus', {set});
            if (!reply.ok) throw new Error(reply.error);
            return reply;
          },
          setType: (set, type, on) => invoke('workspaceSyncSetType', {set, type, on}),
          setHistoryIntoMemory: (set, on) => invoke('workspaceSyncSetHistoryMemory', {set, on}),
          openTabs: set => invoke('workspaceSyncOpenTabs', {set}),
          async extensions(set) {
            const reply = await invoke('workspaceSyncExtensions', {set});
            if (!reply.ok) throw new Error(reply.error);
            return reply.items;
          },
          openStoreItem: (set, id) => invoke('workspaceSyncOpenStoreItem', {set, id}),
          showCode: set => invoke('workspaceSyncShowCode', {set}),
          openSet: set => invoke('workspaceSyncOpenSet', {set}),
          resetCode: set => invoke('workspaceSyncResetCode', {set}),
        });
        host.confirmWorkspaceSpend = confirmWorkspaceSpend;
        host.vibeOpenProject = (project, task) =>
          invoke('vibeOpenProject', task === undefined ? {project} : {project, task});
      }
      return Object.freeze(host);
    }
    if (dropLite) {
      return withStartup({
        dropLite: Object.freeze({
          setActive: args => invoke('dropLite.setActive', args),
          nextEvent: () => invoke('dropLite.nextEvent', {}),
          speak: args => invoke('dropLite.speak', args),
          stopSpeaking: () => invoke('dropLite.stopSpeaking', {}),
          spokenClaim: args => invoke('dropLite.spokenClaim', args),
          pageSnapshot: () => invoke('dropLite.pageSnapshot', {}),
          claimPageDropOrigin: captureId => invoke('dropLite.claimPageDropOrigin', {captureId}),
          frame: Object.freeze({
            set: args => invoke('dropLite.frame.set', args),
          }),
        }),
      });
    }
    if (linuxPackage) return withStartup({});
    async function openSettings(command, section) {
      const reply = await invoke(
          command, section === undefined ? {} : {section});
      if (!reply.ok) throw new Error(reply.error);
    }
    async function patchProgress(key, patch) {
      const scopedKey = {...key};
      const changes = {...patch};
      const current = await invoke('onboardingProgressGet', {key: scopedKey});
      if (!current.ok) {
        return current;
      }
      return invoke('onboardingProgressPatch', {
        key: scopedKey, patch: changes, expectedRevision: current.revision,
      });
    }

    return withStartup({
      settingsGet: () => invoke('settingsGet', {}),
      settingsSet: document => invoke('settingsSet', {document}),
      credentialStatus: () => invoke('credentialStatus', {}),
      credentialAuthorize: item => invoke('credentialAuthorize', {item}),
      onboardingProgressGet: key => invoke('onboardingProgressGet', {key}),
      onboardingProgressPatch: patchProgress,
      desktopConversationGet: key => invoke('desktopConversationGet', {key}),
      desktopConversationSelect: (key, sessionId, change) =>
          invoke('desktopConversationSelect', {key, sessionId, change}),
      androidAuthorityStatus: () => invoke('androidAuthorityStatus', {}),
      androidBootstrapStatus: () => invoke('androidBootstrapStatus', {}),
      androidBootstrapBegin: request => invoke('androidBootstrapBegin', request),
      androidBootstrapConfirm: request => invoke('androidBootstrapConfirm', request),
      androidEnrollmentBegin: request => invoke('androidEnrollmentBegin', request),
      androidEnrollmentCancel: request => invoke('androidEnrollmentCancel', request),
      androidEnrollmentTargets: request => invoke('androidEnrollmentTargets', request),
      androidProposalBegin: request => invoke('androidProposalBegin', request),
      androidProposalPending: request => invoke('androidProposalPending', request),
      androidProposalConfirm: request => invoke('androidProposalConfirm', request),
      androidRecoveryBegin: request => invoke('androidRecoveryBegin', request),
      androidRecoveryConfirm: request => invoke('androidRecoveryConfirm', request),
      macosPairingStatus: () => invoke('macosPairingStatus', {}),
      macosPairingBegin: () => invoke('macosPairingBegin', {}),
      macosPairingApprove: request => invoke('macosPairingApprove', request),
      macosPairingRevoke: () => invoke('macosPairingRevoke', {}),
      macosPairingReset: request => invoke('macosPairingReset', request),
      credentialFetch: request => invoke('credentialFetch', request),
      engineSignIn: credentials => invoke('engineSignIn', credentials),
      getSelectedEngineState: () => invoke('getSelectedEngineState', {}),
      getEdgeClientStatus: () => invoke('getEdgeClientStatus', {}),
      enrollEdgeClient: () => invoke('enrollEdgeClient', {}),
      revokeEdgeClient: () => invoke('revokeEdgeClient', {}),
      retryEdgeClient: () => invoke('retryEdgeClient', {}),
      setEdgeBrowserControl: allowed => invoke('setEdgeBrowserControl', {allowed}),
      setTutorAudioFocus: active => invoke('setTutorAudioFocus', {active}),
      setShortcutRecording: recording =>
          invoke('setShortcutRecording', {recording}),
      getHotkeyMapping: () => invoke('getHotkeyMapping', {}),
      runVoiceRecordingTest: () => invoke('runVoiceRecordingTest', {}),
      openDrawOverlay: () => invoke('openDrawOverlay', {}),
      openSharedSettings: section => openSettings('openSharedSettings', section),
      openThisMacSettings: section => openSettings('openThisMacSettings', section),
    });
  }
)js";

// Feed-first defines window.magicanHost before this reply, ReadOnly, so a
// second DefineOwnProperty cannot replace it. Copy the settings or drop-lite
// methods onto that object and freeze it. The feed-first keys are already
// there; this copy refreshes them from the browser's Admit result, except
// the welcome focusBar, which the frozen host's native binding keeps.
bool CopyOntoExistingHost(v8::Local<v8::Context> context,
                          v8::Local<v8::Object> from,
                          v8::Local<v8::Object> to,
                          bool preserve_native_focus_bar) {
  v8::Isolate* isolate = v8::Isolate::GetCurrent();
  v8::Local<v8::Array> names;
  if (!from->GetOwnPropertyNames(context).ToLocal(&names)) {
    return false;
  }
  for (uint32_t i = 0; i < names->Length(); ++i) {
    v8::Local<v8::Value> key;
    v8::Local<v8::Value> value;
    if (!names->Get(context, i).ToLocal(&key) ||
        !from->Get(context, key).ToLocal(&value)) {
      return false;
    }
    if (preserve_native_focus_bar &&
        key->StrictEquals(gin::StringToV8(isolate, "focusBar"))) {
      // AU1.shell.F7: the frozen feed-first host already carries the native
      // focusBar, which admits the whole floor-focus family (feed and chat).
      // This copy's focusBar re-enters through the Settings document stamp,
      // which the same-document Feed-to-chat move never restamps, so copying
      // it would shadow the native binding and the call would be refused
      // before dispatch. Keep the native one when it is already there.
      v8::Local<v8::Value> existing;
      if (to->Get(context, key).ToLocal(&existing) &&
          existing->IsFunction()) {
        continue;
      }
    }
    if (!to->Set(context, key, value).FromMaybe(false)) {
      return false;
    }
  }
  return to->SetIntegrityLevel(context, v8::IntegrityLevel::kFrozen)
      .FromMaybe(false);
}

}  // namespace

SettingsBindings::SettingsBindings(content::RenderFrame* frame)
    : RenderFrameObserver(frame) {}

SettingsBindings::~SettingsBindings() = default;

void SettingsBindings::DidCreateScriptContext(v8::Local<v8::Context> context,
                                              int32_t world_id) {
  if (world_id != 0 || !render_frame()->IsMainFrame()) {
    return;
  }
  const GURL url(render_frame()->GetWebFrame()->GetDocument().Url());
#if BUILDFLAG(IS_MAC)
  const auto path = url.path();
  const bool server_candidate =
      (url.SchemeIsHTTPOrHTTPS() || chrome::IsPackagedMagicanUiUrl(url)) &&
      (path == "/settings" || path == "/settings/" || path == "/hud" ||
       path == "/hud/" || path == "/login" || path == "/login/");
  const bool setup_candidate =
      url.SchemeIs("chrome") && path == "/" &&
      (url.host() == "magican-setup" || url.host() == "magican-run");
  // Even with Workspaces disabled, packaged tabs need native proof that
  // they are Personal. Install separately gates the Workspace commands.
  const bool packaged_identity_candidate = chrome::IsPackagedMagicanUiUrl(url);
  if (!server_candidate && !setup_candidate && !packaged_identity_candidate &&
      !chrome::IsMagicanDropBridgeUrl(url)) {
    return;
  }
#else
  if (!chrome::IsPackagedMagicanUiUrl(url) &&
      !chrome::IsMagicanDropBridgeUrl(url) && !IsLinuxStudioTerminalUrl(url)) {
    return;
  }
#endif
  // This renderer-side candidate filter is only an optimization. The browser
  // owns the admitted document, path, origin and profile.
  weak_factory_.InvalidateWeakPtrs();
  remote_.reset();
  context_.Reset(v8::Isolate::GetCurrent(), context);
  installed_ = false;
  Probe();
}

void SettingsBindings::DidFinishLoad() {
  // Recheck once after load if a commit-time probe arrived before admission.
  if (!installed_ && !context_.IsEmpty()) {
    Probe();
  }
}

void SettingsBindings::Probe() {
  if (!remote_.is_bound() || !remote_.is_connected()) {
    remote_.reset();
    render_frame()->GetBrowserInterfaceBroker().GetInterface(
        remote_.BindNewPipeAndPassReceiver());
  }
  remote_->Probe(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
      base::BindOnce(&SettingsBindings::Install, weak_factory_.GetWeakPtr()),
      false, false, false, false, false));
}

void SettingsBindings::WillReleaseScriptContext(v8::Local<v8::Context> context,
                                                int32_t world_id) {
  if (world_id == 0 && !context_.IsEmpty() &&
      context_.Get(v8::Isolate::GetCurrent()) == context) {
    weak_factory_.InvalidateWeakPtrs();
    remote_.reset();
    context_.Reset();
  }
}

void SettingsBindings::OnDestruct() {
  delete this;
}

void SettingsBindings::Install(bool settings_admitted,
                               bool wake_inventory_admitted,
                               bool workspace_identity_only,
                               bool panel_search,
                               bool hosted_workspace_product) {
  if ((!settings_admitted && !wake_inventory_admitted) || installed_ ||
      context_.IsEmpty()) {
    return;
  }
  v8::Isolate* isolate =
      render_frame()->GetWebFrame()->GetAgentGroupScheduler()->Isolate();
  v8::HandleScope handles(isolate);
  const auto context = context_.Get(isolate);
  // Mojo delivers this outside V8. Blink's scoped microtask policy rejects
  // Script::Run unless a MicrotasksScope is already active.
  v8::MicrotasksScope microtasks_scope(
      context, v8::MicrotasksScope::kDoNotRunMicrotasks);
  v8::Context::Scope entered(context);
  v8::TryCatch try_catch(isolate);
  v8::Local<v8::Function> native;
  if (!gin::CreateFunctionTemplate(
           isolate, base::BindRepeating(&SettingsBindings::Invoke,
                                        weak_factory_.GetWeakPtr()))
           ->GetFunction(context)
           .ToLocal(&native)) {
    return;
  }
  v8::Local<v8::Script> script;
  v8::Local<v8::Value> factory;
  if (!v8::Script::Compile(context, gin::StringToV8(isolate, kCreateBridge))
           .ToLocal(&script) ||
      !script->Run(context).ToLocal(&factory) || !factory->IsFunction()) {
    return;
  }
  v8::Local<v8::Value> feed_first = v8::Null(isolate);
  v8::Local<v8::Value> auth_retirement = v8::Null(isolate);
  if (FeedFirstBindings* feed = FeedFirstBindings::From(render_frame())) {
    feed->CopyHostValues(context, &feed_first, &auth_retirement);
  }
#if BUILDFLAG(IS_MAC)
  const GURL url(render_frame()->GetWebFrame()->GetDocument().Url());
  const bool drop_only = chrome::IsMagicanDropBridgeUrl(url);
  const bool welcome_resume_only = chrome::IsPackagedWelcomeResumeUrl(url);
  const bool welcome_candidate =
      chrome::IsPackagedMagicanUiUrl(url) && chrome::IsMagicanFeedPath(url);
  const bool packaged_identity = chrome::IsPackagedMagicanUiUrl(url);
  const bool workspace_menu =
      chrome::IsPackagedMagicanUiUrl(url) && url.path() == "/workspace-menu";
  const bool workspace_candidate =
      base::FeatureList::IsEnabled(chrome::features::kMagicanWorkspaces) &&
      chrome::IsPackagedMagicanUiUrl(url);
  const bool terminal_host =
      base::FeatureList::IsEnabled(chrome::features::kMagicanVibeDevTerminalKeys) &&
      chrome::IsPackagedMagicanUiUrl(url);
  const bool terminal_only =
      terminal_host && url.path() == "/vibe" && !workspace_candidate;
  const bool linux_package = false;
  const bool has_voice_inventory =
      wake_inventory_admitted ||
      (!workspace_identity_only && !hosted_workspace_product &&
       (workspace_candidate ||
        (packaged_identity &&
         (url.path() == "/settings" || url.path() == "/settings/"))));
#else
  const GURL url(render_frame()->GetWebFrame()->GetDocument().Url());
  // Linux's packaged Workspace reads use their own native command gate.
  const bool linux_package = chrome::IsPackagedMagicanUiUrl(url);
  const bool drop_only = chrome::IsMagicanDropBridgeUrl(url);
  const bool workspace_candidate = false;
  const bool workspace_menu = false;
  const bool welcome_candidate = false;
  const bool welcome_resume_only = false;
  const bool terminal_host = IsLinuxStudioTerminalUrl(
      GURL(render_frame()->GetWebFrame()->GetDocument().Url()));
  const bool terminal_only = terminal_host;
  const bool has_voice_inventory = false;
  const bool packaged_identity = linux_package;
#endif
  const bool voice_only = !settings_admitted && wake_inventory_admitted;
  std::array<v8::Local<v8::Value>, 17> args = {
      native,
      v8::Boolean::New(isolate, drop_only),
      feed_first,
      auth_retirement,
      v8::Boolean::New(isolate, workspace_candidate),
      v8::Boolean::New(isolate, workspace_menu),
      v8::Boolean::New(isolate, welcome_candidate),
      v8::Boolean::New(isolate, welcome_resume_only),
      v8::Boolean::New(isolate, terminal_host),
      v8::Boolean::New(isolate, terminal_only),
      v8::Boolean::New(isolate, voice_only),
      v8::Boolean::New(isolate, has_voice_inventory),
      v8::Boolean::New(isolate, workspace_identity_only),
      v8::Boolean::New(isolate, panel_search),
      v8::Boolean::New(isolate, packaged_identity),
      v8::Boolean::New(isolate, linux_package),
      v8::Boolean::New(isolate, hosted_workspace_product)};
  v8::Local<v8::Value> bridge;
  if (!factory.As<v8::Function>()
           ->Call(context, v8::Undefined(isolate), args.size(), args.data())
           .ToLocal(&bridge) ||
      !bridge->IsObject()) {
    return;
  }
  v8::Local<v8::Value> existing;
  if (context->Global()
          ->Get(context, gin::StringToV8(isolate, "magicanHost"))
          .ToLocal(&existing) &&
      existing->IsObject()) {
    if (!CopyOntoExistingHost(
            context, bridge.As<v8::Object>(), existing.As<v8::Object>(),
            /*preserve_native_focus_bar=*/welcome_candidate)) {
      return;
    }
  } else if (!context->Global()
                  ->DefineOwnProperty(
                      context, gin::StringToV8(isolate, "magicanHost"), bridge,
                      static_cast<v8::PropertyAttribute>(v8::ReadOnly |
                                                         v8::DontDelete))
                  .FromMaybe(false)) {
    return;
  }
  installed_ = true;
  render_frame()->ExecuteJavaScript(
      u"window.dispatchEvent(new Event('magicanhostready'));");
}

void SettingsBindings::Invoke(gin::Arguments* arguments) {
  v8::Isolate* isolate = arguments->isolate();
  const auto context = isolate->GetCurrentContext();
  if (context_.IsEmpty() || context_.Get(isolate) != context) {
    return;
  }
  v8::Local<v8::Promise::Resolver> resolver;
  if (!v8::Promise::Resolver::New(context).ToLocal(&resolver)) {
    return;
  }
  arguments->Return(resolver->GetPromise());
  v8::Global<v8::Promise::Resolver> pending(isolate, resolver);
  std::string command;
  v8::Local<v8::Value> value;
  v8::Local<v8::String> json;
  v8::TryCatch try_catch(isolate);
  if (!arguments->GetNext(&command) || command.size() > 64 ||
      !arguments->GetNext(&value) || !remote_.is_connected() ||
      !v8::JSON::Stringify(context, value).ToLocal(&json) ||
      static_cast<size_t>(json->Length()) > kMaxArguments) {
    Reply(std::move(pending), kUnavailable);
    return;
  }
  const std::string serialized = gin::V8ToString(isolate, json);
  if (serialized.size() > kMaxArguments) {
    Reply(std::move(pending), kUnavailable);
    return;
  }
  remote_->Invoke(
      command, serialized,
      mojo::WrapCallbackWithDefaultInvokeIfNotRun(
          base::BindOnce(&SettingsBindings::Reply, weak_factory_.GetWeakPtr(),
                         std::move(pending)),
          std::string(kUnavailable)));
}

void SettingsBindings::Reply(v8::Global<v8::Promise::Resolver> resolver,
                             const std::string& json) {
  if (context_.IsEmpty()) {
    return;
  }
  v8::Isolate* isolate =
      render_frame()->GetWebFrame()->GetAgentGroupScheduler()->Isolate();
  v8::HandleScope handles(isolate);
  const auto context = context_.Get(isolate);
  // Resolving the page promise queues a reaction. Run it before returning
  // to the Mojo watcher, or the caller waits forever.
  v8::MicrotasksScope microtasks_scope(context,
                                       v8::MicrotasksScope::kRunMicrotasks);
  v8::Context::Scope entered(context);
  v8::Local<v8::Value> response;
  if (v8::JSON::Parse(context, gin::StringToV8(isolate, json))
          .ToLocal(&response)) {
    (void)resolver.Get(isolate)->Resolve(context, response);
  }
}

}  // namespace magican
