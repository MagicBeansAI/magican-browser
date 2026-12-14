// Copyright 2018 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/profiles/avatar_toolbar_button.h"

#include <algorithm>

#include "base/check.h"
#include "base/check_is_test.h"
#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_avatar_icon_util.h"
#include "chrome/browser/ui/browser_element_identifiers.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/layout_constants.h"
#include "chrome/browser/ui/profiles/profile_colors_util.h"
#include "chrome/browser/ui/ui_features.h"
#include "chrome/browser/ui/view_ids.h"
#include "chrome/browser/ui/views/profiles/avatar_toolbar_button_state_manager.h"
#include "chrome/browser/ui/views/toolbar/toolbar_button.h"
#include "chrome/browser/ui/views/toolbar/toolbar_ink_drop_util.h"
#include "components/user_education/common/user_education_class_properties.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/image_model_utils.h"
#include "ui/color/color_provider.h"
#include "ui/color/color_provider_key.h"
#include "ui/compositor/layer.h"
#include "ui/gfx/image/image.h"
#include "ui/gfx/scoped_animation_duration_scale_mode.h"
#include "ui/gfx/text_constants.h"
#include "ui/native_theme/native_theme.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/animation/ink_drop.h"
#include "ui/views/animation/ink_drop_host.h"
#include "ui/views/controls/button/button_controller.h"
#include "ui/views/controls/image_view.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/view_utils.h"

#if BUILDFLAG(IS_MAC)
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/magican/startup/startup_session.h"
#include "chrome/browser/magican_url.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_frame_view.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/profiles/magican_workspace_switcher.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/base_window.h"
#include "ui/base/window_open_disposition.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/point_f.h"
#include "url/gurl.h"
#endif

namespace {

constexpr int kChromeRefreshImageLabelPadding = 6;

// Value used to enlarge the AvatarIcon to accommodate for DIP scaling.
constexpr int kAvatarIconEnlargement = 1;

#if BUILDFLAG(IS_MAC)
constexpr int kWorkspaceDotSize = 9;
constexpr int kWorkspaceDotSpacing = 6;
#endif

}  // namespace

AvatarToolbarButton::AvatarToolbarButton(BrowserWindowInterface* browser)
    : ToolbarButton(base::BindRepeating(&AvatarToolbarButton::ButtonPressed,
                                        base::Unretained(this),
                                        /*is_source_accelerator=*/false)),
      state_manager_(*this, browser),
      slide_animation_(this) {
  state_manager_.InitializeStates();
#if BUILDFLAG(IS_CHROMEOS)
  // On CrOS this button should only show as badging for Incognito, Guest and
  // captivie portal signin. It's only enabled for non captive portal Incognito
  // where a menu is available for closing all Incognito windows.
  Profile* profile = browser->GetProfile();
  CHECK(profile);
  SetEnabled(profile->IsOffTheRecord() && !profile->IsGuestSession() &&
             !profile->GetOTRProfileID().IsCaptivePortal());
#endif  // BUILDFLAG(IS_CHROMEOS)

  // Activate on press for left-mouse-button only to mimic other MenuButtons
  // without drag-drop actions (specifically the adjacent browser menu).
  button_controller()->set_notify_action(
      views::ButtonController::NotifyAction::kOnPress);
  SetTriggerableEventFlags(ui::EF_LEFT_MOUSE_BUTTON);

  SetID(VIEW_ID_AVATAR_BUTTON);
  SetProperty(views::kElementIdentifierKey, kToolbarAvatarButtonElementId);

  // The avatar should not flip with RTL UI. This does not affect text rendering
  // and LabelButton image/label placement is still flipped like usual.
  SetFlipCanvasOnPaintForRTLUI(false);

  GetViewAccessibility().SetHasPopup(ax::mojom::HasPopup::kMenu);

  // For consistency with identity representation, we need to have the avatar on
  // the left and the (potential) user name on the right.
  SetHorizontalAlignment(gfx::ALIGN_LEFT);

  SetImageLabelSpacing(kChromeRefreshImageLabelPadding);
  label()->SetPaintToLayer();
  label()->SetSkipSubpixelRenderingOpacityCheck(true);
  label()->layer()->SetFillsBoundsOpaquely(false);
  label()->SetSubpixelRenderingEnabled(false);

  // With default (EASE_OUT) tween type.
  slide_animation_.SetSlideDuration(base::Milliseconds(200));
}

AvatarToolbarButton::~AvatarToolbarButton() {
#if BUILDFLAG(IS_MAC)
  if (startup_listener_) {
    magican::startup::GetStartupSession().RemoveListener(startup_listener_);
  }
#endif
}

