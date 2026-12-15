// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/magican_shell_controller.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/check.h"
#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/location.h"
#include "base/logging.h"
#include "base/notreached.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/global_features.h"
#include "chrome/browser/lifetime/application_lifetime.h"
#include "chrome/browser/magican/automation/automation_service.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/magican/common/headless_gate.h"
#include "chrome/browser/magican/composer/composer_document.h"
#include "chrome/browser/magican/host/app_open_bridge.h"
#include "chrome/browser/magican/shell/draw_tutor_session.h"
#include "chrome/browser/magican/shell/hud_session.h"
#include "chrome/browser/magican/shell/magican_app_path.h"
#include "chrome/browser/magican/shell/magican_attention_window.h"
#include "chrome/browser/magican/shell/magican_os_url_rules.h"
#include "chrome/browser/magican/shell/magican_quick_box.h"
#include "chrome/browser/magican/shell/magican_shell_features.h"
#include "chrome/browser/magican/shell/orb_session.h"
#include "chrome/browser/magican/shell/tutor_coach_overlay.h"
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/magican/wheel/wheel_controller.h"
#include "chrome/browser/magican_url.h"
#include "chrome/browser/prefs/incognito_mode_prefs.h"
#include "chrome/browser/profiles/keep_alive/profile_keep_alive_types.h"
#include "chrome/browser/profiles/keep_alive/scoped_profile_keep_alive.h"
#include "chrome/browser/profiles/nuke_profile_directory_utils.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/status_icons/status_icon.h"
#include "chrome/browser/status_icons/status_tray.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/common/magican/composer.mojom.h"
#include "chrome/common/magican_features.h"
#include "chrome/grit/generated_resources.h"
#include "components/policy/core/common/policy_pref_names.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/browser_task_traits.h"
#include "content/public/browser/browser_thread.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/storage_partition.h"
#include "content/public/browser/web_contents.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/base/accelerators/command.h"
#include "ui/base/accelerators/global_accelerator_listener/global_accelerator_listener.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/models/menu_separator_types.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "ui/events/event_constants.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/gfx/paint_vector_icon.h"
#include "url/gurl.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/android_observation/android_observation_ui.h"
#include "chrome/browser/magican/helpers/desktop_duties.h"
#include "chrome/browser/magican/helpers/tutor_coach_action.h"
#include "chrome/browser/magican/helpers/supervisor.h"
#include "chrome/browser/magican/host/android_observation_route.h"
#include "chrome/browser/magican/runtime/runtime_lifecycle_service.h"
#include "chrome/browser/magican/runtime/update_scheduler.h"
#include "chrome/browser/ui/cocoa/dock_attention.h"
#endif

#if BUILDFLAG(IS_LINUX)
#include "cc/paint/paint_flags.h"
#include "chrome/browser/magican/os/linux/notifications_linux.h"
#include "chrome/browser/magican/os/linux/tray_linux.h"
#include "chrome/browser/magican/shell/linux_portal_shortcut.h"
#include "chrome/browser/magican/theme/magican_driver_colors.h"
#include "components/keep_alive_registry/keep_alive_types.h"
#include "components/keep_alive_registry/scoped_keep_alive.h"
#include "components/prefs/pref_service.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/font.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/image/canvas_image_source.h"
#include "ui/gfx/native_ui_types.h"
#endif

namespace magican::shell {

namespace {

// Desktop's tray menu labels
// (desktop/src-tauri/src/tray.rs:159-216,352,375-382).
constexpr char16_t kQuickAutomateLabel[] = u"Quick Automate…";
constexpr char16_t kOpenAppLabel[] = u"Open App";
constexpr uint64_t kMaxCoachGeneration = (uint64_t{1} << 53) - 1;
#if !BUILDFLAG(IS_LINUX)
constexpr char16_t kThisMacLabel[] = u"This Mac…";
#endif

// Open App lands on Home, as Desktop's open_app (tray.rs:1053) does.
constexpr char kHomeUrl[] = "magican://feed";

// Menu-bar template. macOS tints the black image. The glyph is the orbital
// cutout at 18 DIP (magican_star.icon, canvas 18). Painting at that size
// yields the 18 px representation at 1x and the 36 px representation at 2x.
#if BUILDFLAG(IS_LINUX)
// The panel is usually 22 to 24 px and does not tint the image, so the glyph
// stays a mid grey that reads on light and dark panels. The mark is the same
// 18 DIP template. The packaging symbolic icon (P7-linux L15) replaces it.
constexpr int kIconDipSize = 18;
constexpr SkColor kIconColor = SkColorSetRGB(0x88, 0x88, 0x88);

class LinuxTrayBadgeImage final : public gfx::CanvasImageSource {
 public:
  LinuxTrayBadgeImage(gfx::ImageSkia icon, int count)
      : gfx::CanvasImageSource(icon.size()),
        icon_(std::move(icon)),
        label_(count > 99 ? u"99+" : base::NumberToString16(count)) {}

 private:
  void Draw(gfx::Canvas* canvas) override {
    canvas->DrawImageInt(icon_, 0, 0);
    constexpr int kBadgeHeight = 12;
    const int width = 6 + static_cast<int>(label_.size()) * 4;
    const gfx::Rect badge(size().width() - width,
                          size().height() - kBadgeHeight, width, kBadgeHeight);
    cc::PaintFlags background;
    background.setAntiAlias(true);
    background.setColor(theme::kDriverNeedsYou.hue);
    canvas->DrawRoundRect(badge, kBadgeHeight / 2, background);
    const auto font = gfx::FontList()
                          .DeriveWithHeightUpperBound(kBadgeHeight - 1)
                          .DeriveWithWeight(gfx::Font::Weight::BOLD);
    canvas->DrawStringRectWithFlags(label_, font, SK_ColorBLACK, badge,
                                    gfx::Canvas::TEXT_ALIGN_CENTER);
  }

  const gfx::ImageSkia icon_;
  const std::u16string label_;
};
#else
constexpr int kIconDipSize = 18;
constexpr SkColor kIconColor = SK_ColorBLACK;
#endif

gfx::ImageSkia TrayIconImage([[maybe_unused]] int pending_approvals) {
  auto icon = gfx::CreateVectorIcon(kMagicanStarIcon, kIconDipSize, kIconColor);
#if BUILDFLAG(IS_LINUX)
  if (pending_approvals > 0) {
    return gfx::CanvasImageSource::MakeImageSkia<LinuxTrayBadgeImage>(
        std::move(icon), pending_approvals);
  }
#endif
  return icon;
}

TrayItem DisabledLabel(TraySlot slot, std::u16string label) {
  TrayItem item(slot, std::move(label), base::DoNothing());
  item.enabled = false;
  return item;
}

#if BUILDFLAG(IS_MAC)
scoped_refptr<network::SharedURLLoaderFactory>
BrowserUrlLoader(Profile* profile) {
  if (!profile) {
    return nullptr;
  }
  content::StoragePartition* partition =
      profile->GetDefaultStoragePartition();
  if (!partition) {
    return nullptr;
  }
  return partition->GetURLLoaderFactoryForBrowserProcess();
}
#endif

#if BUILDFLAG(IS_LINUX)
constexpr char kPortalShortcutGroup[] = "magican-shell";
constexpr char kPortalShortcutOwner[] = "browser";
constexpr char kPortalShortcutCommand[] = "open-magican";
// The same local-state key used by the extension portal state store.
constexpr char kPortalShortcutStatePref[] =
    "extensions.global_shortcuts.portal_state";

// Extension and browser commands share the portal listener and its persisted
// shortcut state. The listener only installs the first state store.
class PortalShortcutStateStore : public ui::GlobalAcceleratorListener::StateStore {
 public:
  base::DictValue Load() override {
    if (PrefService* local_state = GetPrefs()) {
      return local_state->GetDict(kPortalShortcutStatePref).Clone();
    }
    return {};
  }

  void Save(base::DictValue state) override {
    if (PrefService* local_state = GetPrefs()) {
      local_state->SetDict(kPortalShortcutStatePref, std::move(state));
    }
  }

 private:
  static PrefService* GetPrefs() {
    PrefService* local_state =
        g_browser_process ? g_browser_process->local_state() : nullptr;
    if (!local_state || !local_state->FindPreference(kPortalShortcutStatePref)) {
      return nullptr;
    }
    return local_state;
  }
};
#endif

ui::Accelerator HotkeyFromCommandLine() {
  const auto& command_line = *base::CommandLine::ForCurrentProcess();
  const std::string value = command_line.GetSwitchValueASCII(kQuickHotkeySwitch);
  if (value.empty()) {
#if BUILDFLAG(IS_LINUX)
    if (command_line.HasSwitch(kQuickHotkeySwitch)) {
      return ui::Accelerator();
    }
#endif
    if (chrome::features::IsMagicanComposerPanelEnabled()) {
      return ui::Accelerator(ui::VKEY_SPACE, ui::EF_ALT_DOWN);
    }
    return ui::Accelerator();
  }
  const ui::Accelerator hotkey = ui::Command::StringToAccelerator(value);
  // A global hotkey without a modifier would swallow ordinary typing.
  if (hotkey.IsEmpty() ||
      ui::Accelerator::MaskOutKeyEventFlags(hotkey.modifiers()) == 0) {
    LOG(WARNING) << "Ignoring --" << kQuickHotkeySwitch
                 << ": not a chord with a modifier";
    return ui::Accelerator();
  }
  return hotkey;
}

// Desktop's "restart_app" relaunches the app and leaves the backend services
// alone (tray.rs:960-968); AttemptRestart() relaunches the browser and
// restores its session.
void RestartBrowser() {
  // Leave the menu's action first, as Desktop spawns its restart.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&chrome::AttemptRestart));
}

// Desktop's "quit" (tray.rs:969-981). Its clean-quit marker, which keeps
// magic-supervisor from relaunching Desktop, moves with P2-12.
void QuitBrowser() {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&chrome::AttemptExit));
}

// Tells the controller when its menu opens and closes. StatusIconMenuModel
// is its own SimpleMenuModel delegate; MenuClosed arrives in a task posted
// as the menu closes (simple_menu_model.cc MenuWillClose).
class TrayMenuModel : public StatusIconMenuModel {
 public:
  explicit TrayMenuModel(MagicanShellController* controller)
      : StatusIconMenuModel(controller), controller_(controller) {}
  TrayMenuModel(const TrayMenuModel&) = delete;
  TrayMenuModel& operator=(const TrayMenuModel&) = delete;
  ~TrayMenuModel() override = default;

#if BUILDFLAG(IS_MAC)
  StatusIconMenuModel* AddSection(TraySlot slot, std::u16string label) {
    auto section = std::make_unique<StatusIconMenuModel>(controller_);
    auto* model = section.get();
    sections_.push_back(std::move(section));
    AddSubMenu(TraySubmenuCommandId(slot), label, model);
    return model;
  }
#endif

  // ui::SimpleMenuModel::Delegate:
  void OnMenuWillShow(ui::SimpleMenuModel* source) override {
    StatusIconMenuModel::OnMenuWillShow(source);
    controller_->OnTrayMenuOpened();
  }
  void MenuClosed(ui::SimpleMenuModel* source) override {
    StatusIconMenuModel::MenuClosed(source);
    controller_->OnTrayMenuClosed();
  }

 private:
  // The status icon (owned by the StatusTray) owns this model, and the
  // controller removes the icon before it goes away.
  const raw_ptr<MagicanShellController> controller_;
#if BUILDFLAG(IS_MAC)
  std::vector<std::unique_ptr<StatusIconMenuModel>> sections_;
#endif
};

// The running shell, or null when kMagicanMenuBarItem is off.
MagicanShellController* GetShellController() {
  GlobalFeatures* features =
      g_browser_process ? g_browser_process->GetFeatures() : nullptr;
  return features ? features->magican_shell_controller() : nullptr;
}

}  // namespace

