// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/supervisor.h"

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <stdint.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <deque>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "base/apple/bundle_locations.h"
#include "base/apple/foundation_util.h"
#include "base/base64.h"
#include "base/command_line.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/memory/ref_counted.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/path_service.h"
#include "base/posix/eintr_wrapper.h"
#include "base/process/process.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/sys_string_conversions.h"
#include "base/synchronization/lock.h"
#include "base/synchronization/waitable_event.h"
#include "base/task/bind_post_task.h"
#include "base/task/thread_pool.h"
#include "base/threading/platform_thread.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/uuid.h"
#include "chrome/browser/magican/common/headless_gate.h"
#include "chrome/browser/magican/common/private_run_dir.h"
#include "chrome/browser/magican/desktop_retire/retire_files.h"
#include "chrome/browser/magican/helpers/assist_generate.h"
#include "chrome/browser/magican/helpers/assist_target.h"
#include "chrome/browser/magican/helpers/capture_upload.h"
#include "chrome/browser/magican/helpers/checkpoint_capture_stage.h"
#include "chrome/browser/magican/helpers/desktop_duties.h"
#include "chrome/browser/magican/helpers/helper_appearance.h"
#include "chrome/browser/magican/helpers/helper_permissions.h"
#include "chrome/browser/magican/helpers/host_speech_bridge.h"
#include "chrome/browser/magican/helpers/socket.h"
#include "chrome/browser/magican/helpers/voice_checkpoint.h"
#include "chrome/browser/magican/helpers/voice_gesture_mac.h"
#include "chrome/browser/magican/helpers/wire.h"
#include "chrome/browser/magican/host/token_files.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "chrome/common/chrome_paths.h"
#include "content/public/common/content_switches.h"
#include "ui/base/accelerators/command.h"
#include "ui/base/accelerators/global_accelerator_listener/global_accelerator_listener.h"

namespace magican::helpers {

namespace {

constexpr base::TimeDelta kLaunchTimeout = base::Seconds(10);
constexpr base::TimeDelta kPingInterval = base::Seconds(10);
constexpr base::TimeDelta kPingTimeout = base::Seconds(3);
constexpr base::TimeDelta kEngineScopeInterval = base::Seconds(1);
constexpr base::TimeDelta kStableRun = base::Seconds(30);
constexpr base::TimeDelta kInitialBackoff = base::Seconds(1);
constexpr base::TimeDelta kMaxBackoff = base::Seconds(30);
constexpr base::TimeDelta kRecordingTestTimeout = base::Seconds(8);

Supervisor* g_ui_supervisor = nullptr;

struct ComposerShortcutState {
  Supervisor::ComposerShortcutObserver observer;
  std::optional<ui::Accelerator> accelerator =
      ui::Accelerator(ui::VKEY_SPACE, ui::EF_ALT_DOWN);
  bool recording = false;
};

ComposerShortcutState& GetComposerShortcutState() {
  static base::NoDestructor<ComposerShortcutState> state;
  return *state;
}

void PublishComposerShortcut(std::optional<ui::Accelerator> accelerator,
                             bool recording) {
  auto& state = GetComposerShortcutState();
  if (state.accelerator == accelerator && state.recording == recording) {
    return;
  }
  state.accelerator = accelerator;
  state.recording = recording;
  if (state.observer) {
    state.observer.Run(state.accelerator, state.recording);
  }
}

struct VoiceChordsState {
  Supervisor::VoiceChordsObserver observer;
  std::optional<ui::Accelerator> voice_note;
  std::optional<ui::Accelerator> live_ptt;
};

VoiceChordsState& GetVoiceChordsState() {
  static base::NoDestructor<VoiceChordsState> state;
  return *state;
}

void PublishVoiceChords(std::optional<ui::Accelerator> voice_note,
                        std::optional<ui::Accelerator> live_ptt) {
  auto& state = GetVoiceChordsState();
  if (state.voice_note == voice_note && state.live_ptt == live_ptt) {
    return;
  }
  state.voice_note = voice_note;
  state.live_ptt = live_ptt;
  if (state.observer) {
    state.observer.Run(state.voice_note, state.live_ptt);
  }
}

constexpr base::TimeDelta kStopGrace = base::Milliseconds(750);
constexpr base::TimeDelta kLaunchPoll = base::Milliseconds(100);

void OpenLocalAssist(AssistOpen open) {
  if (open == AssistOpen::kComposerVoice) {
    ToggleDesktopComposerVoice();
  } else {
    PostLocalAssist();
  }
}

void WaitForDeath(NSRunningApplication* app) {
  if (!app || app.isTerminated || app.processIdentifier <= 0) {
    return;
  }
  // Use Launch Services' identity-bearing object to signal. The kernel
  // process wait works even if the browser UI run loop is shutting down.
  base::Process process = base::Process::Open(app.processIdentifier);
  [app forceTerminate];
  while (!app.isTerminated &&
         !process.WaitForExitWithTimeout(base::Seconds(1), nullptr)) {
    base::PlatformThread::Sleep(kLaunchPoll);
  }
}

class LaunchState : public base::RefCountedThreadSafe<LaunchState> {
 public:
  explicit LaunchState(base::ScopedFD owner) : owner_(std::move(owner)) {}

  bool CanLaunch() {
    base::AutoLock lock(lock_);
    return !stopped_;
  }

  void Complete(NSRunningApplication* app) {
    {
      base::AutoLock lock(lock_);
      if (!stopped_) {
        app_ = app;
        completed_.Signal();
        return;
      }
    }
    // The worker timed out or quit while Launch Services was still working.
    // Keep this attempt's lock until the exact returned app has exited.
    const auto state = base::WrapRefCounted(this);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
      @autoreleasepool {
        state->Reap(app);
      }
    });
  }

  NSRunningApplication* WaitForApp(int control_fd, base::TimeTicks deadline) {
    while (!ControlClosed(control_fd)) {
      const auto remaining = deadline - base::TimeTicks::Now();
      if (!remaining.is_positive()) {
        break;
      }
      if (completed_.TimedWait(std::min(remaining, kLaunchPoll))) {
        base::AutoLock lock(lock_);
        return app_;
      }
    }
    return nil;
  }

  void Stop() {
    NSRunningApplication* app = nil;
    {
      base::AutoLock lock(lock_);
      stopped_ = true;
      app = app_;
      app_ = nil;
    }
    Reap(app);
  }

  int owner_fd() const { return owner_.get(); }

 private:
  friend class base::RefCountedThreadSafe<LaunchState>;
  ~LaunchState() = default;

  void Reap(NSRunningApplication* app) { WaitForDeath(app); }

  const base::ScopedFD owner_;
  base::Lock lock_;
  NSRunningApplication* __strong app_ GUARDED_BY(lock_) = nil;
  bool stopped_ GUARDED_BY(lock_) = false;
  base::WaitableEvent completed_;
};

void DispatchEvent(const Message& message,
                   VoiceCheckpoint* voice = nullptr,
                   CaptureUpload* capture = nullptr) {
  if (capture && (message.name == "hud.capture.chunk" ||
                  message.name == "screen.capture.chunk")) {
    capture->OnChunk(message.payload, message.name == "screen.capture.chunk");
    return;
  }
  if (capture && message.name == "screen.capture.selected") {
    capture->OnRegionSelected(message.payload);
    return;
  }
  if (capture && message.name == "screen.capture.failed") {
    capture->OnScreenCaptureFailure(message.payload);
    return;
  }
  if (message.name == kAssistGenerate || message.name == kAssistDismiss) {
    DispatchDesktopAssistEvent(message,
                               base::BindOnce(&RunBrowserAssistGenerate));
    return;
  }
  if (message.name == kAssistProbeEvent) {
    DispatchDesktopAssistProbe(message.payload);
    return;
  }
  if (message.name == kAssistCatalogEvent) {
    DispatchDesktopAssistCatalog(message.payload);
    return;
  }
  if (message.name == kAssistDataEvent) {
    DispatchDesktopAssistData(message.payload);
    return;
  }
  if (message.name == kAssistConfigEvent) {
    DispatchDesktopAssistConfig(message.payload);
    return;
  }
  if (message.name == "desktop.composer.open") {
    DispatchDesktopComposerVoice(message.payload);
    return;
  }
  if (message.name == "desktop.shell.request") {
    DispatchDesktopShellRequest(message.payload);
    return;
  }
  if (message.name == "desktop.notch.badge") {
    DispatchNotchCompletionBadge(message.payload);
    return;
  }
  if (message.name == "desktop.notch.read") {
    DispatchNotchEngineRead(message.payload);
    return;
  }
  if (message.name == "helper.permissions") {
    UpdateHelperPermissions(message.payload);
    if (voice) {
      if (const auto* microphone = message.payload.FindString("microphone")) {
        voice->OnMicrophoneStatus(*microphone);
      }
    }
    return;
  }
  if (voice && message.name.starts_with("voice.")) {
    voice->OnEvent(message);
    return;
  }
  if (message.name == "surface.state") {
    const std::string* label = message.payload.FindString("label");
    const std::string* state = message.payload.FindString("state");
    if (label && state && message.payload.FindString("lease")) {
      VLOG(1) << "Magican desktop helper surface " << *label << ": " << *state;
    }
  }
  // Future event names do not invalidate the authenticated session.
}

std::optional<Message> ReceiveReply(Channel& channel,
                                    int id,
                                    base::TimeTicks deadline,
                                    VoiceCheckpoint* voice = nullptr,
                                    CaptureUpload* capture = nullptr) {
  while (base::TimeTicks::Now() < deadline) {
    auto frame = channel.Receive(deadline);
    if (!frame) {
      break;
    }
    if (frame->kind == Message::Kind::kEvent) {
      DispatchEvent(*frame, voice, capture);
      continue;
    }
    if (frame->id == id && (frame->kind == Message::Kind::kResult ||
                            frame->kind == Message::Kind::kError)) {
      return frame;
    }
    break;
  }
  return std::nullopt;
}

bool EmptyResult(const std::optional<Message>& reply) {
  return reply && reply->kind == Message::Kind::kResult &&
         reply->payload.empty();
}

enum class EngineScopeState { kCurrent, kChecking, kRevoked };

bool NotificationsEnabled() {
  const auto document = settings::ReadConfigFile(
      settings::ConfigPathForHome(base::GetHomeDir(), "macos"));
  return document &&
         settings::ReadNotificationsEnabled(*document).value_or(false);
}

