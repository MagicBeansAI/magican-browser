// Copyright 2022 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_PROFILES_PROFILE_MENU_COORDINATOR_H_
#define CHROME_BROWSER_UI_VIEWS_PROFILES_PROFILE_MENU_COORDINATOR_H_

#include <memory>
#include <optional>

#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/raw_ref.h"
#include "base/memory/weak_ptr.h"
#include "chrome/browser/signin/signin_promo_util.h"
#include "ui/base/unowned_user_data/scoped_unowned_user_data.h"
#include "ui/views/bubble/bubble_anchor.h"
#include "ui/views/view_tracker.h"

namespace views {
class BubbleDialogDelegate;
class Widget;
}  // namespace views

class BrowserWindowInterface;
class Profile;
class ProfileMenuViewBase;

namespace signin_metrics {
enum class AccessPoint;
}  // namespace signin_metrics

// Handles the lifetime and showing/hidden state of the profile menu bubble.
// Owned by the associated browser.
class ProfileMenuCoordinator {
 public:
  DECLARE_USER_DATA(ProfileMenuCoordinator);

  ProfileMenuCoordinator(BrowserWindowInterface* browser, Profile* profile);

  // Returns the coordinator for `browser`, or null if it does not have one.
  static ProfileMenuCoordinator* From(BrowserWindowInterface* browser);
  ProfileMenuCoordinator(const ProfileMenuCoordinator&) = delete;
  ProfileMenuCoordinator& operator=(const ProfileMenuCoordinator&) = delete;
  ~ProfileMenuCoordinator();

  // Shows the the profile bubble for this browser.
  //
  // If `from_avatar_promo` is set, then trigger of the menu originated from a
  // promo that was shown on the AvatarButton.
  //
  // `keep_anchor_visible` is kept alive until the menu is closed, or destroyed
  // immediately if no menu is shown, so callers can keep the avatar button
  // visible while the menu is anchored to it.
  // An alternate anchor is resolved again after any async promo lookup.
  void Show(
      bool is_source_accelerator,
      bool from_avatar_promo = false,
      base::ScopedClosureRunner keep_anchor_visible = {},
      base::RepeatingCallback<views::BubbleAnchor()> anchor_provider = {});

  // Returns true if the bubble is currently showing for the owning browser.
  bool IsShowing() const;

  ProfileMenuViewBase* GetProfileMenuViewBaseForTesting();

 private:
  ui::ScopedUnownedUserData<ProfileMenuCoordinator> scoped_unowned_user_data_;

  bool CanShow();
  BrowserWindowInterface* GetBrowser();
  Profile* GetProfile();

  views::BubbleAnchor GetAvatarToolbarButton();

  void ShowWithPromoResults(
      bool is_source_accelerator,
      bool from_avatar_promo,
      base::ScopedClosureRunner keep_anchor_visible,
      base::RepeatingCallback<views::BubbleAnchor()> anchor_provider
#if BUILDFLAG(ENABLE_DICE_SUPPORT)
      ,
      signin::ProfileMenuAvatarButtonPromoInfo promo_info
#endif
  );

  // TODO(crbug.com/425953501): Replace with `ToolbarButtonProvider` once this
  // bug is fixed.
  const raw_ref<BrowserWindowInterface> browser_;

  const raw_ref<Profile> profile_;
  views::ViewTracker bubble_tracker_;
#if BUILDFLAG(IS_MAC)
  void ShowPackagedWorkspaceMenu(views::BubbleAnchor anchor,
                                 base::ScopedClosureRunner keep_anchor);
  bool workspace_menu_loading_ = false;
  std::unique_ptr<views::BubbleDialogDelegate> workspace_delegate_;
  std::unique_ptr<views::Widget> workspace_widget_;
#endif

  base::WeakPtrFactory<ProfileMenuCoordinator> weak_pointer_factory_{this};
};

#endif  // CHROME_BROWSER_UI_VIEWS_PROFILES_PROFILE_MENU_COORDINATOR_H_