// Registers the optional quick-box chord with the OS for as long as it lives.
class MagicanShellController::HotkeyRegistrar
    : public ui::GlobalAcceleratorListener::Observer {
 public:
  enum class Kind { kComposer, kVoiceNote, kLivePtt };

  HotkeyRegistrar(MagicanShellController* controller,
                  const ui::Accelerator& hotkey,
                  Kind kind = Kind::kComposer)
      : kind_(kind), controller_(controller) {
    ui::GlobalAcceleratorListener* listener =
        ui::GlobalAcceleratorListener::GetInstance();
    if (!listener) {
      return;
    }
#if BUILDFLAG(IS_LINUX)
    const auto shortcut = ChooseLinuxPortalShortcut(
        base::CommandLine::ForCurrentProcess()->HasSwitch(kQuickHotkeySwitch),
        !hotkey.IsEmpty());
    if (kind_ == Kind::kComposer &&
        listener->IsRegistrationHandledExternally() &&
        shortcut != LinuxPortalShortcut::kUnavailable) {
      listener->SetStateStore(std::make_unique<PortalShortcutStateStore>());
      ui::Command command(kPortalShortcutCommand, u"Open Magican", true);
      // Without an override, publish a command without a preferred trigger.
      // The desktop chooses the chord and owns permission for the shortcut.
      if (shortcut == LinuxPortalShortcut::kExplicitTrigger) {
        command.set_accelerator(hotkey);
      }
      ui::CommandMap commands;
      commands.emplace(kPortalShortcutCommand, command);
      listener->OnCommandsChanged(
          kPortalShortcutGroup, kPortalShortcutOwner, commands,
          gfx::kNullAcceleratedWidget,
          base::BindRepeating(&HotkeyRegistrar::ExecuteCommand,
                              portal_weak_factory_.GetWeakPtr()));
      portal_registered_ = true;
      return;
    }
#endif
    if (hotkey.IsEmpty()) {
      return;
    }
    registered_ = listener->RegisterAccelerator(hotkey, this);
    if (!registered_) {
      LOG(WARNING) << "Magican quick box hotkey is taken or unavailable";
    }
  }

  HotkeyRegistrar(const HotkeyRegistrar&) = delete;
  HotkeyRegistrar& operator=(const HotkeyRegistrar&) = delete;

  ~HotkeyRegistrar() override {
#if BUILDFLAG(IS_MAC)
    FinishDictation();
    EndLivePtt(/*released=*/false);
#endif
#if BUILDFLAG(IS_LINUX)
    if (portal_registered_) {
      portal_weak_factory_.InvalidateWeakPtrs();
      if (auto* listener = ui::GlobalAcceleratorListener::GetInstance()) {
        listener->PruneStaleCommands();
      }
      return;
    }
#endif
    if (!registered_) {
      return;
    }
    if (ui::GlobalAcceleratorListener* listener =
            ui::GlobalAcceleratorListener::GetInstance()) {
      listener->UnregisterAccelerators(this);
    }
  }

  bool registered() const { return registered_; }

  // ui::GlobalAcceleratorListener::Observer:
  void OnKeyPressed(const ui::Accelerator& accelerator) override {
#if BUILDFLAG(IS_MAC)
    if (kind_ == Kind::kLivePtt) {
      if (!std::exchange(pressed_, true) && controller_->profile_) {
        auto* panel = controller_->quick_box_
                          ? controller_->quick_box_->GetInteractiveComposerContents()
                          : nullptr;
        live_ptt_ = composer::BeginComposerLivePtt(*controller_->profile_, panel);
        if (live_ptt_) {
          release_watchdog_.Start(
              FROM_HERE, base::Seconds(30),
              base::BindOnce(&HotkeyRegistrar::EndLivePtt,
                             base::Unretained(this), /*released=*/false));
        }
      }
      return;
    }
    if (kind_ == Kind::kVoiceNote) {
      controller_->OnVoiceNoteChord();
      return;
    }
    if (controller_->quick_box_ &&
        controller_->quick_box_->IsComposerAvailable()) {
      if (!pressed_) {
        pressed_ = true;
        hold_.Start(FROM_HERE, base::Milliseconds(260), this,
                    &HotkeyRegistrar::BeginDictation);
      }
      return;
    }
#endif
    controller_->ToggleQuickBox();
  }

#if BUILDFLAG(IS_MAC)
  void OnKeyReleased(const ui::Accelerator&) override {
    if (!std::exchange(pressed_, false)) {
      return;
    }
    if (kind_ == Kind::kLivePtt) {
      EndLivePtt(/*released=*/true);
      return;
    }
    hold_.Stop();
    if (std::exchange(held_, false)) {
      FinishDictation();
    } else if (auto* box = controller_->quick_box_.get()) {
      if (box->IsShowing()) {
        if (!box->SendComposerGesture(
                mojom::ComposerFocusReason::kToggleVoice)) {
          box->Show();
        }
      } else {
        box->Show();
      }
    }
  }
#endif
  void ExecuteCommand(const std::string& accelerator_group_id,
                      const std::string& command_id) override {
#if BUILDFLAG(IS_LINUX)
    if (accelerator_group_id == kPortalShortcutGroup &&
        command_id == kPortalShortcutCommand) {
      controller_->OpenApp();
    }
#endif
  }

 private:
#if BUILDFLAG(IS_MAC)
  void BeginDictation() {
    held_ = true;
    if (auto* box = controller_->quick_box_.get();
        box &&
        box->SendComposerGesture(mojom::ComposerFocusReason::kDictateStart)) {
      dictating_ = true;
      // Losing the physical release cannot leave a capture held indefinitely.
      release_watchdog_.Start(FROM_HERE, base::Seconds(30), this,
                              &HotkeyRegistrar::FinishDictation);
    }
  }

  void FinishDictation() {
    release_watchdog_.Stop();
    if (!std::exchange(dictating_, false)) {
      return;
    }
    if (auto* box = controller_->quick_box_.get()) {
      box->SendComposerGesture(mojom::ComposerFocusReason::kDictateStop);
    }
  }

  void EndLivePtt(bool released) {
    if (live_ptt_) {
      release_watchdog_.Stop();
      std::move(live_ptt_).Run(released);
    }
  }

  base::OnceCallback<void(bool)> live_ptt_;
  bool pressed_ = false;
  bool held_ = false;
  bool dictating_ = false;
  base::OneShotTimer hold_;
  base::OneShotTimer release_watchdog_;
#endif
  Kind kind_ = Kind::kComposer;
  const raw_ptr<MagicanShellController> controller_;
  bool registered_ = false;
#if BUILDFLAG(IS_LINUX)
  bool portal_registered_ = false;
  base::WeakPtrFactory<HotkeyRegistrar> portal_weak_factory_{this};
#endif
};

MagicanShellController::MagicanShellController() {
  // Restart and Quit are the browser's own: always owned. Desktop shows the
  // ⌘Q it binds for Quit (tray.rs:379-382).
#if BUILDFLAG(IS_LINUX)
  // Releases the keep-alive the tray holds first.
  TrayItem quit(TraySlot::kApp,
                l10n_util::GetStringUTF16(IDS_MAGICAN_TRAY_QUIT),
                base::BindRepeating(&MagicanShellController::QuitFromTray,
                                    base::Unretained(this)));
#else
  TrayItem quit(TraySlot::kApp,
                l10n_util::GetStringUTF16(IDS_MAGICAN_TRAY_QUIT),
                base::BindRepeating(&QuitBrowser));
#endif
#if BUILDFLAG(IS_LINUX)
  quit.accelerator = ui::Accelerator(ui::VKEY_Q, ui::EF_CONTROL_DOWN);
#else
  quit.accelerator = ui::Accelerator(ui::VKEY_Q, ui::EF_COMMAND_DOWN);
#endif
  tray_menu_.SetOwned(
      tray_menu_.AddDuty({TrayItem(TraySlot::kApp,
                                   l10n_util::GetStringUTF16(
                                       IDS_MAGICAN_TRAY_RESTART),
                                   base::BindRepeating(&RestartBrowser)),
                          std::move(quit)}),
      true);

  // T5: no menu-bar item, quick box, global hotkey or profile keep-alive in
  // a headless browser. Without a profile the shell never starts, and its
  // links go back to the caller (OnBrowserStartupComplete()).
  if (SkipDesktopSingletonWhenHeadless("menu-bar shell")) {
    return;
  }
  ProfileManager* profile_manager = g_browser_process->profile_manager();
  if (!profile_manager) {
    return;
  }
  profile_manager_observation_.Observe(profile_manager);
  PickProfile();
}

void MagicanShellController::PickProfile() {
  ProfileManager* profile_manager = g_browser_process->profile_manager();
  if (profile_ || !profile_manager) {
    return;
  }
  // Prefer the startup (last used) profile if it is already loaded, as C2's
  // automation host does; otherwise the first eligible profile to load.
  if (Profile* last_used = ProfileManager::GetLastUsedProfileIfLoaded()) {
    OnProfileAdded(last_used->GetOriginalProfile());
  }
  for (Profile* profile : profile_manager->GetLoadedProfiles()) {
    OnProfileAdded(profile);
  }
}

MagicanShellController::~MagicanShellController() {
  Stop();
}

void MagicanShellController::OnProfileAdded(Profile* profile) {
  if (profile_ || !IsEligible(profile)) {
    return;
  }
  Start(profile);
}

// static
bool MagicanShellController::IsEligible(Profile* profile) {
  return profile && profile->IsRegularProfile() &&
         !IsProfileDirectoryMarkedForDeletion(profile->GetPath()) &&
         IncognitoModePrefs::GetAvailability(profile) !=
             policy::IncognitoModeAvailability::kForced;
}

void MagicanShellController::OnIncognitoAvailabilityChanged() {
  // Policy now forces Incognito: take the item and the box down. They come
  // back with the next eligible profile load or browser start.
  if (profile_ && !IsEligible(profile_)) {
    Stop();
  }
}

void MagicanShellController::OnProfileMarkedForPermanentDeletion(
    Profile* profile) {
  if (profile != profile_) {
    return;
  }
  // The profile is being deleted: drop the box (its WebContents) before the
  // keep-alive, so the profile can unload, then move to another eligible
  // profile if one is loaded, or wait for the next one.
  Stop();
  PickProfile();
}

void MagicanShellController::OnProfileManagerDestroying() {
  Stop();
  profile_manager_observation_.Reset();
}

void MagicanShellController::OnProfileWillBeDestroyed(Profile* profile) {
  if (profile == profile_) {
    Stop();
  }
}

void MagicanShellController::OnStatusIconClicked() {
#if BUILDFLAG(IS_MAC)
  magican::helpers::RetireNotchCompletionBadge();
  SetNotchCompletionBadge(false, false);
  SetNotchCompletionBadge(false, true);
  const uint64_t generation = app_open_generation_;
  if (!quick_box_ ||
      !quick_box_->Toggle(base::BindOnce(
          &MagicanShellController::OpenStatusMenuIfCurrent,
          weak_factory_.GetWeakPtr(), generation))) {
    OpenStatusMenuIfCurrent(generation);
  }
#else
  ToggleQuickBox();
#endif
}

#if BUILDFLAG(IS_MAC)
void MagicanShellController::OpenStatusMenuIfCurrent(uint64_t generation) {
  if (generation == app_open_generation_ && status_icon_) {
    status_icon_->OpenContextMenu();
  }
}
#endif

void MagicanShellController::ExecuteCommand(int command_id,
                                            int event_flags) {
  tray_menu_.Execute(command_id);
}

TrayMenu::DutyId MagicanShellController::AddTrayDuty(
    std::vector<TrayItem> items) {
  // Not owned yet, so the menu does not change.
  return tray_menu_.AddDuty(std::move(items));
}

void MagicanShellController::SetTrayDutyOwned(TrayMenu::DutyId duty,
                                              bool owned) {
  if (tray_menu_.SetOwned(duty, owned)) {
    RebuildMenu();
  }
}