bool OwnsProductionNotch() {
  return host::HostGatewayServing() &&
         host::BrowserOwnsHostGateway(host::ResolveGatewayRuntimeRoot());
}

// Ordinary launch. The checkpoint switches do not call this.
// host_gateway.enabled defaults to on when the field is absent, including a
// missing magician.toml. False and a value that is not a boolean stay off.
// `unreadable` is an IO failure. The live attempt keeps its last decision.
struct PreferenceActivation {
  bool unreadable = false;
  bool settings_allow = false;
  bool production = false;
  std::optional<bool> orb_enabled;
};

bool HostGatewaySettingAllows(std::string_view document) {
  return settings::ReadHostGatewayEnabled(document).value_or(false);
}

bool ContentsNameBrowser(const std::optional<std::string>& contents) {
  return contents.has_value() &&
         base::TrimWhitespaceASCII(*contents, base::TRIM_ALL) == "browser";
}

// Retirement writes these. The host-gateway file uses the same reader Assist
// uses. Another marker counts only when its folder exists, and then it must
// read browser. An unavailable host-gateway file stays off.
bool OwnerMarkersNameBrowser() {
  const base::FilePath home = runtime::HomeDirectory();
  if (home.empty()) {
    return false;
  }
  const base::FilePath root = host::ResolveGatewayRuntimeRoot();
  if (!host::BrowserOwnsHostGateway(root)) {
    return false;
  }
  const auto run = GetPrivateRunDirectory();
  if (!run.has_value()) {
    return false;
  }
  const base::FilePath app_data = desktop_retire::DesktopAppDataDirectory(home);
  for (const desktop_retire::OwnerMarker marker :
       desktop_retire::kAllOwnerMarkers) {
    if (marker == desktop_retire::OwnerMarker::kHostGateway) {
      continue;
    }
    const desktop_retire::MarkerState state =
        desktop_retire::ReadOwnerMarker(marker, *run, root, app_data);
    if (!state.location_available) {
      continue;
    }
    if (!ContentsNameBrowser(state.contents)) {
      return false;
    }
  }
  return true;
}

PreferenceActivation ReadPreferenceActivation() {
  PreferenceActivation gate;
  const base::FilePath path =
      settings::ConfigPathForHome(base::GetHomeDir(), "macos");
  if (path.empty()) {
    gate.unreadable = true;
    return gate;
  }
  const auto document = settings::ReadConfigFile(path);
  if (!document.has_value()) {
    gate.unreadable = true;
    return gate;
  }
  if (!HostGatewaySettingAllows(*document)) {
    return gate;
  }
  gate.settings_allow = true;
  gate.production = OwnerMarkersNameBrowser();
  if (auto voice = settings::ReadVoiceSettings(*document)) {
    gate.orb_enabled = voice->orb_enabled;
  }
  return gate;
}

