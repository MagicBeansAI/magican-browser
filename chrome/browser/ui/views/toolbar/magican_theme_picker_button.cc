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
#include "cc/paint/paint_shader.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "third_party/skia/include/core/SkRRect.h"
#include "chrome/browser/magican/theme/magican_frame_palette.h"
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/magican/theme/magican_theme_preview.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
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

const FramePalette& CommittedPalette(Profile& profile) {
  const auto* palette =
      FindFramePalette(profile.GetPrefs()->GetString(kThemeIdPref));
  return palette ? *palette : *FindFramePalette(kDefaultThemeId);
}

std::string_view MotionLevel(Profile& profile) {
  const auto* pref = profile.GetPrefs()->FindPreference(kThemeMotionPref);
  return magican::motion::LevelName(magican::motion::ResolveSavedLevel(
      pref ? profile.GetPrefs()->GetString(kThemeMotionPref)
           : std::string_view(),
      !pref || pref->IsDefaultValue()));
}

// Palette mark from the theme picker design: 19 by 18, corners 7/7/8/6.
constexpr float kMarkWidth = 19.f;
constexpr float kMarkHeight = 18.f;
// find-palette. Full is kDurThink (1200ms). Calm is the design's 680ms.
constexpr base::TimeDelta kFindPaletteCalm = base::Milliseconds(680);
// palette-spark, Full motion only.
constexpr base::TimeDelta kSparkDuration = base::Milliseconds(540);

struct DiscoveryPose {
  float scale = 1.f;
  float halo = 0.f;
  float halo_alpha = 0.f;
};

struct SparkPose {
  float opacity = 0.f;
  float scale = 1.f;
  float dx = 0.f;
  float dy = 0.f;
};

DiscoveryPose PoseForDiscovery(double clock, std::string_view motion) {
  if (motion != "full" && motion != "calm") {
    return {};
  }
  const double u = std::clamp(clock, 0.0, 1.0);
  const bool rising = u <= 0.45;
  const double span = rising ? 0.45 : 0.55;
  const double along =
      motion::EaseSettle(rising ? u / span : (u - 0.45) / span);
  const float amount = static_cast<float>(rising ? along : 1.0 - along);
  const bool full = motion == "full";
  return {full ? 1.f + 0.12f * amount : 1.f, (full ? 5.f : 4.f) * amount,
          (full ? 0.20f : 0.18f) * amount};
}

SparkPose PoseForSpark(double clock) {
  const double u = std::clamp(clock, 0.0, 1.0);
  if (u <= 0.25) {
    const float opacity =
        static_cast<float>(motion::EaseSettle(u / 0.25));
    return {opacity, 1.f, 0.f, 0.f};
  }
  const double along = motion::EaseSettle((u - 0.25) / 0.75);
  return {static_cast<float>(1.0 - along),
          static_cast<float>(1.0 - 0.4 * along),
          static_cast<float>(4.0 * along), static_cast<float>(-4.0 * along)};
}

SkRRect MarkShape(const gfx::RectF& mark) {
  const SkVector radii[4] = {{7.f, 7.f}, {7.f, 7.f}, {8.f, 8.f}, {6.f, 6.f}};
  SkRRect shape;
  shape.setRectRadii(SkRect::MakeXYWH(mark.x(), mark.y(), mark.width(),
                                      mark.height()),
                     radii);
  return shape;
}

SkRRect InflatedMark(const gfx::RectF& mark, float halo) {
  gfx::RectF grown = mark;
  grown.Inset(-halo);
  const SkVector radii[4] = {{7.f + halo, 7.f + halo},
                             {7.f + halo, 7.f + halo},
                             {8.f + halo, 8.f + halo},
                             {6.f + halo, 6.f + halo}};
  SkRRect shape;
  shape.setRectRadii(
      SkRect::MakeXYWH(grown.x(), grown.y(), grown.width(), grown.height()),
      radii);
  return shape;
}

