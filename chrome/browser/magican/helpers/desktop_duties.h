// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_DESKTOP_DUTIES_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_DESKTOP_DUTIES_H_

#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/ref_counted.h"
#include "base/synchronization/lock.h"
#include "base/time/time.h"
#include "chrome/browser/magican/helpers/assist_bridge.h"
#include "chrome/browser/magican/helpers/wire.h"

namespace magican::helpers {

struct DesktopRouteReply {
  int status;
  base::DictValue body;
};
using DesktopRouteCallback = base::OnceCallback<void(DesktopRouteReply)>;
bool IsDesktopHelperRoute(std::string_view method, std::string_view path);

// For the authenticated host gateway, after its per-route checkpoint gate.
// Callbacks run on the helper supervisor worker. False means the gateway
// retains the route, or should return unavailable if ownership is committed.
// Browser-only push of a validated `overlay-coach-step` payload (or a null
// dismissal) to the signed draw-overlay surface (AU1.language.DL40). Never
// traverses the shared host-gateway route. macOS only; false elsewhere.
bool PushDrawOverlayCoachStep(base::DictValue coach_step);

bool DispatchDesktopHelperRoute(std::string_view method,
                                std::string_view path,
                                base::DictValue body,
                                bool assist_enabled,
                                const base::ListValue& excluded_apps,
                                DesktopRouteCallback reply);

// Hotkey open. The queued body has no page target and no browserAssistProbe.
// The helper fills that body from the frontmost app. This does not start a
// presentation or install a probe. False when the queue is down or the
// :3017 accept loop is not running.
bool QueueLocalAssist(bool enabled, const base::ListValue& excluded_apps);

// Reads the assist policy on the blocking pool, then QueueLocalAssist.
// A missing policy drops the open.
void PostLocalAssist();
void ToggleDesktopComposerVoice();

// The helper asked the browser to probe the frontmost Magican window.
// A missing automation profile drops the open. This does not mint a
// browserAssistProbe token.
void DispatchDesktopAssistProbe(const base::DictValue& payload);

// The helper asked for the action catalog or the page's get_config.
// A missing settings document fails get_config. The catalog falls back
// to the local copy. Neither call installs a probe.
void DispatchDesktopAssistCatalog(const base::DictValue& payload);
void DispatchDesktopAssistData(const base::DictValue& payload);
void DispatchDesktopAssistConfig(const base::DictValue& payload);

// Starts or pauses the helper's passive chip. The posted task forces
// `running` false unless the :3017 accept loop is still serving. A missing
// policy also stops the chip.
void PostAssistWatch(bool running, bool paused);

// Called on the browser UI sequence once the shell owner exists. The
// supervisor posts authenticated helper requests back to that sequence.
using OpenDesktopPath = base::RepeatingCallback<bool(std::string_view)>;
using PublishPendingApprovalCount = base::RepeatingCallback<bool(int)>;
enum class DesktopOrbTool { kAssist, kQuickAutomate };
using OpenDesktopOrbTool = base::RepeatingCallback<bool(DesktopOrbTool)>;
// The Orb's Assist tool opens the one Composer bar first when the packaged
// floor owns chat and a shell opener is registered; if the bar is
// unavailable or declines, the desktop Assist panel remains the fallback.
constexpr bool ShouldRouteOrbAssistToFloor(bool floor_owns_chat,
                                           bool tool_opener_bound) {
  return floor_owns_chat && tool_opener_bound;
}
// open_live_work takes a selected work item ID, or an empty ID for the list.
void RegisterDesktopShell(OpenDesktopPath open,
                          PublishPendingApprovalCount count,
                          OpenDesktopPath open_live_work = {},
                          OpenDesktopOrbTool open_orb_tool = {});
// Scoped notch activity is reflected by the browser-owned menu-bar item.
// `needs_you` selects the persistent amber attention halo instead of the
// short blue completion pop.
using PublishNotchCompletionBadge =
    base::RepeatingCallback<bool(bool visible, bool needs_you)>;
void RegisterNotchCompletionBadge(PublishNotchCompletionBadge publish);
void DispatchNotchCompletionBadge(const base::DictValue& request);
// A direct menu-bar gesture retires queued completions as well as the badge.
void RetireNotchCompletionBadge();
void DispatchDesktopShellRequest(const base::DictValue& request);
void DispatchDesktopAssistEvent(const Message& event, AssistRun run);

// Browser-only stage adapter. It takes an already captured PNG and the
// existing /screen/capture metadata. The selected engine and credentials are
// resolved by the browser. No callback means the HUD capture duty stays off.
struct ScreenCaptureScope {
  std::string principal;
  std::string workspace;
};
using ScreenCaptureStager =
    base::RepeatingCallback<std::optional<base::DictValue>(
        base::DictValue, std::string, const std::optional<ScreenCaptureScope> &,
        base::RepeatingCallback<bool()>)>;
void RegisterScreenCaptureStager(ScreenCaptureStager stager);
ScreenCaptureStager GetScreenCaptureStager();

enum class ScreenAction { kAsk, kRegion, kClip, kWatch };
// Only the native tray and global shortcut call TriggerDesktopScreenAction.
// A null result leaves non-floor hosts on their existing capture path.
using FloorScreenAsk =
    base::RepeatingCallback<std::optional<bool>(ScreenAction)>;
void RegisterFloorScreenAsk(FloorScreenAsk offer);
// Native menu and chord entry point. A disconnected duty queue refuses it.
bool TriggerDesktopScreenAction(ScreenAction action);
// The strip retains its Workspace and document through selection and staging.
// The callback is safe on a blocking worker and owns its UI sequence hop.
bool TriggerScopedDesktopRegion(ScreenCaptureScope scope,
                                base::RepeatingCallback<bool()> is_current);
enum class ScreenPreview { kRegion, kFullDisplay };
// The caller pins its document with a worker-safe check and revalidates on
// the UI sequence before delivering the local image.
bool RequestDesktopScreenPreview(ScreenPreview preview,
                                 base::RepeatingCallback<bool()> is_current,
                                 DesktopRouteCallback reply);
bool DesktopScreenActionsAvailable();
bool DesktopScreenActionAvailable(ScreenAction action);

enum class OrbTrayAction {
  kToggleVisibility,
  kTalk,
  kPauseOrResume,
  kArmOrRest
};
struct OrbComposerAnchor {
  int x;
  int y;
};
struct OrbTrayStatus {
  std::string lease;
  std::string status;
  bool visible = false;
  bool visibility_locked = false;
  bool paused = false;
  bool armed = false;
  bool can_talk = false;
  bool can_pause = false;
  bool can_arm = false;
  std::optional<OrbComposerAnchor> composer_anchor;
};
std::optional<OrbTrayStatus> GetOrbTrayStatus();
void RegisterDesktopComposer(
    base::RepeatingCallback<void(std::optional<OrbComposerAnchor>)> open);
using AssistComposerOpener =
    base::RepeatingCallback<void(const base::FilePath&,
                                 AssistValidity,
                                 base::OnceCallback<void(bool)>)>;
void RegisterAssistComposer(AssistComposerOpener open);
void OpenAssistComposer(const base::FilePath& profile_path,
                        AssistValidity current,
                        base::OnceCallback<void(bool)> reply);
base::DictValue OrbComposerPresentation();
void DispatchDesktopComposerVoice(const base::DictValue& request);
void SetOrbComposerVoice(bool dictate,
                         bool active,
                         bool speaking,
                         std::string_view resting_face);
bool TriggerOrbTrayAction(OrbTrayAction action,
                          std::string_view rendered_lease,
                          bool expected);

inline constexpr size_t kCaptureMaxBytes = 1'350'000;
inline constexpr size_t kCaptureChunkBytes = 24 * 1024;
inline constexpr size_t kNotchReadResponseBytes = 512 * 1024;
inline constexpr size_t kNotchReadChunkBytes = 16 * 1024;
inline constexpr size_t kDrawMaxRequestBytes = 512 * 1024 + 256;
inline constexpr char kDutiesSwitch[] = "magican-desktop-helper-duties";

struct StagedBrowserAssist {
  std::string presentation;
  base::DictValue probe;
  base::OnceClosure publish_document;
};

struct DesktopRequest {
  std::string method;
  base::DictValue body;
  base::TimeTicks expires;
  DesktopRouteCallback reply;
  std::optional<StagedBrowserAssist> browser_assist = std::nullopt;
  // Assist data is scoped. The supervisor checks this again before delivery.
  base::RepeatingCallback<bool()> authorize_data_reply = {};
  base::RepeatingCallback<bool()> authorize_screen_capture = {};
  std::optional<ScreenCaptureScope> screen_capture_scope = std::nullopt;
};

using NotchEngineReader =
    base::RepeatingCallback<std::optional<base::DictValue>(std::string_view)>;
void DispatchNotchEngineRead(const base::DictValue& request);
using NotchDeliveryFence = base::RepeatingCallback<bool()>;
using PinNotchDeliveryFence = base::RepeatingCallback<NotchDeliveryFence()>;

// Registered only while an opt-in signed helper is ready. Bounded and owned
// by one supervisor attempt, with no request replay across disconnect.
class DesktopDutyQueue : public base::RefCountedThreadSafe<DesktopDutyQueue> {
 public:
  DesktopDutyQueue(std::string orb_lease,
                   std::string notify_lease,
                   std::string hud_lease = {});
  bool Push(DesktopRequest request);
  // Keep the candidate separate until the signed helper accepts its open.
  bool PushBrowserAssist(base::DictValue params,
                         base::DictValue probe,
                         base::OnceClosure publish_document,
                         base::TimeTicks deadline,
                         DesktopRouteCallback reply);
  std::optional<DesktopRequest> Take();
  bool connected();
  std::string_view SurfaceLease(bool assist) const {
    return assist ? assist_lease_ : draw_lease_;
  }
  std::string_view HudLease() const { return hud_lease_; }
  std::string_view ShellLease(bool notify) const {
    return notify ? notify_lease_ : orb_lease_;
  }
  void SetOrbTrayStatus(const base::DictValue* snapshot,
                        bool talk_ready,
                        bool wake_owned,
                        bool can_change_wake_preference);
  std::optional<OrbTrayStatus> ReadOrbTrayStatus();
  void EnableScreenActions(std::string hud, std::string picker);
  void SetLocalScreenCaptureReady(bool ready);
  bool SupportsScreenAction(ScreenAction action);
  void SetNotchEngineReader(NotchEngineReader reader);
  void SetNotchAuthority(base::RepeatingCallback<bool()> verify,
                         base::RepeatingCallback<bool()> serving,
                         PinNotchDeliveryFence fence = {});
  void SetNotchScopeSettled(bool settled);
  bool NotchScopeReady();
  bool NotchRevoked();
  // Performs an origin/session and owner-file check on the transport worker.
  NotchDeliveryFence PinNotchDelivery();
  // Pins the current scope during its transient periodic recheck; delivery
  // must still wait for NotchScopeReady() and recheck this fence on UI.
  NotchDeliveryFence PinNotchBadgeDelivery();
  bool AuthorizeNotchDelivery();
  NotchEngineReader BeginNotchRead();
  void EndNotchRead();
  std::string ScreenLease(bool picker);
  bool BeginScreenAction();
  void EndScreenAction();
  void Disconnect();
  std::string BeginAssistPresentation();
  bool InstallAssistProbe(std::string_view presentation,
                          std::optional<base::DictValue> probe);
  bool IsAssistCurrent(std::string_view presentation);
  std::optional<base::DictValue> CurrentAssistProbe(
      std::string_view presentation);
  std::optional<base::DictValue> TakeAssistRequest(const Message& event);
  // Coalesces pending native draft deltas and refuses stale presentations.
  bool PublishAssistDraftDelta(std::string_view presentation,
                               std::string_view chat_turn_id,
                               std::string_view delta);
  void FinishAssistRequest(std::string_view presentation);
  void DismissAssist(std::string_view presentation);