bool Supervise(Channel& channel,
               int control_fd,
               NSRunningApplication* app,
               base::DictValue checkpoint_surface,
               std::string voice_duty,
               std::string wake_phrase,
               scoped_refptr<GestureQueue> gestures,
               scoped_refptr<WakeRecovery> wake_recovery,
               bool desktop_duties,
               bool share_foreground,
               scoped_refptr<VoicePowerPolicy> power_policy,
               scoped_refptr<VoiceUiBridge> ui,
               scoped_refptr<HostSpeechWake> speech_wake) {
  auto deadline = base::TimeTicks::Now() + kHandshakeTimeout;
  if (!channel.Send({Message::Kind::kRequest, 1, "hello", {}}, deadline) ||
      !EmptyResult(ReceiveReply(channel, 1, deadline))) {
    return false;
  }
  auto ready = channel.Receive(deadline);
  if (!ready || ready->kind != Message::Kind::kEvent ||
      ready->name != "ready" || !ready->payload.empty()) {
    return false;
  }

  VLOG(1) << "Magican desktop helper is ready";
  const auto started = base::TimeTicks::Now();
  const auto gateway_generation = host::HostGatewayServingGeneration();
  // The duty switch stays the developer path and does not read markers.
  // Production is the ordinary launch: markers read browser and the gateway
  // setting allows it. The notch window stays the narrower path when
  // production is off, the gateway is serving, and the setting allows it.
  const PreferenceActivation activation = share_foreground && !desktop_duties
                                              ? ReadPreferenceActivation()
                                              : PreferenceActivation();
  const bool production = activation.production;
  const bool notch_only = share_foreground && !desktop_duties && !production &&
                          activation.settings_allow &&
                          gateway_generation != 0 && OwnsProductionNotch();
  const bool production_orb =
      production && gateway_generation != 0 && OwnsProductionNotch();
  const bool publish_duties = desktop_duties || production;
  const bool notch_window = notch_only || production_orb;
  if (notch_window) {
    checkpoint_surface.Set("label", "magician-notch-orb");
    checkpoint_surface.Set("lease",
                           base::Uuid::GenerateRandomV4().AsLowercaseString());
    checkpoint_surface.Set("attention_only",
                           !activation.orb_enabled.value_or(false));
  }
  int id = 2;
  const auto* label = checkpoint_surface.FindString("label");
  const std::string surface_label = label ? *label : std::string();
  const auto* lease_value = checkpoint_surface.FindString("lease");
  const std::string lease = lease_value ? *lease_value : std::string();
  const std::string orb_lease =
      surface_label == "magician-notch-orb" ? lease : std::string();
  std::string notify_lease;
  if (surface_label == "notify-overlay") {
    notify_lease = lease;
  } else if (desktop_duties || notch_window) {
    notify_lease = base::Uuid::GenerateRandomV4().AsLowercaseString();
  }
  if (!orb_lease.empty()) {
    if (const auto document = settings::ReadConfigFile(
            settings::ConfigPathForHome(base::GetHomeDir(), "macos"))) {
      if (const auto dock = settings::ReadOrbDockY(*document)) {
        checkpoint_surface.Set("dock_y", *dock);
      }
    }
  }
  scoped_refptr<DesktopDutyQueue> duty_queue;
  bool local_screen_capture_supported = false;
  if (publish_duties || notch_only) {
    deadline = base::TimeTicks::Now() + kPingTimeout;
    const auto result =
        channel.Send({Message::Kind::kRequest, id, "desktop.ready", {}},
                     deadline)
            ? ReceiveReply(channel, id, deadline)
            : std::nullopt;
    if (!result) {
      return false;
    }
    if (result->kind == Message::Kind::kResult) {
      local_screen_capture_supported =
          result->payload.FindBool("local_screen_capture").value_or(false);
      duty_queue = base::MakeRefCounted<DesktopDutyQueue>(
          orb_lease, notify_lease,
          surface_label == "overlay" ? lease : std::string());
    }
    ++id;
  }
  if (notch_window && !duty_queue) {
    checkpoint_surface.clear();
  }
  const auto engine_scope =
      duty_queue ? BindHelperEngineScope() : base::RepeatingCallback<bool()>();
  using EngineScopeStatus = base::RefCountedData<std::atomic<EngineScopeState>>;
  const auto engine_scope_status =
      engine_scope ? base::MakeRefCounted<EngineScopeStatus>(
                         std::in_place, EngineScopeState::kCurrent)
                   : nullptr;
  auto next_scope_check = base::TimeTicks::Now() + kEngineScopeInterval;
  auto stage = publish_duties && duty_queue ? GetScreenCaptureStager()
                                            : ScreenCaptureStager();
  if (!stage && publish_duties && duty_queue) {
    stage = MakeConfiguredCaptureStager();
  }
  const auto screen_action = publish_duties && duty_queue
                                 ? MakeConfiguredScreenActionRunner()
                                 : ScreenActionRunner();
  if (duty_queue) {
    const auto notch_root =
        notch_window ? host::ResolveGatewayRuntimeRoot() : base::FilePath();
    duty_queue->SetNotchEngineReader(MakeConfiguredNotchEngineReader());
    duty_queue->SetNotchAuthority(
        base::BindRepeating(
            [](base::RepeatingCallback<bool()> scope, bool check_owner,
               const base::FilePath& root) {
              return scope && scope.Run() &&
                     (!check_owner ||
                      (host::ResolveGatewayRuntimeRoot() == root &&
                       host::BrowserOwnsHostGateway(root)));
            },
            engine_scope, notch_window, notch_root),
        notch_window
            ? base::BindRepeating(
                  [](uint64_t admitted) {
                    return host::HostGatewayServingGeneration() == admitted;
                  },
                  gateway_generation)
            : base::RepeatingCallback<bool()>(),
        notch_window
            ? base::BindRepeating(&PinConfiguredNotchDelivery, notch_root)
            : PinNotchDeliveryFence());
  }
  const std::string screen_hud_lease =
      duty_queue ? std::string(duty_queue->HudLease()) : std::string();
  const std::string capture_lease = stage ? screen_hud_lease : std::string();
  if (screen_action) {
    duty_queue->EnableScreenActions(
        screen_hud_lease, base::Uuid::GenerateRandomV4().AsLowercaseString());
  }
  if (!capture_lease.empty() && surface_label == "overlay") {
    checkpoint_surface.Set("capture", true);
  }
  CaptureUpload capture(
      duty_queue, std::move(stage), capture_lease,
      base::ThreadPool::CreateTaskRunner(
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN}));
  bool connected = true;
  bool notch_surface_ready = false;
  std::optional<bool> notified_preference;
  // The Orb document reads get_app_theme as soon as surface.acquire starts
  // it. Fill the helper cache before that acquire. Later publishes carry a
  // newer revision and are sent on the live channel, not through the duty
  // queue.
  int appearance_applied = 0;
  if (RememberedHelperAppearanceRevision() > appearance_applied) {
    if (auto appearance = RememberedHelperAppearance()) {
      const std::optional<int> revision = appearance->FindInt("revision");
      if (revision && *revision > appearance_applied) {
        deadline = base::TimeTicks::Now() + kPingTimeout;
        auto result = channel.Send({Message::Kind::kRequest, id,
                                    "helper.appearance", std::move(*appearance)},
                                   deadline)
                          ? ReceiveReply(channel, id, deadline)
                          : std::nullopt;
        ++id;
        if (!result) {
          connected = false;
        } else {
          appearance_applied = *revision;
        }
      }
    }
  }
  if (connected && !checkpoint_surface.empty()) {
    if (surface_label == "notify-overlay") {
      notified_preference = NotificationsEnabled();
      checkpoint_surface.Set("notifications_enabled", *notified_preference);
    }
    deadline = base::TimeTicks::Now() + kPingTimeout;
    auto result = channel.Send({Message::Kind::kRequest, id, "surface.acquire",
                                std::move(checkpoint_surface)},
                               deadline)
                      ? ReceiveReply(channel, id, deadline)
                      : std::nullopt;
    connected = result.has_value();
    notch_surface_ready = result && result->kind == Message::Kind::kResult;
    if (result && result->kind == Message::Kind::kError) {
      const std::string* code = result->payload.FindString("code");
      LOG(WARNING) << "Magican desktop checkpoint window refused: "
                   << (code ? *code : "invalid_reply");
    }
    ++id;
  }

  // The hidden notification producer has its own lease and remains available
  // when the Orb is disabled or the active auxiliary surface is the HUD.
  // Duties without an acquired orb do not acquire it. The developer switch
  // keeps its existing acquire, including an empty checkpoint surface.
  if (connected && duty_queue && surface_label != "notify-overlay" &&
      (desktop_duties || !orb_lease.empty())) {
    deadline = base::TimeTicks::Now() + kPingTimeout;
    notified_preference = NotificationsEnabled();
    auto notify = base::DictValue()
                      .Set("label", "notify-overlay")
                      .Set("lease", notify_lease)
                      .Set("notifications_enabled", *notified_preference)
                      .Set("hidden", true);
    const auto result = channel.Send({Message::Kind::kRequest, id,
                                      "surface.acquire", std::move(notify)},
                                     deadline)
                            ? ReceiveReply(channel, id, deadline)
                            : std::nullopt;
    connected = result.has_value();
    if (!result || result->kind != Message::Kind::kResult) {
      notified_preference.reset();
      notch_surface_ready = false;
    }
    ++id;
  }

  base::ScopedClosureRunner disconnect_notch;
  if (notch_only && duty_queue) {
    connected = connected && notch_surface_ready;
    if (connected) {
      PublishNotchDutyQueue(duty_queue);
      disconnect_notch.ReplaceClosure(base::BindOnce(
          [](scoped_refptr<DesktopDutyQueue> queue) {
            queue->Disconnect();
            PublishNotchDutyQueue(nullptr);
          },
          duty_queue));
    }
  }

  // A preference launch keeps the saved duty only while production is on.
  // Tauri coexistence leaves the foreground dictation worker and acquires
  // nothing. The developer switches pass their duty through unchanged.
  if (share_foreground && !desktop_duties && !production) {
    voice_duty.clear();
    wake_phrase.clear();
  }
  const bool has_voice_duty = !voice_duty.empty();
  VoiceCheckpoint voice(std::move(voice_duty), std::move(wake_phrase),
                        std::move(gestures), orb_lease,
                        std::move(wake_recovery), share_foreground,
                        std::move(power_policy), ui);
  base::ScopedClosureRunner disconnect_voice_shortcut(
      base::BindOnce(&VoiceUiBridge::SetVoiceShortcutReady, ui, false));
  const auto request_voice = base::BindRepeating(
      [](Channel* channel, VoiceCheckpoint* voice, CaptureUpload* capture,
         int* id, std::string method,
         base::DictValue params) -> std::optional<Message> {
        const int request_id = *id;
        *id =
            request_id == std::numeric_limits<int>::max() ? 2 : request_id + 1;
        const auto deadline = base::TimeTicks::Now() + base::Milliseconds(750);
        Message frame{Message::Kind::kRequest, request_id, std::move(method),
                      std::move(params)};
        if (!Encode(frame)) {
          return Message{
              Message::Kind::kError,
              request_id,
              {},
              base::DictValue().Set("code", "desktop_frame_too_large")};
        }
        if (!channel->Send(frame, deadline)) {
          return std::nullopt;
        }
        return ReceiveReply(*channel, request_id, deadline, voice, capture);
      },
      base::Unretained(&channel), base::Unretained(&voice),
      base::Unretained(&capture), base::Unretained(&id));
  const auto send_voice_event = base::BindRepeating(
      [](Channel* channel, Message event) {
        return channel->Send(event,
                             base::TimeTicks::Now() + base::Milliseconds(750));
      },
      base::Unretained(&channel));
  const auto deliver_appearance = [&]() -> bool {
    if (RememberedHelperAppearanceRevision() <= appearance_applied) {
      return true;
    }
    auto snapshot = RememberedHelperAppearance();
    const std::optional<int> revision =
        snapshot ? snapshot->FindInt("revision") : std::nullopt;
    if (!snapshot || !revision || *revision <= appearance_applied) {
      return true;
    }
    const auto result =
        request_voice.Run("helper.appearance", std::move(*snapshot));
    if (!result.has_value()) {
      return false;
    }
    appearance_applied = *revision;
    return true;
  };
  base::ScopedClosureRunner clear_permissions(
      base::BindOnce(&ClearHelperPermissions));
  base::ScopedClosureRunner disconnect_duties;
  if (connected && duty_queue && publish_duties) {
    PublishDesktopDutyQueue(duty_queue);
    disconnect_duties.ReplaceClosure(base::BindOnce(
        [](scoped_refptr<DesktopDutyQueue> queue) {
          queue->Disconnect();
          PublishDesktopDutyQueue(nullptr);
        },
        duty_queue));
  }
  const auto refresh_permissions = [&] {
    auto reply = request_voice.Run("helper.permissions", {});
    if (duty_queue) {
      const auto* screen_recording =
          reply && reply->kind == Message::Kind::kResult
              ? reply->payload.FindString("screen_recording")
              : nullptr;
      duty_queue->SetLocalScreenCaptureReady(
          local_screen_capture_supported && !capture_lease.empty() &&
          screen_recording && *screen_recording == "granted");
    }
    if (reply && reply->kind == Message::Kind::kResult) {
      UpdateHelperPermissions(reply->payload);
      if (const auto* microphone = reply->payload.FindString("microphone")) {
        voice.OnMicrophoneStatus(*microphone);
      }
    }
    return reply.has_value();
  };
  const auto refresh_notification_preference = [&] {
    if (!notified_preference.has_value()) {
      return true;
    }
    const bool enabled = NotificationsEnabled();
    if (*notified_preference == enabled) {
      return true;
    }
    auto result = request_voice.Run(
        "surface.event", base::DictValue()
                             .Set("label", "notify-overlay")
                             .Set("lease", notify_lease)
                             .Set("event", "notifications-enabled-changed")
                             .Set("payload", enabled));
    if (result && result->kind == Message::Kind::kResult) {
      notified_preference = enabled;
    }
    return result.has_value();
  };
  if (connected) {
    connected = refresh_permissions();
  }
  // A publish that landed while the checkpoint window was opening.
  if (connected) {
    connected = deliver_appearance();
  }
  if (connected && has_voice_duty) {
    settings::VoiceSettings config;
    if (const auto document = settings::ReadConfigFile(
            settings::ConfigPathForHome(base::GetHomeDir(), "macos"))) {
      config = settings::ReadVoiceSettings(*document).value_or(config);
    }
    connected = voice.Start(request_voice, config);
    // At this point foreground dictation has not joined, so active() here
    // reports the accepted voice duty. A live event tap alone cannot do so.
    ui->SetVoiceShortcutReady(connected && voice.active());
  }
  if (!speech_wake || speech_wake->read_fd() < 0) {
    return false;
  }
  // Preference launches keep the foreground dictation worker beside a saved
  // duty. The checkpoint path stays exclusive: a nonempty duty does not
  // publish that worker.
  if (connected && (share_foreground || !has_voice_duty)) {
    voice.EnableDropSpeech(
        base::BindRepeating(&HostSpeechWake::Signal, speech_wake));
  }
  std::array<HostSpeechClient, kHostSpeechOperations.size()> speech = {
      HostSpeechClient(HostSpeechOperation::kStatus, speech_wake),
      HostSpeechClient(HostSpeechOperation::kTranscribe, speech_wake),
      HostSpeechClient(HostSpeechOperation::kSynthesize, speech_wake),
  };

  const auto refresh_tray_orb = [&] {
    if (!duty_queue || orb_lease.empty()) {
      return true;
    }
    auto result = request_voice.Run(
        "surface.orb.tray", base::DictValue()
                                .Set("label", "magician-notch-orb")
                                .Set("lease", orb_lease)
                                .Set("composer", OrbComposerPresentation()));
    duty_queue->SetOrbTrayStatus(
        result && result->kind == Message::Kind::kResult ? &result->payload
                                                         : nullptr,
        voice.CanTalkFromOrbTray(), voice.OwnsOrbWake(), share_foreground);
    return result.has_value();
  };
  base::ScopedClosureRunner disconnect_tray_orb;
  if (connected && duty_queue && !orb_lease.empty()) {
    PublishOrbTrayQueue(duty_queue);
    disconnect_tray_orb.ReplaceClosure(
        base::BindOnce(&PublishOrbTrayQueue, nullptr));
    connected = refresh_tray_orb();
  }

  auto next_ping = base::TimeTicks::Now() + kPingInterval;
  bool assist_watch_down = false;
  const auto dispatch_screen_action = [&](base::DictValue body,
                                          DesktopRouteCallback preview = {},
                                          base::RepeatingCallback<bool()>
                                              authorize_region = {},
                                          std::optional<ScreenCaptureScope>
                                              region_scope = std::nullopt) {
    const auto choice = body.FindInt("action");
    if (!screen_action || !choice || *choice < 0 ||
        *choice > static_cast<int>(ScreenAction::kWatch) ||
        (preview && *choice != static_cast<int>(ScreenAction::kRegion) &&
         *choice != static_cast<int>(ScreenAction::kAsk))) {
      if (preview) {
        std::move(preview).Run(
            {503,
             base::DictValue().Set("error", "screen_preview_unavailable")});
      }
      return true;
    }
    const auto action = static_cast<ScreenAction>(*choice);
    if (action == ScreenAction::kAsk || action == ScreenAction::kRegion) {
      if (capture_lease.empty()) {
        if (preview) {
          std::move(preview).Run(
              {503,
               base::DictValue().Set("error", "screen_preview_unavailable")});
        }
        return true;
      }
      const auto capture_id = base::Uuid::GenerateRandomV4().AsLowercaseString();
      const bool local_capture = preview || region_scope;
      capture.ArmScreenCapture(capture_id, std::move(preview),
                               std::move(authorize_region),
                               std::move(region_scope),
                               action == ScreenAction::kRegion);
      const auto reply = request_voice.Run(
          action == ScreenAction::kRegion ? "desktop.screen_picker_open"
                                          : "desktop.screen_capture_ask",
          base::DictValue()
              .Set("lease", action == ScreenAction::kRegion
                                ? duty_queue->ScreenLease(true)
                                : capture_lease)
              .Set("capture_lease", capture_lease)
              .Set("capture_id", capture_id)
              .Set("local_preview", local_capture));
      if (reply && reply->kind == Message::Kind::kError) {
        capture.TakeScreenCaptureResult(capture_id);
        const auto* code = reply->payload.FindString("code");
        if (code && (*code == "screen_recording_unavailable" ||
                     *code == "screen_capture_unsupported")) {
          duty_queue->SetLocalScreenCaptureReady(false);
        }
        LOG(WARNING) << "Magican local screen capture refused: "
                     << (code ? *code : "invalid_reply");
      }
      return reply.has_value();
    }
    if (!duty_queue->BeginScreenAction()) {
      return true;
    }
    if (!base::ThreadPool::PostTask(
            FROM_HERE,
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskPriority::USER_VISIBLE},
            base::BindOnce(
                [](scoped_refptr<DesktopDutyQueue> queue,
                   ScreenActionRunner run, ScreenAction action,
                   bool capture_enabled) {
                  base::ScopedClosureRunner finish(
                      base::BindOnce(&DesktopDutyQueue::EndScreenAction, queue));
                  if (!queue->connected()) {
                    return;
                  }
                  auto capture = run.Run(action);
                  const auto hud_lease = queue->ScreenLease(false);
                  if (capture && !hud_lease.empty()) {
                    queue->Push({"desktop.screen_capture_present",
                                 base::DictValue()
                                     .Set("lease", hud_lease)
                                     .Set("capture_enabled", capture_enabled)
                                     .Set("capture", std::move(*capture)),
                                 base::TimeTicks::Now() + base::Seconds(2), {}});
                  }
                },
                duty_queue, screen_action, action, !capture_lease.empty()))) {
      duty_queue->EndScreenAction();
    }
    return true;
  };
  struct NotchReply {
    DesktopRequest request;
    size_t offset = 0;
  };
  std::deque<NotchReply> notch_replies;
  const auto send_notch_part = [&] {
    if (notch_replies.empty() || !duty_queue->NotchScopeReady()) {
      return true;
    }
    auto& item = notch_replies.front();
    const auto& payload = item.request.body;
    const auto* id = payload.FindString("id");
    const auto* lease = payload.FindString("lease");
    const auto* body = payload.FindString("body");
    const auto status = payload.FindInt("status");
    if (!id || !lease || !body || !status ||
        base::TimeTicks::Now() >= item.request.expires) {
      notch_replies.pop_front();
      return true;
    }
    const auto part =
        std::string_view(*body).substr(item.offset, kNotchReadChunkBytes);
    const bool last = item.offset + part.size() == body->size();
    // Partial bytes are inert. Check the pinned publisher immediately before
    // the final fragment lets Notify consume the snapshot.
    if (last && !duty_queue->AuthorizeNotchDelivery()) {
      notch_replies.pop_front();
      return !duty_queue->NotchRevoked();
    }
    const auto result =
        request_voice.Run("desktop.notch_read_part",
                          base::DictValue()
                              .Set("id", *id)
                              .Set("lease", *lease)
                              .Set("status", *status)
                              .Set("offset", static_cast<int>(item.offset))
                              .Set("last", last)
                              .Set("base64", base::Base64Encode(part)));
    if (last || !result || result->kind != Message::Kind::kResult) {
      notch_replies.pop_front();
    } else {
      item.offset += part.size();
    }
    return result.has_value();
  };
  const auto forward_duty = [&request_voice](DesktopRequest& request) {
    if (request.method == "surface.orb.composer") {
      request.body.Set("composer", OrbComposerPresentation());
    }
    if (request.method != "desktop.draw" ||
        Encode({Message::Kind::kRequest, std::numeric_limits<int>::max(),
                request.method, request.body.Clone()})) {
      return request_voice.Run(std::move(request.method),
                               std::move(request.body));
    }
    auto raw = base::WriteJsonWithOptions(
        request.body, base::JSONWriter::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION);
    if (!raw || raw->size() > kDrawMaxRequestBytes) {
      return std::optional<Message>(
          Message{Message::Kind::kError,
                  0,
                  {},
                  base::DictValue().Set("code", "desktop_draw_too_large")});
    }
    std::optional<Message> result;
    const std::string_view bytes(*raw);
    for (size_t offset = 0; offset < bytes.size();
         offset += kCaptureChunkBytes) {
      if (base::TimeTicks::Now() >= request.expires) {
        return std::optional<Message>(
            Message{Message::Kind::kError,
                    0,
                    {},
                    base::DictValue().Set("code", "desktop_helper_timeout")});
      }
      const auto part = bytes.substr(offset, kCaptureChunkBytes);
      result = request_voice.Run(
          "desktop.draw.part",
          base::DictValue()
              .Set("offset", static_cast<int>(offset))
              .Set("final", offset + part.size() == bytes.size())
              .Set("base64", base::Base64Encode(part)));
      if (!result || result->kind != Message::Kind::kResult) {
        break;
      }
    }
    return result;
  };
  while (connected && !ControlClosed(control_fd)) {
    if (auto decision = capture.NextRegionDecision()) {
      auto reply = request_voice.Run("desktop.screen_picker_settle",
                                     base::DictValue()
                                         .Set("capture_id", decision->id)
                                         .Set("lease", capture_lease)
                                         .Set("allow", decision->allow));
      if (!reply) {
        break;
      }
      if (decision->allow && reply->kind != Message::Kind::kResult) {
        capture.TakeScreenCaptureResult(decision->id);
      }
    }
    if (!deliver_appearance()) {
      break;
    }
    if (notch_window &&
        (host::HostGatewayServingGeneration() != gateway_generation ||
         (duty_queue && duty_queue->NotchRevoked()))) {
      break;
    }
    if (engine_scope_status) {
      const auto state = engine_scope_status->data.load();
      if (state == EngineScopeState::kRevoked) {
        break;
      }
      if (state == EngineScopeState::kCurrent &&
          base::TimeTicks::Now() >= next_scope_check) {
        next_scope_check = base::TimeTicks::Now() + kEngineScopeInterval;
        duty_queue->SetNotchScopeSettled(false);
        engine_scope_status->data.store(EngineScopeState::kChecking);
        if (!base::ThreadPool::PostTask(
                FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
                base::BindOnce(
                    [](scoped_refptr<EngineScopeStatus> status,
                       scoped_refptr<DesktopDutyQueue> queue,
                       base::RepeatingCallback<bool()> scope) {
                      const bool current = scope.Run();
                      queue->SetNotchScopeSettled(current);
                      status->data.store(current ? EngineScopeState::kCurrent
                                                 : EngineScopeState::kRevoked);
                    },
                    engine_scope_status, duty_queue, engine_scope))) {
          break;
        }
      }
    }
    speech_wake->Drain();
    if (!std::ranges::all_of(speech, [&](HostSpeechClient& slot) {
          return slot.Poll(channel, request_voice);
        })) {
      break;
    }
    if (!send_notch_part()) {
      break;
    }
    if (duty_queue) {
      if (host::HostGatewayServing()) {
        assist_watch_down = false;
      } else if (publish_duties && duty_queue->connected() &&
                 !assist_watch_down) {
        assist_watch_down = true;
        PostAssistWatch(/*running=*/false, /*paused=*/false);
      }
      if (auto request = duty_queue->Take()) {
        const bool local_open = request->method == "desktop.assist_open";
        if (local_open && !host::HostGatewayServing()) {
          if (request->reply) {
            std::move(request->reply).Run(
                {503, base::DictValue().Set("error",
                                            "desktop_helper_unavailable")});
          }
        } else if (base::TimeTicks::Now() >= request->expires) {
          if (request->reply) {
            std::move(request->reply)
                .Run({503, base::DictValue().Set("error",
                                                 "desktop_helper_timeout")});
          }
        } else if (request->method == "desktop.notch_read_complete") {
          // Send one fragment per heartbeat turn. Voice, host speech and
          // surface requests can run between fragments of a large snapshot.
          if (notch_replies.size() < 3) {
            notch_replies.push_back({std::move(*request)});
          }
        } else if (request->method == "screen.capture.preview") {
          if (!request->reply) {
            continue;
          }
          if (!request->authorize_screen_capture ||
              !request->authorize_screen_capture.Run()) {
            std::move(request->reply)
                .Run({503, base::DictValue().Set("error",
                                                 "screen_preview_cancelled")});
          } else if (!dispatch_screen_action(
                         std::move(request->body), std::move(request->reply),
                         std::move(request->authorize_screen_capture))) {
            break;
          }
        } else if (request->method == "screen.capture.action") {
          // Strip-issued picker starts pin the capture custody that raised
          // the control; refuse when it retired while the request queued.
          // This runs on the blocking worker: the callback owns its thread
          // contract and must not read UI objects here (the strip's callback
          // posts the custody check to the UI sequence with a bounded wait;
          // the global tray path passes no callback).
          if ((request->authorize_screen_capture &&
               !request->authorize_screen_capture.Run()) ||
              base::TimeTicks::Now() >= request->expires) {
            if (request->reply) {
              std::move(request->reply)
                  .Run({503, base::DictValue().Set("error",
                                                   "screen_action_cancelled")});
            }
            continue;
          }
          if (!dispatch_screen_action(
                  std::move(request->body), {},
                  std::move(request->authorize_screen_capture),
                  std::move(request->screen_capture_scope))) {
            break;
          }
        } else {
          if (request->method == "desktop.screen_capture_present") {
            if (request->authorize_screen_capture &&
                !request->authorize_screen_capture.Run()) {
              continue;
            }
            if (const auto* request_id =
                    request->body.FindString("request_id");
                request_id && !capture.TakeScreenCaptureResult(*request_id)) {
              continue;
            }
          }
          if (request->method == kAssistWatchEvent &&
              !host::HostGatewayServing()) {
            request->body.Set("running", false);
          }
          if (request->authorize_data_reply) {
            if (request->method == kAssistComplete) {
              if (!request->authorize_data_reply.Run()) {
                request->body.Remove("result");
              }
            } else if (!duty_queue->NotchScopeReady() ||
                       !request->authorize_data_reply.Run()) {
              request->body.Remove("data");
            }
          }
          const bool orb_tray = request->method == "surface.orb.tray";
          bool enable_saved_wake = false;
          if (orb_tray) {
            const auto* command = request->body.FindString("command");
            if (!command ||
                (*command == "talk" && !voice.CanTalkFromOrbTray()) ||
                (*command == "pause" && !voice.OwnsOrbWake()) ||
                (*command == "arm" && !voice.OwnsOrbWake() &&
                 !share_foreground) ||
                (share_foreground &&
                 (!host::HostGatewayServing() ||
                  !host::BrowserOwnsHostGateway(
                      host::ResolveGatewayRuntimeRoot()))) ||
                (engine_scope_status && engine_scope_status->data.load() !=
                                            EngineScopeState::kCurrent)) {
              continue;
            }
            enable_saved_wake = *command == "arm" && share_foreground &&
                                !voice.OwnsOrbWake() &&
                                request->body.FindBool("expected") == false;
          }
          auto result = forward_duty(*request);
          if (orb_tray) {
            if (enable_saved_wake && result &&
                result->kind == Message::Kind::kResult) {
              settings::OrbSettingsPatch patch;
              patch.enabled = true;
              if (!settings::SaveOrbSettingsPatch(
                      settings::ConfigPathForHome(base::GetHomeDir(), "macos"),
                      patch)) {
                LOG(WARNING) << "Magican tray could not enable Orb wake";
              }
            }
            duty_queue->SetOrbTrayStatus(
                result && result->kind == Message::Kind::kResult
                    ? &result->payload
                    : nullptr,
                voice.CanTalkFromOrbTray(), voice.OwnsOrbWake(),
                share_foreground);
          }
          if (request->reply) {
            const int status = !result                                  ? 503
                               : result->kind == Message::Kind::kResult ? 200
                                                                        : 400;
            if (result && status == 400) {
              if (const auto* code = result->payload.FindString("code")) {
                result->payload.Set("error", std::string(*code));
                result->payload.Remove("code");
              }
            }
            std::move(request->reply)
                .Run({status,
                      result ? std::move(result->payload)
                             : base::DictValue().Set(
                                   "error", "desktop_helper_disconnected")});
          }
          if (!result) {
            break;
          }
        }
      }
    }
    if (!voice.Poll(request_voice, send_voice_event)) {
      break;
    }
    if (base::TimeTicks::Now() < next_ping) {
      auto receive_deadline = next_ping;
      if (std::ranges::any_of(speech, &HostSpeechClient::active)) {
        receive_deadline = std::min(
            next_ping, base::TimeTicks::Now() + base::Milliseconds(50));
      }
      if (voice.active() || duty_queue) {
        receive_deadline = std::min(
            next_ping, base::TimeTicks::Now() + base::Milliseconds(15));
      }
      bool idle = false;
      auto frame =
          channel.Receive(receive_deadline, &idle, speech_wake->read_fd());
      if (frame) {
        if (frame->kind != Message::Kind::kEvent) {
          break;
        }
        DispatchEvent(*frame, &voice, &capture);
        continue;
      }
      if (!idle) {
        break;
      }
      if (base::TimeTicks::Now() < next_ping) {
        continue;
      }
    }
    deadline = base::TimeTicks::Now() + kPingTimeout;
    if (!channel.Send({Message::Kind::kRequest, id, "ping", {}}, deadline) ||
        !EmptyResult(ReceiveReply(channel, id, deadline, &voice, &capture))) {
      break;
    }
    id = id == std::numeric_limits<int>::max() ? 2 : id + 1;
    if (share_foreground && !desktop_duties) {
      const PreferenceActivation now = ReadPreferenceActivation();
      // A torn read is not a settings change. The arming timer applies the
      // next complete document and keeps the last duty until then.
      if (!now.unreadable &&
          (now.production != production ||
           (notch_window && now.orb_enabled &&
            now.orb_enabled != activation.orb_enabled) ||
           (!production &&
            notch_only != (now.settings_allow && OwnsProductionNotch())) ||
           (production &&
            production_orb != (host::HostGatewayServingGeneration() != 0 &&
                               OwnsProductionNotch())))) {
        break;
      }
    }
    if (!refresh_permissions() || !refresh_notification_preference()) {
      break;
    }
    if (!refresh_tray_orb()) {
      break;
    }
    next_ping = base::TimeTicks::Now() + kPingInterval;
  }
  voice.ReleaseTutorFocus();

  disconnect_tray_orb.RunAndReset();
  disconnect_duties.RunAndReset();
  disconnect_notch.RunAndReset();
  for (auto& slot : speech) {
    slot.Disconnect();
  }
  if (ControlClosed(control_fd)) {
    // A request of its own, with a fresh deadline, after the control FD has
    // canceled the heartbeat or acquisition. Use a distinct request ID.
    channel.DetachCancellation();
    deadline = base::TimeTicks::Now() + kStopGrace;
    if (channel.Send({Message::Kind::kRequest, 1, "stop", {}}, deadline)) {
      ReceiveReply(channel, 1, deadline);
      if (!app.isTerminated) {
        auto remaining =
            std::max(base::TimeDelta(), deadline - base::TimeTicks::Now());
        base::Process::Open(app.processIdentifier)
            .WaitForExitWithTimeout(remaining, nullptr);
      }
    }
  }
  return base::TimeTicks::Now() - started >= kStableRun;
}

