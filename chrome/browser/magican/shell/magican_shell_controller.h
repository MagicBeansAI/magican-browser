// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_SHELL_CONTROLLER_H_
#define CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_SHELL_CONTROLLER_H_

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/callback_list.h"
#include "base/containers/flat_map.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "chrome/browser/magican/shell/magican_tray.h"
#include "chrome/browser/profiles/profile_manager_observer.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "chrome/browser/status_icons/status_icon_menu_model.h"
#include "chrome/browser/status_icons/status_icon_observer.h"
#include "components/prefs/pref_change_registrar.h"
#include "ui/base/accelerators/accelerator.h"
#include "content/public/browser/weak_document_ptr.h"
#include "url/gurl.h"

namespace content {
class WebContents;
}

class Profile;
class ProfileManager;
class ScopedKeepAlive;
class ScopedProfileKeepAlive;
class StatusIcon;

#if BUILDFLAG(IS_LINUX)
namespace magican::os {
class LinuxNotifications;
class LinuxTray;
}  // namespace magican::os
#endif

#if BUILDFLAG(IS_MAC)
namespace magican::helpers {
enum class DesktopOrbTool;
}  // namespace magican::helpers

namespace magican::runtime {
enum class LifecycleCommand;
}  // namespace magican::runtime
#endif