void MagicanShellController::RemoveTrayDuty(TrayMenu::DutyId duty) {
  const std::vector<int> layout = tray_menu_.Layout();
  tray_menu_.RemoveDuty(duty);
  if (tray_menu_.Layout() != layout) {
    RebuildMenu();
  }
}

void MagicanShellController::SetPendingApprovalCount(uint32_t raw_count) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  // Anything above the cap reads the same ("999+").
  const int count = static_cast<int>(std::min<uint32_t>(
      raw_count, static_cast<uint32_t>(kMaxShownPendingApprovals) + 1));
  if (count == pending_approval_count_) {
    return;
  }
#if BUILDFLAG(IS_LINUX) || BUILDFLAG(IS_MAC)
  const int previous_count = pending_approval_count_;
#endif
  pending_approval_count_ = count;
  ApplyPendingApprovalCount();
#if BUILDFLAG(IS_LINUX)
  ApplyNotification(previous_count);
#endif
#if BUILDFLAG(IS_MAC)
  // BM26 Path A: the first pending approval is "a run needs you". Request
  // Dock attention once for the transition while Magican is not frontmost;
  // a higher count is another ask on the same waiting run(s) and must not
  // re-request. Clearing the count cancels a request activation never
  // fulfilled.
  if (previous_count == 0 && count > 0) {
    chrome::MagicanRequestDockAttention();
  } else if (previous_count > 0 && count == 0) {
    chrome::MagicanCancelDockAttention();
  }
#endif
}

#if BUILDFLAG(IS_LINUX)
void MagicanShellController::ApplyNotification(int previous_count) {
  if (!notifications_) {
    return;
  }
  notifications_->SetPendingCount(
      static_cast<uint32_t>(pending_approval_count_));
  if (pending_approval_count_ == 0) {
    (void)notifications_->SetVisible(false);
  } else if (pending_approval_count_ > previous_count) {
    (void)notifications_->SetVisible(true);
  }
}

void MagicanShellController::OpenApprovals() {
  OpenAppPath("/approvals");
}

void MagicanShellController::OnTrayWatcher(bool available) {
  tray_watcher_present_ = available;
  if (!available) {
    LOG(WARNING) << "Magican: no StatusNotifierWatcher on the session bus, so "
                    "the tray item may not show and the browser will close "
                    "with its last window; Open App stays reachable through "
                    "the desktop actions and notifications";
  }
  UpdateKeepAlive();
}

void MagicanShellController::UpdateKeepAlive() {
  // The item is the user's way back to the browser, so it must outlive the
  // last window, but only while it can be seen: it exists, and a watcher
  // owns its name. If the desktop's tray host goes, so does the hold; if it
  // comes back, StatusIconLinuxDbus registers again and the hold returns.
  // BACKGROUND_MODE_MANAGER is the origin for "keep running in the
  // background with a tray icon"; a Magican origin would need a histogram
  // enum entry. Restart stays allowed.
  const bool want = status_icon_ && tray_watcher_present_;
  if (want && !keep_alive_) {
    keep_alive_ = std::make_unique<ScopedKeepAlive>(
        KeepAliveOrigin::BACKGROUND_MODE_MANAGER,
        KeepAliveRestartOption::ENABLED);
  } else if (!want) {
    keep_alive_.reset();
  }
}

void MagicanShellController::QuitFromTray() {
  keep_alive_.reset();
  QuitBrowser();
}
#endif

void MagicanShellController::SetPendingApprovalCountIfCurrent(
    uint64_t generation,
    uint32_t count) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  if (generation == app_open_generation_) {
    SetPendingApprovalCount(count);
  }
}

void MagicanShellController::Start(Profile* profile) {
  profile_ = profile;
  profile_observation_.Observe(profile);
  profile_pref_registrar_.Init(profile->GetPrefs());
  profile_pref_registrar_.Add(
      policy::policy_prefs::kIncognitoModeAvailability,
      base::BindRepeating(
          &MagicanShellController::OnIncognitoAvailabilityChanged,
          base::Unretained(this)));
#if BUILDFLAG(IS_MAC)
  if (profile->GetPrefs()->FindPreference(theme::kThemeMotionPref)) {
    profile_pref_registrar_.Add(
        theme::kThemeMotionPref,
        base::BindRepeating(&MagicanShellController::ApplyPendingApprovalCount,
                            base::Unretained(this)));
  }
#endif
  // Keep the profile (and the box's page) loaded with every window closed.
  profile_keep_alive_ = ScopedProfileKeepAlive::TryAcquire(
      profile, ProfileKeepAliveOrigin::kMagicanShell);
  hud_window_ = std::make_unique<StubHudWindowAcquisition>();
  hud_session_ = std::make_unique<HudSession>(hud_window_.get());
  draw_window_ = std::make_unique<TutorCoachOverlay>(base::BindRepeating(
      [](base::WeakPtr<MagicanShellController> controller) {
        return controller ? controller->lesson_producer_document_
                          : content::WeakDocumentPtr();
      },
      weak_factory_.GetWeakPtr()));
  draw_engine_ = std::make_unique<DecliningDrawTutorEngine>();
  auto* draw_window = draw_window_.get();
  auto* draw_engine = draw_engine_.get();
  draw_tutor_ = std::make_unique<DrawTutorSession>(draw_window, draw_engine);
  draw_tutor_->SetHudSession(hud_session_.get());
  draw_tutor_->SetLessonStepCallback(base::BindRepeating(
      &MagicanShellController::SyncLessonTapeScope,
      weak_factory_.GetWeakPtr()));
  SetTutorPageCoachPublisher(
      base::BindRepeating(
          [](base::WeakPtr<MagicanShellController> controller,
             content::WebContents* source, LessonStepTarget step) {
            return controller &&
                   controller->PresentLessonStep(source, std::move(step));
          },
          weak_factory_.GetWeakPtr()),
      base::BindRepeating(
          [](base::WeakPtr<MagicanShellController> controller,
             const LessonStepTarget& step) {
            if (controller && controller->draw_tutor_) {
              controller->draw_tutor_->ClearPageLessonStep(step);
#if BUILDFLAG(IS_MAC)
              controller->PushCoachStepDismissalToDrawSurface();
#endif
            }
          },
          weak_factory_.GetWeakPtr()));
#if BUILDFLAG(IS_MAC)
  helpers::SetTutorCoachActionHandler(base::BindRepeating(
      &MagicanShellController::OnTutorCoachHelperAction,
      weak_factory_.GetWeakPtr()));
#endif
  // The notch window is declined until lane H. Geometry stays notchless
  // until a screen reader is installed. Start does not show the orb.
  orb_window_ = std::make_unique<StubNotchOrbAcquisition>();
  orb_geometry_ = std::make_unique<AbsentNotchGeometry>();
  auto* orb_window = orb_window_.get();
  auto* orb_geometry = orb_geometry_.get();
  orb_session_ = std::make_unique<OrbSession>(orb_window, orb_geometry);
  orb_session_->SetTutorSession(draw_tutor_.get());
  quick_box_ = std::make_unique<MagicanQuickBox>(profile);
  quick_box_->SetHudSession(hud_session_.get());
#if BUILDFLAG(IS_MAC)
  if (quick_box_->IsComposerAvailable()) {
    helpers::RegisterAssistComposer(base::BindRepeating(
        [](base::WeakPtr<MagicanShellController> controller,
           const base::FilePath& profile_path,
           helpers::AssistValidity current,
           base::OnceCallback<void(bool)> reply) {
          if (!controller || !controller->quick_box_ || !controller->profile_ ||
              controller->profile_->GetPath() != profile_path) {
            std::move(reply).Run(false);
            return;
          }
          controller->quick_box_->ShowForAssist(std::move(current),
                                                std::move(reply));
        },
        weak_factory_.GetWeakPtr()));
    helpers::RegisterDesktopComposer(base::BindRepeating(
        [](base::WeakPtr<MagicanShellController> controller,
           std::optional<helpers::OrbComposerAnchor> anchor) {
          if (controller && controller->quick_box_) {
            controller->quick_box_->ToggleVoice(
                anchor ? std::optional(gfx::Point(anchor->x, anchor->y))
                       : std::nullopt);
          }
        },
        weak_factory_.GetWeakPtr()));
    quick_box_->PrepareVoiceEar();
  }
#endif
  hotkey_ = HotkeyFromCommandLine();
  if (!hotkey_.IsEmpty() || BUILDFLAG(IS_LINUX)) {
    hotkey_registrar_ = std::make_unique<HotkeyRegistrar>(this, hotkey_);
  }
#if BUILDFLAG(IS_MAC)
  helpers::Supervisor::SetComposerShortcutObserver(
      base::BindRepeating(&MagicanShellController::ApplySavedComposerShortcut,
                          weak_factory_.GetWeakPtr()));
#endif
#if BUILDFLAG(IS_MAC)
  helpers::Supervisor::SetVoiceChordsObserver(base::BindRepeating(
      &MagicanShellController::ApplySavedVoiceChords,
      weak_factory_.GetWeakPtr()));
#endif
  TrayItem quick_automate(
      TraySlot::kQuickAutomate, kQuickAutomateLabel,
      base::BindRepeating(&MagicanShellController::ShowQuickBox,
                          base::Unretained(this)));
  std::vector<TrayItem> shell_items;
  shell_items.push_back(std::move(quick_automate));
  shell_items.emplace_back(
      TraySlot::kOpenApp, kOpenAppLabel,
      base::BindRepeating(&MagicanShellController::OpenApp,
                          base::Unretained(this)));
#if !BUILDFLAG(IS_LINUX)
  // The macOS settings page is served by the browser even with the engine down.
  shell_items.emplace_back(
      TraySlot::kSettings, kThisMacLabel,
      base::BindRepeating(&MagicanShellController::ViewLogs,
                          base::Unretained(this)));
  shell_items.back().accelerator =
      ui::Accelerator(ui::VKEY_OEM_COMMA, ui::EF_COMMAND_DOWN);
#endif
  shell_duty_ = tray_menu_.AddDuty(std::move(shell_items));
  tray_menu_.SetOwned(shell_duty_, true);
  AddSurfaceDuty();
  ShowStatusIcon();
#if BUILDFLAG(IS_LINUX)
  // The tray may be missing (GNOME without the AppIndicator extension), so a
  // waiting approval also reaches the user as a desktop notification, whose
  // Open action leads to the attention window.
  notifications_ = std::make_unique<os::LinuxNotifications>(
      profile, base::BindRepeating(&MagicanShellController::OpenApprovals,
                                   weak_factory_.GetWeakPtr()));
  ApplyNotification(/*previous_count=*/0);
  tray_ = std::make_unique<os::LinuxTray>();
  tray_->Watch(base::BindRepeating(&MagicanShellController::OnTrayWatcher,
                                   weak_factory_.GetWeakPtr()));
#endif
  if (held_attention_link_) {
    // Not from inside the profile manager's notification.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE,
        base::BindOnce(&MagicanShellController::OpenHeldAttentionLink,
                       weak_factory_.GetWeakPtr()));
  }
  if (held_quick_automate_) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE,
        base::BindOnce(&MagicanShellController::ShowHeldQuickAutomate,
                       weak_factory_.GetWeakPtr()));
  }
  // G2's /host/app/open route (host_routes, app_open_bridge.h) reaches the
  // shell through this hook. The gateway's accept thread runs it and never
  // waits. A path ResolveAppPath refuses (a pure parse, safe on that
  // thread) is kRefused, a fixed 400, and nothing is posted. Otherwise the
  // path is copied and posted to the UI thread: kPosted when posted,
  // kShellAbsent (a 503) when the post fails.
  // The post is tied to this registration: it carries the controller's
  // WeakPtr and the registration generation, and the UI thread drops it if
  // the shell stopped or restarted (perhaps with another profile) since
  // (X1 r2 I6). The accept thread only copies the WeakPtr; it is
  // dereferenced on the UI thread, where the task runs.
  ++app_open_generation_;
  // Tie gateway badge updates to this registration, like /host/app/open.
  magican::host::SetPendingApprovalsHandler(base::BindRepeating(
      [](base::WeakPtr<MagicanShellController> controller,
         uint64_t generation, unsigned int count) {
        const bool posted = content::GetUIThreadTaskRunner({})->PostTask(
            FROM_HERE,
            base::BindOnce(
                &MagicanShellController::SetPendingApprovalCountIfCurrent,
                std::move(controller), generation, count));
        return posted ? magican::host::AppOpenResult::kPosted
                      : magican::host::AppOpenResult::kShellAbsent;
      },
      weak_factory_.GetWeakPtr(), app_open_generation_));
  magican::host::SetOpenAppPathHandler(base::BindRepeating(
      [](base::WeakPtr<MagicanShellController> controller, uint64_t generation,
         std::string_view path) {
        if (!ResolveAppPath(path)) {
          // Neither the path nor the request body is logged: the path may
          // name a user's item.
          LOG(WARNING) << "Magican: /host/app/open refused a path that is "
                          "not a UI path";
          return magican::host::AppOpenResult::kRefused;
        }
        const bool posted = content::GetUIThreadTaskRunner({})->PostTask(
            FROM_HERE,
            base::BindOnce(&MagicanShellController::OpenAppPathIfCurrent,
                           std::move(controller), generation,
                           std::string(path)));
        return posted ? magican::host::AppOpenResult::kPosted
                      : magican::host::AppOpenResult::kShellAbsent;
      },
      weak_factory_.GetWeakPtr(), app_open_generation_));