bool RunAttempt(base::ScopedFD control,
                base::DictValue checkpoint_surface,
                std::string voice_duty,
                std::string wake_phrase,
                scoped_refptr<GestureQueue> gestures,
                scoped_refptr<WakeRecovery> wake_recovery,
                bool desktop_duties,
                bool share_foreground,
                scoped_refptr<VoicePowerPolicy> power_policy,
                scoped_refptr<VoiceUiBridge> ui,
                scoped_refptr<HostSpeechWake> speech_wake,
                base::OnceCallback<void(scoped_refptr<LaunchState>,
                                        base::FilePath,
                                        base::TimeTicks)> launch) {
  @autoreleasepool {
    base::ScopedBlockingCall blocking(FROM_HERE,
                                      base::BlockingType::WILL_BLOCK);
    auto listener = CreateListener();
    if (!listener) {
      return false;
    }
    const auto state =
        base::MakeRefCounted<LaunchState>(std::move(listener->owner_lock));
    base::ScopedClosureRunner finish(base::BindOnce(&LaunchState::Stop, state));
    const auto launch_deadline = base::TimeTicks::Now() + kLaunchTimeout;
    std::move(launch).Run(state, listener->socket_path, launch_deadline);
    NSRunningApplication* app =
        state->WaitForApp(control.get(), launch_deadline);
    if (!app || app.isTerminated || app.processIdentifier <= 0) {
      return false;
    }

    const auto deadline = base::TimeTicks::Now() + kHandshakeTimeout;
    auto peer =
        AcceptPeer(*listener, app.processIdentifier, control.get(), deadline);
    if (!peer.is_valid() || !ShareOwnerLock(peer.get(), state->owner_fd(),
                                            control.get(), deadline)) {
      return false;
    }
    listener->socket.reset();
    if (!checkpoint_surface.empty()) {
      checkpoint_surface.Set(
          "lease", base::Uuid::GenerateRandomV4().AsLowercaseString());
    }
    Channel channel(std::move(peer), control.get());
    return Supervise(channel, control.get(), app, std::move(checkpoint_surface),
                     std::move(voice_duty), std::move(wake_phrase),
                     std::move(gestures), std::move(wake_recovery),
                     desktop_duties, share_foreground, std::move(power_policy),
                     std::move(ui), std::move(speech_wake));
  }
}