void AvatarToolbarButton::UpdateIcon() {
  // If the widget is not set yet, the button doesn't have access to the theme
  // provider to set colors. Defer updating until AddedToWidget(). This may get
  // called as a result of OnUserIdentityChanged() called from the constructor
  // when the button is not yet added to the ToolbarView's hierarchy.
  if (!GetWidget()) {
    return;
  }

  const int icon_size = GetIconSize();
  const ui::ColorProvider* const color_provider = GetColorProvider();
  CHECK(color_provider);
  StateProvider* state_provider = state_manager_.GetActiveStateProvider();
  auto [icon, icon_type] = state_provider->GetAvatarIcon(
      icon_size, GetForegroundColor(ButtonState::STATE_NORMAL),
      *color_provider);

  SetImageModel(ButtonState::STATE_NORMAL, icon);
  SetImageModel(ButtonState::STATE_DISABLED,
                ui::GetDefaultDisabledIconFromImageModel(icon));

  // In forced-colors mode, re-color the placeholder avatar for
  // hover/pressed/highlighted states so it remains visible against the
  // opaque ink drop background. Cache both icons so
  // OnInkDropHighlightedChanged() can swap them cheaply.
  const ui::NativeTheme* theme = GetNativeTheme();
  if (theme &&
      theme->forced_colors() != ui::ColorProviderKey::ForcedColors::kNone &&
      icon_type == AvatarIconType::kPlaceholder) {
    forced_colors_normal_icon_ = icon;
    const SkColor hovered_color =
        color_provider->GetColor(ui::kColorIconHovered);
    forced_colors_hovered_icon_ =
        ui::ImageModel::FromImage(profiles::GetSizedAvatarIcon(
            profiles::GetPlaceholderAvatarIconWithColors(
                hovered_color, hovered_color, icon_size,
                profiles::PlaceholderAvatarIconParams{.has_padding = false,
                                                      .has_background = false}),
            icon_size, icon_size, profiles::SHAPE_CIRCLE));
    SetImageModel(ButtonState::STATE_HOVERED, forced_colors_hovered_icon_);
    SetImageModel(ButtonState::STATE_PRESSED, forced_colors_hovered_icon_);

    // Also override STATE_NORMAL when the ink drop is highlighted
    // (e.g. profile menu bubble is open).
    OnInkDropHighlightedChanged();
  } else {
    forced_colors_normal_icon_ = ui::ImageModel();
    forced_colors_hovered_icon_ = ui::ImageModel();
    SetImageModel(ButtonState::STATE_HOVERED, std::nullopt);
    SetImageModel(ButtonState::STATE_PRESSED, std::nullopt);
  }

  // Update the layout insets as the new icon might have caused them to change
  // size (e.g. in the case of an avatar ring addition/removal).
  UpdateLayoutInsets();
  state_manager_.NotifyIconUpdated();
}

void AvatarToolbarButton::AddedToWidget() {
  // `AddedToWidget()` can potentially be called more than once. E.g: on Mac
  // when entering/exiting fullscreen.

  ToolbarButton::AddedToWidget();

  // A call to `OnThemeChanged()` occurred before adding the widget, and could
  // not be processed since the state manager was not initialized yet.
  // This will also end up calling `UpdateIcon()`.
  OnThemeChanged();
#if BUILDFLAG(IS_MAC)
  auto& browser = *state_manager_.browser();
  if (!startup_listener_ &&
      browser.GetType() == BrowserWindowInterface::TYPE_NORMAL &&
      browser.GetProfile()->IsRegularProfile()) {
    startup_listener_ = magican::startup::GetStartupSession().AddListener(
        base::BindRepeating(&AvatarToolbarButton::OnWorkspaceAuthorityChanged,
                            weak_ptr_factory_.GetWeakPtr()));
  }
  if (!workspace_metadata_listener_ &&
      magican::WorkspaceSwitcherEnabled(browser)) {
    workspace_metadata_listener_ = magican::startup::ObserveWorkspaceMetadata(
        base::BindRepeating(&AvatarToolbarButton::OnWorkspaceMetadataChanged,
                            weak_ptr_factory_.GetWeakPtr()));
  }
  RefreshWorkspaceIdentity();
  ArmGrantClock();
#endif
}