namespace magican::shell {

class DrawOverlayAcquisition;
class DrawTutorEngine;
class DrawTutorSession;
struct DrawRect;
struct LessonStepTarget;
class HudSession;
class HudWindowAcquisition;
class MagicanAttentionWindow;
class MagicanQuickBox;
class NotchGeometrySource;
class NotchOrbAcquisition;
class OrbSession;

// Magican: the browser-process owner of Magican's desktop surfaces when every
// window is closed (Study 4, "One app"). Today it owns the menu-bar item, the
// quick box and the attention window; the Orb notch and the Left-Option menu
// attach here when they move from Desktop (P2-helpers). Created by
// GlobalFeatures only with kMagicanMenuBarItem. Designs:
// plans/work/out/design-P1quick.md, plans/work/out/design-C2-p2-06.md.
//
// Primary click on the item toggles the quick box; secondary click opens the
// menu (Quick Automate, Open App, This Mac, Restart Magican, Quit Magican).
// Desktop's other tray items join it as their duties move in Phase 2
// (AddTrayDuty()).
class MagicanShellController : public ProfileManagerObserver,
                               public ProfileObserver,
                               public StatusIconObserver,
                               public StatusIconMenuModel::Delegate {
 public:
  MagicanShellController();
  MagicanShellController(const MagicanShellController&) = delete;
  MagicanShellController& operator=(const MagicanShellController&) = delete;
  ~MagicanShellController() override;

  // Opens a web UI path, as Desktop's open_app_at_path does: /attention and
  // /approvals (with attention_item, approval_id or correlation_id) in the
  // attention window, any other path in a regular tab. `path` is relative to
  // the UI origin; anything else is refused (see ResolveAppPath()). Returns
  // false when refused or when the shell has no profile. UI thread only.
  bool OpenAppPath(std::string_view path);
  bool OpenLiveWork(std::string_view item_id);
#if BUILDFLAG(IS_MAC)
  bool OpenOrbTool(helpers::DesktopOrbTool tool);
#endif
  bool CanOpenNotchRuns(const Profile* launch_profile) const;
  void AddComposerShortcutMapping(base::DictValue& mapping) const;
  void AddVoiceChordMapping(base::DictValue& mapping) const;

  // A magican:// `link` to /attention or /approvals (its UI path `path`) from
  // Launch Services. Opens it now when the shell has its profile; during
  // startup, before it has one, holds it (the latest link wins) and opens it
  // once the shell starts on a profile (X1 swap r1, I1). Returns false when
  // the caller should open the link in a tab: startup is over and the shell
  // has no eligible profile, or OpenAppPath() refuses the path. UI thread
  // only.
  // `launch_profile`, when given, is the profile the launch chose: a shell
  // running on another profile hands the link back (false) for a tab in that
  // profile instead of showing it in its own.
  bool HandleAttentionDeepLink(const GURL& link,
                               std::string_view path,
                               Profile* launch_profile = nullptr);

  // The desktop's Quick Automate action (magican://quick-automate, P7-linux
  // L12): shows the quick box now when the shell has its profile. During
  // startup, before it has one, holds the request and shows the box once the
  // shell starts on a profile. Returns false when there is nothing to show it
  // with: startup is over and the shell has no eligible profile. UI thread
  // only.
  // With `launch_profile`, a shell on another profile returns false.
  bool HandleQuickAutomate(Profile* launch_profile = nullptr);

  // Called once AppController has finished launching. Returns the held link
  // if the shell still has no profile, for the caller to open as a tab; from
  // now on a shell without a profile hands its links straight back.
  std::optional<GURL> OnBrowserStartupComplete();

  // The menu-bar item's menu (design-C2-p2-06.md §2, "Tray"). A lane adds its
  // items as a duty and marks it owned while the browser owns that duty; until
  // then Desktop's tray serves those items and this menu hides them. The
  // items' actions must stay valid until the duty is removed. UI thread only.
  TrayMenu::DutyId AddTrayDuty(std::vector<TrayItem> items);
  void SetTrayDutyOwned(TrayMenu::DutyId duty, bool owned);
  void RemoveTrayDuty(TrayMenu::DutyId duty);

  // Shows `count` pending approvals next to the menu-bar icon, as Desktop's
  // set_pending_approval_count (tray.rs:775-791) does; zero clears it.
  // Above kMaxShownPendingApprovals it shows as
  // "999+". Unsigned, as Desktop's u32, so a large count never wraps
  // negative. The count is kept while the item is down and shown when it
  // comes back. UI thread only.
  void SetPendingApprovalCount(uint32_t count);
#if BUILDFLAG(IS_MAC)
  void SetNotchCompletionBadge(bool visible, bool needs_you);
#endif

  // Called by the tray's menu model as its menu opens and closes. A rebuild
  // asked for while it is open runs after it closes.
  void OnTrayMenuOpened();
  void OnTrayMenuClosed();

  // The menu-bar item, whose context menu model a click on one of its items
  // activates; null while the item is down.
  StatusIcon* status_icon_for_testing() { return status_icon_; }

  // ProfileManagerObserver:
  void OnProfileAdded(Profile* profile) override;
  void OnProfileMarkedForPermanentDeletion(Profile* profile) override;
  void OnProfileManagerDestroying() override;

  // ProfileObserver:
  void OnProfileWillBeDestroyed(Profile* profile) override;

  // StatusIconObserver:
  void OnStatusIconClicked() override;

  // StatusIconMenuModel::Delegate:
  void ExecuteCommand(int command_id, int event_flags) override;

  // Lesson-step ingress for the engine lesson stream: captures the exact
  // producer tab and live primary document before drawing the step and
  // arming redacted Tape clicks. Fed by the Tutor page-coach publisher;
  // a missing target with an accessible name is resolved in the producer
  // before the held card upgrades.
  bool PresentLessonStep(content::WebContents* producer,
                         LessonStepTarget step);

 private:
  // Asks the producing tab to resolve `step.target_name` (accessible name,
  // #id, or "the <name> <role>" phrase) and upgrades the held
  // missing-target card when exactly one visible element matches and the
  // exact requested presentation is still current in the same document.
  void ResolveLessonTargetByName(content::WebContents* producer,
                                 const LessonStepTarget& step);
  void OnLessonTargetResolved(content::WeakDocumentPtr producer_document,
                              uint64_t generation,
                              const LessonStepTarget& requested,
                              std::optional<DrawRect> rect);
#if BUILDFLAG(IS_MAC)
  void OnTutorCoachHelperAction(const base::DictValue& payload);
  void PushCoachStepToDrawSurface(const LessonStepTarget& step);
  void PushCoachStepDismissalToDrawSurface();
  uint64_t coach_step_sequence_ = 0;
  uint64_t coach_presentation_generation_ = 0;
  std::string stopped_lesson_id_;
#endif

  class HotkeyRegistrar;
#if BUILDFLAG(IS_MAC)
  void ApplySavedComposerShortcut(std::optional<ui::Accelerator> accelerator,
                                  bool recording);
  void ApplySavedVoiceChords(std::optional<ui::Accelerator> voice_note,
                             std::optional<ui::Accelerator> live_ptt);
  void UpdateLivePttRegistration();
  void OnVoiceNoteChord();
#endif

  // Pins `profile` (the first regular profile, as C2 pins its automation
  // profile) and brings up the item, the box and the optional hotkey.
  void Start(Profile* profile);
  void Stop();
  // Runs a posted /host/app/open on the UI thread if `generation` is still
  // the current registration.
  void OpenAppPathIfCurrent(uint64_t generation, const std::string& path);
#if BUILDFLAG(IS_MAC)
  // Runs a posted /host/ui/android-observation on the UI thread if
  // `generation` is still the current registration: records the request and
  // opens the browser's approval page.
  void OpenAndroidObservationApprovalIfCurrent(uint64_t generation,
                                               const std::string& trust_mode);
#endif
  // Pins the startup profile if it is eligible, else the first eligible
  // loaded profile, if any.
  void PickProfile();
  // Whether `profile` may host the shell: a regular profile that is not being
  // deleted and whose policy does not force Incognito (the box would
  // otherwise browse with the profile's persistent storage, which the policy
  // forbids).
  static bool IsEligible(Profile* profile);
  void OnIncognitoAvailabilityChanged();
  void ShowStatusIcon();
  void HideStatusIcon();
  // Gives the item a new menu model built from `tray_menu_`. While the menu
  // is open the rebuild waits until it closes: the open Cocoa menu keeps
  // its items, and they would reach a destroyed model (self r1, Important).
  void RebuildMenu();
  // Shows `pending_approval_count_` as the item's title and in its tooltip.
  void ApplyPendingApprovalCount();
#if BUILDFLAG(IS_LINUX)
  // Keeps the desktop notification in step with the count (P7-linux L13): it
  // is shown (or replaced) when the count rises, updated in place when it
  // falls, and closed at zero. `previous_count` is the count before the
  // change.
  void ApplyNotification(int previous_count);
  // The notification's Open action: the approvals in the attention window.
  void OpenApprovals();
  // The StatusNotifierWatcher appeared or went (the desktop's tray host
  // restarted, or was removed). Reported once at start and on each change.
  void OnTrayWatcher(bool available);
  // The browser stays running after its last window closes, as the macOS
  // menu-bar item does, exactly while the item is installed and a watcher
  // owns its name now. Otherwise the process ends as any Linux browser does,
  // since nothing would show it.
  void UpdateKeepAlive();
  // The tray menu's Quit: releases that hold, then quits.
  void QuitFromTray();
#endif
  // The gateway's /host/app/pending-approvals, on the UI thread, if
  // `generation` is still the current registration.
  void SetPendingApprovalCountIfCurrent(uint64_t generation, uint32_t count);
  void ShowQuickBox();
  void ToggleQuickBox();
#if BUILDFLAG(IS_MAC)
  void OpenStatusMenuIfCurrent(uint64_t generation);
#endif
  void OpenApp();
  // Opens This Mac in a tab (see ViewLogsUrl()).
  void ViewLogs();
  // Status and runtime labels, then the rows. Orb, screen, and the six
  // dev-service rows stay disabled until a handler exists. Linux has no
  // runtime service, so Start, Stop, Restart, and Check for Updates stay
  // disabled there. Settings is Mac-only. Launch-at-login is not here.
  void AddSurfaceDuty();
  enum class TrayLifecycle {
    kStart,
    kStop,
    kRestart,
  };
#if BUILDFLAG(IS_MAC)
  static const char* TrayLifecycleName(TrayLifecycle which);
  static magican::runtime::LifecycleCommand
      TrayLifecycleCommand(TrayLifecycle which);
#endif
  TrayItem ActionRow(TraySlot slot, std::u16string label, TrayAction action);
  TrayItem LifecycleRow(TraySlot slot,
                        std::u16string label,
                        TrayLifecycle which);
  void RunSurfaceAction(TrayAction action);
  // A tray click is a trusted menu gesture, so the Mac menu calls Run()
  // directly. NeedsUserActivation gates page invokes. The service still
  // refuses a mutation when the owner marker does not name this browser.
  // Linux rows are disabled, and this returns without a service.
  void RunTrayLifecycle(TrayLifecycle which);
  void FinishTrayLifecycle(uint64_t generation, const char* command_name,
                           bool ok);
  void RefreshTrayStatus();
#if BUILDFLAG(IS_MAC)
  void RefreshTraySurfaceActions();
  void ApplyTrayRuntimeAvailability(bool lifecycle, bool backend);
  void RunTrayBackend(bool restart);
  void AddUpdateDuty();
  void RefreshUpdateMenu();
  void ClickAppUpdate();
  void ClickBackendUpdate();
#endif
  void ApplyTrayStatusLabels(std::u16string status, std::u16string runtime);
  // Opens the link HandleAttentionDeepLink() held, now that the shell has a
  // profile. Posted by Start().
  void OpenHeldAttentionLink();
  // Shows the quick box HandleQuickAutomate() held. Posted by Start().
  void ShowHeldQuickAutomate();
  // Opens `url` in a new foreground tab of the shell's profile,
  // browser-initiated so a magican:// alias resolves to the UI origin.
  void OpenInTab(const GURL& url);
  void SyncLessonTapeScope(const std::optional<LessonStepTarget>& step);

  raw_ptr<Profile> profile_ = nullptr;
  std::unique_ptr<ScopedProfileKeepAlive> profile_keep_alive_;
  // Declared before `quick_box_` so the box is destroyed first. It holds
  // a raw pointer at the HUD session. The draw session is declared after
  // the two seams it points at, so those outlive it. The orb session
  // follows the draw session it reads and the notch seams it points at.
  std::unique_ptr<HudWindowAcquisition> hud_window_;
  std::unique_ptr<HudSession> hud_session_;
  std::unique_ptr<DrawOverlayAcquisition> draw_window_;
  std::unique_ptr<DrawTutorEngine> draw_engine_;
  std::unique_ptr<DrawTutorSession> draw_tutor_;
  int lesson_producer_tab_ = 0;
  content::WeakDocumentPtr lesson_producer_document_;
  uint64_t lesson_target_resolve_generation_ = 0;
  std::unique_ptr<NotchOrbAcquisition> orb_window_;
  std::unique_ptr<NotchGeometrySource> orb_geometry_;
  std::unique_ptr<OrbSession> orb_session_;
  std::unique_ptr<MagicanQuickBox> quick_box_;
#if BUILDFLAG(IS_MAC)
  std::unique_ptr<MagicanQuickBox> orb_quick_automate_box_;
#endif
  // Created on the first attention request.
  std::unique_ptr<MagicanAttentionWindow> attention_window_;
  std::unique_ptr<MagicanAttentionWindow> live_work_window_;
  // An attention deep link delivered during startup before the shell had a
  // profile; the latest wins.
  std::optional<GURL> held_attention_link_;
  // A Quick Automate request delivered during startup before the shell had a
  // profile.
  bool held_quick_automate_ = false;
  // Set by OnBrowserStartupComplete().
  bool browser_startup_complete_ = false;
  raw_ptr<StatusIcon> status_icon_ = nullptr;
  TrayMenu tray_menu_;
  // The shell's own items (Quick Automate, Open App, This Mac), added by
  // Start().
  TrayMenu::DutyId shell_duty_;
  // Status through updates. Removed with `shell_duty_` in Stop().
  TrayMenu::DutyId surface_duty_;
  int status_command_id_ = 0;
  int runtime_command_id_ = 0;
#if BUILDFLAG(IS_MAC)
  struct OrbTrayAdmission {
    std::string lease;
    bool visible = false;
    bool paused = false;
    bool armed = false;

    bool operator==(const OrbTrayAdmission&) const = default;
  };
  OrbTrayAdmission next_orb_menu_;
  OrbTrayAdmission rendered_orb_menu_;
  base::flat_map<TrayAction, int> tray_action_ids_;
  std::array<int, 3> lifecycle_command_ids_{};
  int tray_orb_status_id_ = 0;
  TrayMenu::DutyId app_update_duty_;
  TrayMenu::DutyId backend_update_duty_;
  int app_update_command_id_ = 0;
  int backend_update_status_id_ = 0;
  int backend_update_command_id_ = 0;
  uint64_t next_update_revision_ = 0;
  uint64_t rendered_update_revision_ = 0;
  base::CallbackListSubscription update_subscription_;
  base::RepeatingTimer tray_status_timer_;
#endif
  int pending_approval_count_ = 0;
#if BUILDFLAG(IS_MAC)
  bool notch_completion_badge_ = false;
  bool notch_needs_you_badge_ = false;
#endif
#if BUILDFLAG(IS_LINUX)
  // Created by Start() and gone by Stop(): they hold the profile.
  std::unique_ptr<os::LinuxNotifications> notifications_;
  std::unique_ptr<os::LinuxTray> tray_;
  bool tray_watcher_present_ = false;
  // Keeps the browser process alive with no window, while the tray shows.
  std::unique_ptr<ScopedKeepAlive> keep_alive_;
#endif
  // Opens not yet matched by a close: a reopen can arrive before the last
  // close's posted notification (self r2 M3).
  int tray_menu_opens_ = 0;
  // Bumped by every Start() and Stop(): an app-open or approval request
  // posted under an earlier registration is dropped (X1 r2 I6).
  uint64_t app_open_generation_ = 0;
  // The get_status refresh in flight. A reply clears it only when its id
  // still matches, so an older reply cannot drop a newer refresh. Stop()
  // clears the id and `status_refresh_again_`.
  std::optional<uint64_t> status_refresh_generation_;
  uint64_t status_refresh_seq_ = 0;
  bool status_refresh_again_ = false;
  bool rebuild_pending_ = false;
  ui::Accelerator hotkey_;
#if BUILDFLAG(IS_MAC)
  const char* composer_shortcut_note_ = nullptr;
#endif

  PrefChangeRegistrar profile_pref_registrar_;
  std::unique_ptr<HotkeyRegistrar> hotkey_registrar_;
  std::unique_ptr<HotkeyRegistrar> voice_note_registrar_;
  ui::Accelerator voice_note_chord_;
  bool voice_note_dictating_ = false;
  bool voice_note_conflict_ = false;
#if BUILDFLAG(IS_MAC)
  std::unique_ptr<HotkeyRegistrar> live_ptt_registrar_;
  std::optional<ui::Accelerator> live_ptt_requested_;
  ui::Accelerator live_ptt_chord_;
  bool shortcut_recording_ = false;
  bool live_ptt_conflict_ = false;
#endif

  base::ScopedObservation<ProfileManager, ProfileManagerObserver>
      profile_manager_observation_{this};
  base::ScopedObservation<Profile, ProfileObserver> profile_observation_{
      this};
  base::WeakPtrFactory<MagicanShellController> weak_factory_{this};
};

// MagicanShellController::OpenAppPath() on the running shell, for callers
// outside it (X2's helper for notify-card and Orb clicks; G2's
// /host/app/open goes through the hook Start() registers instead). False
// when the shell is off (kMagicanMenuBarItem), not started, or refuses the
// path, so the caller can fall back. UI thread only, and synchronous: a
// caller that posts the request first must itself drop it if the shell
// stopped or restarted in between (see OpenAppPathIfCurrent).
bool OpenAppPath(std::string_view path);
// Signed Orb requests only. Opens the existing notch drawer in its own window.
bool OpenLiveWork(std::string_view item_id);
#if BUILDFLAG(IS_MAC)
bool OpenOrbTool(helpers::DesktopOrbTool tool);
#endif
// The browser menu can address only the running shell's own regular profile.
bool CanOpenNotchRuns(const Profile* launch_profile);
bool OpenNotchRuns(const Profile* launch_profile);
void AddComposerShortcutMapping(base::DictValue& mapping);
void AddVoiceChordMapping(base::DictValue& mapping);

// MagicanShellController::SetPendingApprovalCount() on the shell, for X2's
// helper, which forwards the notify overlay's set_pending_approval_count.
// False when the shell is off (kMagicanMenuBarItem). UI thread only.
bool SetPendingApprovalCount(uint32_t count);
#if BUILDFLAG(IS_MAC)
bool SetNotchCompletionBadge(bool visible, bool needs_you);
#endif

// Opens a magican:// deep link to /attention or /approvals in the attention
// window, or holds it while the browser starts (see
// MagicanShellController::HandleAttentionDeepLink()). False for any other
// link, when the shell is off (kMagicanMenuBarItem), or when the shell hands
// it back, so the caller opens the link in a tab as before.
bool OpenAttentionDeepLink(const GURL& url, Profile* launch_profile = nullptr);

// MagicanShellController::HandleQuickAutomate() on the shell, for the OS-URL
// router (magican_os_url.h). False when the shell is off
// (kMagicanMenuBarItem) or has nothing to show the box with, so the caller
// opens Home in a tab. UI thread only.
bool ShowQuickAutomate(Profile* launch_profile = nullptr);

// MagicanShellController::OnBrowserStartupComplete() on the shell, for
// AppController's -applicationDidFinishLaunching:. Nullopt when the shell is
// off or holds no link.
std::optional<GURL> OnBrowserStartupComplete();

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_SHELL_CONTROLLER_H_