struct SavedArming {
  bool malformed = false;
  // The file could not be read. A running attempt keeps its last duty.
  bool unreadable = false;
  bool helper_present = false;
  // Markers read browser and host_gateway.enabled is not false. A voice
  // table that cannot be read does not clear this.
  bool production = false;
  settings::VoiceArming arming;
  settings::ScreenShortcuts screen_shortcuts;
};

SavedArming ReadSavedArming(base::FilePath bundle) {
  SavedArming saved;
  saved.helper_present = base::DirectoryExists(bundle);
  const base::FilePath path =
      settings::ConfigPathForHome(base::GetHomeDir(), "macos");
  if (path.empty()) {
    saved.malformed = true;
    saved.unreadable = true;
    return saved;
  }
  const auto document = settings::ReadConfigFile(path);
  if (!document.has_value()) {
    saved.malformed = true;
    saved.unreadable = true;
    return saved;
  }
  if (HostGatewaySettingAllows(*document)) {
    saved.production = OwnerMarkersNameBrowser();
  }
  saved.screen_shortcuts = settings::ReadScreenShortcuts(*document).value_or(
      settings::ScreenShortcuts());
  auto arming = settings::ReadVoiceArming(*document);
  if (!arming) {
    saved.malformed = true;
    return saved;
  }
  saved.arming = std::move(*arming);
  return saved;
}

ui::Accelerator SavedAccelerator(std::string_view chord,
                                  bool allow_backquote = false) {
  std::string normalized;
  constexpr std::string_view kBackquote = "Backquote";
  const bool backquote =
      allow_backquote && base::EndsWith(chord, "+Backquote",
                                        base::CompareCase::INSENSITIVE_ASCII);
  std::string parseable_chord(chord);
  // The extension command parser validates modifiers and letter keys.
  // Capture the physical grave key even when Option produces a dead key.
  if (backquote) {
    parseable_chord.replace(parseable_chord.size() - kBackquote.size(),
                           kBackquote.size(), "A");
  }
  for (const auto part : base::SplitStringPiece(
           parseable_chord, "+", base::TRIM_WHITESPACE, base::SPLIT_WANT_ALL)) {
    if (part.empty()) {
      return {};
    }
    const auto lower = base::ToLowerASCII(part);
    if (!normalized.empty()) {
      normalized.push_back('+');
    }
    if (lower == "alt" || lower == "option") {
      normalized.append("Alt");
    } else if (lower == "cmd" || lower == "command" || lower == "super" ||
               lower == "meta" || lower == "cmdorctrl") {
      normalized.append("Command");
    } else if (lower == "ctrl" || lower == "control") {
      normalized.append("Ctrl");
    } else if (lower == "shift") {
      normalized.append("Shift");
    } else {
      normalized.append(part.size() == 1 ? base::ToUpperASCII(part)
                                          : std::string(part));
    }
  }
  auto accelerator = ui::Command::StringToAccelerator(normalized);
  if (backquote && !accelerator.IsEmpty()) {
    return ui::Accelerator(ui::VKEY_OEM_3, accelerator.modifiers());
  }
  return accelerator;
}