void AvatarToolbarButton::OnBoundsChanged(const gfx::Rect& previous_bounds) {
  ToolbarButton::OnBoundsChanged(previous_bounds);
  // This is needed to update the layout insets when the button is resized.
  // `ToolbarButton::SetHighlight` may NOT clear the text immediately when the
  // text is empty (clearing is delayed until the bounds are changed).
  UpdateLayoutInsets();
}

void AvatarToolbarButton::Layout(PassKey) {
  LayoutSuperclass<ToolbarButton>(this);

  // TODO(crbug.com/40707582): this is a hack to avoid mismatch between avatar
  // bitmap scaling and DIP->canvas pixel scaling in fractional DIP scaling
  // modes (125%, 133%, etc.) that can cause the right-hand or bottom pixel row
  // of the avatar image to be sliced off at certain specific browser sizes and
  // configurations.
  //
  // In order to solve this, we increase the width and height of the image by 1
  // after layout, so the rest of the layout is before. Since the profile image
  // uses transparency, visually this does not cause any change in cases where
  // the bug doesn't manifest.
  auto* image = views::AsViewClass<views::ImageView>(image_container_view());
  CHECK(image);
  image->SetHorizontalAlignment(views::ImageView::Alignment::kLeading);
  image->SetVerticalAlignment(views::ImageView::Alignment::kLeading);
  gfx::Size image_size = image->GetImage().size();
  image_size.Enlarge(kAvatarIconEnlargement, kAvatarIconEnlargement);
  image->SetSize(image_size);
}

#if BUILDFLAG(IS_MAC)
std::u16string AvatarToolbarButton::MagicanSignInLabel() const {
  auto* browser = state_manager_.browser();
  const auto* profile = browser->GetProfile();
  if (HasExplicitButtonState() ||
      browser->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      !profile->IsRegularProfile() || profile->IsOffTheRecord() ||
      magican::startup::RequiresWorkspaceWindowSession(*browser)) {
    return {};
  }
  const auto& startup = magican::startup::GetStartupSession();
  const auto profile_key = reinterpret_cast<uintptr_t>(profile);
  if (!startup.RequiresNativeCustody(profile_key) ||
      startup.VerifiedScope(profile_key)) {
    return {};
  }
  using State = magican::startup::StartupSession::AcquisitionState;
  switch (startup.acquisition_state(profile_key)) {
    case State::kSignIn:
      return u"Sign in";
    case State::kSignInAgain:
      return u"Sign in again";
    case State::kIdle:
    case State::kConnecting:
    case State::kRetry:
      return {};
  }
}

bool AvatarToolbarButton::OpenMagicanSignIn() {
  if (MagicanSignInLabel().empty()) {
    return false;
  }
  auto* browser = state_manager_.browser();
  auto* tabs = browser->GetTabStripModel();
  if (!tabs || browser->IsDeleteScheduled() || !browser->GetWindow() ||
      !browser->GetWindow()->IsActive()) {
    return false;
  }
  const GURL destination("magican://feed#sign-in");
  const GURL reopen("magican://feed#sign-in-reopen");
  for (int i = 0; i < tabs->count(); ++i) {
    auto* tab = tabs->GetWebContentsAt(i);
    const GURL committed = tab->GetLastCommittedURL();
    const GURL displayed = chrome::PublicMagicanAppUrl(committed);
    if (!chrome::IsPackagedMagicanUiUrl(committed) ||
        (displayed != destination && displayed != reopen)) {
      continue;
    }
    auto existing = tab->GetWeakPtr();
    tabs->ActivateTabAt(i);
    if (existing && existing->GetLastCommittedURL() == committed) {
      // Change only the fragment so the existing sheet can reopen after
      // Cancel without losing an approval that's already in progress.
      GURL::Replacements fragment;
      fragment.SetRefStr(displayed == destination ? "sign-in-reopen"
                                                  : "sign-in");
      content::NavigationController::LoadURLParams params(
          committed.ReplaceComponents(fragment));
      params.transition_type = ui::PAGE_TRANSITION_LINK;
      params.should_replace_current_entry = true;
      existing->GetController().LoadURLWithParams(params);
    }
    return true;
  }
  NavigateParams params(browser, destination, ui::PAGE_TRANSITION_LINK);
  params.disposition = WindowOpenDisposition::kNewForegroundTab;
  Navigate(&params);
  return true;
}

bool AvatarToolbarButton::ShowWorkspaceIdentity() const {
  const auto state = state_manager_.GetActiveState();
  return (state == AvatarToolbarButtonState::kNormal ||
          state == AvatarToolbarButtonState::kShowIdentityName) &&
         MagicanSignInLabel().empty() && !workspace_name_.empty() &&
         GetCurrentWorkspaceColor().has_value();
}