#if BUILDFLAG(IS_MAC)
  // The gateway's /host/ui/android-observation route (desktop-removal B4)
  // reaches the approval page through this hook, under the same generation.
  // The route has already checked the caller's origin and the trust mode;
  // the request only records the mode and opens the page, and nothing is
  // approved without a user gesture there.
  magican::host::SetAndroidObservationOpener(base::BindRepeating(
      [](base::WeakPtr<MagicanShellController> controller, uint64_t generation,
         std::string_view trust_mode) {
        return content::GetUIThreadTaskRunner({})->PostTask(
            FROM_HERE,
            base::BindOnce(&MagicanShellController::
                               OpenAndroidObservationApprovalIfCurrent,
                           std::move(controller), generation,
                           std::string(trust_mode)));
      },
      weak_factory_.GetWeakPtr(), app_open_generation_));
#endif
  // After the generation bump above, so a reply from this Start matches.
  RefreshTrayStatus();
#if BUILDFLAG(IS_MAC)
  tray_status_timer_.Start(FROM_HERE, base::Seconds(15), this,
                           &MagicanShellController::RefreshTrayStatus);
#endif
}

void MagicanShellController::OpenAppPathIfCurrent(uint64_t generation,
                                                  const std::string& path) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  if (generation != app_open_generation_) {
    return;
  }
  OpenAppPath(path);
}

#if BUILDFLAG(IS_MAC)
void MagicanShellController::OpenAndroidObservationApprovalIfCurrent(
    uint64_t generation,
    const std::string& trust_mode) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  if (generation != app_open_generation_ || !profile_ ||
      !magican::android_observation::RequestApproval(*profile_,
                                                     trust_mode)) {
    return;
  }
  // One approval tab: a repeated request focuses it rather than stacking
  // tabs, as Desktop focused its one Settings window.
  NavigateParams params(
      profile_.get(),
      GURL(magican::android_observation::kAndroidObservationUrl),
      ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
  params.disposition = WindowOpenDisposition::kSingletonTab;
  params.window_action = NavigateParams::WindowAction::kShowWindow;
  ::Navigate(&params);
}
#endif  // BUILDFLAG(IS_MAC)

void MagicanShellController::Stop() {
  // The route answers "shell absent" again until the next Start(), and any
  // open still in flight from this registration is dropped (X1 r2 I6).
  ++app_open_generation_;
  status_refresh_generation_.reset();
  status_refresh_again_ = false;
#if BUILDFLAG(IS_MAC)
  tray_status_timer_.Stop();
  tray_action_ids_.clear();
  next_orb_menu_ = {};
  rendered_orb_menu_ = {};
  lifecycle_command_ids_.fill(0);
  tray_orb_status_id_ = 0;
  update_subscription_ = {};
  tray_menu_.RemoveDuty(app_update_duty_);
  tray_menu_.RemoveDuty(backend_update_duty_);
  app_update_duty_ = {};
  backend_update_duty_ = {};
  app_update_command_id_ = 0;
  backend_update_status_id_ = 0;
  backend_update_command_id_ = 0;
  next_update_revision_ = 0;
  rendered_update_revision_ = 0;
#endif
  magican::host::SetOpenAppPathHandler({});
  magican::host::SetPendingApprovalsHandler({});
#if BUILDFLAG(IS_MAC)
  magican::host::SetAndroidObservationOpener({});
  // Retiring this profile also retires its waiting approvals and Dock request.
  chrome::MagicanCancelDockAttention();
  // A new profile must wait for its own first count before showing a badge.
  pending_approval_count_ = 0;
  notch_completion_badge_ = false;
  notch_needs_you_badge_ = false;
#endif
#if BUILDFLAG(IS_LINUX)
  // They hold the profile, which goes with this Stop().
  notifications_.reset();
  tray_.reset();
  // With no item left, nothing is a reason to keep the process up.
  keep_alive_.reset();
#endif
  HideStatusIcon();
  tray_menu_.RemoveDuty(shell_duty_);
  tray_menu_.RemoveDuty(surface_duty_);
  shell_duty_ = TrayMenu::DutyId();
  surface_duty_ = TrayMenu::DutyId();
  status_command_id_ = 0;
  runtime_command_id_ = 0;
#if BUILDFLAG(IS_MAC)
  helpers::Supervisor::SetComposerShortcutObserver({});
  helpers::Supervisor::SetVoiceChordsObserver({});
  live_ptt_registrar_.reset();
  live_ptt_requested_.reset();
  live_ptt_chord_ = ui::Accelerator();
  live_ptt_conflict_ = false;
  shortcut_recording_ = false;
  helpers::RegisterAssistComposer({});
  helpers::RegisterDesktopComposer({});
#endif
  hotkey_registrar_.reset();
#if BUILDFLAG(IS_MAC)
  composer_shortcut_note_ = nullptr;
  orb_quick_automate_box_.reset();
#endif
  if (quick_box_) {
    quick_box_->Hide();
    quick_box_->SetHudSession(nullptr);
  }
  quick_box_.reset();
  // The orb session reads the draw session, so it goes first.
  if (orb_session_) {
    orb_session_->SetTutorSession(nullptr);
  }
  orb_session_.reset();
  orb_geometry_.reset();
  orb_window_.reset();
  // The draw session holds the HUD session, so it goes first.
  SetTutorPageCoachPublisher({}, {});
#if BUILDFLAG(IS_MAC)
  helpers::SetTutorCoachActionHandler({});
#endif
  if (draw_tutor_) {
    draw_tutor_->SetHudSession(nullptr);
  }
  draw_tutor_.reset();
  draw_engine_.reset();
  draw_window_.reset();
  hud_session_.reset();
  hud_window_.reset();
  attention_window_.reset();
  live_work_window_.reset();
  profile_keep_alive_.reset();
  profile_pref_registrar_.Reset();
  profile_observation_.Reset();
  profile_ = nullptr;
}

void MagicanShellController::ShowStatusIcon() {
  if (status_icon_) {
    return;
  }
  StatusTray* status_tray = g_browser_process->status_tray();
  if (!status_tray) {
    return;
  }
  status_icon_ = status_tray->CreateStatusIcon(
      StatusTray::OTHER_ICON, TrayIconImage(pending_approval_count_),
      TrayToolTip(pending_approval_count_));
  if (!status_icon_) {
    return;
  }
  status_icon_->AddObserver(this);
  // Primary click toggles the box; secondary click opens the menu.
  status_icon_->SetOpenMenuWithSecondaryClick(true);
  status_icon_->SetImageTemplate(true);
  RebuildMenu();
#if !BUILDFLAG(IS_LINUX)
  if (pending_approval_count_ > 0) {
    ApplyPendingApprovalCount();
  }
#endif
}

#if BUILDFLAG(IS_MAC)
void MagicanShellController::ApplySavedComposerShortcut(
    std::optional<ui::Accelerator> accelerator,
    bool recording) {
  shortcut_recording_ = recording;
  UpdateLivePttRegistration();
  composer_shortcut_note_ = nullptr;
  if (recording) {
    hotkey_registrar_.reset();
    composer_shortcut_note_ = "Finish editing the shortcut to resume it.";
    RebuildMenu();
    return;
  }

  const bool launch_override =
      base::CommandLine::ForCurrentProcess()->HasSwitch(kQuickHotkeySwitch);
  if (!launch_override && !chrome::features::IsMagicanComposerPanelEnabled()) {
    return;
  }
  if (launch_override) {
    accelerator = HotkeyFromCommandLine();
    composer_shortcut_note_ = "The launch switch sets this shortcut.";
  }
  if (!accelerator ||
      (!accelerator->IsEmpty() && !accelerator->IsAltDown() &&
       !accelerator->IsCtrlDown() && !accelerator->IsCmdDown())) {
    composer_shortcut_note_ = "Use a shortcut with Control, Option or Command.";
  } else if (accelerator->IsEmpty()) {
    hotkey_ = *accelerator;
    hotkey_registrar_.reset();
  } else if (*accelerator != hotkey_ || !hotkey_registrar_ ||
             !hotkey_registrar_->registered()) {
    auto next = std::make_unique<HotkeyRegistrar>(this, *accelerator);
    if (next->registered()) {
      hotkey_ = *accelerator;
      hotkey_registrar_ = std::move(next);
    } else {
      composer_shortcut_note_ = "That shortcut is unavailable or in use.";
    }
  }
  if (!hotkey_registrar_ && !hotkey_.IsEmpty()) {
    // Ending shortcut recording first restores the previous registration
    // if the replacement could not be acquired.
    hotkey_registrar_ = std::make_unique<HotkeyRegistrar>(this, hotkey_);
  }
  RebuildMenu();
}

void MagicanShellController::ApplySavedVoiceChords(
    std::optional<ui::Accelerator> voice_note,
    std::optional<ui::Accelerator> live_ptt) {
  live_ptt_requested_ = live_ptt;
  UpdateLivePttRegistration();
  voice_note_dictating_ = false;
  if (!voice_note || voice_note->IsEmpty()) {
    voice_note_registrar_.reset();
    voice_note_chord_ = ui::Accelerator();
    voice_note_conflict_ = false;
    return;
  }
  if (voice_note_registrar_ && voice_note_registrar_->registered() &&
      voice_note_chord_ == *voice_note) {
    // Unchanged and still registered: rebuilding the registrar would
    // drop the chord — RegisterAccelerator refuses a duplicate.
    return;
  }
  auto next = std::make_unique<HotkeyRegistrar>(
      this, *voice_note, HotkeyRegistrar::Kind::kVoiceNote);
  if (next->registered()) {
    voice_note_chord_ = *voice_note;
    voice_note_registrar_ = std::move(next);
    voice_note_conflict_ = false;
  } else {
    // Keep the still-live previous registration (if any) and record the
    // refusal so the mapping can surface the conflict.
    voice_note_conflict_ = true;
  }
}