class ScreenShortcutObserver final
    : public ui::GlobalAcceleratorListener::Observer {
 public:
  ~ScreenShortcutObserver() override { Update({}); }

  bool has_failed_binding() const { return has_failed_binding_; }

  void Update(const settings::ScreenShortcuts& shortcuts) {
    auto* listener = ui::GlobalAcceleratorListener::GetInstance();
    if (!listener || shortcuts == shortcuts_) {
      return;
    }
    listener->UnregisterAccelerators(this);
    accelerators_ = {};
    has_failed_binding_ = false;
    if (listener->IsShortcutHandlingSuspended()) {
      shortcuts_ = {};
      return;
    }
    shortcuts_ = shortcuts;
    for (size_t i = 0; i < shortcuts.size(); ++i) {
      if (shortcuts[i].empty()) {
        continue;
      }
      const auto accelerator = SavedAccelerator(shortcuts[i]);
      if (!accelerator.IsEmpty() &&
          listener->RegisterAccelerator(accelerator, this)) {
        accelerators_[i] = accelerator;
      } else {
        has_failed_binding_ = true;
      }
    }
  }

  void OnKeyPressed(const ui::Accelerator& accelerator) override {
    for (size_t i = 0; i < accelerators_.size(); ++i) {
      if (accelerators_[i] == accelerator) {
        TriggerDesktopScreenAction(static_cast<ScreenAction>(i));
        return;
      }
    }
  }

  void ExecuteCommand(const std::string&, const std::string&) override {}

 private:
  settings::ScreenShortcuts shortcuts_;
  std::array<ui::Accelerator, 4> accelerators_;
  bool has_failed_binding_ = false;
};

class OrbShortcutObserver final
    : public ui::GlobalAcceleratorListener::Observer {
 public:
  ~OrbShortcutObserver() override { Update(""); }

  void Update(std::string_view chord) {
    auto* listener = ui::GlobalAcceleratorListener::GetInstance();
    if (!listener || chord == chord_) {
      return;
    }
    listener->UnregisterAccelerators(this);
    chord_ = chord;
    pressed_ = false;
    active_ = false;
    if (chord.empty()) {
      return;
    }
    if (listener->IsShortcutHandlingSuspended()) {
      chord_.clear();
      return;
    }
    const auto accelerator = SavedAccelerator(chord);
    // Option-Space belongs to the composer, including on older installs
    // whose Orb preference was saved with the former default.
    if (accelerator.IsEmpty() ||
        !(accelerator.IsAltDown() || accelerator.IsCtrlDown() ||
          accelerator.IsCmdDown()) ||
        accelerator == ui::Accelerator(ui::VKEY_SPACE, ui::EF_ALT_DOWN)) {
      return;
    }
    active_ = listener->RegisterAccelerator(accelerator, this);
  }

  bool failed() const { return !chord_.empty() && !active_; }

  void OnKeyPressed(const ui::Accelerator&) override {
    if (pressed_) {
      return;
    }
    pressed_ = true;
    if (const auto status = GetOrbTrayStatus()) {
      TriggerOrbTrayAction(OrbTrayAction::kToggleVisibility, status->lease,
                           status->visible);
    }
  }

  void OnKeyReleased(const ui::Accelerator&) override { pressed_ = false; }

  void ExecuteCommand(const std::string&, const std::string&) override {}

 private:
  std::string chord_;
  bool active_ = false;
  bool pressed_ = false;
};

