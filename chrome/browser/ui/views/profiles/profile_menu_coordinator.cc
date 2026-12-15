// Copyright 2022 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/profiles/profile_menu_coordinator.h"

#include "base/check_deref.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/signin/identity_manager_factory.h"
#include "chrome/browser/signin/signin_promo_util.h"
#include "chrome/browser/signin/signin_ui_util.h"
#include "chrome/browser/signin/signin_util.h"
#include "chrome/browser/ui/browser_element_identifiers.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/interaction/browser_elements.h"
#include "chrome/browser/ui/user_education/browser_user_education_interface.h"
#include "chrome/browser/ui/views/profiles/incognito_menu_view.h"
#include "chrome/browser/ui/views/profiles/isolated_mode_menu_view.h"
#include "chrome/browser/ui/views/profiles/profile_menu_view_base.h"
#include "chrome/browser/ui/views/toolbar/avatar_toolbar_button_interface.h"
#include "components/feature_engagement/public/feature_constants.h"
#include "ui/views/bubble/bubble_anchor.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/view_utils.h"

#if !BUILDFLAG(IS_CHROMEOS)
#include "chrome/browser/ui/views/profiles/profile_menu_view.h"
#endif  // !BUILDFLAG(IS_CHROMEOS)

#if BUILDFLAG(IS_MAC)
#include "base/feature_list.h"
#include "base/memory/ref_counted.h"
#include "base/strings/utf_string_conversions.h"
#include "chrome/browser/magican/startup/workspace_menu_document.h"
#include "chrome/browser/magican/theme/magican_theme_preview.h"
#include "chrome/browser/profiles/profile_window.h"
#include "chrome/browser/profiles/profiles_state.h"
#include "chrome/browser/ui/chrome_pages.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/profiles/magican_peer_signin.h"
#include "chrome/browser/ui/views/profiles/magican_workspace_menu.h"
#include "chrome/browser/ui/views/profiles/magican_workspace_switcher.h"
#include "chrome/common/magican_features.h"
#include "content/public/browser/site_instance.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/base_window.h"
#include "ui/base/mojom/ui_base_types.mojom.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/layout/box_layout.h"
#include "url/gurl.h"
#endif  // BUILDFLAG(IS_MAC)

ProfileMenuCoordinator::~ProfileMenuCoordinator() {
  // Ensure the ProfileMenuCoordinator does not outlive its associated bubble
  // widget to mitigate the risk of dangling references.
  if (bubble_tracker_ && bubble_tracker_.view()->GetWidget()) {
    bubble_tracker_.view()->GetWidget()->CloseNow();
  }
}