void MagicanShellController::UpdateLivePttRegistration() {
  if (shortcut_recording_) {
    live_ptt_registrar_.reset();
    return;
  }
  if (!live_ptt_requested_ || live_ptt_requested_->IsEmpty()) {
    live_ptt_registrar_.reset();
    live_ptt_chord_ = ui::Accelerator();
    live_ptt_conflict_ = false;
    return;
  }
  if (live_ptt_registrar_ && live_ptt_chord_ == *live_ptt_requested_) {
    live_ptt_conflict_ = false;
    return;
  }
  auto next = std::make_unique<HotkeyRegistrar>(
      this, *live_ptt_requested_, HotkeyRegistrar::Kind::kLivePtt);
  live_ptt_conflict_ = !next->registered();
  if (!live_ptt_conflict_) {
    live_ptt_chord_ = *live_ptt_requested_;
    live_ptt_registrar_ = std::move(next);
  } else if (!live_ptt_registrar_ && !live_ptt_chord_.IsEmpty()) {
    // The editor temporarily releases the old shortcut. Restore it if a
    // replacement cannot be acquired, without reporting the new one as live.
    auto previous = std::make_unique<HotkeyRegistrar>(
        this, live_ptt_chord_, HotkeyRegistrar::Kind::kLivePtt);
    if (previous->registered()) {
      live_ptt_registrar_ = std::move(previous);
    }
  }
}

void MagicanShellController::OnVoiceNoteChord() {
  if (!quick_box_) {
    return;
  }
  // The Voice note is the panel's own dictate (a decision of 14 Dec):
  // press opens the panel and starts recording, pressing again stops it
  // and leaves the transcription in the quick chat as a draft, never
  // sent.
  if (!quick_box_->IsShowing()) {
    quick_box_->Show();
  }
  if (quick_box_->SendComposerGesture(
          voice_note_dictating_ ? mojom::ComposerFocusReason::kDictateStop
                                : mojom::ComposerFocusReason::kDictateStart)) {
    voice_note_dictating_ = !voice_note_dictating_;
  }
}
#endif

void MagicanShellController::AddComposerShortcutMapping(
    base::DictValue& mapping) const {
  const bool active = hotkey_registrar_ && hotkey_registrar_->registered();
  mapping.Set("composer_shortcut_active", active);
#if BUILDFLAG(IS_MAC)
  mapping.Set("composer_shortcut_hold",
              active && quick_box_ && quick_box_->IsComposerAvailable());
#endif
  if (active) {
    mapping.Set("composer_shortcut_binding",
                base::UTF16ToUTF8(hotkey_.GetShortcutText()));
  }
#if BUILDFLAG(IS_MAC)
  if (composer_shortcut_note_) {
    mapping.Set("composer_shortcut_note", composer_shortcut_note_);
  }
#endif
}

void MagicanShellController::AddVoiceChordMapping(
    base::DictValue& mapping) const {
  const bool voice_note_active =
      voice_note_registrar_ && voice_note_registrar_->registered();
  mapping.Set("voice_note_active", voice_note_active);
  if (voice_note_active) {
    mapping.Set(
        "voice_note_binding",
        base::UTF16ToUTF8(voice_note_chord_.GetShortcutText()));
  }
  if (voice_note_conflict_) {
    mapping.Set("voice_note_note", "Shortcut in use by another app");
  }
#if BUILDFLAG(IS_MAC)
  mapping.Set("live_ptt_active", live_ptt_registrar_ != nullptr);
  if (live_ptt_registrar_) {
    mapping.Set("live_ptt_binding",
                base::UTF16ToUTF8(live_ptt_chord_.GetShortcutText()));
  }
  if (live_ptt_conflict_) {
    mapping.Set("live_ptt_note", "Shortcut unavailable or already in use.");
  }
#else
  mapping.Set("live_ptt_active", false);
#endif
}

void MagicanShellController::RebuildMenu() {
  if (!status_icon_) {
    return;
  }
  // Never while the menu is open: an open Cocoa menu keeps its items, and
  // StatusIconMac only swaps its model pointer, so a click there would reach
  // the destroyed model (self r1, Important). A rebuild asked for from
  // ExecuteCommand() waits too, since the menu's close notification is
  // posted and arrives after the command; it runs once that lands.
  if (tray_menu_opens_ > 0) {
    rebuild_pending_ = true;
    return;
  }
  auto menu = std::make_unique<TrayMenuModel>(this);
  StatusIconMenuModel* section = menu.get();
#if BUILDFLAG(IS_MAC)
  std::optional<TraySlot> nested;
#endif
  for (int command_id : tray_menu_.Layout()) {
    if (command_id == kTraySeparator) {
      menu->AddSeparator(ui::NORMAL_SEPARATOR);
      continue;
    }
    const TrayItem* item = tray_menu_.FindItem(command_id);
    CHECK(item);
#if BUILDFLAG(IS_MAC)
    const auto slot = item->slot;
    if (slot == TraySlot::kOrb || slot == TraySlot::kScreen ||
        slot == TraySlot::kServices) {
      if (nested != slot) {
        const char16_t* label = slot == TraySlot::kOrb      ? u"Ambient Orb"
                                : slot == TraySlot::kScreen ? u"Screen"
                                                            : u"Services";
        section = menu->AddSection(slot, label);
      }
      nested = slot;
    } else {
      nested.reset();
      section = menu.get();
    }
#endif
    section->AddItem(command_id, item->label);
    const auto accelerator =
        item->slot == TraySlot::kQuickAutomate
            ? hotkey_registrar_ && hotkey_registrar_->registered()
                  ? std::optional(hotkey_)
                  : std::nullopt
            : item->accelerator;
    if (accelerator) {
      section->SetAcceleratorForCommandId(command_id, &*accelerator);
      section->SetForceShowAcceleratorForItemAt(section->GetItemCount() - 1,
                                                true);
    }
    if (!item->enabled) {
      section->SetEnabledAt(section->GetItemCount() - 1, false);
    }
  }
#if BUILDFLAG(IS_MAC)
  rendered_orb_menu_ = next_orb_menu_;
  rendered_update_revision_ = next_update_revision_;
#endif
  status_icon_->SetContextMenu(std::move(menu));
}

void MagicanShellController::OnTrayMenuOpened() {
  ++tray_menu_opens_;
  RefreshTrayStatus();
}

void MagicanShellController::OnTrayMenuClosed() {
  if (tray_menu_opens_ > 0) {
    --tray_menu_opens_;
  }
  if (tray_menu_opens_ == 0 && rebuild_pending_) {
    rebuild_pending_ = false;
    // Not from inside the closing model's callback, which the rebuild
    // destroys.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&MagicanShellController::RebuildMenu,
                                  weak_factory_.GetWeakPtr()));
  }
}

#if BUILDFLAG(IS_MAC)
void MagicanShellController::SetNotchCompletionBadge(bool visible,
                                                     bool needs_you) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  if (visible && (!profile_ || !status_icon_)) return;
  bool& badge = needs_you ? notch_needs_you_badge_ : notch_completion_badge_;
  if (badge == visible) return;
  badge = visible;
  if (visible) {
    // The menu-bar item presents one notch state at a time. A Needs-you
    // arrival supersedes a completion pop; a later completion can replace
    // the amber marker once the wait has been handled.
    (needs_you ? notch_completion_badge_ : notch_needs_you_badge_) = false;
  }
  ApplyPendingApprovalCount();
}
#endif

void MagicanShellController::ApplyPendingApprovalCount() {
  if (!status_icon_) {
    return;
  }
#if BUILDFLAG(IS_LINUX)
  // StatusNotifierItem presents the image. Linux StatusIcon does not render
  // SetTitle as a badge.
  status_icon_->SetImage(TrayIconImage(pending_approval_count_));
#else
#if BUILDFLAG(IS_MAC)
  const auto level = motion::MotionLevelFor(profile_ ? profile_->GetPrefs() : nullptr);
  const bool show_completion = pending_approval_count_ == 0 &&
                               notch_completion_badge_ &&
                               !notch_needs_you_badge_;
  status_icon_->SetTitle(PendingApprovalTitle(pending_approval_count_));
  status_icon_->SetAttentionBadge(pending_approval_count_ > 0 ||
                                      notch_needs_you_badge_,
                                  level != motion::Level::kStill);
  status_icon_->SetCompletionBadge(show_completion,
      level == motion::Level::kStill ? 0.0 : 0.42,
      level == motion::Level::kFull);
#else
  status_icon_->SetTitle(PendingApprovalTitle(pending_approval_count_));
#endif
#endif
#if BUILDFLAG(IS_MAC)
  const std::u16string tooltip =
      pending_approval_count_ > 0
          ? TrayToolTip(pending_approval_count_)
          : notch_needs_you_badge_ ? u"Magican: needs you"
          : notch_completion_badge_ ? u"Magican: run finished"
                                    : TrayToolTip(0);
  status_icon_->SetToolTip(tooltip);
#else
  status_icon_->SetToolTip(TrayToolTip(pending_approval_count_));
#endif
}

void MagicanShellController::ShowQuickBox() {
  if (quick_box_) {
    quick_box_->Show();
  }
}

void MagicanShellController::HideStatusIcon() {
  if (!status_icon_) {
    return;
  }
  status_icon_->RemoveObserver(this);
  // The icon's menu goes with it, and its close notification may never
  // come; a later Start() must not find the menu "open" (self r2 M1).
  tray_menu_opens_ = 0;
  rebuild_pending_ = false;
  // Clear the raw_ptr before the icon is destroyed.
  StatusIcon* status_icon = status_icon_;
  status_icon_ = nullptr;
  if (StatusTray* status_tray = g_browser_process->status_tray()) {
    status_tray->RemoveStatusIcon(status_icon);
  }
}

void MagicanShellController::ToggleQuickBox() {
  if (quick_box_) {
    quick_box_->Toggle();
  }
}

void MagicanShellController::OpenApp() {
  OpenInTab(GURL(kHomeUrl));
}

void MagicanShellController::ViewLogs() {
  // This Mac, which the browser serves with the engine down (ViewLogsUrl()).
  OpenInTab(ViewLogsUrl());
}

TrayItem MagicanShellController::ActionRow(TraySlot slot,
                                           std::u16string label,
                                           TrayAction action) {
  return TrayItem(slot, std::move(label),
                  base::BindRepeating(&MagicanShellController::RunSurfaceAction,
                                      weak_factory_.GetWeakPtr(), action));
}

TrayItem MagicanShellController::LifecycleRow(TraySlot slot,
                                              std::u16string label,
                                              TrayLifecycle which) {
  auto run = &MagicanShellController::RunTrayLifecycle;
  return TrayItem(slot, std::move(label),
                  base::BindRepeating(run, weak_factory_.GetWeakPtr(), which));
}

