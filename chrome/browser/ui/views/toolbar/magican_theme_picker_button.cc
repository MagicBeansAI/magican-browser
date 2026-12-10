// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/toolbar/magican_theme_picker_button.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string_view>
#include <utility>

#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/magican/theme/magican_frame_palette.h"
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/magican/theme/magican_theme_preview.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/grit/generated_resources.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/site_instance.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/base/accelerators/accelerator_manager.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/color/color_provider.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/animation/tween.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/color_utils.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/controls/button/menu_button_controller.h"
#include "ui/views/controls/webview/web_contents_set_background_color.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/widget/widget.h"
#include "url/gurl.h"

namespace magican::theme {
namespace {

constexpr int kPickerWidth = 560;
constexpr int kPickerHeight = 460;
constexpr int kWindowMargin = 32;
constexpr char kThemePickerFrameName[] = "magican-theme-picker";

const FramePalette& CommittedPalette(Profile& profile) {
  const auto* palette =
      FindFramePalette(profile.GetPrefs()->GetString(kThemeIdPref));
  return palette ? *palette : *FindFramePalette(kDefaultThemeId);
}

std::string_view MotionLevel(Profile& profile) {
  if (!gfx::Animation::ShouldRenderRichAnimation() ||
      gfx::Animation::PrefersReducedMotion()) {
    return "still";
  }
  return profile.GetPrefs()->GetString(kThemeMotionPref);
}

}  // namespace

class ThemePickerBubble final : private content::WebContentsObserver,
                                private ui::AcceleratorTarget {
 public:
  ThemePickerBubble(BrowserWindowInterface& browser,
                    ToolbarButton& anchor,
                    views::MenuButtonController& controller)
      : anchor_(anchor), pressed_lock_(controller.TakeLock()) {
    const GURL url =
        GURL(chrome::kPackagedMagicanUiOrigin).Resolve("/theme-picker");
    Profile* profile = browser.GetProfile();
    auto view = std::make_unique<views::WebView>(profile);
    web_view_ = view.get();
    web_view_->SetPreferredSize(Fit(kPickerHeight));
    web_view_->SetAcceleratorHandling(
        views::WebContentsAcceleratorHandling::kEnabled);
    web_view_->SetOnEscCallback(base::BindRepeating(
        [](base::WeakPtr<ThemePickerBubble> bubble) {
          return bubble && bubble->HandleEscape();
        },
        weak_factory_.GetWeakPtr()));
    content::WebContents::CreateParams create(profile);
    create.site_instance = content::SiteInstance::CreateForURL(profile, url);
    // The initial document uses this name only to keep its boot paint bare.
    // Picker admission is based on the owning WebContents.
    create.main_frame_name = kThemePickerFrameName;
    auto owned_contents = content::WebContents::Create(create);
    auto* contents = owned_contents.get();
    const SkColor paper = CommittedPalette(*profile).frame;
    // Cover the native view before its first compositor frame and seed the
    // page's base color while the packaged stylesheet is still loading.
    web_view_->SetBackground(views::CreateSolidBackground(paper));
    views::WebContentsSetBackgroundColor::CreateForWebContentsWithColor(
        contents, paper);
    if (auto* render_view = contents->GetRenderWidgetHostView()) {
      render_view->SetBackgroundColor(paper);
    }
    contents->SetPageBaseBackgroundColor(paper);
    AssociateThemeWindow(*contents, browser, /*is_picker=*/true);
    Observe(contents);
    web_view_->SetOwnedWebContents(std::move(owned_contents));

    delegate_ = std::make_unique<views::BubbleDialogDelegate>(
        &anchor, views::BubbleBorder::TOP_RIGHT);
    delegate_->SetTitle(l10n_util::GetStringUTF16(IDS_MAGICAN_THEME_PICKER));
    delegate_->SetShowTitle(false);
    delegate_->SetShowCloseButton(false);
    delegate_->SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
    delegate_->SetBackgroundColor(paper);
    delegate_->SetCanActivate(true);
    delegate_->set_margins(gfx::Insets());
    delegate_->set_close_on_deactivate(true);
    delegate_->SetContentsView(std::move(view));
    delegate_->SetInitiallyFocusedView(web_view_);
    widget_ = views::BubbleDialogDelegate::CreateBubble(
        delegate_.get(), base::BindOnce(&ThemePickerBubble::OnClosed,
                                        weak_factory_.GetWeakPtr()));
    // On macOS the anchor can still own the key window after a mouse open.
    // Either window can close this session directly without a renderer ack.
    const ui::Accelerator escape(ui::VKEY_ESCAPE, ui::EF_NONE);
    auto* anchor_focus = anchor_->GetFocusManager();
    if (anchor_focus) {
      anchor_focus->RegisterAccelerator(
          escape, ui::AcceleratorManager::kNormalPriority, this);
    }
    if (auto* bubble_focus = widget_->GetFocusManager();
        bubble_focus && bubble_focus != anchor_focus) {
      bubble_focus->RegisterAccelerator(
          escape, ui::AcceleratorManager::kNormalPriority, this);
    }
    session_ = std::make_unique<ThemePickerSession>(
        browser.GetUnownedUserDataHost(), contents,
        base::BindRepeating(&ThemePickerBubble::BeginClosing,
                            weak_factory_.GetWeakPtr()),
        base::BindRepeating(&ThemePickerBubble::Resize,
                            weak_factory_.GetWeakPtr()));
    web_view_->LoadInitialURL(url,
                              views::WebView::HttpsUpgradePolicy::kNoUpgrade);
    widget_->Show();
    if (IsOpen()) {
      widget_->Activate();
    }
    if (IsOpen()) {
      // Initial Views focus may already have been assigned before the Mac
      // bubble became key. In that case RequestFocus would be a no-op.
      if (web_view_->HasFocus()) {
        web_view_->web_contents()->Focus();
      } else {
        web_view_->RequestFocus();
      }
    }
  }

  ~ThemePickerBubble() override {
    UnregisterEscape();
    session_.reset();
    Observe(nullptr);
  }

  bool IsOpen() const { return widget_ && !widget_->IsClosed(); }

  void UpdateSize() {
    if (IsOpen()) {
      Resize(requested_height_);
    }
  }

  void BeginClosing() {
    // Revoke before posting close. A navigation or renderer disconnect can
    // arrive during native widget teardown.
    session_.reset();
    if (!closing_) {
      closing_ = true;
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE, base::BindOnce(&ThemePickerBubble::CloseWidget,
                                    weak_factory_.GetWeakPtr()));
    }
  }