void ProfileMenuCoordinator::Show(
    bool is_source_accelerator,
    bool from_avatar_promo,
    base::ScopedClosureRunner keep_anchor_visible,
    base::RepeatingCallback<views::BubbleAnchor()> anchor_provider) {
  if ((anchor_provider ? anchor_provider.Run() : GetAvatarToolbarButton())
          .IsNull() ||
      !CanShow()) {
    return;
  }

#if BUILDFLAG(IS_MAC)
  const bool show_workspace_menu =
      from_avatar_promo ? magican::WorkspaceOwnsAvatarPromo(*GetBrowser())
                        : magican::WorkspaceSwitcherEnabled(*GetBrowser());
  if (show_workspace_menu) {
    if (workspace_menu_loading_) {
      return;
    }
    workspace_menu_loading_ = true;
    magican::ReadWorkspaceMenu(
        *GetBrowser(),
        base::BindOnce(
            [](base::WeakPtr<ProfileMenuCoordinator> menu,
               base::ScopedClosureRunner keep_anchor,
               base::RepeatingCallback<views::BubbleAnchor()> anchor_provider,
               std::optional<magican::startup::WorkspaceRoster> roster) {
              if (!menu) {
                return;
              }
              menu->workspace_menu_loading_ = false;
              const auto anchor = anchor_provider
                                      ? anchor_provider.Run()
                                      : menu->GetAvatarToolbarButton();
              auto* browser = menu->GetBrowser();
              if (!menu->CanShow() || anchor.IsNull() ||
                  !browser->GetWindow() || !browser->GetWindow()->IsActive()) {
                return;
              }
              if (!anchor_provider && roster &&
                  base::FeatureList::IsEnabled(
                      chrome::features::kMagicanWorkspaceMenu) &&
                  (magican::startup::WorkspaceSessionForWindow(*browser) ||
                   (!magican::startup::RequiresWorkspaceWindowSession(
                        *browser) &&
                    roster->login_scope.workspace == "default"))) {
                menu->ShowPackagedWorkspaceMenu(anchor, std::move(keep_anchor));
                return;
              }
              auto bubble = std::make_unique<views::BubbleDialogDelegate>(
                  anchor, views::BubbleBorder::TOP_RIGHT);
              bubble->SetTitle(u"You and your workspaces");
              bubble->SetButtons(
                  static_cast<int>(ui::mojom::DialogButton::kNone));
              auto contents = std::make_unique<views::View>();
              contents->SetLayoutManager(std::make_unique<views::BoxLayout>(
                  views::BoxLayout::Orientation::kVertical));
              contents->SetProperty(views::kElementIdentifierKey,
                                    kToolbarAvatarBubbleElementId);
              const auto window = browser->GetWeakPtr();
              auto add_button = [&contents](std::u16string label,
                                            base::RepeatingClosure press) {
                return contents->AddChildView(
                    std::make_unique<views::LabelButton>(std::move(press),
                                                         std::move(label)));
              };
              views::View* initial_focus = nullptr;
              if (roster) {
                auto window_session =
                    magican::startup::WorkspaceSessionForWindow(*browser);
                const auto current = window_session
                                         ? window_session->workspace().id
                                         : roster->login_scope.workspace;
                auto snapshot = base::MakeRefCounted<
                    base::RefCountedData<magican::startup::WorkspaceRoster>>(
                    std::move(*roster));
                for (const auto& row : snapshot->data.rows) {
                  const auto label = row.id == current
                                         ? u"✓ " + base::UTF8ToUTF16(row.label)
                                         : base::UTF8ToUTF16(row.label);
                  auto* button = add_button(
                      label,
                      base::BindRepeating(
                          [](base::WeakPtr<BrowserWindowInterface> window,
                             scoped_refptr<base::RefCountedData<
                                 magican::startup::WorkspaceRoster>> snapshot,
                             const std::string& id) {
                            if (window) {
                              magican::ActivateWorkspace(*window,
                                                         snapshot->data, id);
                            }
                          },
                          window, snapshot, row.id));
                  if (row.id == current) {
                    initial_focus = button;
                  }
                }
              }
              using SettingsSection = chrome::MagicanWorkspaceSettingsSection;
              auto add_page = [&](std::u16string label, SettingsSection page) {
                add_button(std::move(label),
                           base::BindRepeating(
                               [](base::WeakPtr<BrowserWindowInterface> window,
                                  SettingsSection page) {
                                 if (window) {
                                   chrome::ShowMagicanWorkspaceSettings(
                                       window.get(), page);
                                 }
                               },
                               window, page));
              };
              if (roster) {
                add_page(u"New workspace…", SettingsSection::kCreate);
              }
              add_page(u"You · settings", SettingsSection::kYou);
              add_page(u"Devices & sync", SettingsSection::kDevices);
              if (magican::CanShowPeerSignInInvitations(*browser)) {
                add_button(u"Paired sign-in invitations",
                           base::BindRepeating(
                               &magican::ShowPeerSignInInvitations, window));
              }
              if (roster) {
                add_page(u"Circle · people and installs",
                         SettingsSection::kCircle);
              }
              if (profiles::IsGuestModeEnabled(*browser->GetProfile())) {
                add_button(u"Guest window", base::BindRepeating([] {
                             profiles::SwitchToGuestProfile();
                           }));
              }
              menu->bubble_tracker_.SetView(contents.get());
              menu->bubble_tracker_.SetIsDeletingCallback(
                  base::DoNothingWithBoundArgs(std::move(keep_anchor)));
              auto scroll = std::make_unique<views::ScrollView>();
              scroll->ClipHeightTo(0, 400);
              scroll->SetContents(std::move(contents));
              bubble->SetContentsView(std::move(scroll));
              if (initial_focus) {
                bubble->SetInitiallyFocusedView(initial_focus);
              }
              menu->workspace_delegate_ = std::move(bubble);
              menu->workspace_widget_ =
                  views::BubbleDialogDelegate::CreateBubble(
                      menu->workspace_delegate_.get(),
                      base::BindOnce(
                          [](base::WeakPtr<ProfileMenuCoordinator> menu,
                             views::Widget::ClosedReason) {
                            if (menu) {
                              menu->workspace_widget_.reset();
                              menu->workspace_delegate_.reset();
                            }
                          },
                          menu));
              menu->workspace_widget_->Show();
            },
            weak_pointer_factory_.GetWeakPtr(), std::move(keep_anchor_visible),
            std::move(anchor_provider)));
    return;
  }
#endif  // BUILDFLAG(IS_MAC)

#if BUILDFLAG(ENABLE_DICE_SUPPORT)
  // Batch upload promos in the profile menu identity header are only shown
  // if the user opened the menu via the avatar promo pill. Outside of pill
  // expansions, batch upload promos are suppressed so they don't overshadow
  // other promos (such as History Sync), while still fetching local data count
  // to show the batch upload row item in the menu.
  const bool allow_batch_upload_promos = from_avatar_promo;

  // `keep_anchor_visible` is bound to the callback, so that the avatar button
  // stays visible while waiting for the results. If the callback is dropped,
  // `keep_anchor_visible` will be destroyed, allowing the button to be hidden
  // again.
  signin::ComputeProfileMenuAvatarButtonPromoInfo(
      *GetProfile(),
      base::BindOnce(&ProfileMenuCoordinator::ShowWithPromoResults,
                     weak_pointer_factory_.GetWeakPtr(), is_source_accelerator,
                     from_avatar_promo, std::move(keep_anchor_visible),
                     std::move(anchor_provider)),
      allow_batch_upload_promos);
#else
  ShowWithPromoResults(is_source_accelerator, from_avatar_promo,
                       std::move(keep_anchor_visible),
                       std::move(anchor_provider));
#endif
}