 private:
  friend class base::RefCountedThreadSafe<DesktopDutyQueue>;
  ~DesktopDutyQueue();
  void OnBrowserAssistReply(StagedBrowserAssist candidate,
                            DesktopRouteCallback reply,
                            DesktopRouteReply result);

  const std::string draw_lease_;
  const std::string assist_lease_;
  const std::string hud_lease_;
  const std::string orb_lease_;
  const std::string notify_lease_;
  base::Lock lock_;
  bool connected_ GUARDED_BY(lock_) = true;
  std::string assist_presentation_ GUARDED_BY(lock_);
  std::optional<base::DictValue> assist_probe_ GUARDED_BY(lock_);
  bool assist_busy_ GUARDED_BY(lock_) = false;
  size_t assist_delta_bytes_ GUARDED_BY(lock_) = 0;
  std::optional<OrbTrayStatus> orb_tray_status_ GUARDED_BY(lock_);
  bool screen_busy_ GUARDED_BY(lock_) = false;
  bool local_screen_capture_ready_ GUARDED_BY(lock_) = false;
  std::string screen_hud_lease_ GUARDED_BY(lock_);
  std::string screen_picker_lease_ GUARDED_BY(lock_);
  NotchEngineReader notch_reader_ GUARDED_BY(lock_);
  size_t notch_reads_ GUARDED_BY(lock_) = 0;
  base::RepeatingCallback<bool()> notch_verify_ GUARDED_BY(lock_);
  base::RepeatingCallback<bool()> notch_serving_ GUARDED_BY(lock_);
  PinNotchDeliveryFence pin_notch_fence_ GUARDED_BY(lock_);
  bool notch_scope_settled_ GUARDED_BY(lock_) = true;
  bool notch_revoked_ GUARDED_BY(lock_) = false;
  std::deque<DesktopRequest> requests_ GUARDED_BY(lock_);
};

void PublishOrbTrayQueue(scoped_refptr<DesktopDutyQueue> queue);

void PublishDesktopDutyQueue(scoped_refptr<DesktopDutyQueue> queue);
void PublishNotchDutyQueue(scoped_refptr<DesktopDutyQueue> queue);
// True only for the currently connected browser-owned draw surface.
bool IsCurrentDrawSurfaceLease(std::string_view lease);

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_DESKTOP_DUTIES_H_