 private:
  bool CanHandleAccelerators() const override { return IsOpen() && !closing_; }

  bool AcceleratorPressed(const ui::Accelerator& accelerator) override {
    return HandleEscape();
  }

  void UnregisterEscape() {
    if (auto* focus = anchor_->GetFocusManager()) {
      focus->UnregisterAccelerators(this);
    }
    if (widget_ && widget_->GetFocusManager()) {
      widget_->GetFocusManager()->UnregisterAccelerators(this);
    }
  }

  bool HandleEscape() {
    BeginClosing();
    return true;
  }

  void DidStartNavigation(content::NavigationHandle* handle) override {
    if (!handle->IsInPrimaryMainFrame()) {
      return;
    }
    // The packaged app records its history state during hydration. Keep the
    // current document alive when that update preserves the exact picker URL.
    if (!IsThemePickerUrl(handle->GetURL()) ||
        (started_initial_load_ && !handle->IsSameDocument())) {
      BeginClosing();
    }
    started_initial_load_ = true;
  }

  void DidFinishNavigation(content::NavigationHandle* handle) override {
    if (handle->IsInPrimaryMainFrame() &&
        (!handle->HasCommitted() || handle->IsErrorPage())) {
      BeginClosing();
    }
  }

  void PrimaryMainFrameRenderProcessGone(base::TerminationStatus) override {
    BeginClosing();
  }