std::optional<SkColor> AvatarToolbarButton::GetCurrentWorkspaceColor() const {
  if (!workspace_current_ || !workspace_current_.Run()) {
    return std::nullopt;
  }
  return workspace_color_;
}

void AvatarToolbarButton::InvalidateWorkspaceFrame() {
  auto *view = BrowserView::GetBrowserViewForBrowser(state_manager_.browser());
  if (view && view->browser_widget()) {
    if (auto *frame = view->browser_widget()->GetFrameView()) {
      frame->InvalidateLayout();
    }
  }
}

void AvatarToolbarButton::ClearWorkspaceIdentity() {
  workspace_name_.clear();
  workspace_color_.reset();
  workspace_current_.Reset();
  state_manager_.RefreshWorkspaceState();
  InvalidateWorkspaceFrame();
}

void AvatarToolbarButton::ArmGrantClock() {
  grant_clock_.Stop();
  auto* browser = state_manager_.browser();
  if (!browser || browser->IsDeleteScheduled() || !browser->GetProfile()) {
    return;
  }
  const auto key = reinterpret_cast<uintptr_t>(browser->GetProfile());
  auto& startup = magican::startup::GetStartupSession();
  // One sample decides both the sign-in transition and the next timer.
  // A second read can fall past the deadline after the first read still
  // saw a valid grant, which stops the old timer and starts none.
  const auto now = base::Time::Now();
  const bool changed = startup.NoteGrantClock(key, now);
  if (const auto expiry = startup.GrantExpiry(key)) {
    const auto delay = *expiry - now;
    if (delay.is_positive()) {
      grant_clock_.Start(FROM_HERE, delay, this,
                          &AvatarToolbarButton::OnGrantClock);
    }
  }
  if (changed) {
    UpdateText();
  }
}

void AvatarToolbarButton::OnGrantClock() {
  ArmGrantClock();
}

void AvatarToolbarButton::OnWorkspaceAuthorityChanged(uintptr_t profile_key,
                                                      bool auth_lost) {
  ArmGrantClock();
  const auto* browser = state_manager_.browser();
  const bool own_profile =
      profile_key == reinterpret_cast<uintptr_t>(browser->GetProfile());
  if (auth_lost &&
      (own_profile || (workspace_current_ && !workspace_current_.Run()))) {
    ++workspace_refresh_generation_;
    workspace_refresh_pending_ = false;
    workspace_metadata_dirty_ = false;
    ClearWorkspaceIdentity();
    return;
  }
  if (own_profile) {
    state_manager_.RefreshWorkspaceState();
    if (workspace_name_.empty()) {
      RefreshWorkspaceIdentity();
    }
  }
}

void AvatarToolbarButton::OnWorkspaceMetadataChanged(
    const base::FilePath& login_profile_path,
    std::string_view workspace) {
  auto& browser = *state_manager_.browser();
  const auto session = magican::startup::WorkspaceSessionForWindow(browser);
  if (!session && magican::startup::RequiresWorkspaceWindowSession(browser)) {
    return;
  }
  if (login_profile_path != (session ? session->roster().login_owner.path
                                     : browser.GetProfile()->GetPath()) ||
      workspace != (session ? std::string_view(session->workspace().id)
                            : std::string_view("default"))) {
    return;
  }
  workspace_metadata_dirty_ = true;
  RefreshWorkspaceIdentity();
}