void ProfileMenuCoordinator::ShowWithPromoResults(
    bool is_source_accelerator,
    bool from_avatar_promo,
    base::ScopedClosureRunner keep_anchor_visible,
    base::RepeatingCallback<views::BubbleAnchor()> anchor_provider
#if BUILDFLAG(ENABLE_DICE_SUPPORT)
    ,
    signin::ProfileMenuAvatarButtonPromoInfo promo_info
#endif
) {
#if BUILDFLAG(IS_MAC)
  // A Workspace can take over the avatar while the promo lookup is pending.
  // Show rechecks the anchor and open menu before starting the Workspace read.
  if (from_avatar_promo && magican::WorkspaceOwnsAvatarPromo(*GetBrowser())) {
    Show(is_source_accelerator, from_avatar_promo,
         std::move(keep_anchor_visible), std::move(anchor_provider));
    return;
  }
#endif  // BUILDFLAG(IS_MAC)
  // Results are asynchronous, which can cause the menu to be already shown
  // before receiving them. If this happens, ignore the second request as the
  // menu is already shown.
  auto avatar_toolbar_button =
      anchor_provider ? anchor_provider.Run() : GetAvatarToolbarButton();
  if (!CanShow() || avatar_toolbar_button.IsNull()) {
    return;
  }

  signin_ui_util::RecordProfileMenuViewShown(GetProfile());
  // Close any existing IPH bubble for the profile menu.
  BrowserUserEducationInterface::From(GetBrowser())
      ->NotifyFeaturePromoFeatureUsed(
          feature_engagement::kIPHProfileSwitchFeature,
          FeaturePromoFeatureUsedAction::kClosePromoIfPresent);
#if BUILDFLAG(IS_WIN) || BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  BrowserUserEducationInterface::From(GetBrowser())
      ->NotifyFeaturePromoFeatureUsed(
          feature_engagement::kIPHSupervisedUserProfileSigninFeature,
          FeaturePromoFeatureUsedAction::kClosePromoIfPresent);
#endif

  std::unique_ptr<ProfileMenuViewBase> bubble;
  const bool is_incognito = GetProfile()->IsIncognitoProfile();
  if (is_incognito) {
    bubble = std::make_unique<IncognitoMenuView>(avatar_toolbar_button,
                                                 &browser_.get());
  } else if (GetProfile()->IsEnterpriseIsolatedModeProfile()) {
    bubble = std::make_unique<IsolatedModeMenuView>(avatar_toolbar_button,
                                                    &browser_.get());
  } else {
#if BUILDFLAG(IS_CHROMEOS)
    // Note: on Ash, only incognito windows have a profile menu.
    NOTREACHED() << "The profile menu is not implemented on Ash.";
#else
    bubble = std::make_unique<ProfileMenuView>(
        avatar_toolbar_button, &browser_.get(), promo_info, from_avatar_promo);
#endif  // BUILDFLAG(IS_CHROMEOS)
  }
  bubble->SetProperty(views::kElementIdentifierKey,
                      kToolbarAvatarBubbleElementId);

  auto* bubble_ptr = bubble.get();
  CHECK_EQ(nullptr, bubble_tracker_.view(), base::NotFatalUntil::M162);
  bubble_tracker_.SetView(bubble_ptr);
  // Keep the avatar button from being hidden until the bubble is destroyed.
  bubble_tracker_.SetIsDeletingCallback(
      base::DoNothingWithBoundArgs(std::move(keep_anchor_visible)));

  views::Widget* widget =
      views::BubbleDialogDelegateView::CreateBubble(std::move(bubble));
  bubble_ptr->CreateAXWidgetObserver(widget);
  widget->Show();
  if (is_source_accelerator) {
    bubble_ptr->FocusFirstProfileButton();
  }
}