class SupervisorMac final : public Supervisor {
 public:
  SupervisorMac(base::FilePath bundle_path,
                base::DictValue checkpoint_surface,
                std::string voice_duty,
                std::string wake_phrase,
                bool right_option,
                bool desktop_duties,
                bool bundled_speech_only,
                bool from_preferences)
      : bundle_path_(std::move(bundle_path)),
        checkpoint_surface_(std::move(checkpoint_surface)),
        voice_duty_(std::move(voice_duty)),
        wake_phrase_(std::move(wake_phrase)),
        right_option_(right_option),
        desktop_duties_(desktop_duties),
        from_preferences_(from_preferences) {
    g_ui_supervisor = this;
    if (from_preferences_) {
      power_policy_ = base::MakeRefCounted<VoicePowerPolicy>();
      PostArmingRead();
      refresh_.Start(FROM_HERE, base::Seconds(2), this,
                     &SupervisorMac::PostArmingRead);
      return;
    }
    if (voice_duty_ == "ptt" || voice_duty_ == "speech" ||
        voice_duty_ == "note") {
      // One tap, created with assist off. The owner file can turn it on.
      // A false read does not create another tap.
      gesture_enabled_ = true;
      gesture_tap_ = VoiceGestureTap::Create(
          right_option_, /*assist_enabled=*/false,
          base::BindRepeating(&GestureQueue::Push, gestures_),
          base::BindRepeating(&OpenLocalAssist));
      // Right Option stays voice-only, so it does not read the owner file.
      if (gesture_tap_ && !right_option_) {
        base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
            base::BindOnce([]() -> bool {
              return magican::host::BrowserOwnsHostGateway(
                  magican::host::ResolveGatewayRuntimeRoot());
            }),
            base::BindOnce(&SupervisorMac::OnHostGatewayOwner,
                           weak_factory_.GetWeakPtr()));
      }
      ApplyShortcutSuspension();
    }
    if (bundled_speech_only) {
      base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
          base::BindOnce(&base::DirectoryExists, bundle_path_),
          base::BindOnce(&SupervisorMac::StartBundledSpeech,
                         weak_factory_.GetWeakPtr()));
    } else {
      Start();
    }
    if (desktop_duties_) {
      PostArmingRead();
      refresh_.Start(FROM_HERE, base::Seconds(2), this,
                     &SupervisorMac::PostArmingRead);
    }
  }

  ~SupervisorMac() override {
    g_ui_supervisor = nullptr;
    PublishComposerShortcut(GetComposerShortcutState().accelerator,
                            /*recording=*/false);
    test_timer_.Stop();
    refresh_.Stop();
    watch_refresh_.Stop();
    retry_.Stop();
    ui_->CompleteRecordingTest(
        base::DictValue()
            .Set("ok", false)
            .Set("error", "The voice helper restarted."));
    weak_factory_.InvalidateWeakPtrs();
    StopAttempt();
  }

  base::DictValue GetGestureMapping() const override {
    const char* label = "Push to talk";
    const char* description = "Start voice capture while held.";
    if (voice_duty_ == "note") {
      label = "Voice note";
      description = "Record a voice note while held.";
    } else if (voice_duty_ == "wake") {
      label = "Wake";
      description = "Listen for the saved wake phrase.";
    }
    const bool tap_active = gesture_tap_ && gesture_tap_->IsActive();
    const bool active = signed_helper_identity_ && control_.is_valid() &&
                        ui_->VoiceShortcutActive(tap_active);
    auto item = base::DictValue()
                    .Set("id", "desktop-voice-hold")
                    .Set("label", label)
                    .Set("description", description)
                    .Set("source", "macOS event tap")
                    .Set("active", active);
    if (gesture_enabled_) {
      item.Set("binding",
               right_option_ ? "Hold Right Option" : "Hold Left Option");
    }
    if (!signed_helper_identity_) {
      item.Set("note",
               "Use the signed Magican app for global voice shortcuts.");
    } else if (recording_) {
      item.Set("note", "Finish editing the shortcut to resume it.");
    } else if (gesture_enabled_ && !AXIsProcessTrusted()) {
      item.Set("permission_needed", "accessibility");
      item.Set("note", "Grant Magican Accessibility in System Settings.");
    } else if (gesture_enabled_ &&
               (!gesture_tap_ || !gesture_tap_->IsActive())) {
      if (CGPreflightListenEventAccess()) {
        item.Set("note", "The macOS event tap is unavailable.");
      } else {
        item.Set("permission_needed", "input_monitoring");
        item.Set("note", "Grant Magican Input Monitoring in System Settings.");
      }
    } else if (from_preferences_ && !production_) {
      item.Set("note", "The browser must own the local host gateway.");
    } else if (tap_active && !active) {
      item.Set("note",
               "Waiting for the Magican Desktop Helper to accept voice.");
    }
    if (!GetOrbTrayStatus()) {
      item.Set("orb_unavailable_reason", OrbUnavailableReason());
    }
    if (orb_shortcut_.failed()) {
      item.Set("orb_shortcut_note",
               "This Orb shortcut is invalid or in use. Choose a different "
               "chord.");
    }
    if (!signed_helper_identity_) {
      item.Set("screen_shortcuts_note",
               "Use the signed Magican app for Screen shortcuts.");
    } else if (recording_) {
      item.Set("screen_shortcuts_note",
               "Click outside the shortcut field to resume Screen shortcuts.");
    } else if (!DesktopScreenActionAvailable(ScreenAction::kAsk)) {
      item.Set("screen_shortcuts_note",
               "Screen shortcuts need the browser's local capture helper.");
    } else if (screen_shortcuts_.has_failed_binding()) {
      item.Set("screen_shortcuts_note",
               "A Screen shortcut is invalid or already in use. Choose a "
               "different chord.");
    }
    return item;
  }

  const char* OrbUnavailableReason() const override {
    if (!signed_helper_identity_) {
      return "Orb and notch need the signed Magican app";
    }
    if (helper_missing_) {
      return "Orb and notch need the bundled Magican Desktop Helper";
    }
    if (from_preferences_ && !host::HostGatewayServing()) {
      return "Orb and notch need the browser's local host gateway";
    }
    return "Waiting for the Magican Desktop Helper";
  }

  void SetShortcutRecording(bool recording,
                            ShortcutDocumentId document) override {
    const bool changed = recording ? shortcut_suspensions_.Hold(document)
                                   : shortcut_suspensions_.Release(document);
    if (!changed) {
      return;
    }
    recording_ = shortcut_suspensions_.suspended();
    PublishComposerShortcut(GetComposerShortcutState().accelerator, recording_);
    screen_shortcut_recording_ = recording_;
    if (recording_) {
      screen_shortcuts_.Update({});
      orb_shortcut_.Update("");
    } else if (from_preferences_ || desktop_duties_) {
      PostArmingRead();
    }
    if (gesture_tap_) {
      gesture_tap_->SetRecording(recording_);
    }
    if (assist_owned_) {
      PostAssistWatch(host::HostGatewayServing(), recording_);
    }
  }

  void SetTutorAudioFocus(bool active) override {
    ui_->SetTutorFocus(active);
    wake_->Signal();
  }

  bool RecordingTestInFlight() const override {
    return ui_->RecordingTestOutstanding();
  }

  bool StartRecordingTest(
      base::OnceCallback<void(base::DictValue)>* done) override {
    if (!done || !*done || ui_->RecordingTestOutstanding()) {
      return false;
    }
    auto posted = base::BindPostTaskToCurrentDefault(base::BindOnce(
        [](base::WeakPtr<SupervisorMac> self,
           base::OnceCallback<void(base::DictValue)> finish,
           base::DictValue result) {
          if (self) {
            self->test_timer_.Stop();
          }
          std::move(finish).Run(std::move(result));
        },
        weak_factory_.GetWeakPtr(), std::move(*done)));
    std::string id;
    if (!ui_->BeginRecordingTest(&posted, &id)) {
      *done = std::move(posted);
      return false;
    }
    recording_test_id_ = std::move(id);
    test_timer_.Start(FROM_HERE, kRecordingTestTimeout, this,
                      &SupervisorMac::OnRecordingTestTimeout);
    wake_->Signal();
    return true;
  }

 private:
  void OnHostGatewayOwner(bool owns) {
    if (!owns || !gesture_tap_ || assist_owned_) {
      return;
    }
    // The marker is desired ownership. Opens still require the accept loop.
    gesture_tap_->EnableAssist();
    assist_owned_ = true;
    PostAssistWatch(host::HostGatewayServing(), recording_);
    watch_refresh_.Start(FROM_HERE, base::Seconds(5), this,
                         &SupervisorMac::RefreshAssistWatch);
  }

  void RefreshAssistWatch() {
    if (assist_owned_) {
      PostAssistWatch(host::HostGatewayServing(), recording_);
    }
  }

  void StartBundledSpeech(bool helper_exists) {
    if (helper_exists) {
      Start();
    }
  }

  void PostArmingRead() {
    const uint64_t generation = ++arming_generation_;
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
        base::BindOnce(&ReadSavedArming, bundle_path_),
        base::BindOnce(&SupervisorMac::OnSaved, weak_factory_.GetWeakPtr(),
                       generation));
  }

  void ApplySavedScreenShortcuts(const settings::ScreenShortcuts& shortcuts,
                                 bool enabled) {
    settings::ScreenShortcuts available;
    if (enabled && !screen_shortcut_recording_) {
      for (size_t i = 0; i < available.size(); ++i) {
        if (DesktopScreenActionAvailable(static_cast<ScreenAction>(i))) {
          available[i] = shortcuts[i];
        }
      }
    }
    screen_shortcuts_.Update(available);
  }

  void OnSaved(uint64_t generation, SavedArming saved) {
    if (generation != arming_generation_) {
      return;
    }
    // An unreadable file is not a settings change. A parsed document that
    // leaves production where it already is keeps the running duty when the
    // voice table itself cannot be read.
    if (from_preferences_ && started_ &&
        (saved.unreadable ||
         (saved.malformed && saved.production == production_))) {
      return;
    }
    // Checkpoint launches keep their switch duty. Preference launches take
    // the saved duty only while production is on, and drop screen chords
    // while it is off so a running Tauri keeps those keys.
    helper_missing_ = !saved.helper_present;
    const bool allow_shortcuts =
        !saved.malformed && (!from_preferences_ || saved.production);
    ApplySavedScreenShortcuts(saved.screen_shortcuts, allow_shortcuts);
    const bool allow_orb_shortcut = allow_shortcuts && !recording_ &&
                                    signed_helper_identity_ && GetOrbTrayStatus();
    orb_shortcut_.Update(allow_orb_shortcut ? saved.arming.orb_shortcut
                                            : std::string_view());
    // Restore the other saved registrations before attempting a Composer
    // replacement so a conflict cannot take an existing Orb or screen key.
    if (!saved.malformed) {
      std::optional<ui::Accelerator> accelerator;
      if (const auto& chord = saved.arming.composer_shortcut) {
        auto parsed = SavedAccelerator(*chord);
        if (chord->empty() || !parsed.IsEmpty()) {
          accelerator = parsed;
        }
      }
      PublishComposerShortcut(accelerator, recording_);
      // The Voice note and live hold-to-talk chords register the same
      // way (a decision of 14 Dec: the browser's own accelerator
      // listener is their only consumer).
      std::optional<ui::Accelerator> voice_note_chord;
      std::optional<ui::Accelerator> live_ptt_chord;
      if (const auto& chord = saved.arming.voice_note_shortcut) {
        auto parsed = SavedAccelerator(*chord);
        if (!chord->empty() && !parsed.IsEmpty()) {
          voice_note_chord = parsed;
        }
      }
      if (const auto& chord = saved.arming.live_ptt_shortcut) {
        auto parsed = SavedAccelerator(*chord, /*allow_backquote=*/true);
        if (!chord->empty() && !parsed.IsEmpty()) {
          live_ptt_chord = parsed;
        }
      }
      PublishVoiceChords(voice_note_chord, live_ptt_chord);
    }
    if (!from_preferences_) {
      return;
    }
    if (!started_ && !saved.helper_present) {
      return;
    }
    if (!saved.malformed && power_policy_) {
      power_policy_->SetArmedOnBattery(saved.arming.armed_on_battery);
    }
    settings::VoiceArming next;
    if (!saved.malformed && saved.production) {
      next = std::move(saved.arming);
    }
    if (started_ && saved.production == production_ && SameArming(next)) {
      // This read matches the applied duty, including a revert that arrived
      // before Retry committed an older pending arming.
      pending_.reset();
      // A grant can arrive while the saved gesture itself stays unchanged.
      if (gesture_enabled_ && !gesture_tap_ && !recording_ &&
          AXIsProcessTrusted()) {
        StartPreferenceGestureTap();
      }
      return;
    }
    production_ = saved.production;
    pending_ = std::move(next);
    if (started_ && (launching_ || control_.is_valid())) {
      StopAttempt();
      return;
    }
    CommitPending();
    started_ = true;
    Start();
  }

  bool SameArming(const settings::VoiceArming& arming) const {
    const bool gesture =
        arming.gesture && (arming.duty == "ptt" || arming.duty == "note" ||
                           arming.duty == "wake");
    return voice_duty_ == arming.duty && wake_phrase_ == arming.wake_phrase &&
           right_option_ == (gesture && arming.right_option) &&
           gesture_enabled_ == gesture;
  }

  void CommitPending() {
    if (!pending_) {
      return;
    }
    const settings::VoiceArming arming = std::move(*pending_);
    pending_.reset();
    voice_duty_ = arming.duty;
    wake_phrase_ = arming.wake_phrase;
    gesture_enabled_ =
        arming.gesture && (voice_duty_ == "ptt" || voice_duty_ == "note" ||
                           voice_duty_ == "wake");
    right_option_ = gesture_enabled_ && arming.right_option;
    if (gesture_enabled_) {
      StartPreferenceGestureTap();
    } else {
      gesture_tap_.reset();
    }
  }

  void StartPreferenceGestureTap() {
    // Replace an inactive tap before trying again. Assist stays off until
    // this process verifies its existing gateway ownership.
    gesture_tap_.reset();
    gesture_tap_ = VoiceGestureTap::Create(
        right_option_, /*assist_enabled=*/false,
        base::BindRepeating(&GestureQueue::Push, gestures_),
        base::BindRepeating(&OpenLocalAssist));
    // Right Option stays voice-only, so it does not read the owner file.
    // A replacement tap keeps an ownership the browser already confirmed.
    if (gesture_tap_ && !right_option_) {
      if (assist_owned_) {
        gesture_tap_->EnableAssist();
      } else {
        base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
            base::BindOnce([]() -> bool {
              return magican::host::BrowserOwnsHostGateway(
                  magican::host::ResolveGatewayRuntimeRoot());
            }),
            base::BindOnce(&SupervisorMac::OnHostGatewayOwner,
                           weak_factory_.GetWeakPtr()));
      }
    }
    ApplyShortcutSuspension();
  }

  void ApplyShortcutSuspension() {
    if (gesture_tap_ && shortcut_suspensions_.suspended()) {
      gesture_tap_->SetRecording(true);
    }
  }

  void Start() {
    if (pending_) {
      CommitPending();
    }
    std::array<int, 2> pair;
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair.data()) != 0) {
      Retry(false);
      return;
    }
    base::ScopedFD control(pair[0]);
    base::ScopedFD worker_control(pair[1]);
    if (fcntl(control.get(), F_SETFD, FD_CLOEXEC) != 0 ||
        fcntl(worker_control.get(), F_SETFD, FD_CLOEXEC) != 0) {
      Retry(false);
      return;
    }

    control_ = std::move(control);
    launching_ = true;
    auto launch = base::BindPostTaskToCurrentDefault(base::BindOnce(
        &SupervisorMac::Launch, weak_factory_.GetWeakPtr(), ++attempt_));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE,
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
            base::BindOnce(&RunAttempt, std::move(worker_control),
                           checkpoint_surface_.Clone(), voice_duty_,
                           wake_phrase_, gestures_, wake_recovery_,
                           desktop_duties_, from_preferences_, power_policy_,
                           ui_, wake_, std::move(launch)),
            base::BindOnce(&SupervisorMac::Retry,
                           weak_factory_.GetWeakPtr()))) {
      StopAttempt();
      launching_ = false;
      // A preference launch keeps retrying. The checkpoint path does not
      // gain a new retry here.
      if (from_preferences_) {
        Retry(false);
      }
    }
  }

  void Launch(uint64_t attempt,
              scoped_refptr<LaunchState> state,
              base::FilePath path,
              base::TimeTicks deadline) {
    if (attempt_ != attempt || !control_.is_valid() ||
        base::TimeTicks::Now() >= deadline || !state->CanLaunch()) {
      return;
    }
    NSWorkspaceOpenConfiguration* configuration =
        [NSWorkspaceOpenConfiguration configuration];
    configuration.activates = NO;
    configuration.addsToRecentItems = NO;
    configuration.allowsRunningApplicationSubstitution = NO;
    configuration.createsNewApplicationInstance = YES;
    configuration.promptsUserIfNeeded = NO;
    configuration.arguments = @[
      base::SysUTF8ToNSString(
          base::StrCat({"--", kSocketSwitch, "=", path.value()})),
      base::SysUTF8ToNSString(base::StrCat(
          {"--", kBrowserPidSwitch, "=", base::NumberToString(getpid())})),
    ];
    NSURL* expected_url = base::apple::FilePathToNSURL(bundle_path_);
    if (!expected_url) {
      state->Complete(nil);
      return;
    }
    const base::FilePath expected_path = bundle_path_;
    [NSWorkspace.sharedWorkspace
        openApplicationAtURL:expected_url
               configuration:configuration
           completionHandler:^(NSRunningApplication* app, NSError* error) {
             if (error) {
               VLOG(1)
                   << "Launch Services reported a desktop helper launch error";
             }
             const bool launched =
                 app && base::apple::NSURLToFilePath(app.bundleURL)
                                .StripTrailingSeparators() == expected_path;
             state->Complete(launched ? app : nil);
           }];
  }

  void OnRecordingTestTimeout() {
    // The callback stays until the worker settles this id. A later test
    // cannot be completed by this timer or by the old helper event.
    ui_->ExpireRecordingTest(recording_test_id_);
    wake_->Signal();
  }

  void StopAttempt() { control_.reset(); }

  void Retry(bool stable) {
    StopAttempt();
    launching_ = true;
    if (pending_) {
      if (SameArming(*pending_)) {
        pending_.reset();
      } else {
        CommitPending();
        stable = false;
        backoff_ = kInitialBackoff;
      }
    }
    if (stable) {
      backoff_ = kInitialBackoff;
    }
    retry_.Start(FROM_HERE, backoff_, this, &SupervisorMac::Start);
    backoff_ = std::min(kMaxBackoff, backoff_ * 2);
  }

  const scoped_refptr<WakeRecovery> wake_recovery_ =
      base::MakeRefCounted<WakeRecovery>();
  const base::FilePath bundle_path_;
  const base::DictValue checkpoint_surface_;
  std::string voice_duty_;
  std::string wake_phrase_;
  bool right_option_;
  const bool desktop_duties_;
  const bool from_preferences_;
  const bool signed_helper_identity_ = HasSignedHelperPeerIdentity();
  bool helper_missing_ = false;
  // Last preference read. The worker re-reads the files for the queue.
  bool production_ = false;
  scoped_refptr<VoicePowerPolicy> power_policy_;
  const scoped_refptr<GestureQueue> gestures_ =
      base::MakeRefCounted<GestureQueue>();
  const scoped_refptr<VoiceUiBridge> ui_ =
      base::MakeRefCounted<VoiceUiBridge>();
  const scoped_refptr<HostSpeechWake> wake_ =
      base::MakeRefCounted<HostSpeechWake>();
  std::unique_ptr<VoiceGestureTap> gesture_tap_;
  ScreenShortcutObserver screen_shortcuts_;
  OrbShortcutObserver orb_shortcut_;
  bool screen_shortcut_recording_ = false;
  ShortcutSuspensions shortcut_suspensions_;
  bool gesture_enabled_ = false;
  bool assist_owned_ = false;
  bool recording_ = false;
  bool started_ = false;
  bool launching_ = false;
  uint64_t arming_generation_ = 0;
  std::optional<settings::VoiceArming> pending_;
  uint64_t attempt_ = 0;
  base::ScopedFD control_;
  base::OneShotTimer retry_;
  base::OneShotTimer test_timer_;
  std::string recording_test_id_;
  base::RepeatingTimer refresh_;
  base::RepeatingTimer watch_refresh_;
  base::TimeDelta backoff_ = kInitialBackoff;
  base::WeakPtrFactory<SupervisorMac> weak_factory_{this};
};

}  // namespace