void AvatarToolbarButton::RefreshWorkspaceIdentity() {
  auto* browser = state_manager_.browser();
  if (!GetWidget() || workspace_refresh_pending_ ||
      browser->IsDeleteScheduled() ||
      !base::FeatureList::IsEnabled(chrome::features::kMagicanWorkspaceMenu) ||
      !magican::WorkspaceSwitcherEnabled(*browser)) {
    return;
  }
  workspace_refresh_pending_ = true;
  workspace_metadata_dirty_ = false;
  magican::ReadWorkspaceMenu(
      *browser,
      base::BindOnce(
          [](base::WeakPtr<AvatarToolbarButton> button, uint64_t generation,
             std::optional<magican::startup::WorkspaceRoster> roster) {
            if (!button ||
                generation != button->workspace_refresh_generation_) {
              return;
            }
            button->workspace_refresh_pending_ = false;
            if (button->workspace_metadata_dirty_) {
              button->RefreshWorkspaceIdentity();
              return;
            }
            auto* window = button->state_manager_.browser();
            if (!roster || !roster->ticket.current() ||
                window->IsDeleteScheduled()) {
              if (button->workspace_current_ &&
                  !button->workspace_current_.Run()) {
                button->ClearWorkspaceIdentity();
              }
              return;
            }
            auto session = magican::startup::WorkspaceSessionForWindow(*window);
            if (session) {
              const auto& admitted = session->roster();
              if (roster->login_owner.path != admitted.login_owner.path ||
                  roster->login_scope.principal !=
                      admitted.login_scope.principal ||
                  roster->route_revision != admitted.route_revision) {
                button->ClearWorkspaceIdentity();
                return;
              }
            } else if (
                magican::startup::RequiresWorkspaceWindowSession(*window) ||
                roster->login_scope.workspace != "default" ||
                roster->login_owner.path != window->GetProfile()->GetPath()) {
              button->ClearWorkspaceIdentity();
              return;
            }
            const auto& id = session ? session->workspace().id
                                     : roster->login_scope.workspace;
            const auto row = std::ranges::find(
                roster->rows, id, &magican::startup::WorkspaceRow::id);
            if (row == roster->rows.end() ||
                (session &&
                 (row->generation != session->workspace().generation ||
                  row->sign_in_set != session->workspace().sign_in_set))) {
              button->ClearWorkspaceIdentity();
              return;
            }
            button->workspace_name_ = base::CollapseWhitespace(
                base::UTF8ToUTF16(row->label),
                /*trim_sequences_with_line_breaks=*/false);
            button->workspace_color_ =
                SkColorSetA(row->color_rgb, SK_AlphaOPAQUE);
            button->workspace_current_ = base::BindRepeating(
                [](base::WeakPtr<BrowserWindowInterface> owner,
                   magican::startup::CustodyTicket ticket,
                   scoped_refptr<magican::startup::WorkspaceWindowSession>
                       expected) {
                  if (!owner || owner->IsDeleteScheduled() ||
                      !ticket.current()) {
                    return false;
                  }
                  if (expected) {
                    return magican::startup::WorkspaceSessionForWindow(
                               *owner) == expected;
                  }
                  return !magican::startup::RequiresWorkspaceWindowSession(
                      *owner);
                },
                window->GetWeakPtr(), roster->ticket, std::move(session));
            button->state_manager_.RefreshWorkspaceState();
            button->InvalidateWorkspaceFrame();
          },
          weak_ptr_factory_.GetWeakPtr(), ++workspace_refresh_generation_));
}

void AvatarToolbarButton::PaintButtonContents(gfx::Canvas* canvas) {
  ToolbarButton::PaintButtonContents(canvas);
  if (!ShowWorkspaceIdentity()) {
    return;
  }
  const auto image = image_container_view()->GetMirroredBounds();
  const auto text = label()->GetMirroredBounds();
  constexpr float radius = kWorkspaceDotSize / 2.0f;
  float x = image.right() - radius;
  if (text.x() - image.right() >= kWorkspaceDotSize) {
    x = (text.x() + image.right()) / 2.0f;
  } else if (image.x() - text.right() >= kWorkspaceDotSize) {
    x = (image.x() + text.right()) / 2.0f;
  }
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(*workspace_color_);
  canvas->DrawCircle(gfx::PointF(x, image.CenterPoint().y()), radius, flags);
}
#endif

void AvatarToolbarButton::AnimateTextChange(
    StateProvider* state_provider,
    const ui::ColorProvider* color_provider) {
  std::u16string new_text = state_provider->GetText();
#if BUILDFLAG(IS_MAC)
  const auto sign_in = MagicanSignInLabel();
  if (!sign_in.empty()) {
    new_text = sign_in;
  } else if (ShowWorkspaceIdentity()) {
    new_text = workspace_name_;
  }
#endif
  const std::u16string_view current_text = GetText();

  if (new_text == current_text ||
      gfx::ScopedAnimationDurationScaleMode::is_zero()) {
    SetHighlight(new_text, state_provider->GetHighlightColor(*color_provider));
    return;
  }

  label()->SetElideBehavior(gfx::NO_ELIDE);

  if (!current_text.empty() && new_text.empty()) {
    // Defer SetHighlight() to AnimationEnded() to avoid text disappearing and
    // collapsing the animation immediately.
    slide_animation_.Hide();
    return;
  }

  SetHighlight(new_text, state_provider->GetHighlightColor(*color_provider));

  if (current_text.empty()) {
    slide_animation_.Show();
    return;
  }

  // Animate resizing between two non-empty texts.
  UpdateLayoutInsets();
  const int icon_width =
      ::GetLayoutInsets(TOOLBAR_BUTTON).width() + GetIconSize();
  const int target_width =
      ToolbarButton::CalculatePreferredSize(views::SizeBounds(width(), {}))
          .width();
  double start_value = 1.0;
  if (target_width > icon_width) {
    start_value =
        static_cast<double>(width() - icon_width) / (target_width - icon_width);
  }

  slide_animation_.Reset(std::clamp(start_value, 0.0, 1.0));
  slide_animation_.Show();
}