#if BUILDFLAG(IS_MAC)
void ProfileMenuCoordinator::ShowPackagedWorkspaceMenu(
    views::BubbleAnchor anchor,
    base::ScopedClosureRunner keep_anchor) {
  auto bubble = std::make_unique<views::BubbleDialogDelegate>(
      anchor, views::BubbleBorder::TOP_RIGHT);
  bubble->SetTitle(u"You and your workspaces");
  bubble->SetShowTitle(false);
  bubble->SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
  bubble->SetCanActivate(true);
  bubble->set_close_on_deactivate(true);
  bubble->set_margins(gfx::Insets());

  auto view = std::make_unique<views::WebView>(GetProfile());
  auto* web_view = view.get();
  web_view->SetPreferredSize(gfx::Size(368, 480));
  web_view->SetProperty(views::kElementIdentifierKey,
                        kToolbarAvatarBubbleElementId);
  web_view->SetAcceleratorHandling(
      views::WebContentsAcceleratorHandling::kEnabled);
  const GURL url(magican::startup::kWorkspaceMenuUrl);
  content::WebContents::CreateParams params(GetProfile());
  params.site_instance = content::SiteInstance::CreateForURL(GetProfile(), url);
  auto owned = content::WebContents::Create(params);
  auto* contents = owned.get();
  magican::theme::AssociateThemeWindow(*contents, *GetBrowser(),
                                       /*is_picker=*/false);
  web_view->SetOwnedWebContents(std::move(owned));
  bubble_tracker_.SetView(web_view);
  bubble_tracker_.SetIsDeletingCallback(
      base::DoNothingWithBoundArgs(std::move(keep_anchor)));
  if (magican::CanShowPeerSignInInvitations(*GetBrowser())) {
    auto container = std::make_unique<views::View>();
    container->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical));
    container->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&magican::ShowPeerSignInInvitations,
                            GetBrowser()->GetWeakPtr()),
        u"Paired sign-in invitations"));
    container->AddChildView(std::move(view));
    bubble->SetContentsView(std::move(container));
  } else {
    bubble->SetContentsView(std::move(view));
  }
  bubble->SetInitiallyFocusedView(web_view);
  workspace_delegate_ = std::move(bubble);
  auto* browser_view = BrowserView::GetBrowserViewForBrowser(GetBrowser());
  auto set_sheet = base::BindRepeating(
      [](base::WeakPtr<BrowserView> view, bool visible) {
        if (view) {
          view->SetMagicanWorkspaceSheetVisible(visible);
        }
      },
      browser_view ? browser_view->GetAsWeakPtr() : base::WeakPtr<BrowserView>());
  workspace_widget_ = views::BubbleDialogDelegate::CreateBubble(
      workspace_delegate_.get(),
      base::BindOnce(
          [](base::WeakPtr<ProfileMenuCoordinator> menu,
             base::RepeatingCallback<void(bool)> set_sheet,
             views::Widget::ClosedReason) {
            set_sheet.Run(false);
            if (menu) {
              menu->workspace_widget_.reset();
              menu->workspace_delegate_.reset();
            }
          },
          weak_pointer_factory_.GetWeakPtr(), set_sheet));
  web_view->SetOnEscCallback(base::BindRepeating(
      [](base::WeakPtr<views::Widget> widget) {
        if (!widget) {
          return false;
        }
        widget->Close();
        return true;
      },
      workspace_widget_->GetWeakPtr()));
  magican::BindPackagedWorkspaceMenu(*GetBrowser(), *workspace_widget_,
                                     *contents, std::move(set_sheet));
  web_view->LoadInitialURL(url);
  workspace_widget_->Show();
  workspace_widget_->Activate();
  web_view->RequestFocus();
}
#endif