Supervisor* Supervisor::Get() {
  return g_ui_supervisor;
}

void Supervisor::SetComposerShortcutObserver(
    ComposerShortcutObserver observer) {
  auto& state = GetComposerShortcutState();
  state.observer = std::move(observer);
  if (state.observer) {
    state.observer.Run(state.accelerator, state.recording);
  }
}

void Supervisor::SetVoiceChordsObserver(VoiceChordsObserver observer) {
  auto& state = GetVoiceChordsState();
  state.observer = std::move(observer);
  if (state.observer) {
    state.observer.Run(state.voice_note, state.live_ptt);
  }
}

namespace {

base::FilePath PackagedHelperBundle() {
  return base::apple::OuterBundlePath()
      .Append("Contents")
      .Append("Helpers")
      .Append(kHelperBundleName);
}

}  // namespace

base::FilePath Supervisor::PackagedWakeModelDirectory() {
  if (!base::apple::AmIBundled()) {
    return {};
  }
  return PackagedHelperBundle()
      .Append("Contents")
      .Append("Resources")
      .Append("vosk-model");
}

namespace {

// A complete model tree has its acoustic model and config, and no link
// inside or on the path to it. Shared by the effective-directory pick and
// the managed install check.
bool WakeModelTreeUsable(const base::FilePath& model) {
  if (model.empty()) {
    return false;
  }
  for (base::FilePath parent = model; parent != parent.DirName();
       parent = parent.DirName()) {
    if (base::IsLink(parent)) {
      return false;
    }
  }
  const base::FilePath acoustic_model = model.Append("am").Append("final.mdl");
  const base::FilePath model_config = model.Append("conf").Append("model.conf");
  bool has_acoustic_model = false;
  bool has_model_config = false;
  constexpr size_t kMaxEntries = 2048;
  base::FileEnumerator entries(
      model, true,
      base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES |
          base::FileEnumerator::SHOW_SYM_LINKS,
      base::FilePath::StringType(), base::FileEnumerator::FolderSearchPolicy::ALL,
      base::FileEnumerator::ErrorPolicy::STOP_ENUMERATION);
  size_t count = 0;
  for (base::FilePath item = entries.Next(); !item.empty();
       item = entries.Next()) {
    const auto info = entries.GetInfo();
    if (++count > kMaxEntries || S_ISLNK(info.stat().st_mode)) {
      return false;
    }
    if (info.IsDirectory()) {
      continue;
    }
    has_acoustic_model |= item == acoustic_model && info.GetSize() > 0;
    has_model_config |= item == model_config && info.GetSize() > 0;
  }
  return entries.GetError() == base::File::FILE_OK && has_acoustic_model &&
         has_model_config;
}

}  // namespace

base::FilePath Supervisor::DeviceWakeModelDirectory() {
  base::FilePath user_data;
  if (!base::apple::AmIBundled() ||
      !base::PathService::Get(chrome::DIR_USER_DATA, &user_data) ||
      user_data.empty()) {
    return {};
  }
  return user_data.Append("WakeModel");
}

bool Supervisor::IsUsableWakeModelDirectory(const base::FilePath& model) {
  return WakeModelTreeUsable(model);
}

base::FilePath Supervisor::EffectiveWakeModelDirectory() {
  const base::FilePath managed = DeviceWakeModelDirectory();
  if (!managed.empty() && WakeModelTreeUsable(managed)) {
    return managed;
  }
  return PackagedWakeModelDirectory();
}

bool Supervisor::InstallDeviceWakeModel() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const base::FilePath source = PackagedWakeModelDirectory();
  const base::FilePath destination = DeviceWakeModelDirectory();
  if (source.empty() || destination.empty() ||
      !WakeModelTreeUsable(source) || base::PathExists(destination) ||
      base::IsLink(destination)) {
    return false;
  }
  // The managed directory and its browser-owned ancestors must be plain
  // directories, so the copy cannot follow a link outside the user data dir.
  for (base::FilePath parent = destination.DirName();
       parent != parent.DirName(); parent = parent.DirName()) {
    if (base::IsLink(parent)) {
      return false;
    }
  }
  if (!base::CreateDirectory(destination) ||
      !base::CopyDirectory(source, destination, /*recursive=*/true)) {
    base::DeletePathRecursively(destination);
    return false;
  }
  if (!WakeModelTreeUsable(destination)) {
    base::DeletePathRecursively(destination);
    return false;
  }
  return true;
}

bool Supervisor::UninstallDeviceWakeModel() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const base::FilePath managed = DeviceWakeModelDirectory();
  // Only remove the validated plain managed directory, never a linked leaf
  // or a tree reached through a linked ancestor.
  if (managed.empty() || !base::DirectoryExists(managed)) {
    return false;
  }
  for (base::FilePath parent = managed; parent != parent.DirName();
       parent = parent.DirName()) {
    if (base::IsLink(parent)) {
      return false;
    }
  }
  return base::DeletePathRecursively(managed) &&
         !base::PathExists(managed);
}

std::unique_ptr<Supervisor> Supervisor::MaybeStart() {
  const auto& command_line = *base::CommandLine::ForCurrentProcess();
  if (!base::apple::AmIBundled()) {
    return nullptr;
  }
  // T5: the helper app, its surfaces, voice and the desktop duties are the
  // user's own browser's.
  if (SkipDesktopSingletonWhenHeadless("helpers supervisor")) {
    return nullptr;
  }
  const base::FilePath bundle_path = PackagedHelperBundle();
  if (!command_line.HasSwitch(kEnableHelperSwitch)) {
    if (command_line.HasSwitch(switches::kTestType)) {
      return nullptr;
    }
    // A shipped browser serves foreground dictation immediately. When the
    // owner markers read browser and host_gateway stays enabled, the saved
    // voice duty, the notch orb and the desktop duty queue turn on from
    // magician.toml. Anything short of that leaves them off. The checkpoint
    // switches below stay the developer override and do not read markers.
    return std::make_unique<SupervisorMac>(
        bundle_path, base::DictValue(), std::string(), std::string(),
        /*right_option=*/false, /*desktop_duties=*/false,
        /*bundled_speech_only=*/true, /*from_preferences=*/true);
  }

  const bool desktop_duties = command_line.HasSwitch(kDutiesSwitch);

  base::DictValue checkpoint_surface;
  const auto label = command_line.GetSwitchValueASCII(kSurfaceSwitch);
  if (!label.empty()) {
    checkpoint_surface.Set("label", label);
    if (label == "draw-overlay") {
      checkpoint_surface.Set("owner", "tutor");
    }
    if (label == "notch-attention") {
      checkpoint_surface.Set("server_origin", command_line.GetSwitchValueASCII(
                                                  kHelperServerOriginSwitch));
      checkpoint_surface.Set("attention_url", command_line.GetSwitchValueASCII(
                                                  kHelperAttentionURLSwitch));
    }
  }
  return std::make_unique<SupervisorMac>(
      bundle_path, std::move(checkpoint_surface),
      command_line.GetSwitchValueASCII(kVoiceDutySwitch),
      command_line.GetSwitchValueNative(kWakePhraseSwitch),
      command_line.HasSwitch(kRightOptionSwitch), desktop_duties,
      /*bundled_speech_only=*/false, /*from_preferences=*/false);
}

}  // namespace magican::helpers
