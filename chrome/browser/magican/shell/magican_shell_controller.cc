// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/magican_shell_controller.h"

#include <optional>
#include <string>
#include <utility>

#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/notreached.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/global_features.h"
#include "chrome/browser/magican/shell/magican_app_path.h"
#include "chrome/browser/magican/shell/magican_attention_window.h"
#include "chrome/browser/magican/shell/magican_quick_box.h"
#include "chrome/browser/magican/shell/magican_shell_features.h"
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
#include "components/policy/core/common/policy_pref_names.h"
#include "components/vector_icons/vector_icons.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/base/accelerators/command.h"
#include "ui/base/accelerators/global_accelerator_listener/global_accelerator_listener.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/gfx/paint_vector_icon.h"
#include "url/gurl.h"

namespace magican::shell {

namespace {

// Menu command ids, local to this item's menu model.
enum MenuCommand {
  kMenuQuickAutomate = 1,
  kMenuOpenApp = 2,
};

// Desktop's tray menu labels (desktop/src-tauri/src/tray.rs:159-216).
constexpr char16_t kQuickAutomateLabel[] = u"Quick Automate…";
constexpr char16_t kOpenAppLabel[] = u"Open App";
constexpr char16_t kTooltip[] = u"Magican Browser";

// Open App lands on Home, as Desktop's open_app (tray.rs:1053) does.
constexpr char kHomeUrl[] = "magican://home";

// A template image: macOS tints it for the menu bar. Placeholder glyph until
// lane A supplies the Magican menu-bar icon.
constexpr int kIconDipSize = 16;

ui::Accelerator HotkeyFromCommandLine() {
  const std::string value =
      base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII(
          kQuickHotkeySwitch);
  if (value.empty()) {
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

}  // namespace

// Registers the optional quick-box chord with the OS for as long as it lives.
class MagicanShellController::HotkeyRegistrar
    : public ui::GlobalAcceleratorListener::Observer {
 public:
  HotkeyRegistrar(MagicanShellController* controller,
                  const ui::Accelerator& hotkey)
      : controller_(controller) {
    ui::GlobalAcceleratorListener* listener =
        ui::GlobalAcceleratorListener::GetInstance();
    if (!listener || hotkey.IsEmpty()) {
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
    controller_->ToggleQuickBox();
  }
  void ExecuteCommand(const std::string& accelerator_group_id,
                      const std::string& command_id) override {}

 private:
  const raw_ptr<MagicanShellController> controller_;
  bool registered_ = false;
};

MagicanShellController::MagicanShellController() {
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
  ToggleQuickBox();
}

void MagicanShellController::ExecuteCommand(int command_id,
                                            int event_flags) {
  switch (command_id) {
    case kMenuQuickAutomate:
      if (quick_box_) {
        quick_box_->Show();
      }
      break;
    case kMenuOpenApp:
      OpenApp();
      break;
    default:
      break;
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
  // Keep the profile (and the box's page) loaded with every window closed.
  profile_keep_alive_ = ScopedProfileKeepAlive::TryAcquire(
      profile, ProfileKeepAliveOrigin::kMagicanShell);
  quick_box_ = std::make_unique<MagicanQuickBox>(profile);
  hotkey_ = HotkeyFromCommandLine();
  if (!hotkey_.IsEmpty()) {
    hotkey_registrar_ = std::make_unique<HotkeyRegistrar>(this, hotkey_);
  }
  ShowStatusIcon();
}

void MagicanShellController::Stop() {
  HideStatusIcon();
  hotkey_registrar_.reset();
  quick_box_.reset();
  attention_window_.reset();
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
  const gfx::ImageSkia icon = gfx::CreateVectorIcon(
      vector_icons::kButtonMagicIcon, kIconDipSize, SK_ColorBLACK);
  status_icon_ =
      status_tray->CreateStatusIcon(StatusTray::OTHER_ICON, icon, kTooltip);
  if (!status_icon_) {
    return;
  }
  status_icon_->AddObserver(this);
  // Primary click toggles the box; secondary click opens the menu.
  status_icon_->SetOpenMenuWithSecondaryClick(true);
  status_icon_->SetImageTemplate(true);

  auto menu = std::make_unique<StatusIconMenuModel>(this);
  menu->AddItem(kMenuQuickAutomate, kQuickAutomateLabel);
  if (hotkey_registrar_ && hotkey_registrar_->registered()) {
    menu->SetAcceleratorForCommandId(kMenuQuickAutomate, &hotkey_);
    menu->SetForceShowAcceleratorForItemAt(0, true);
  }
  menu->AddItem(kMenuOpenApp, kOpenAppLabel);
  status_icon_->SetContextMenu(std::move(menu));
}

void MagicanShellController::HideStatusIcon() {
  if (!status_icon_) {
    return;
  }
  status_icon_->RemoveObserver(this);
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

void MagicanShellController::OpenInTab(const GURL& url) {
  if (!profile_) {
    return;
  }
  NavigateParams params(profile_.get(), url, ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
  params.disposition = WindowOpenDisposition::kNewForegroundTab;
  params.window_action = NavigateParams::WindowAction::kShowWindow;
  ::Navigate(&params);
}

bool OpenAppPath(std::string_view path) {
  GlobalFeatures* features =
      g_browser_process ? g_browser_process->GetFeatures() : nullptr;
  MagicanShellController* controller =
      features ? features->magican_shell_controller() : nullptr;
  return controller && controller->OpenAppPath(path);
}

bool OpenAttentionDeepLink(const GURL& url) {
  const std::optional<std::string> path = AppPathFromDeepLink(url);
  if (!path) {
    return false;
  }
  const std::optional<AppDestination> destination = ResolveAppPath(*path);
  return destination &&
         destination->kind == AppDestination::Kind::kAttentionWindow &&
         OpenAppPath(*path);
}

}  // namespace magican::shell