void AvatarToolbarButton::UpdateText() {
  if (!GetWidget()) {
    return;
  }

  StateProvider* state_provider = state_manager_.GetActiveStateProvider();
  const auto* const color_provider = GetColorProvider();
  CHECK(color_provider);

#if BUILDFLAG(IS_MAC)
  const bool show_workspace = ShowWorkspaceIdentity();
  SetImageLabelSpacing(show_workspace ? kWorkspaceDotSize + kWorkspaceDotSpacing
                                      : kChromeRefreshImageLabelPadding);
#endif
  AnimateTextChange(state_provider, color_provider);
#if BUILDFLAG(IS_MAC)
  const auto sign_in = MagicanSignInLabel();
  SetTooltipText(!sign_in.empty() ? sign_in
                 : show_workspace ? workspace_name_
                                  : state_provider->GetAvatarTooltipText());
#else
  SetTooltipText(state_provider->GetAvatarTooltipText());
#endif
  UpdateAccessibilityLabel();
  // Update the layout insets after `SetHighlight()` since
  // text might be updated by setting the highlight.
  UpdateLayoutInsets();

  UpdateInkdrop();
  // Outset focus ring should be present for the chip but not when only
  // the icon is visible, when there is no text.
  views::FocusRing::Get(this)->SetOutsetFocusRingDisabled(
      !IsLabelPresentAndVisible());

  // TODO(crbug.com/40689215): this is a hack because toolbar buttons don't
  // correctly calculate their preferred size until they've been laid out once
  // or twice, because they modify their own borders and insets in response to
  // their size and have their own preferred size caching mechanic. These should
  // both ideally be handled with a modern layout manager instead.
  //
  // In the meantime, to ensure that correct (or nearly correct) bounds are set,
  // we will force a resize then invalidate layout to let the layout manager
  // take over.
  SizeToPreferredSize();
  InvalidateLayout();
#if BUILDFLAG(IS_MAC)
  SchedulePaint();
#endif
}

void AvatarToolbarButton::SetAnnounceCallbackForTesting(
    base::OnceCallback<void(std::u16string)> callback) {
  CHECK_IS_TEST();
  announce_callback_for_testing_ = std::move(callback);
}

void AvatarToolbarButton::AnnounceInternal(std::u16string text) {
  if (announce_callback_for_testing_) {
    std::move(announce_callback_for_testing_).Run(text);
  }
  GetViewAccessibility().AnnounceAlert(std::move(text));
}

void AvatarToolbarButton::UpdateAccessibilityLabel() {
  auto [name, description] = state_manager_.GetAccessibilityLabels(GetText());

#if BUILDFLAG(IS_MAC)
  auto sign_in = MagicanSignInLabel();
  GetViewAccessibility().SetHasPopup(
      sign_in.empty() ? ax::mojom::HasPopup::kMenu : ax::mojom::HasPopup::kFalse);
  if (!sign_in.empty()) {
    name = std::move(sign_in);
    description.clear();
  } else if (ShowWorkspaceIdentity()) {
    name = workspace_name_;
  }
#endif
  GetViewAccessibility().SetName(name);
  GetViewAccessibility().SetDescription(description);
}

gfx::Size AvatarToolbarButton::CalculatePreferredSize(
    const views::SizeBounds& available_size) const {
  gfx::Size size = ToolbarButton::CalculatePreferredSize(available_size);
  if (slide_animation_.is_animating()) {
    int icon_width = ::GetLayoutInsets(TOOLBAR_BUTTON).width() + GetIconSize();
    size.set_width(icon_width + (size.width() - icon_width) *
                                    slide_animation_.GetCurrentValue());
  }
  return size;
}

gfx::Size AvatarToolbarButton::GetMinimumSize() const {
  const int size = GetTargetInsets().width() + GetIconSize();
  return gfx::Size(size, size);
}

void AvatarToolbarButton::AnimationProgressed(const gfx::Animation* animation) {
  CHECK_EQ(animation, &slide_animation_);
  PreferredSizeChanged();
}