  void WebContentsDestroyed() override { BeginClosing(); }

  void CloseWidget() {
    if (IsOpen()) {
      widget_->Close();
    }
  }

  void OnClosed(views::Widget::ClosedReason) {
    UnregisterEscape();
    session_.reset();
    Observe(nullptr);
    widget_.reset();
    web_view_ = nullptr;
    delegate_.reset();
    pressed_lock_.reset();
  }

  gfx::Size Fit(int requested_height) const {
    const auto* parent = anchor_->GetWidget();
    const auto work_area = parent->GetWorkAreaBoundsInScreen();
    const int width =
        std::min(work_area.width(), parent->GetWindowBoundsInScreen().width());
    return {std::clamp(width - kWindowMargin, 1, kPickerWidth),
            std::clamp(requested_height, 1,
                       std::max(1, work_area.height() - kWindowMargin))};
  }

  void Resize(int height) {
    requested_height_ = height;
    const auto size = Fit(height);
    if (web_view_->GetPreferredSize() != size) {
      web_view_->SetPreferredSize(size);
      delegate_->SizeToContents();
    }
  }

  const raw_ref<ToolbarButton> anchor_;
  std::unique_ptr<views::MenuButtonController::PressedLock> pressed_lock_;
  raw_ptr<views::WebView> web_view_ = nullptr;
  std::unique_ptr<views::BubbleDialogDelegate> delegate_;
  std::unique_ptr<views::Widget> widget_;
  std::unique_ptr<ThemePickerSession> session_;
  int requested_height_ = kPickerHeight;
  bool started_initial_load_ = false;
  bool closing_ = false;
  base::WeakPtrFactory<ThemePickerBubble> weak_factory_{this};
};

ThemePickerButton::ThemePickerButton(BrowserWindowInterface& browser)
    : ToolbarButton(PressedCallback()),
      browser_(browser),
      previous_(CommittedSwatches()),
      committed_(previous_) {
  SetButtonController(std::make_unique<views::MenuButtonController>(
      this,
      base::BindRepeating(&ThemePickerButton::TogglePicker,
                          base::Unretained(this)),
      std::make_unique<views::Button::DefaultButtonControllerDelegate>(this)));
  const auto title = l10n_util::GetStringUTF16(IDS_MAGICAN_THEME_PICKER);
  SetTooltipText(title);
  GetViewAccessibility().SetName(title);
  GetViewAccessibility().SetHasPopup(ax::mojom::HasPopup::kDialog);
  breathe_.SetTweenType(gfx::Tween::LINEAR);
  swap_.SetTweenType(gfx::Tween::LINEAR);
  swap_.Reset(1);
}

ThemePickerButton::~ThemePickerButton() = default;

void ThemePickerButton::TogglePicker() {
  if (bubble_ && bubble_->IsOpen()) {
    bubble_->BeginClosing();
  } else if (GetWidget() && IsDrawn()) {
    bubble_ = std::make_unique<ThemePickerBubble>(
        *browser_, *this,
        *static_cast<views::MenuButtonController*>(button_controller()));
  }
}

gfx::Size ThemePickerButton::CalculatePreferredSize(
    const views::SizeBounds& available_size) const {
  auto size = ToolbarButton::CalculatePreferredSize(available_size);
  size.SetToMax(gfx::Size(36, 32));
  return size;
}

std::array<SkColor, 3> ThemePickerButton::CommittedSwatches() const {
  const auto& palette = CommittedPalette(*browser_->GetProfile());
  return {palette.frame, palette.surface, palette.text};
}