void PaintSpark(gfx::Canvas* canvas, gfx::PointF center, const SparkPose& pose,
                SkColor ink) {
  if (pose.opacity <= 0.f) {
    return;
  }
  const float outer = 4.5f * pose.scale;
  const float inner = 1.5f * pose.scale;
  SkPathBuilder star;
  star.moveTo(center.x(), center.y() - outer);
  for (int point = 1; point < 8; ++point) {
    const float angle = (-0.5f + 0.25f * point) *
                        static_cast<float>(std::numbers::pi);
    const float radius = (point % 2) ? inner : outer;
    star.lineTo(center.x() + std::cos(angle) * radius,
                center.y() + std::sin(angle) * radius);
  }
  star.close();
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(SkColorSetA(
      ink, static_cast<uint8_t>(std::clamp(pose.opacity, 0.f, 1.f) * 255.f)));
  canvas->DrawPath(star.detach(), flags);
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
      committed_(previous_),
      previous_ink_(CommittedInk()),
      committed_ink_(previous_ink_) {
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
  spark_.SetTweenType(gfx::Tween::LINEAR);
  swap_.Reset(1);
  spark_.Reset(0);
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
  const FramePalette palette =
      GetNativeFramePalette(CommittedPalette(*browser_->GetProfile()));
  return {palette.accent, palette.secondary, palette.surface};
}

SkColor ThemePickerButton::CommittedInk() const {
  return GetNativeFramePalette(CommittedPalette(*browser_->GetProfile()))
      .text;
}

void ThemePickerButton::OnThemeChanged() {
  ToolbarButton::OnThemeChanged();
  const auto colors = CommittedSwatches();
  const SkColor ink = CommittedInk();
  if (colors == committed_ && ink == committed_ink_) {
    return;
  }
  previous_ = committed_;
  previous_ink_ = committed_ink_;
  committed_ = colors;
  committed_ink_ = ink;
  const auto motion = MotionLevel(*browser_->GetProfile());
  swap_.Reset(motion == "still" ? 1 : 0);
  if (motion != "still") {
    swap_.SetSlideDuration(motion == "calm" ? motion::kDurPress
                                            : motion::kDurQuick);
    swap_.Show();
  }
  if (motion == "full") {
    spark_.Reset(0);
    spark_.SetSlideDuration(kSparkDuration);
    spark_.Show();
  } else {
    spark_.Reset(0);
  }
  SchedulePaint();
}

void ThemePickerButton::PaintButtonContents(gfx::Canvas* canvas) {
  ToolbarButton::PaintButtonContents(canvas);
  const gfx::Rect bounds = GetLocalBounds();
  if (bounds.IsEmpty()) {
    return;
  }
  const auto motion = MotionLevel(*browser_->GetProfile());
  const float progress = static_cast<float>(swap_.GetCurrentValue());
  std::array<SkColor, 3> swatch;
  for (size_t i = 0; i < swatch.size(); ++i) {
    swatch[i] =
        color_utils::AlphaBlend(committed_[i], previous_[i], progress);
  }
  const SkColor ink =
      color_utils::AlphaBlend(committed_ink_, previous_ink_, progress);
  const gfx::RectF mark(
      bounds.x() + (bounds.width() - kMarkWidth) / 2.f,
      bounds.y() + (bounds.height() - kMarkHeight) / 2.f, kMarkWidth,
      kMarkHeight);
  const gfx::PointF center(mark.CenterPoint());
  const DiscoveryPose discovery =
      PoseForDiscovery(breathe_.GetCurrentValue(), motion);
  if (GetState() == STATE_PRESSED) {
    // The button's own press state paints before the picker WebView loads.
    // Keep this cue visible in Still as well.
    cc::PaintFlags press_outline;
    press_outline.setAntiAlias(true);
    press_outline.setStyle(cc::PaintFlags::kStroke_Style);
    press_outline.setStrokeWidth(1.5f);
    press_outline.setColor(ink);
    canvas->DrawPath(
        SkPathBuilder().addRRect(InflatedMark(mark, 2.f)).detach(),
        press_outline);
  }

  canvas->Save();
  canvas->sk_canvas()->translate(center.x(), center.y());
  canvas->sk_canvas()->scale(discovery.scale, discovery.scale);
  canvas->sk_canvas()->translate(-center.x(), -center.y());

  if (discovery.halo > 0.f && discovery.halo_alpha > 0.f) {
    cc::PaintFlags halo;
    halo.setAntiAlias(true);
    halo.setStyle(cc::PaintFlags::kFill_Style);
    halo.setColor(SkColorSetA(
        swatch[0], static_cast<uint8_t>(discovery.halo_alpha * 255.f)));
    canvas->DrawPath(
        SkPathBuilder().addRRect(InflatedMark(mark, discovery.halo)).detach(),
        halo);
  }

  const SkRRect shape = MarkShape(mark);
  canvas->Save();
  canvas->sk_canvas()->clipRRect(shape, /*do_anti_alias=*/true);
  cc::PaintFlags fill;
  fill.setAntiAlias(true);
  // CSS conic 0 is up. Skia sweep 0 is +x, so the design's -25deg starts
  // at -115deg and runs a full turn.
  constexpr float kSweepStart = -115.f;
  const SkColor4f stops[] = {
      SkColor4f::FromColor(swatch[0]), SkColor4f::FromColor(swatch[0]),
      SkColor4f::FromColor(swatch[1]), SkColor4f::FromColor(swatch[1]),
      SkColor4f::FromColor(swatch[2]), SkColor4f::FromColor(swatch[2]),
  };
  const SkScalar positions[] = {0.f, 0.319f, 0.321f, 0.639f, 0.641f, 1.f};
  fill.setShader(cc::PaintShader::MakeSweepGradient(
      center.x(), center.y(), stops, positions, 6, SkTileMode::kClamp,
      kSweepStart, kSweepStart + 360.f));
  canvas->DrawRect(mark, fill);
  cc::PaintFlags gloss;
  gloss.setAntiAlias(true);
  gloss.setColor(SkColorSetARGB(0x52, 0xff, 0xff, 0xff));
  canvas->DrawRect(gfx::RectF(mark.x(), mark.y(), mark.width(), 1.f), gloss);
  gloss.setColor(SkColorSetARGB(0x28, 0xff, 0xff, 0xff));
  canvas->DrawRect(gfx::RectF(mark.x(), mark.y() + 1.f, mark.width(), 1.f),
                   gloss);
  canvas->Restore();

  cc::PaintFlags stroke;
  stroke.setAntiAlias(true);
  stroke.setStyle(cc::PaintFlags::kStroke_Style);
  stroke.setStrokeWidth(1.f);
  stroke.setColor(ink);
  canvas->DrawPath(SkPathBuilder().addRRect(shape).detach(), stroke);

  const gfx::PointF hole(mark.right() - 4.5f, mark.bottom() - 4.5f);
  cc::PaintFlags hole_fill;
  hole_fill.setAntiAlias(true);
  hole_fill.setColor(swatch[2]);
  canvas->DrawCircle(hole, 2.5f, hole_fill);
  stroke.setStrokeWidth(1.f);
  canvas->DrawCircle(hole, 2.f, stroke);
  canvas->Restore();

  if (spark_.is_animating() && motion == "full") {
    const SparkPose spark = PoseForSpark(spark_.GetCurrentValue());
    PaintSpark(canvas,
               gfx::PointF(mark.right() - 1.f + spark.dx, mark.y() + 1.f + spark.dy),
               spark, ink);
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
  if (level == "full" || level == "calm") {
    breathe_.SetSlideDuration(level == "calm" ? kFindPaletteCalm
                                              : motion::kDurThink);
    breathe_.Show();
  }
}

void ThemePickerButton::AnimationProgressed(const gfx::Animation* animation) {
  if (animation != &breathe_ && animation != &swap_ && animation != &spark_) {
    ToolbarButton::AnimationProgressed(animation);
    return;
  }
  SchedulePaint();
}

void ThemePickerButton::AnimationEnded(const gfx::Animation* animation) {
  if (animation != &breathe_ && animation != &swap_ && animation != &spark_) {
    ToolbarButton::AnimationEnded(animation);
    return;
  }
  SchedulePaint();
}

BEGIN_METADATA(ThemePickerButton)
END_METADATA

}  // namespace magican::theme