bool ProfileMenuCoordinator::CanShow() {
#if BUILDFLAG(IS_MAC)
  if (auto* view = BrowserView::GetBrowserViewForBrowser(GetBrowser());
      view && view->HasMagicanTapeSheet()) {
    return false;
  }
#endif
  return !IsShowing();
}

bool ProfileMenuCoordinator::IsShowing() const {
  return bubble_tracker_.view() != nullptr;
}

ProfileMenuViewBase*
ProfileMenuCoordinator::GetProfileMenuViewBaseForTesting() {
  return IsShowing()
             ? views::AsViewClass<ProfileMenuViewBase>(bubble_tracker_.view())
             : nullptr;
}

BrowserWindowInterface* ProfileMenuCoordinator::GetBrowser() {
  return &browser_.get();
}

Profile* ProfileMenuCoordinator::GetProfile() {
  return &profile_.get();
}

views::BubbleAnchor ProfileMenuCoordinator::GetAvatarToolbarButton() {
  return AvatarToolbarButtonInterface::GetBubbleAnchor(*GetBrowser());
}

DEFINE_USER_DATA(ProfileMenuCoordinator);

// static
ProfileMenuCoordinator* ProfileMenuCoordinator::From(
    BrowserWindowInterface* browser) {
  return Get(browser->GetUnownedUserDataHost());
}

ProfileMenuCoordinator::ProfileMenuCoordinator(BrowserWindowInterface* browser,
                                               Profile* profile)
    : scoped_unowned_user_data_(browser->GetUnownedUserDataHost(), *this),
      browser_(CHECK_DEREF(browser)),
      profile_(CHECK_DEREF(profile)) {}