void ThemePickerButton::OnThemeChanged() {
  ToolbarButton::OnThemeChanged();
  const auto colors = CommittedSwatches();
  if (colors == committed_) {
    return;
  }
  previous_ = committed_;
  committed_ = colors;
  const auto motion = MotionLevel(*browser_->GetProfile());
  swap_.Reset(motion == "still" ? 1 : 0);
  if (motion != "still") {
    swap_.SetSlideDuration(motion == "calm" ? base::Milliseconds(100)
                                            : base::Milliseconds(180));
    swap_.Show();
  }
  SchedulePaint();
}

void ThemePickerButton::PaintButtonContents(gfx::Canvas* canvas) {
  ToolbarButton::PaintButtonContents(canvas);
  const gfx::Point center = GetLocalBounds().CenterPoint();
  const float pulse = static_cast<float>(
      std::sin(std::numbers::pi * breathe_.GetCurrentValue()));
  const float radius = 4.0f + pulse * 0.75f;
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  const auto ink = GetColorProvider()->GetColor(kColorToolbarButtonIcon);
  const float progress = static_cast<float>(swap_.GetCurrentValue());
  for (size_t i = 0; i < committed_.size(); ++i) {
    const gfx::PointF point(center.x() + (static_cast<float>(i) - 1) * 9.0f,
                            center.y());
    flags.setColor(ink);
    canvas->DrawCircle(point, radius + 0.6f, flags);
    flags.setColor(
        color_utils::AlphaBlend(committed_[i], previous_[i], progress));
    canvas->DrawCircle(point, radius, flags);
  }
  if (swap_.is_animating() && MotionLevel(*browser_->GetProfile()) == "full") {
    flags.setColor(ink);
    canvas->DrawCircle(gfx::PointF(center.x() + 12.0f + progress * 3.0f,
                                   center.y() - 6.0f - progress * 3.0f),
                       1.5f * (1.0f - progress), flags);
  }
}

void ThemePickerButton::AddedToWidget() {
  ToolbarButton::AddedToWidget();
  observation_.Observe(GetWidget());
  if (GetWidget()->IsVisible()) {
    MaybeBreathe();
  }
}

void ThemePickerButton::RemovedFromWidget() {
  bubble_.reset();
  observation_.Reset();
  ToolbarButton::RemovedFromWidget();
}

void ThemePickerButton::OnWidgetVisibilityChanged(views::Widget*,
                                                  bool visible) {
  if (visible) {
    MaybeBreathe();
  } else if (bubble_) {
    bubble_->BeginClosing();
  }
}

void ThemePickerButton::OnWidgetBoundsChanged(views::Widget*,
                                              const gfx::Rect&) {
  if (bubble_) {
    bubble_->UpdateSize();
  }
}

void ThemePickerButton::OnWidgetDestroying(views::Widget*) {
  bubble_.reset();
  observation_.Reset();
}

void ThemePickerButton::MaybeBreathe() {
  auto* profile = browser_->GetProfile();
  auto* prefs = profile->GetPrefs();
  if (!IsDrawn() || prefs->GetBoolean(kThemePickerSeenPref)) {
    return;
  }
  prefs->SetBoolean(kThemePickerSeenPref, true);
  const auto level = MotionLevel(*profile);
  if (level != "still") {
    breathe_.SetSlideDuration(level == "calm" ? base::Milliseconds(300)
                                              : motion::kDurLaunch);
    breathe_.Show();
  }
}

void ThemePickerButton::AnimationProgressed(const gfx::Animation* animation) {
  if (animation != &breathe_ && animation != &swap_) {
    ToolbarButton::AnimationProgressed(animation);
    return;
  }
  SchedulePaint();
}

void ThemePickerButton::AnimationEnded(const gfx::Animation* animation) {
  if (animation != &breathe_ && animation != &swap_) {
    ToolbarButton::AnimationEnded(animation);
    return;
  }
  SchedulePaint();
}

BEGIN_METADATA(ThemePickerButton)
END_METADATA

}  // namespace magican::theme