void MagicanShellController::AddSurfaceDuty() {
  std::vector<TrayItem> items;
  items.push_back(DisabledLabel(TraySlot::kStatus, u"Magican"));
  items.push_back(DisabledLabel(TraySlot::kRuntime, u"Runtime"));
#if BUILDFLAG(IS_MAC)
  std::vector<std::pair<TrayAction, size_t>> action_indices;
  const auto add_action = [&](TraySlot slot, std::u16string label,
                              TrayAction action) {
    action_indices.emplace_back(action, items.size());
    items.push_back(ActionRow(slot, std::move(label), action));
    items.back().enabled = false;
  };
  const size_t orb_status = items.size();
  items.push_back(DisabledLabel(TraySlot::kOrb, u"Orb unavailable"));
  add_action(TraySlot::kOrb, u"Show Orb", TrayAction::kOrbToggle);
  add_action(TraySlot::kOrb, u"Talk Now", TrayAction::kOrbTalk);
  add_action(TraySlot::kOrb, u"Pause for 1 Hour", TrayAction::kOrbPause);
  add_action(TraySlot::kOrb, u"Wake Orb", TrayAction::kOrbArm);
  add_action(TraySlot::kScreen, u"Screenshot + Ask", TrayAction::kScreenAsk);
  add_action(TraySlot::kScreen, u"Pick Region + Ask",
             TrayAction::kScreenRegion);
  add_action(TraySlot::kScreen, u"Record Clip (press again to stop)",
             TrayAction::kScreenClip);
  add_action(TraySlot::kScreen, u"Watch Screen (press again to stop)",
             TrayAction::kScreenWatch);

  const size_t lifecycle = items.size();
  items.push_back(LifecycleRow(TraySlot::kRuntimeControls, u"Start",
                               TrayLifecycle::kStart));
  items.push_back(LifecycleRow(TraySlot::kRuntimeControls, u"Stop",
                               TrayLifecycle::kStop));
  items.push_back(LifecycleRow(TraySlot::kRuntimeControls, u"Restart",
                               TrayLifecycle::kRestart));
  for (size_t i = lifecycle; i < items.size(); ++i) {
    items[i].enabled = false;
  }
  add_action(TraySlot::kServices, u"Restart Magician backend",
             TrayAction::kRestartMagicianBackend);
  add_action(TraySlot::kServices, u"Stop Magician backend",
             TrayAction::kStopMagicianBackend);
  add_action(TraySlot::kServices, u"Restart Supervisor",
             TrayAction::kRestartSupervisor);
  add_action(TraySlot::kServices, u"Stop Supervisor",
             TrayAction::kStopSupervisor);
  items.push_back(DisabledLabel(TraySlot::kServices, u"Restart UI Dev Server"));
  items.push_back(DisabledLabel(TraySlot::kServices, u"Stop UI Dev Server"));
#else
  items.push_back(DisabledLabel(TraySlot::kRuntimeControls, u"Start"));
  items.push_back(DisabledLabel(TraySlot::kRuntimeControls, u"Stop"));
  items.push_back(DisabledLabel(TraySlot::kRuntimeControls, u"Restart"));
  items.push_back(
      DisabledLabel(TraySlot::kServices, u"Restart Magician backend"));
  items.push_back(DisabledLabel(TraySlot::kServices, u"Stop Magician backend"));
  items.push_back(DisabledLabel(TraySlot::kServices, u"Restart Supervisor"));
  items.push_back(DisabledLabel(TraySlot::kServices, u"Stop Supervisor"));
  items.push_back(DisabledLabel(TraySlot::kServices, u"Restart UI Dev Server"));
  items.push_back(DisabledLabel(TraySlot::kServices, u"Stop UI Dev Server"));
  items.push_back(DisabledLabel(TraySlot::kUpdates, u"Check for Updates…"));
#endif

  surface_duty_ = tray_menu_.AddDuty(std::move(items));
  tray_menu_.SetOwned(surface_duty_, true);
  const std::vector<int> ids = tray_menu_.CommandIdsFor(surface_duty_);
  status_command_id_ = ids[0];
  runtime_command_id_ = ids[1];
#if BUILDFLAG(IS_MAC)
  for (const auto& [action, index] : action_indices) {
    tray_action_ids_.emplace(action, ids[index]);
  }
  for (size_t i = 0; i < lifecycle_command_ids_.size(); ++i) {
    lifecycle_command_ids_[i] = ids[lifecycle + i];
  }
  tray_orb_status_id_ = ids[orb_status];
  AddUpdateDuty();
#endif
}

void MagicanShellController::RunSurfaceAction(TrayAction action) {
#if BUILDFLAG(IS_MAC)
  using helpers::OrbTrayAction;
  using helpers::ScreenAction;
  switch (action) {
    case TrayAction::kOrbToggle:
      helpers::TriggerOrbTrayAction(OrbTrayAction::kToggleVisibility,
                                    rendered_orb_menu_.lease,
                                    rendered_orb_menu_.visible);
      break;
    case TrayAction::kOrbTalk:
      helpers::TriggerOrbTrayAction(OrbTrayAction::kTalk,
                                    rendered_orb_menu_.lease, false);
      break;
    case TrayAction::kOrbPause:
      helpers::TriggerOrbTrayAction(OrbTrayAction::kPauseOrResume,
                                    rendered_orb_menu_.lease,
                                    rendered_orb_menu_.paused);
      break;
    case TrayAction::kOrbArm:
      helpers::TriggerOrbTrayAction(OrbTrayAction::kArmOrRest,
                                    rendered_orb_menu_.lease,
                                    rendered_orb_menu_.armed);
      break;
    case TrayAction::kScreenAsk:
      helpers::TriggerDesktopScreenAction(ScreenAction::kAsk);
      break;
    case TrayAction::kScreenRegion:
      helpers::TriggerDesktopScreenAction(ScreenAction::kRegion);
      break;
    case TrayAction::kScreenClip:
      helpers::TriggerDesktopScreenAction(ScreenAction::kClip);
      break;
    case TrayAction::kScreenWatch:
      helpers::TriggerDesktopScreenAction(ScreenAction::kWatch);
      break;
    case TrayAction::kRestartMagicianBackend:
    case TrayAction::kStopMagicianBackend:
      RunTrayBackend(action == TrayAction::kRestartMagicianBackend);
      break;
    case TrayAction::kRestartSupervisor:
    case TrayAction::kStopSupervisor:
      RunTrayLifecycle(action == TrayAction::kRestartSupervisor
                           ? TrayLifecycle::kRestart
                           : TrayLifecycle::kStop);
      break;
    case TrayAction::kRestartUiDevServer:
    case TrayAction::kStopUiDevServer:
      break;
  }
#endif
}

#if BUILDFLAG(IS_MAC)
const char* MagicanShellController::TrayLifecycleName(TrayLifecycle which) {
  switch (which) {
    case TrayLifecycle::kStart:
      return "start_container";
    case TrayLifecycle::kStop:
      return "stop_container";
    case TrayLifecycle::kRestart:
      return "restart_container";
  }
  NOTREACHED();
}

magican::runtime::LifecycleCommand
MagicanShellController::TrayLifecycleCommand(TrayLifecycle which) {
  using Command = magican::runtime::LifecycleCommand;
  switch (which) {
    case TrayLifecycle::kStart:
      return Command::kStartContainer;
    case TrayLifecycle::kStop:
      return Command::kStopContainer;
    case TrayLifecycle::kRestart:
      return Command::kRestartContainer;
  }
  NOTREACHED();
}
#endif

#if !BUILDFLAG(IS_MAC)
void MagicanShellController::RunTrayLifecycle(TrayLifecycle) {}
#else
void MagicanShellController::RunTrayLifecycle(TrayLifecycle which) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  auto factory = BrowserUrlLoader(profile_);
  if (!factory) {
    return;
  }
  using Reply = magican::runtime::RuntimeLifecycleService::Reply;
  const uint64_t generation = app_open_generation_;
  const char* const name = TrayLifecycleName(which);
  auto* service = &magican::runtime::RuntimeLifecycleService::GetInstance();
  auto on_done = base::BindOnce(
      [](base::WeakPtr<MagicanShellController> controller, uint64_t generation,
         const char* name, Reply reply) {
        if (!controller || controller->app_open_generation_ != generation) {
          return;
        }
        const bool ok = reply.result.has_value();
        controller->FinishTrayLifecycle(generation, name, ok);
      },
      weak_factory_.GetWeakPtr(), generation, name);
  service->Run(TrayLifecycleCommand(which), std::move(factory), {},
               std::move(on_done));
}
#endif

void MagicanShellController::FinishTrayLifecycle(uint64_t generation,
                                                 const char* command_name,
                                                 bool ok) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  if (generation != app_open_generation_) {
    return;
  }
  // The error string can name a path. Keep the command name only.
  if (!ok) {
    LOG(WARNING) << "Magican tray: " << command_name << " failed";
  }
  RefreshTrayStatus();
}

#if BUILDFLAG(IS_MAC)
void MagicanShellController::AddUpdateDuty() {
  std::vector<TrayItem> rows;
  rows.emplace_back(TraySlot::kUpdates, u"Check for Updates…",
                    base::BindRepeating(&MagicanShellController::ClickAppUpdate,
                                        base::Unretained(this)));
  rows.push_back(
      DisabledLabel(TraySlot::kUpdates, u"Runtime image not checked"));
  app_update_duty_ = tray_menu_.AddDuty(std::move(rows));
  const auto ids = tray_menu_.CommandIdsFor(app_update_duty_);
  app_update_command_id_ = ids[0];
  backend_update_status_id_ = ids[1];
  backend_update_duty_ = tray_menu_.AddDuty(
      {TrayItem(TraySlot::kUpdates, u"Update Magican’s backend",
                base::BindRepeating(&MagicanShellController::ClickBackendUpdate,
                                    base::Unretained(this)))});
  backend_update_command_id_ =
      tray_menu_.CommandIdsFor(backend_update_duty_).front();

  update_subscription_ = runtime::UpdateScheduler::Get().Observe(
      base::BindRepeating(&MagicanShellController::RefreshUpdateMenu,
                          weak_factory_.GetWeakPtr()));
  RefreshUpdateMenu();
}

void MagicanShellController::RefreshUpdateMenu() {
  using runtime::AppUpdateStatus;
  using runtime::BackendUpdateStatus;
  const auto& state = runtime::UpdateScheduler::Get().state();
  next_update_revision_ = state.revision;

  std::u16string label = u"Check for Updates…";
  bool enabled = state.backend != BackendUpdateStatus::kApplying;
  switch (state.app) {
    case AppUpdateStatus::kIdle:
      break;
    case AppUpdateStatus::kChecking:
      label = u"Checking…";
      enabled = false;
      break;
    case AppUpdateStatus::kAvailable:
      label = u"Magican " + base::UTF8ToUTF16(state.version) + u" is available";
      break;
    case AppUpdateStatus::kDownloading:
      label = u"Downloading…";
      if (state.download_percent >= 0) {
        label += u" " + base::NumberToString16(state.download_percent) + u"%";
      }
      enabled = false;
      break;
    case AppUpdateStatus::kRestart:
      label = u"Restart to finish the update";
      break;
    case AppUpdateStatus::kCurrent:
      label = u"Magican is up to date";
      break;
    case AppUpdateStatus::kManualDownload:
      label = u"Download Magican " + base::UTF8ToUTF16(state.version);
      break;
    case AppUpdateStatus::kFailed:
      label = u"Could not update Magican · Check again";
      break;
  }
  const char16_t* backend = u"Runtime image not checked";
  switch (state.backend) {
    case BackendUpdateStatus::kUnchecked:
      break;
    case BackendUpdateStatus::kUnavailable:
      backend = u"Could not check runtime image";
      break;
    case BackendUpdateStatus::kCurrent:
      backend = u"Runtime image is current";
      break;
    case BackendUpdateStatus::kAvailable:
      backend = u"Runtime image update available";
      break;
    case BackendUpdateStatus::kApplying:
      backend = u"Updating Magican’s backend…";
      break;
    case BackendUpdateStatus::kUpdated:
      backend = u"Magican’s backend updated";
      break;
    case BackendUpdateStatus::kFailed:
      backend = u"Could not update Magican’s backend";
      break;
  }
  tray_menu_.SetOwned(app_update_duty_, state.enabled);
  tray_menu_.SetLabel(app_update_command_id_, std::move(label));
  tray_menu_.SetEnabled(app_update_command_id_, enabled);
  tray_menu_.SetLabel(backend_update_status_id_, backend);
  tray_menu_.SetOwned(
      backend_update_duty_,
      state.enabled && state.backend == BackendUpdateStatus::kAvailable);
  tray_menu_.SetEnabled(backend_update_command_id_,
                        state.app != AppUpdateStatus::kChecking &&
                            state.app != AppUpdateStatus::kDownloading);
  RebuildMenu();
}

void MagicanShellController::ClickAppUpdate() {
  const GURL manual =
      runtime::UpdateScheduler::Get().ClickApp(rendered_update_revision_);
  if (manual.is_valid()) {
    OpenInTab(manual);
  }
}

void MagicanShellController::ClickBackendUpdate() {
  runtime::UpdateScheduler::Get().ClickBackend(rendered_update_revision_);
}