void AvatarToolbarButton::AnimationEnded(const gfx::Animation* animation) {
  CHECK_EQ(animation, &slide_animation_);
  label()->SetElideBehavior(gfx::ELIDE_TAIL);
  if (slide_animation_.GetCurrentValue() == 0.0) {
    SetHighlight(std::u16string(), std::nullopt);
    // When animation finishes hiding the pill update the layout.
    UpdateText();
  }
}

std::optional<SkColor> AvatarToolbarButton::GetHighlightTextColor() const {
  if (!GetWidget()) {
    return std::nullopt;
  }

  StateProvider* state_provider = state_manager_.GetActiveStateProvider();
  const auto* const color_provider = GetColorProvider();
  CHECK(color_provider);

  // For the identity pill hiding animation, text color is default foreground
  // color to avoid defaulting to background color and text disappearing
  // immediately.
  std::optional<SkColor> color =
      state_provider->GetHighlightTextColor(*color_provider);
  if (color.has_value()) {
    return color;
  }

  if (!GetText().empty()) {
    return color_provider->GetColor(
        kColorAvatarButtonHighlightDefaultForeground);
  }

  return std::nullopt;
}

std::optional<SkColor> AvatarToolbarButton::GetHighlightBorderColor() const {
  if (!GetWidget()) {
    return std::nullopt;
  }

  const auto* const color_provider = GetColorProvider();
  CHECK(color_provider);
  return color_provider->GetColor(kColorToolbarButtonBorder);
}

void AvatarToolbarButton::UpdateInkdrop() {
  StateProvider* state_provider = state_manager_.GetActiveStateProvider();
  auto [hover_color_id, ripple_color_id] = state_provider->GetInkdropColors();
  ConfigureToolbarInkdropForRefresh2023(this, hover_color_id, ripple_color_id);
}

bool AvatarToolbarButton::ShouldPaintBorder() const {
  if (!IsLabelPresentAndVisible()) {
    return false;
  }
  StateProvider* state_provider = state_manager_.GetActiveStateProvider();
  return state_provider->ShouldPaintBorder();
}

bool AvatarToolbarButton::ShouldBlendHighlightColor() const {
  return false;
}

base::ScopedClosureRunner AvatarToolbarButton::SetExplicitButtonState(
    const std::u16string& text,
    std::optional<std::u16string> accessibility_label,
    std::optional<base::RepeatingCallback<void(bool)>> explicit_action,
    bool should_announce) {
  if (should_announce) {
    // Announce with a delay: if passwords are being uploaded, the OS may be
    // showing a keychain dialog. The keychain dialog is closing and focus is
    // moving back to Chrome. Announcing during this process may result in the
    // announcement to be dropped.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE,
        base::BindOnce(&AvatarToolbarButton::AnnounceInternal,
                       weak_ptr_factory_.GetWeakPtr(), text),
        AvatarToolbarButtonInterface::kAccessibilityAnnouncementDelay);
  }

  return state_manager_.SetExplicitState(text, std::move(accessibility_label),
                                         std::move(explicit_action));
}

bool AvatarToolbarButton::HasExplicitButtonState() const {
  return state_manager_.HasExplicitButtonState();
}

bool AvatarToolbarButton::IsReadyForIPH() const {
  return true;
}

void AvatarToolbarButton::MaybeShowExplicitBrowserSigninPreferenceRememberedIPH(
    const AccountInfo& account_info) {
  state_manager_.MaybeShowExplicitBrowserSigninPreferenceRememberedIPH(
      account_info);
}

void AvatarToolbarButton::OnMouseExited(const ui::MouseEvent& event) {
  state_manager_.NotifyMouseExited();
  ToolbarButton::OnMouseExited(event);
}

void AvatarToolbarButton::OnBlur() {
  state_manager_.NotifyBlur();
  ToolbarButton::OnBlur();
}

void AvatarToolbarButton::OnThemeChanged() {
  ToolbarButton::OnThemeChanged();

  UpdateProfileThemeColors(state_manager_.browser(), GetColorProvider());
  UpdateText();
  UpdateInkdrop();

  // Update icon when ink drop highlight changes (for forced-colors mode).
  if (auto* ink_drop_host = views::InkDrop::Get(this)) {
    ink_drop_highlight_subscription_ =
        ink_drop_host->AddHighlightedChangedCallback(base::BindRepeating(
            &AvatarToolbarButton::OnInkDropHighlightedChanged,
            base::Unretained(this)));
  }
}

