// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_SHELL_CONTROLLER_H_
#define CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_SHELL_CONTROLLER_H_

#include <memory>

#include "base/memory/raw_ptr.h"
#include "base/scoped_observation.h"
#include "chrome/browser/profiles/profile_manager_observer.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "chrome/browser/status_icons/status_icon_menu_model.h"
#include "chrome/browser/status_icons/status_icon_observer.h"
#include "components/prefs/pref_change_registrar.h"
#include "ui/base/accelerators/accelerator.h"

class Profile;
class ProfileManager;
class ScopedProfileKeepAlive;
class StatusIcon;

namespace magican::shell {

class MagicanQuickBox;

// Magican: the browser-process owner of Magican's desktop surfaces when every
// window is closed (Study 4, "One app"). Today it owns the menu-bar item and
// the quick box; the Orb notch and the Left-Option menu attach here when
// they move from Desktop (P2-helpers). Created by GlobalFeatures only with
// kMagicanMenuBarItem. Design: plans/work/out/design-P1quick.md.
//
// Primary click on the item toggles the quick box; secondary click opens the
// menu (Quick Automate, Open App). Desktop's other tray items move here as
// their duties move in Phase 2.
class MagicanShellController : public ProfileManagerObserver,
                               public ProfileObserver,
                               public StatusIconObserver,
                               public StatusIconMenuModel::Delegate {
 public:
  MagicanShellController();
  MagicanShellController(const MagicanShellController&) = delete;
  MagicanShellController& operator=(const MagicanShellController&) = delete;
  ~MagicanShellController() override;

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

 private:
  class HotkeyRegistrar;

  // Pins `profile` (the first regular profile, as C2 pins its automation
  // profile) and brings up the item, the box and the optional hotkey.
  void Start(Profile* profile);
  void Stop();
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
  void ToggleQuickBox();
  void OpenApp();

  raw_ptr<Profile> profile_ = nullptr;
  std::unique_ptr<ScopedProfileKeepAlive> profile_keep_alive_;
  std::unique_ptr<MagicanQuickBox> quick_box_;
  raw_ptr<StatusIcon> status_icon_ = nullptr;
  ui::Accelerator hotkey_;
  PrefChangeRegistrar profile_pref_registrar_;
  std::unique_ptr<HotkeyRegistrar> hotkey_registrar_;

  base::ScopedObservation<ProfileManager, ProfileManagerObserver>
      profile_manager_observation_{this};
  base::ScopedObservation<Profile, ProfileObserver> profile_observation_{
      this};
};

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_SHELL_CONTROLLER_H_