void MagicanShellController::RunTrayBackend(bool restart) {
  using Service = runtime::RuntimeLifecycleService;
  const auto action = restart ? Service::BackendServiceAction::kRestart
                              : Service::BackendServiceAction::kStop;
  Service::GetInstance().RunBackendService(
      action,
      base::BindOnce(
          [](base::WeakPtr<MagicanShellController> controller,
             uint64_t generation, Service::Reply reply) {
            if (!controller || controller->app_open_generation_ != generation) {
              return;
            }
            controller->FinishTrayLifecycle(generation, "magician_backend",
                                            reply.result.has_value());
          },
          weak_factory_.GetWeakPtr(), app_open_generation_));
}

void MagicanShellController::ApplyTrayRuntimeAvailability(bool lifecycle,
                                                          bool backend) {
  bool changed = false;
  for (int id : lifecycle_command_ids_) {
    changed |= tray_menu_.SetEnabled(id, lifecycle);
  }
  for (const auto action :
       {TrayAction::kRestartSupervisor, TrayAction::kStopSupervisor}) {
    changed |= tray_menu_.SetEnabled(tray_action_ids_.at(action), lifecycle);
  }
  for (const auto action : {TrayAction::kRestartMagicianBackend,
                            TrayAction::kStopMagicianBackend}) {
    changed |= tray_menu_.SetEnabled(tray_action_ids_.at(action), backend);
  }
  if (changed) {
    RebuildMenu();
  }
}

void MagicanShellController::RefreshTraySurfaceActions() {
  using helpers::ScreenAction;
  const auto orb = helpers::GetOrbTrayStatus();
  const OrbTrayAdmission next =
      orb ? OrbTrayAdmission{orb->lease, orb->visible, orb->paused, orb->armed}
          : OrbTrayAdmission{};
  bool changed = next_orb_menu_ != next;
  next_orb_menu_ = next;
  const auto set_enabled = [&](TrayAction action, bool enabled) {
    changed |= tray_menu_.SetEnabled(tray_action_ids_.at(action), enabled);
  };
  const auto set_label = [&](TrayAction action, std::u16string label) {
    changed |=
        tray_menu_.SetLabel(tray_action_ids_.at(action), std::move(label));
  };
  const auto* supervisor = helpers::Supervisor::Get();
  const std::string_view orb_status =
      orb ? std::string_view(orb->status)
          : (supervisor ? supervisor->OrbUnavailableReason()
                        : "Magican Desktop Helper is unavailable");
  changed |=
      tray_menu_.SetLabel(tray_orb_status_id_, base::UTF8ToUTF16(orb_status));
  const bool visibility_locked = orb && orb->visibility_locked;
  set_enabled(TrayAction::kOrbToggle, orb && !visibility_locked);
  set_enabled(TrayAction::kOrbTalk, orb && orb->can_talk);
  set_enabled(TrayAction::kOrbPause, orb && orb->can_pause);
  set_enabled(TrayAction::kOrbArm, orb && orb->can_arm);
  const auto legacy_visibility_label =
      orb && orb->visible ? u"Hide Orb" : u"Show Orb";
  set_label(TrayAction::kOrbToggle, visibility_locked
                                        ? u"Voice ear stays visible"
                                        : legacy_visibility_label);
  set_label(TrayAction::kOrbPause,
            orb && orb->paused ? u"Resume Listening" : u"Pause for 1 Hour");
  set_label(TrayAction::kOrbArm,
            orb && orb->armed ? u"Let Orb Rest" : u"Wake Orb");
  for (const auto& [action, screen] :
       {std::pair{TrayAction::kScreenAsk, ScreenAction::kAsk},
        std::pair{TrayAction::kScreenRegion, ScreenAction::kRegion},
        std::pair{TrayAction::kScreenClip, ScreenAction::kClip},
        std::pair{TrayAction::kScreenWatch, ScreenAction::kWatch}}) {
    set_enabled(action, helpers::DesktopScreenActionAvailable(screen));
  }
  if (changed) {
    RebuildMenu();
  }
}
#endif

#if !BUILDFLAG(IS_MAC)
void MagicanShellController::RefreshTrayStatus() {}
#else
void MagicanShellController::RefreshTrayStatus() {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  if (!profile_ || tray_action_ids_.empty()) {
    return;
  }
  RefreshTraySurfaceActions();
  if (status_refresh_generation_) {
    status_refresh_again_ = true;
    return;
  }
  auto factory = BrowserUrlLoader(profile_);
  if (!factory) {
    return;
  }
  using Reply = magican::runtime::RuntimeLifecycleService::Reply;
  const uint64_t refresh_id = ++status_refresh_seq_;
  status_refresh_generation_ = refresh_id;
  const uint64_t generation = app_open_generation_;
  auto* service = &magican::runtime::RuntimeLifecycleService::GetInstance();
  auto on_status =
      base::BindOnce(
                     [](base::WeakPtr<MagicanShellController> controller,
                        uint64_t generation, uint64_t refresh_id, Reply reply) {
                       if (!controller) {
                         return;
                       }
                       const uint64_t open = controller->app_open_generation_;
                       const auto seen = controller->status_refresh_generation_;
                       if (open != generation || seen != refresh_id) {
                         return;
                       }
                       controller->status_refresh_generation_.reset();
                       const bool again = controller->status_refresh_again_;
                       controller->status_refresh_again_ = false;
                       const bool dict =
                           reply.result.has_value() && reply.result->is_dict();
                       if (dict) {
                         const TrayStatusLabels labels =
                             TrayLabelsFromStatus(reply.result->GetDict());
                         std::u16string status = std::move(labels.status);
                         std::u16string runtime = std::move(labels.runtime);
                         controller->ApplyTrayStatusLabels(std::move(status),
                                                           std::move(runtime));
                         const auto& state = reply.result->GetDict();
                         controller->ApplyTrayRuntimeAvailability(
                             state.FindBool("tray_lifecycle_available")
                                 .value_or(false),
                             state.FindBool("tray_backend_available")
                                 .value_or(false));
                       } else if (!reply.result.has_value()) {
                         LOG(WARNING) << "Magican tray: get_status failed";
                         controller->ApplyTrayRuntimeAvailability(false, false);
                       }
                       if (again) {
                         controller->RefreshTrayStatus();
                       }
                     },
                     weak_factory_.GetWeakPtr(), generation, refresh_id);
  service->ReadTrayStatus(std::move(factory), std::move(on_status));
}
#endif

void MagicanShellController::ApplyTrayStatusLabels(std::u16string status,
                                                   std::u16string runtime) {
  bool changed = false;
  if (status_command_id_ != 0 &&
      tray_menu_.SetLabel(status_command_id_, std::move(status))) {
    changed = true;
  }
  if (runtime_command_id_ != 0 &&
      tray_menu_.SetLabel(runtime_command_id_, std::move(runtime))) {
    changed = true;
  }
  if (changed) {
    RebuildMenu();
  }
}

bool MagicanShellController::OpenAppPath(std::string_view path) {
  if (!profile_) {
    return false;
  }
  std::optional<AppDestination> destination = ResolveAppPath(path);
  if (!destination) {
    // Not logged: the path may name a user's item.
    LOG(WARNING) << "Magican: refused an app path that is not a UI path";
    return false;
  }
  switch (destination->kind) {
    case AppDestination::Kind::kAttentionWindow:
      if (!attention_window_) {
        attention_window_ = std::make_unique<MagicanAttentionWindow>(profile_);
      }
      attention_window_->Open(destination->url);
      return true;
    case AppDestination::Kind::kTab:
      OpenInTab(destination->url);
      return true;
  }
  NOTREACHED();
}

bool MagicanShellController::CanOpenNotchRuns(
    const Profile* launch_profile) const {
  return launch_profile && profile_.get() == launch_profile &&
         profile_->IsRegularProfile() && !profile_->IsOffTheRecord();
}

bool MagicanShellController::OpenLiveWork(std::string_view item_id) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  if (!profile_) {
    return false;
  }
  if (!live_work_window_) {
    live_work_window_ = std::make_unique<MagicanAttentionWindow>(
        profile_, MagicanAttentionWindow::Page::kLiveWork);
  }
  std::optional<gfx::Point> ear_anchor;
  if (const auto orb = helpers::GetOrbTrayStatus();
      orb && orb->visible && orb->composer_anchor) {
    ear_anchor.emplace(orb->composer_anchor->x, orb->composer_anchor->y);
  }
  live_work_window_->Open(LiveWorkWindowUrl(item_id), ear_anchor);
  return true;
}

#if BUILDFLAG(IS_MAC)
bool MagicanShellController::OpenOrbTool(helpers::DesktopOrbTool tool) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  if (!profile_ || !profile_->IsRegularProfile() ||
      profile_->IsOffTheRecord()) {
    return false;
  }
  switch (tool) {
    case helpers::DesktopOrbTool::kAssist:
      if (!quick_box_ || !quick_box_->IsComposerAvailable()) {
        return false;
      }
      return quick_box_->Show();
    case helpers::DesktopOrbTool::kQuickAutomate:
      if (!orb_quick_automate_box_) {
        orb_quick_automate_box_ = std::make_unique<MagicanQuickBox>(
            profile_.get(), MagicanQuickBox::Surface::kQuickAutomate);
      }
      return orb_quick_automate_box_->Show();
  }
  NOTREACHED();
}
#endif

bool MagicanShellController::HandleAttentionDeepLink(const GURL& link,
                                                     std::string_view path,
                                                     Profile* launch_profile) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  if (!ShellCanServeLaunchProfile(profile_.get(), launch_profile)) {
    return false;
  }
  switch (DecideAttentionDeepLink(/*shell_has_profile=*/profile_ != nullptr,
                                  browser_startup_complete_)) {
    case AttentionDeepLinkAction::kOpen:
      // The newest link wins: a held one whose posted open has not run yet
      // is superseded (self r1 M1).
      held_attention_link_.reset();
      return OpenAppPath(path);
    case AttentionDeepLinkAction::kHold:
      held_attention_link_ = link;
      return true;
    case AttentionDeepLinkAction::kOpenInTab:
      return false;
  }
  NOTREACHED();
}

bool MagicanShellController::HandleQuickAutomate(Profile* launch_profile) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  if (!ShellCanServeLaunchProfile(profile_.get(), launch_profile)) {
    return false;
  }
  if (profile_) {
    held_quick_automate_ = false;
    ShowQuickBox();
    return true;
  }
  if (!browser_startup_complete_) {
    held_quick_automate_ = true;
    return true;
  }
  return false;
}

void MagicanShellController::ShowHeldQuickAutomate() {
  // Like a held attention link: a Stop() since Start() posted this, or a
  // startup that finished without it, leaves nothing to show.
  if (!held_quick_automate_) {
    return;
  }
  if (!profile_) {
    if (browser_startup_complete_) {
      held_quick_automate_ = false;
    }
    return;
  }
  held_quick_automate_ = false;
  ShowQuickBox();
}

std::optional<GURL> MagicanShellController::OnBrowserStartupComplete() {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  browser_startup_complete_ = true;
  // A Quick Automate request nobody could show is not kept for a later
  // profile: it would pop the box unprompted.
  if (!profile_) {
    held_quick_automate_ = false;
  }
  // With a profile, Start() has already posted OpenHeldAttentionLink().
  if (profile_) {
    return std::nullopt;
  }
  return std::exchange(held_attention_link_, std::nullopt);
}

void MagicanShellController::OpenHeldAttentionLink() {
  // After startup a Stop() since Start() posted this drops the link: a much
  // later Start() must not open a stale window unprompted (self r1 M2).
  // Before startup completes it stays held for the next Start().
  if (!profile_ || !held_attention_link_) {
    if (browser_startup_complete_) {
      held_attention_link_.reset();
    }
    return;
  }
  const GURL link = *std::exchange(held_attention_link_, std::nullopt);
  if (std::optional<std::string> path = AppPathFromDeepLink(link)) {
    OpenAppPath(*path);
  }
}