void AvatarToolbarButton::ButtonPressed(bool is_source_accelerator) {
#if BUILDFLAG(IS_MAC)
  if (OpenMagicanSignIn()) {
    return;
  }
  RefreshWorkspaceIdentity();
#endif
  // The Views toolbar pops the button out once the profile menu is shown (see
  // ToolbarController's PopOutHandler), so no token is needed.
  state_manager_.HandleButtonPressed(is_source_accelerator,
                                     /*keep_anchor_visible=*/{});
}

void AvatarToolbarButton::AfterPropertyChange(const void* key,
                                              int64_t old_value) {
  if (key == user_education::kHasInProductHelpPromoKey) {
    state_manager_.NotifyIPHPromoChanged(
        GetProperty(user_education::kHasInProductHelpPromoKey));
  }
  ToolbarButton::AfterPropertyChange(key, old_value);
}

SkColor AvatarToolbarButton::GetForegroundColor(ButtonState state) const {
  const ui::ColorProvider* const color_provider = GetColorProvider();
  if (IsLabelPresentAndVisible() && color_provider) {
    return GetHighlightTextColor().value_or(
        color_provider->GetColor(kColorAvatarButtonHighlightDefaultForeground));
  }
  return ToolbarButton::GetForegroundColor(state);
}

bool AvatarToolbarButton::IsLabelPresentAndVisible() const {
  if (!label() || !label()->GetVisible() || label()->GetText().empty()) {
    return false;
  }
  if (!base::FeatureList::IsEnabled(features::kToolbarProfileChipResizing)) {
    return true;
  }
  // If the chip is narrow enough that text doesn't fit, return false. The left
  // padding is wider than the right padding so the label will disappear when
  // the right padding is equal to the left.
  const int icon_width =
      ::GetLayoutInsets(AVATAR_CHIP_PADDING).left() * 2 + GetIconSize();
  return GetLocalBounds().width() > icon_width;
}

bool AvatarToolbarButton::IsMouseHovered() const {
  return views::View::IsMouseHovered();
}

bool AvatarToolbarButton::HasFocus() const {
  return views::View::HasFocus();
}

views::DialogDelegate* AvatarToolbarButton::GetDialogDelegate() {
  return GetProperty(views::kAnchoredDialogKey);
}

void AvatarToolbarButton::UpdateLayoutInsets() {
  const bool is_label_visible = IsLabelPresentAndVisible();
  std::optional<ui::ImageModel> icon = GetImageModel(GetState());
  if (!icon || icon->IsEmpty()) {
    icon = GetImageModel(ButtonState::STATE_NORMAL);
  }
  // total_icon_size is the avatar size plus the potential width for the AI
  // ring and its gap.
  int total_icon_size =
      (!icon || icon->IsEmpty()) ? GetIconSize() : icon->Size().width();
  const gfx::Insets insets = state_manager_.GetLayoutInsets(
      total_icon_size, GetIconSize(), is_label_visible);

  SetLayoutInsets(insets);
  SetHorizontalAlignment(is_label_visible ? gfx::ALIGN_LEFT
                                          : gfx::ALIGN_CENTER);
}

void AvatarToolbarButton::OnInkDropHighlightedChanged() {
  // In forced-colors mode, swap STATE_NORMAL between the cached normal and
  // hovered icons based on the ink drop highlight state.
  if (forced_colors_hovered_icon_.IsEmpty()) {
    return;
  }
  CHECK(!forced_colors_normal_icon_.IsEmpty());
  const auto* ink_drop_host = views::InkDrop::Get(this);
  CHECK(ink_drop_host);
  if (ink_drop_host->GetHighlighted()) {
    SetImageModel(ButtonState::STATE_NORMAL, forced_colors_hovered_icon_);
  } else {
    SetImageModel(ButtonState::STATE_NORMAL, forced_colors_normal_icon_);
  }
}

void AvatarToolbarButton::AddObserver(Observer* observer) {
  state_manager_.AddObserver(observer);
}

void AvatarToolbarButton::RemoveObserver(Observer* observer) {
  state_manager_.RemoveObserver(observer);
}

void AvatarToolbarButton::ClearActiveStateForTesting() {
  StateProvider* state_provider = state_manager_.GetActiveStateProvider();
  state_provider->ClearForTesting();  // IN-TEST
}

#if BUILDFLAG(ENABLE_DICE_SUPPORT)
void AvatarToolbarButton::ForceShowingPromoForTesting() {
  state_manager_.ForceShowingPromoForTesting();
}
#endif  // BUILDFLAG(ENABLE_DICE_SUPPORT)

BEGIN_METADATA(AvatarToolbarButton)
END_METADATA