void MagicanShellController::OpenInTab(const GURL& url) {
  if (!profile_) {
    return;
  }
  const GURL public_url = chrome::PublicMagicanAppUrl(url);
  NavigateParams params(profile_.get(), public_url,
                        ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
  params.disposition =
      chrome::IsPlainMagicanFeedTabUrl(public_url)
          ? WindowOpenDisposition::kSingletonTab
          : WindowOpenDisposition::kNewForegroundTab;
  params.window_action = NavigateParams::WindowAction::kShowWindow;
  ::Navigate(&params);
}

bool MagicanShellController::PresentLessonStep(content::WebContents* producer,
                                               LessonStepTarget step) {
  if (!producer || !draw_tutor_ || !profile_ ||
      producer->GetBrowserContext() != profile_.get() ||
      profile_->IsOffTheRecord() || !IsTutorCoachProducer(*producer)) {
    return false;
  }
  auto* frame = producer->GetPrimaryMainFrame();
  auto* tab = tabs::TabInterface::MaybeGetFromContents(producer);
  const int previous_tab = lesson_producer_tab_;
  auto previous_document = lesson_producer_document_;
  lesson_producer_tab_ = tab->GetHandle().raw_value();
  lesson_producer_document_ = frame->GetWeakDocumentPtr();
  step.producer_tab = lesson_producer_tab_;
#if BUILDFLAG(IS_MAC)
  if (step.presentation_generation == 0) {
    if (const auto& active = draw_tutor_->active_lesson_step()) {
      LessonStepTarget prior = *active;
      prior.presentation_generation = 0;
      prior.show_me_pulse = 0;
      if (prior == step) {
        step.presentation_generation = active->presentation_generation;
        step.show_me_pulse = active->show_me_pulse;
      }
    }
    if (step.presentation_generation == 0) {
      coach_presentation_generation_ =
          coach_presentation_generation_ >= kMaxCoachGeneration
              ? 1
              : coach_presentation_generation_ + 1;
      step.presentation_generation = coach_presentation_generation_;
    }
  }
  if (step.presentation_generation > kMaxCoachGeneration) {
    lesson_producer_tab_ = previous_tab;
    lesson_producer_document_ = std::move(previous_document);
    return false;
  }
  const bool changed =
      !draw_tutor_->active_lesson_step() ||
      *draw_tutor_->active_lesson_step() != step;
#endif
  if (step.target_missing && !step.target_name.empty()) {
    // The engine could not place this step's target but sent its
    // accessible name: try resolving that name in the producing tab and
    // upgrade the held missing-target card when exactly one visible
    // element matches (the same resolver the composer cue sampler uses).
    ResolveLessonTargetByName(producer, step);
  }
  if (draw_tutor_->ShowLessonStep(step) == DrawTutorResult::kOk) {
#if BUILDFLAG(IS_MAC)
    if (changed) {
      PushCoachStepToDrawSurface(*draw_tutor_->active_lesson_step());
    }
#endif
    return true;
  }
  lesson_producer_tab_ = previous_tab;
  lesson_producer_document_ = std::move(previous_document);
  return false;
}

#if BUILDFLAG(IS_MAC)
void MagicanShellController::PushCoachStepToDrawSurface(
    const LessonStepTarget& step) {
  base::DictValue target;
  if (!step.target_missing) {
    target.Set("rect", base::DictValue()
                           .Set("x", step.element_rect.x)
                           .Set("y", step.element_rect.y)
                           .Set("width", step.element_rect.width)
                           .Set("height", step.element_rect.height));
  }
  if (!step.target_name.empty()) {
    target.Set("accessibleName", step.target_name);
  }
  target.Set("visible", !step.target_missing);
  base::DictValue payload =
      base::DictValue()
          .Set("sequence", static_cast<double>(++coach_step_sequence_))
          .Set("lessonId", step.lesson_id)
          .Set("stepId", step.step_id)
          .Set("stepIndex", static_cast<double>(step.step_index))
          .Set("totalSteps", static_cast<double>(step.step_count))
          .Set("instruction", step.instruction)
          .Set("target", std::move(target))
          .Set("tabRevision", step.tab_revision)
          .Set("presentationGeneration",
               static_cast<double>(step.presentation_generation));
  if (!step.stage_id.empty()) {
    payload.Set("stageId", step.stage_id);
  }
  if (!step.title.empty()) {
    payload.Set("title", step.title);
  }
  if (!step.why.empty()) {
    payload.Set("whySummary", step.why);
  }
  helpers::PushDrawOverlayCoachStep(std::move(payload));
}

void MagicanShellController::PushCoachStepDismissalToDrawSurface() {
  helpers::PushDrawOverlayCoachStep(
      base::DictValue()
          .Set("sequence", static_cast<double>(++coach_step_sequence_))
          .Set("dismiss", true));
}

void MagicanShellController::OnTutorCoachHelperAction(
    const base::DictValue& payload) {
  if (!draw_tutor_ || !draw_tutor_->active_lesson_step() ||
      !lesson_producer_document_.AsRenderFrameHostIfValid()) {
    return;
  }
  const auto& active = *draw_tutor_->active_lesson_step();
  const std::string* owner = payload.FindString("owner");
  const std::string* lease = payload.FindString("lease");
  const std::string* lesson_id = payload.FindString("lesson_id");
  const std::string* tab_revision = payload.FindString("tab_revision");
  const std::string* command = payload.FindString("command");
  const std::string expected_owner =
      active.stage_id.empty() ? "tutor" : "stage";
  const auto generation = payload.FindDouble("presentation_generation");
  if (!owner || *owner != expected_owner || !lease ||
      !helpers::IsCurrentDrawSurfaceLease(*lease) || !lesson_id ||
      *lesson_id != active.lesson_id || !tab_revision ||
      *tab_revision != active.tab_revision || !command || !generation ||
      !std::isfinite(*generation) || *generation < 1 ||
      *generation > static_cast<double>(kMaxCoachGeneration) ||
      std::floor(*generation) != *generation ||
      static_cast<uint64_t>(*generation) != active.presentation_generation) {
    return;
  }
  const std::string* step_id = payload.FindString("step_id");
  if (*command != "tutor_coach_notify_show_me" || !step_id ||
      *step_id != active.step_id) {
    return;
  }
  if (draw_tutor_->ShowMe() == DrawTutorResult::kOk) {
    PushCoachStepToDrawSurface(*draw_tutor_->active_lesson_step());
  }
}
#endif  // BUILDFLAG(IS_MAC)

void MagicanShellController::ResolveLessonTargetByName(
    content::WebContents* producer,
    const LessonStepTarget& step) {
  auto* frame = producer->GetPrimaryMainFrame();
  if (!frame) {
    return;
  }
  const uint64_t generation = ++lesson_target_resolve_generation_;
  ResolveTutorCoachTarget(
      *frame, step.target_name,
      base::BindOnce(&MagicanShellController::OnLessonTargetResolved,
                     weak_factory_.GetWeakPtr(),
                     frame->GetWeakDocumentPtr(), generation, step));
}

void MagicanShellController::OnLessonTargetResolved(
    content::WeakDocumentPtr producer_document,
    uint64_t generation,
    const LessonStepTarget& requested,
    std::optional<DrawRect> rect) {
  if (!rect || !draw_tutor_ ||
      generation != lesson_target_resolve_generation_ ||
      producer_document.AsRenderFrameHostIfValid() !=
          lesson_producer_document_.AsRenderFrameHostIfValid()) {
    return;
  }
  auto* frame = producer_document.AsRenderFrameHostIfValid();
  auto* contents =
      frame ? content::WebContents::FromRenderFrameHost(frame) : nullptr;
  if (!contents || frame != contents->GetPrimaryMainFrame() ||
      !IsTutorCoachProducer(*contents)) {
    return;
  }
  // Upgrade only when the exact requested presentation (including target
  // name, instruction and why) is still the held missing-target step.
  const auto& active = draw_tutor_->active_lesson_step();
  if (!active || !active->target_missing || *active != requested) {
    return;
  }
  LessonStepTarget resolved = requested;
  resolved.element_rect = *rect;
  resolved.cursor_x = rect->x + rect->width / 2;
  resolved.cursor_y = rect->y + rect->height / 2;
  resolved.target_missing = false;
  if (draw_tutor_->ShowLessonStep(resolved) == DrawTutorResult::kOk) {
#if BUILDFLAG(IS_MAC)
    PushCoachStepToDrawSurface(*draw_tutor_->active_lesson_step());
#endif
  }
}

void MagicanShellController::SyncLessonTapeScope(
    const std::optional<LessonStepTarget>& step) {
  auto* host = automation::GetBrowserAutomationHost();
  if (!host || !host->wheel_controller()) {
    return;
  }
  if (!step) {
    lesson_producer_document_ = content::WeakDocumentPtr();
    host->SetLessonTapeScope(0, content::WeakDocumentPtr(), "", "", "");
    return;
  }
  if (step->execution_id.empty()) {
    host->SetLessonTapeScope(0, content::WeakDocumentPtr(), "", "", "");
    return;
  }
  host->SetLessonTapeScope(step->producer_tab, lesson_producer_document_,
                           step->execution_id, step->lesson_id,
                           step->tab_revision);
}

void AddComposerShortcutMapping(base::DictValue& mapping) {
  if (auto* controller = GetShellController()) {
    controller->AddComposerShortcutMapping(mapping);
  }
}

void AddVoiceChordMapping(base::DictValue& mapping) {
  if (auto* controller = GetShellController()) {
    controller->AddVoiceChordMapping(mapping);
  }
}

bool OpenAppPath(std::string_view path) {
  MagicanShellController* controller = GetShellController();
  return controller && controller->OpenAppPath(path);
}

bool OpenLiveWork(std::string_view item_id) {
  MagicanShellController* controller = GetShellController();
  return controller && controller->OpenLiveWork(item_id);
}

#if BUILDFLAG(IS_MAC)
bool OpenOrbTool(helpers::DesktopOrbTool tool) {
  auto* controller = GetShellController();
  return controller && controller->OpenOrbTool(tool);
}
#endif

bool CanOpenNotchRuns(const Profile* launch_profile) {
  auto* controller = GetShellController();
  return controller && controller->CanOpenNotchRuns(launch_profile);
}

bool OpenNotchRuns(const Profile* launch_profile) {
  auto* controller = GetShellController();
  return controller && controller->CanOpenNotchRuns(launch_profile) &&
         controller->OpenLiveWork({});
}

bool SetPendingApprovalCount(uint32_t count) {
  MagicanShellController* controller = GetShellController();
  if (!controller) {
    return false;
  }
  controller->SetPendingApprovalCount(count);
  return true;
}

#if BUILDFLAG(IS_MAC)
bool SetNotchCompletionBadge(bool visible, bool needs_you) {
  auto* controller = GetShellController();
  if (!controller) return false;
  controller->SetNotchCompletionBadge(visible, needs_you);
  return true;
}
#endif

bool OpenAttentionDeepLink(const GURL& url, Profile* launch_profile) {
  const std::optional<std::string> path = AppPathFromDeepLink(url);
  if (!path) {
    return false;
  }
  const std::optional<AppDestination> destination = ResolveAppPath(*path);
  if (!destination ||
      destination->kind != AppDestination::Kind::kAttentionWindow) {
    return false;
  }
  MagicanShellController* controller = GetShellController();
  return controller &&
         controller->HandleAttentionDeepLink(url, *path, launch_profile);
}

bool ShowQuickAutomate(Profile* launch_profile) {
  MagicanShellController* controller = GetShellController();
  return controller && controller->HandleQuickAutomate(launch_profile);
}

std::optional<GURL> OnBrowserStartupComplete() {
  MagicanShellController* controller = GetShellController();
  if (!controller) {
    return std::nullopt;
  }
  return controller->OnBrowserStartupComplete();
}

}  // namespace magican::shell
