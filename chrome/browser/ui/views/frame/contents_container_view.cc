// Copyright 2025 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/contents_container_view.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/i18n/rtl.h"
#include "base/memory/raw_ref.h"
#include "base/scoped_observation.h"
#include "base/strings/utf_string_conversions.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/actor/ui/actor_overlay_web_view.h"
#include "chrome/browser/devtools/devtools_contents_resizing_strategy.h"
#include "chrome/browser/enterprise/data_protection/data_protection_overlay_view.h"
#include "chrome/browser/glic/browser_ui/context_sharing_border_view.h"
#include "chrome/browser/glic/browser_ui/context_sharing_border_view_controller_impl.h"
#include "chrome/browser/glic/public/glic_enabling.h"
#include "chrome/browser/magican/overlay/automation_overlay_controller.h"
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/shell/tutor_coach_overlay.h"
#endif
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/magican/theme/window_motion_lease.h"
#include "chrome/browser/magican/wheel/wheel_presentation.h"
#include "chrome/browser/magican/wheel/wheel_state.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/ai_overlay_dialog/ai_overlay_dialog_controller.h"
#include "chrome/browser/ui/browser_element_identifiers.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/read_anything/read_anything_immersive_overlay_view.h"
#include "chrome/browser/ui/ui_features.h"
#include "chrome/browser/ui/view_ids.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/contents_capture_border_view.h"
#include "chrome/browser/ui/views/frame/contents_container_outline.h"
#include "chrome/browser/ui/views/frame/contents_separator.h"
#include "chrome/browser/ui/views/frame/contents_web_view.h"
#include "chrome/browser/ui/views/frame/multi_contents_view_mini_toolbar.h"
#include "chrome/browser/ui/views/frame/scrim_view.h"
#include "chrome/browser/ui/views/frame/tab_modal_dialog_host.h"
#include "chrome/browser/ui/views/frame/top_container_view.h"
#include "chrome/browser/ui/views/indigo/indigo_toolbar.h"
#include "chrome/browser/ui/views/new_tab_footer/footer_web_view.h"
#include "chrome/common/chrome_features.h"
#include "components/search/ntp_features.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "ui/accessibility/accessibility_features.h"
#include "chrome/grit/generated_resources.h"
#include "content/public/browser/host_zoom_map.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "third_party/blink/public/common/page/page_zoom.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/color/color_id.h"
#include "ui/color/color_provider.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/compositor/layer.h"
#include "ui/gfx/animation/linear_animation.h"
#include "ui/gfx/animation/tween.h"
#include "ui/display/screen.h"
#include "ui/events/event_observer.h"
#include "ui/events/types/event_type.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/color_utils.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/scoped_canvas.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/point_conversions.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/rect_conversions.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/rounded_corners_f.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/border.h"
#include "ui/views/event_monitor.h"
#include "ui/views/layout/delegating_layout_manager.h"
#include "ui/views/layout/fill_layout.h"
#include "ui/views/layout/proposed_layout.h"
#include "ui/views/metadata/view_factory.h"
#include "ui/views/view.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"

#if BUILDFLAG(IS_WIN)
#include "ui/views/widget/native_widget_aura.h"
#endif

namespace {
constexpr int kSplitViewContentPadding = 4;
constexpr int kNewTabFooterSeparatorHeight = 1;
constexpr int kNewTabFooterHeight = 56;
}  // namespace

class MagicanPageMarksView : public views::View,
                             public gfx::AnimationDelegate,
                             public ui::EventObserver,
                             public views::WidgetObserver,
                             public content::WebContentsObserver {
 public:
  MagicanPageMarksView(ContentsWebView& page, const PrefService* prefs)
      : page_(page),
        prefs_(prefs),
        glide_(this),
        handoff_(this)
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
        ,
        coach_pulse_(this)
#endif
  {
    SetCanProcessEventsWithinSubtree(false);
    GetViewAccessibility().SetIsIgnored(true);
    SetPaintToLayer();
    layer()->SetFillsBoundsOpaquely(false);
    layer()->SetMasksToBounds(true);
    marks_ = magican::ObserveAutomationPageMarks(base::BindRepeating(
        &MagicanPageMarksView::OnMark, base::Unretained(this)));
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
    coach_marks_ = magican::shell::ObserveTutorCoachMarks(base::BindRepeating(
        &MagicanPageMarksView::OnTutorCoachMark, base::Unretained(this)));
#endif
    peer_pointers_ = magican::ObservePeerPagePointers(base::BindRepeating(
        &MagicanPageMarksView::OnPeerPointer, base::Unretained(this)));
    attach_ = page_->AddWebContentsAttachedCallback(base::BindRepeating(
        [](MagicanPageMarksView* view, views::WebView*) { view->BindWheel(); },
        base::Unretained(this)));
    detach_ = page_->AddWebContentsDetachedCallback(base::BindRepeating(
        [](MagicanPageMarksView* view, views::WebView*) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
          view->coach_.reset();
#endif
          view->wheel_watch_.reset();
          view->Observe(nullptr);
          view->ClearPeerPointer();
          view->wheel_initialized_ = false;
          view->wheel_driver_.reset();
          view->RefreshHumanMonitor();
          view->StopHandoff();
          view->Clear();
        },
        base::Unretained(this)));
    BindWheel();
  }

  ~MagicanPageMarksView() override = default;

 private:
  void BindWheel() {
    wheel_watch_.reset();
    ClearPeerPointer();
    wheel_initialized_ = false;
    wheel_driver_.reset();
    RefreshHumanMonitor();
    StopHandoff();
    Clear();
    auto* contents = page_->web_contents();
    Observe(contents);
    auto* tab = contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
    if (!tab || tab->GetContents() != contents) return;
    wheel_watch_ = std::make_unique<magican::wheel::WheelStateObservation>(
        tab->GetHandle().raw_value(),
        base::BindRepeating(&MagicanPageMarksView::OnWheel, base::Unretained(this)));
  }

  void OnWheel(magican::wheel::WheelSnapshot snapshot) {
    if (!wheel_initialized_) {
      wheel_initialized_ = true;
      wheel_driver_ = snapshot.driver;
      RefreshHumanMonitor();
      SchedulePaint();
      return;
    }
    if (peer_pointer_ &&
        (snapshot.driver != magican::wheel::WheelDriver::kPeer ||
         peer_pointer_->wheel_revision != snapshot.revision ||
         peer_pointer_->peer_name != snapshot.peer_name)) {
      ClearPeerPointer();
    }
    if (wheel_driver_ == snapshot.driver) return;
    const auto previous = wheel_driver_;
    wheel_driver_ = snapshot.driver;
    RefreshHumanMonitor();
    SchedulePaint();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
    if (snapshot.driver == magican::wheel::WheelDriver::kMagican && coach_) {
      coach_.reset();
      SchedulePaint();
    }
#endif
    StopHandoff();
    // Keep the agent's last point only as a short-lived outgoing mark. The
    // person's ring follows the real pointer, never this captured point.
    const std::optional<gfx::PointF> yielding_agent =
        previous == magican::wheel::WheelDriver::kMagican &&
                snapshot.driver == magican::wheel::WheelDriver::kYou && target_
            ? std::make_optional(CurrentPoint())
            : std::nullopt;
    if (snapshot.driver != magican::wheel::WheelDriver::kMagican)
      Clear();
    auto* contents = page_->web_contents();
    // A peer snapshot carries authority and a name, but no pointer location.
    // Never use its color as the outgoing mark at a local pointer position.
    if (!previous || !snapshot.driver ||
        previous == magican::wheel::WheelDriver::kPeer ||
        snapshot.driver == magican::wheel::WheelDriver::kPeer ||
        !IsDrawn() || !contents ||
        contents->GetVisibility() != content::Visibility::VISIBLE) {
      return;
    }
    const auto duration = magican::motion::DurationFor(
        magican::motion::MotionLevelFor(prefs_), magican::motion::kDurHandoff);
    auto* tab = tabs::TabInterface::MaybeGetFromContents(contents);
    auto* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
    if (!duration.is_zero() && window && GetWidget() &&
        GetWidget()->IsActive()) {
      handoff_moment_ = magican::motion::AcquireWindowMoment(*window);
      if (!handoff_moment_) {
        return;
      }
      outgoing_driver_ = previous;
      retiring_agent_ = yielding_agent;
      handoff_.SetDuration(duration);
      magican::wheel::UseWheelHandoffClock(handoff_);
      handoff_.Start();
      // The outgoing human ring still follows the real pointer during the
      // reverse handoff, even though the agent is now the driver.
      RefreshHumanMonitor();
      SchedulePaint();
    }
  }

  void OnPeerPointer(content::WebContents* source,
                     const magican::PeerPagePointer& pointer) {
    if (source != page_->web_contents() || !IsDrawn()) {
      return;
    }
    peer_pointer_ = pointer;
    peer_hide_.Start(FROM_HERE, base::Milliseconds(600), this,
                     &MagicanPageMarksView::ClearPeerPointer);
    SchedulePaint();
  }

  void ClearPeerPointer() {
    peer_hide_.Stop();
    peer_pointer_.reset();
    SchedulePaint();
  }

  void PaintPeerPointer(gfx::Canvas* canvas, const ui::ColorProvider& colors) {
    auto* contents = page_->web_contents();
    if (!peer_pointer_ || !contents || !GetWidget() || !GetWidget()->IsActive() ||
        contents->GetVisibility() != content::Visibility::VISIBLE) {
      return;
    }
    auto* frame = peer_pointer_->document.AsRenderFrameHostIfValid();
    auto* tab = tabs::TabInterface::MaybeGetFromContents(contents);
    if (!tab || !frame || frame != contents->GetPrimaryMainFrame() ||
        !frame->IsActive() || frame->GetNavigationId() != peer_pointer_->navigation_id) {
      return;
    }
    const auto snapshot =
        magican::wheel::ReadWheelState(tab->GetHandle().raw_value());
    if (snapshot.driver != magican::wheel::WheelDriver::kPeer ||
        snapshot.revision != peer_pointer_->wheel_revision ||
        snapshot.peer_name != peer_pointer_->peer_name) {
      return;
    }
    const auto fraction = peer_pointer_->viewport_fraction;
    const gfx::PointF point(fraction.x() * width(), fraction.y() * height());
    const SkColor color = colors.GetColor(
        magican::wheel::DriverHueColorId(magican::wheel::WheelDriver::kPeer));
    // Use only the peer name admitted by the exact Wheel revision above; an
    // unnamed peer keeps the localized label instead of exposing a device or
    // lane key as identity.
    const std::u16string label =
        snapshot.peer_name.empty()
            ? l10n_util::GetStringUTF16(IDS_MAGICAN_WHEEL_PEER)
            : base::UTF8ToUTF16(snapshot.peer_name);
    const gfx::FontList font;
    const gfx::Point badge_origin = gfx::ToRoundedPoint(point);
    gfx::Rect badge(badge_origin.x() + 14, badge_origin.y() + 17,
                    gfx::Canvas::GetStringWidth(label, font) + 12,
                    font.GetHeight() + 6);
    badge.AdjustToFit(GetLocalBounds());
    // A peer point is painted only after the exact document and Wheel checks
    // above. Reveal that real point on the shared handoff beat, without
    // pretending that the previous driver occupied the peer's position.
    const float progress = handoff_.is_animating() && outgoing_driver_
        ? static_cast<float>(magican::motion::EaseSettle(handoff_.GetCurrentValue()))
        : 1.f;
    const float left = std::min(point.x() - 13.f, static_cast<float>(badge.x()));
    const float top = std::min(point.y() - 13.f, static_cast<float>(badge.y()));
    const float right = std::max(point.x() + 13.f, static_cast<float>(badge.right()));
    const float bottom = std::max(point.y() + 13.f, static_cast<float>(badge.bottom()));
    const float span = (right - left) * progress;
    gfx::ScopedCanvas clip(canvas);
    canvas->ClipRect(gfx::RectF(base::i18n::IsRTL() ? right - span : left,
                                top, span, bottom - top));
    cc::PaintFlags paint;
    paint.setAntiAlias(true);
    paint.setColor(color);
    paint.setStyle(cc::PaintFlags::kStroke_Style);
    paint.setStrokeWidth(3.f);
    canvas->DrawCircle(point, 11.f, paint);
    paint.setStyle(cc::PaintFlags::kFill_Style);
    canvas->DrawRoundRect(badge, 6, paint);
    badge.Inset(gfx::Insets::VH(0, 6));
    canvas->DrawStringRectWithFlags(
        label, font, color_utils::GetColorWithMaxContrast(color), badge,
        gfx::Canvas::TEXT_ALIGN_CENTER);
  }

  void OnMark(content::WebContents* source,
              const magican::AutomationPageMark* mark) {
    if (!source || source != page_->web_contents()) {
      return;
    }
    // A tab may have gained its native handle after the WebView attached.
    if (!wheel_watch_) BindWheel();
    if ((wheel_driver_ && *wheel_driver_ != magican::wheel::WheelDriver::kMagican) ||
        !mark || !mark->rect || !IsDrawn() ||
        source->GetVisibility() != content::Visibility::VISIBLE) {
      Clear();
      return;
    }
    const auto& raw = *mark->rect;
    if (!std::isfinite(raw.x) || !std::isfinite(raw.y) ||
        !std::isfinite(raw.width) || !std::isfinite(raw.height) ||
        raw.width < 0 || raw.height < 0) {
      Clear();
      return;
    }

    const double zoom = blink::ZoomLevelToZoomFactor(
        content::HostZoomMap::GetZoomLevel(source));
    gfx::RectF rect(raw.x, raw.y, raw.width, raw.height);
    rect.Scale(static_cast<float>(zoom));
    const gfx::PointF target = rect.CenterPoint();
    if (!gfx::RectF(GetLocalBounds()).Contains(target)) {
      Clear();
      return;
    }

    const auto duration = magican::motion::DurationFor(
        magican::motion::MotionLevelFor(prefs_), magican::motion::kDurQuick);
    const gfx::PointF previous = CurrentPoint();
    glide_.Stop();
    const bool click = mark->action == magican::mojom::OverlayAction::kClick &&
                       mark->phase ==
                           magican::mojom::OverlayEffectPhase::kComplete;
    from_ = target_ && !click ? previous : target;
    target_ = target;
    rect.Intersect(gfx::RectF(GetLocalBounds()));
    spotlight_ = rect;
    phase_ = mark->phase;
    click_ring_ = click;
    if (!duration.is_zero() && from_ != target) {
      glide_.SetDuration(duration);
      glide_.Start();
    }
    hide_.Start(FROM_HERE, base::Milliseconds(600), this,
                &MagicanPageMarksView::Clear);
    SchedulePaint();
  }

  gfx::PointF CurrentPoint() const {
    if (!target_ || !glide_.is_animating()) {
      return target_.value_or(gfx::PointF());
    }
    const double progress =
        gfx::Tween::CalculateValue(gfx::Tween::EASE_IN_OUT,
                                   glide_.GetCurrentValue());
    return gfx::PointF(
        gfx::Tween::FloatValueBetween(progress, from_.x(), target_->x()),
        gfx::Tween::FloatValueBetween(progress, from_.y(), target_->y()));
  }

  void Clear() {
    hide_.Stop();
    glide_.Stop();
    target_.reset();
    retiring_agent_.reset();
    SchedulePaint();
  }

  void VisibilityChanged(views::View* starting_from, bool visible) override {
    views::View::VisibilityChanged(starting_from, visible);
    if (!IsDrawn()) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
      coach_.reset();
#endif
      StopHandoff();
      Clear();
    }
    RefreshHumanMonitor();
    SchedulePaint();
  }

  void AddedToWidget() override {
    views::View::AddedToWidget();
    widget_observation_.Observe(GetWidget());
    RefreshHumanMonitor();
  }

  void RemovedFromWidget() override {
    StopHandoff();
    human_monitor_.reset();
    widget_observation_.Reset();
    views::View::RemovedFromWidget();
  }

  void OnWidgetActivationChanged(views::Widget* widget, bool active) override {
    if (!active) {
      StopHandoff();
    }
    RefreshHumanMonitor();
    SchedulePaint();
  }

  void OnWidgetDestroying(views::Widget* widget) override {
    StopHandoff();
    human_monitor_.reset();
    widget_observation_.Reset();
  }

  void OnVisibilityChanged(content::Visibility visibility) override {
    if (visibility != content::Visibility::VISIBLE) {
      StopHandoff();
      human_monitor_.reset();
      ClearPeerPointer();
    } else {
      RefreshHumanMonitor();
    }
    SchedulePaint();
  }

  void WebContentsDestroyed() override {
    StopHandoff();
    ClearPeerPointer();
    human_monitor_.reset();
    SchedulePaint();
  }

  void OnEvent(const ui::Event& event) override { SchedulePaint(); }

  bool TracksHumanPointer() const {
    return wheel_driver_ == magican::wheel::WheelDriver::kYou ||
           (wheel_driver_ == magican::wheel::WheelDriver::kMagican &&
            handoff_.is_animating() &&
            outgoing_driver_ == magican::wheel::WheelDriver::kYou);
  }

  void RefreshHumanMonitor() {
    const bool human = TracksHumanPointer();
    auto* widget = GetWidget();
    auto* contents = page_->web_contents();
    if (!human || !widget || !widget->IsActive() || !IsDrawn() ||
        !contents || contents != web_contents() ||
        contents->GetVisibility() != content::Visibility::VISIBLE) {
      human_monitor_.reset();
      return;
    }
    if (!human_monitor_) {
      human_monitor_ = views::EventMonitor::CreateWindowMonitor(
          this, widget->GetNativeWindow(),
          {ui::EventType::kMouseMoved, ui::EventType::kMouseDragged,
           ui::EventType::kMouseEntered, ui::EventType::kMouseExited});
    }
  }

  void AnimationProgressed(const gfx::Animation* animation) override {
    auto* contents = page_->web_contents();
    if (animation == &handoff_ &&
        (!contents || contents->GetVisibility() != content::Visibility::VISIBLE ||
         magican::motion::DurationFor(magican::motion::MotionLevelFor(prefs_),
                                      magican::motion::kDurHandoff).is_zero())) {
      StopHandoff();
      RefreshHumanMonitor();
    }
    SchedulePaint();
  }

  void AnimationEnded(const gfx::Animation* animation) override {
    if (animation == &handoff_) {
      handoff_moment_.RunAndReset();
      outgoing_driver_.reset();
      retiring_agent_.reset();
      RefreshHumanMonitor();
    }
    SchedulePaint();
  }

  void StopHandoff() {
    handoff_.Stop();
    handoff_moment_.RunAndReset();
    outgoing_driver_.reset();
    retiring_agent_.reset();
  }

  void PaintHumanHandoff(gfx::Canvas* canvas, const ui::ColorProvider& colors) {
    auto* contents = page_->web_contents();
    if (!TracksHumanPointer() || !IsDrawn() || !contents ||
        contents->GetVisibility() != content::Visibility::VISIBLE ||
        !GetWidget() || !GetWidget()->IsActive() || !display::Screen::Get())
      return;
    gfx::Point at = display::Screen::Get()->GetCursorScreenPoint();
    views::View::ConvertPointFromScreen(this, &at);
    if (!GetLocalBounds().Contains(at)) return;
    const gfx::PointF center(at.x(), at.y());
    constexpr float radius = 11.f;
    const bool wiping = handoff_.is_animating() && outgoing_driver_;
    const float progress = wiping ? static_cast<float>(
        magican::motion::EaseSettle(handoff_.GetCurrentValue())) : 1.f;
    cc::PaintFlags ring;
    ring.setAntiAlias(true);
    ring.setStyle(cc::PaintFlags::kStroke_Style);
    ring.setStrokeWidth(3.f);
    if (wiping) {
      ring.setColor(colors.GetColor(magican::wheel::DriverHueColorId(*outgoing_driver_)));
      canvas->DrawCircle(center, radius, ring);
    }
    const SkColor incoming = colors.GetColor(
        magican::wheel::DriverHueColorId(*wheel_driver_));
    {
      gfx::ScopedCanvas clip(canvas);
      const float span = (radius + 2.f) * 2.f * progress;
      const float left = at.x() - radius - 2.f;
      canvas->ClipRect(gfx::RectF(base::i18n::IsRTL() ? left + (radius + 2.f) * 2.f - span : left,
                                  at.y() - radius - 2.f, span, (radius + 2.f) * 2.f));
      ring.setColor(incoming);
      canvas->DrawCircle(center, radius, ring);
    }

    // The local label is only truthful while You owns the Wheel. Reveal it
    // with the same handoff clock; it never turns a peer or agent into You.
    if (*wheel_driver_ == magican::wheel::WheelDriver::kYou) {
      const std::u16string label =
          l10n_util::GetStringUTF16(IDS_MAGICAN_WHEEL_CHIP_YOU);
      const gfx::FontList font;
      gfx::Rect badge(at.x() + 14, at.y() + 17,
                      gfx::Canvas::GetStringWidth(label, font) + 12,
                      font.GetHeight() + 6);
      badge.AdjustToFit(GetLocalBounds());
      gfx::ScopedCanvas clip(canvas);
      const float span = badge.width() * progress;
      canvas->ClipRect(gfx::RectF(
          base::i18n::IsRTL() ? badge.right() - span : badge.x(), badge.y(),
          span, badge.height()));
      cc::PaintFlags fill;
      fill.setAntiAlias(true);
      fill.setColor(incoming);
      fill.setStyle(cc::PaintFlags::kFill_Style);
      canvas->DrawRoundRect(badge, 6, fill);
      badge.Inset(gfx::Insets::VH(0, 6));
      canvas->DrawStringRectWithFlags(
          label, font, color_utils::GetColorWithMaxContrast(incoming), badge,
          gfx::Canvas::TEXT_ALIGN_CENTER);
    }
  }

  void PaintYieldingAgent(gfx::Canvas* canvas, const ui::ColorProvider& colors) {
    auto* contents = page_->web_contents();
    if (!retiring_agent_ || !handoff_.is_animating() ||
        wheel_driver_ != magican::wheel::WheelDriver::kYou || !IsDrawn() ||
        !contents || contents != web_contents() ||
        contents->GetVisibility() != content::Visibility::VISIBLE ||
        !GetWidget() || !GetWidget()->IsActive()) {
      return;
    }
    const gfx::PointF point = *retiring_agent_;
    const std::u16string label =
        l10n_util::GetStringUTF16(IDS_MAGICAN_OVERLAY_CURSOR_TAG);
    const gfx::FontList font;
    gfx::Rect badge(gfx::ToRoundedPoint(point).x() + 14,
                    gfx::ToRoundedPoint(point).y() + 17,
                    gfx::Canvas::GetStringWidth(label, font) + 12,
                    font.GetHeight() + 6);
    badge.AdjustToFit(GetLocalBounds());
    const float left_edge = std::min(point.x(), static_cast<float>(badge.x())) - 1.f;
    const float top = std::min(point.y(), static_cast<float>(badge.y())) - 1.f;
    const float right = std::max(point.x() + 18.f, static_cast<float>(badge.right())) + 1.f;
    const float bottom = std::max(point.y() + 18.f, static_cast<float>(badge.bottom())) + 1.f;
    const float progress = static_cast<float>(
        magican::motion::EaseSettle(handoff_.GetCurrentValue()));
    const float remaining = (right - left_edge) * (1.f - progress);
    gfx::ScopedCanvas clip(canvas);
    const float left = base::i18n::IsRTL()
                           ? left_edge
                           : right - remaining;
    canvas->ClipRect(gfx::RectF(left, top, remaining, bottom - top));
    SkPathBuilder pointer;
    pointer.moveTo(point.x(), point.y())
        .lineTo(point.x() + 5.f, point.y() + 16.f)
        .lineTo(point.x() + 9.f, point.y() + 10.f)
        .lineTo(point.x() + 16.f, point.y() + 8.f)
        .close();
    cc::PaintFlags paint;
    paint.setAntiAlias(true);
    paint.setStyle(cc::PaintFlags::kFill_Style);
    const SkColor agent = colors.GetColor(kColorMagicanDriverAgent);
    paint.setColor(agent);
    canvas->DrawPath(pointer.detach(), paint);
    canvas->DrawRoundRect(badge, 6, paint);
    canvas->DrawStringRectWithFlags(
        label, font, color_utils::GetColorWithMaxContrast(agent), badge,
        gfx::Canvas::TEXT_ALIGN_CENTER);
  }

  void OnPaint(gfx::Canvas* canvas) override {
    const auto* colors = GetColorProvider();
    if (!colors) return;
    PaintYieldingAgent(canvas, *colors);
    PaintHumanHandoff(canvas, *colors);
    PaintPeerPointer(canvas, *colors);
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
    PaintTutorCoach(canvas, *colors);
#endif
    if (!target_) return;
    const gfx::PointF point = CurrentPoint();
    const SkColor actor = colors->GetColor(kColorMagicanDriverAgent);
    cc::PaintFlags paint;
    paint.setAntiAlias(true);
    const SkColor mark = phase_ == magican::mojom::OverlayEffectPhase::kFailed
                             ? colors->GetColor(ui::kColorSysError)
                             : actor;
    paint.setColor(mark);
    paint.setStyle(cc::PaintFlags::kStroke_Style);
    paint.setStrokeWidth(2);
    if (click_ring_) {
      canvas->DrawCircle(point, 12.f, paint);
    } else if (!spotlight_.IsEmpty()) {
      canvas->DrawRoundRect(spotlight_, 6.f, paint);
    }

    const std::u16string label =
        l10n_util::GetStringUTF16(IDS_MAGICAN_OVERLAY_CURSOR_TAG);
    const gfx::FontList font;
    gfx::Rect badge(gfx::ToRoundedPoint(point).x() + 14,
                    gfx::ToRoundedPoint(point).y() + 17,
                    gfx::Canvas::GetStringWidth(label, font) + 12,
                    font.GetHeight() + 6);
    badge.AdjustToFit(GetLocalBounds());
    SkPathBuilder pointer;
    pointer.moveTo(point.x(), point.y())
        .lineTo(point.x() + 5.f, point.y() + 16.f)
        .lineTo(point.x() + 9.f, point.y() + 10.f)
        .lineTo(point.x() + 16.f, point.y() + 8.f)
        .close();
    const SkPath arrow = pointer.detach();
    auto draw_cursor = [&](SkColor color) {
      paint.setColor(color);
      paint.setStyle(cc::PaintFlags::kFill_Style);
      canvas->DrawPath(arrow, paint);
      paint.setStyle(cc::PaintFlags::kStroke_Style);
      paint.setStrokeWidth(1);
      paint.setColor(SK_ColorWHITE);
      canvas->DrawPath(arrow, paint);
      paint.setColor(color);
      paint.setStyle(cc::PaintFlags::kFill_Style);
      canvas->DrawRoundRect(badge, 6, paint);
      canvas->DrawStringRectWithFlags(
          label, font, color_utils::GetColorWithMaxContrast(color), badge,
          gfx::Canvas::TEXT_ALIGN_CENTER);
    };
    if (handoff_.is_animating() && outgoing_driver_) {
      draw_cursor(colors->GetColor(magican::wheel::DriverHueColorId(*outgoing_driver_)));
      const float left = std::min(point.x(), static_cast<float>(badge.x())) - 2;
      const float top = std::min(point.y(), static_cast<float>(badge.y())) - 2;
      const float right = std::max(point.x() + 18.f, static_cast<float>(badge.right())) + 2;
      const float bottom = std::max(point.y() + 18.f, static_cast<float>(badge.bottom())) + 2;
      const float progress = static_cast<float>(magican::motion::EaseSettle(handoff_.GetCurrentValue()));
      const float span = (right - left) * progress;
      gfx::ScopedCanvas clip(canvas);
      canvas->ClipRect(gfx::RectF(base::i18n::IsRTL() ? right - span : left,
                                  top, span, bottom - top));
      draw_cursor(actor);
    } else {
      draw_cursor(actor);
    }
  }

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  void OnTutorCoachMark(content::WebContents* source,
                        const magican::shell::TutorCoachMark* mark) {
    if (source != page_->web_contents()) {
      return;
    }
    coach_.reset();
    coach_pulse_.Stop();
    if (mark && IsDrawn() &&
        wheel_driver_ != magican::wheel::WheelDriver::kMagican) {
      coach_ = *mark;
      coach_zoom_ = content::HostZoomMap::GetZoomLevel(source);
      if (mark->step.show_me_pulse > 0 &&
          (mark->step.lesson_id != last_pulse_lesson_ ||
           mark->step.step_id != last_pulse_step_ ||
           mark->step.presentation_generation != last_pulse_generation_ ||
           mark->step.show_me_pulse != last_show_me_pulse_)) {
        last_pulse_lesson_ = mark->step.lesson_id;
        last_pulse_step_ = mark->step.step_id;
        last_pulse_generation_ = mark->step.presentation_generation;
        last_show_me_pulse_ = mark->step.show_me_pulse;
        const auto level = magican::motion::MotionLevelFor(prefs_);
        const base::TimeDelta duration =
            magican::motion::DurationFor(level, base::Milliseconds(600));
        if (!duration.is_zero()) {
          coach_pulse_.SetDuration(duration);
          coach_pulse_.Start();
        }
      }
    }
    SchedulePaint();
  }

  void OnBoundsChanged(const gfx::Rect& previous_bounds) override {
    views::View::OnBoundsChanged(previous_bounds);
    if (size() != previous_bounds.size() && coach_) {
      coach_.reset();
      SchedulePaint();
    }
  }

  void PaintTutorCoach(gfx::Canvas* canvas, const ui::ColorProvider& colors) {
    if (!coach_ || wheel_driver_ == magican::wheel::WheelDriver::kMagican) {
      return;
    }
    auto* source = page_->web_contents();
    auto* frame = coach_->document.AsRenderFrameHostIfValid();
    if (!source || !frame || frame != source->GetPrimaryMainFrame() ||
        source->GetVisibility() != content::Visibility::VISIBLE ||
        content::HostZoomMap::GetZoomLevel(source) != coach_zoom_) {
      coach_.reset();
      return;
    }
    const auto& step = coach_->step;
    const auto& raw = step.element_rect;
    const double zoom = blink::ZoomLevelToZoomFactor(coach_zoom_);
    const gfx::Rect viewport = GetLocalBounds();
    if (!step.target_missing) {
      const double tip_x = step.cursor_x * zoom;
      const double tip_y = step.cursor_y * zoom;
      if (tip_x < 0 || tip_x >= viewport.width() || tip_y < 0 ||
          tip_y >= viewport.height()) {
        return;
      }
      const auto clip = [zoom](double edge, int limit) {
        return static_cast<float>(
            std::clamp(edge * zoom, 0.0, static_cast<double>(limit)));
      };
      const float left = clip(raw.x, viewport.width());
      const float top = clip(raw.y, viewport.height());
      const float right = clip(raw.x + raw.width, viewport.width());
      const float bottom = clip(raw.y + raw.height, viewport.height());
      const gfx::RectF outline(left, top, right - left, bottom - top);
      if (outline.IsEmpty()) {
        return;
      }
      const gfx::PointF tip(static_cast<float>(tip_x),
                            static_cast<float>(tip_y));
      const SkColor accent = colors.GetColor(ui::kColorSysPrimary);
      cc::PaintFlags paint;
      paint.setAntiAlias(true);
      paint.setColor(accent);
      paint.setStyle(cc::PaintFlags::kStroke_Style);
      paint.setStrokeWidth(2);
      canvas->DrawRoundRect(outline, 6, paint);
      SkPathBuilder pointer;
      pointer.moveTo(tip.x(), tip.y())
          .lineTo(tip.x() + 5, tip.y() + 16)
          .lineTo(tip.x() + 9, tip.y() + 10)
          .lineTo(tip.x() + 16, tip.y() + 8)
          .close();
      paint.setStyle(cc::PaintFlags::kFill_Style);
      canvas->DrawPath(pointer.detach(), paint);
      if (coach_pulse_.is_animating()) {
        // Show me pulses once at the target and never clicks or lends the
        // wheel (AU1.language.DL40).
        const float t = static_cast<float>(coach_pulse_.GetCurrentValue());
        const float radius = 6.0f + 22.0f * t;
        cc::PaintFlags ring;
        ring.setAntiAlias(true);
        ring.setStyle(cc::PaintFlags::kStroke_Style);
        ring.setStrokeWidth(2.5f);
        ring.setColor(SkColorSetARGB(static_cast<U8CPU>((1.0f - t) * 220),
                                     SkColorGetR(accent),
                                     SkColorGetG(accent),
                                     SkColorGetB(accent)));
        canvas->DrawCircle(tip, radius, ring);
      }
    }

    constexpr int padding = 12;
    constexpr int gap = 8;
    const int width = std::min(288, viewport.width() - 2 * gap);
    if (width < 160) {
      return;
    }
    const gfx::FontList font;
    const int line = font.GetHeight();
    const auto progress =
        base::UTF8ToUTF16("Step " + std::to_string(step.step_index) + " of " +
                          std::to_string(step.step_count));
    // The recorded element is not on the page: the card sits at the top of
    // the page area and says so. Skip step and Stop lesson stay on the
    // interactive card (the draw surface), not on this paint-only layer.
    const auto title = step.target_missing
                           ? l10n_util::GetStringUTF16(
                                 IDS_MAGICAN_TUTOR_TARGET_MISSING)
                           : base::UTF8ToUTF16(step.title);
    const auto body = base::UTF8ToUTF16(step.instruction);
    int body_width = width - 2 * padding;
    int body_height = 0;
    gfx::Canvas::SizeStringInt(body, font, &body_width, &body_height, 0,
                               gfx::Canvas::MULTI_LINE);
    int why_height = 0;
    if (step.why_expanded && !step.why.empty()) {
      int why_width = width - 2 * padding;
      gfx::Canvas::SizeStringInt(base::UTF8ToUTF16(step.why), font, &why_width,
                                 &why_height, 0, gfx::Canvas::MULTI_LINE);
    }
    const int height = 2 * padding + 2 * line + body_height + why_height + 8;
    int card_top;
    int card_x;
    if (step.target_missing) {
      card_top = gap;
      card_x = gap;
    } else {
      const auto clip = [zoom](double edge, int limit) {
        return static_cast<float>(
            std::clamp(edge * zoom, 0.0, static_cast<double>(limit)));
      };
      const float left = clip(raw.x, viewport.width());
      const float top = clip(raw.y, viewport.height());
      const float right = clip(raw.x + raw.width, viewport.width());
      const float bottom = clip(raw.y + raw.height, viewport.height());
      const gfx::Rect target = gfx::ToEnclosingRect(
          gfx::RectF(left, top, right - left, bottom - top));
      const int below = target.bottom() + gap;
      const int above = target.y() - gap - height;
      card_top = below + height <= viewport.bottom() - gap ? below : above;
      if (card_top < gap) {
        return;
      }
      card_x = std::clamp(target.x(), gap, viewport.right() - width - gap);
    }
    const gfx::Rect card(card_x, card_top, width, height);
    cc::PaintFlags paint;
    paint.setAntiAlias(true);
    paint.setColor(colors.GetColor(ui::kColorSysSurfaceContainerHigh));
    canvas->DrawRoundRect(gfx::RectF(card), 10, paint);
    const SkColor text = colors.GetColor(ui::kColorSysOnSurface);
    const int x = card.x() + padding;
    int y = card.y() + padding;
    const int text_width = card.width() - 2 * padding;
    canvas->DrawStringRectWithFlags(progress, font, text,
                                    gfx::Rect(x, y, text_width, line),
                                    gfx::Canvas::TEXT_ALIGN_LEFT);
    y += line + 4;
    canvas->DrawStringRectWithFlags(
        title, font.DeriveWithWeight(gfx::Font::Weight::BOLD), text,
        gfx::Rect(x, y, text_width, line), gfx::Canvas::TEXT_ALIGN_LEFT);
    y += line + 4;
    canvas->DrawStringRectWithFlags(
        body, font, text, gfx::Rect(x, y, text_width, body_height),
        gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::MULTI_LINE);
    if (why_height > 0) {
      y += body_height + 4;
      canvas->DrawStringRectWithFlags(
          base::UTF8ToUTF16(step.why), font, text,
          gfx::Rect(x, y, text_width, why_height),
          gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::MULTI_LINE);
    }
  }

  std::optional<magican::shell::TutorCoachMark> coach_;
  double coach_zoom_ = 0;
  gfx::LinearAnimation coach_pulse_;
  uint64_t last_show_me_pulse_ = 0;
  uint64_t last_pulse_generation_ = 0;
  std::string last_pulse_lesson_;
  std::string last_pulse_step_;
  base::CallbackListSubscription coach_marks_;
#endif

  const raw_ref<ContentsWebView> page_;
  const raw_ptr<const PrefService> prefs_;
  std::optional<gfx::PointF> target_;
  // Only paints during an active agent-to-person handoff; never an input target.
  std::optional<gfx::PointF> retiring_agent_;
  gfx::PointF from_;
  gfx::RectF spotlight_;
  magican::mojom::OverlayEffectPhase phase_ =
      magican::mojom::OverlayEffectPhase::kPreview;
  bool click_ring_ = false;
  gfx::LinearAnimation glide_;
  gfx::LinearAnimation handoff_;
  base::ScopedClosureRunner handoff_moment_;
  bool wheel_initialized_ = false;
  std::optional<magican::wheel::WheelDriver> wheel_driver_;
  std::optional<magican::wheel::WheelDriver> outgoing_driver_;
  std::unique_ptr<views::EventMonitor> human_monitor_;
  base::ScopedObservation<views::Widget, views::WidgetObserver>
      widget_observation_{this};
  std::unique_ptr<magican::wheel::WheelStateObservation> wheel_watch_;
  base::OneShotTimer hide_;
  base::CallbackListSubscription marks_;
  base::CallbackListSubscription peer_pointers_;
  base::OneShotTimer peer_hide_;
  std::optional<magican::PeerPagePointer> peer_pointer_;
  base::CallbackListSubscription attach_;
  base::CallbackListSubscription detach_;
};

ContentsContainerView::ContentsContainerView(BrowserView* browser_view)
    : browser_view_(browser_view),
      web_contents_modal_dialog_host_(browser_view_, this) {
  SetLayoutManager(std::make_unique<views::DelegatingLayoutManager>(this));
  SetProperty(views::kElementIdentifierKey, kContentsContainerViewElementId);

  // The default z-order is the order in which children were added to the
  // parent view. So first added devtools and the devtools scrim view (as it
  // exists behind the content view), then the content view and new tab page
  // footer. This should be followed by scrims, borders and lastly mini-toolbar.

  auto devtools_web_view =
      std::make_unique<views::WebView>(browser_view->GetProfile());
  devtools_web_view->SetID(VIEW_ID_DEV_TOOLS_DOCKED);
  devtools_web_view->SetVisible(false);
  devtools_web_view_ = AddChildView(std::move(devtools_web_view));

  devtools_scrim_view_ = AddChildView(std::make_unique<ScrimView>());
  devtools_scrim_view_->layer()->SetName(
      "ContentsContainerView:DevtoolsScrimView");

  toast_anchor_view_ = AddChildView(std::make_unique<views::View>());

  contents_view_ = AddChildView(
      std::make_unique<ContentsWebView>(browser_view->GetProfile()));
  contents_view_->SetID(VIEW_ID_TAB_CONTAINER);
  automation_marks_ = AddChildView(std::make_unique<MagicanPageMarksView>(
      *contents_view_, browser_view_->GetProfile()->GetPrefs()));

  if (base::FeatureList::IsEnabled(ntp_features::kNtpFooter)) {
    new_tab_footer_view_separator_ =
        AddChildView(ContentsSeparator::CreateContentsSeparator());
    new_tab_footer_view_separator_->SetVisible(false);
    new_tab_footer_view_separator_->SetProperty(
        views::kElementIdentifierKey, kFooterWebViewSeparatorElementId);

    new_tab_footer_view_ =
        AddChildView(std::make_unique<new_tab_footer::NewTabFooterWebView>(
            browser_view->browser()));
    new_tab_footer_view_->SetVisible(false);
  }

  data_protection_overlay_view_ =
      AddChildView(std::make_unique<
                   enterprise_data_protection::DataProtectionOverlayView>());

  if (base::FeatureList::IsEnabled(features::kIndigo)) {
    indigo_overlay_view_ = AddChildView(indigo::CreateIndigoOverlayView());
    indigo_overlay_view_->InsertBeforeInFocusList(contents_view_);
  }

  if (base::FeatureList::IsEnabled(features::kAiOverlayDialog)) {
    auto ai_overlay_dialog_view =
        std::make_unique<views::WebView>(browser_view->GetProfile());
    ai_overlay_dialog_view->SetVisible(false);
    ai_overlay_dialog_view->SetProperty(views::kElementIdentifierKey,
                                        kAiOverlayDialogWebViewElementId);
    ai_overlay_dialog_view->EnableSizingFromWebContents(gfx::Size(1, 1),
                                                        gfx::Size(800, 600));
    ai_overlay_dialog_view_ = AddChildView(std::move(ai_overlay_dialog_view));
  }

  auto read_anything_immersive_overlay_view =
      std::make_unique<ReadAnythingImmersiveOverlayView>(contents_view_);
  read_anything_immersive_overlay_view_ =
      AddChildView(std::move(read_anything_immersive_overlay_view));

  contents_scrim_view_ = AddChildView(std::make_unique<ScrimView>());
  contents_scrim_view_->layer()->SetName(
      "ContentsContainerView:ContentsScrimView");

  if (base::FeatureList::IsEnabled(features::kGlicActorUi) &&
      features::kGlicActorUiOverlay.Get()) {
    auto actor_overlay_web_view =
        std::make_unique<ActorOverlayWebView>(browser_view->browser());
    actor_overlay_web_view->SetID(VIEW_ID_ACTOR_OVERLAY);
    actor_overlay_web_view_ = AddChildView(std::move(actor_overlay_web_view));
  }

  glic_selection_overlay_view_ = AddChildView(std::make_unique<views::View>());
  glic_selection_overlay_view_->SetProperty(views::kElementIdentifierKey,
                                            kGlicSelectionOverlayViewElementId);
  glic_selection_overlay_view_->SetVisible(false);
  glic_selection_overlay_view_->SetLayoutManager(
      std::make_unique<views::FillLayout>());
  glic_selection_overlay_view_->SetPaintToLayer();

  if (glic::GlicEnabling::IsProfileEligible(browser_view->GetProfile())) {
    glic_border_ = AddChildView(
        views::Builder<glic::ContextSharingBorderView>(
            glic::ContextSharingBorderView::Factory::Create(
                std::make_unique<
                    glic::ContextSharingBorderViewControllerImpl>(),
                browser_view->browser(), contents_view_))
            .SetVisible(false)
            .SetCanProcessEventsWithinSubtree(false)
            .Build());
  }

  mini_toolbar_ = AddChildView(std::make_unique<MultiContentsViewMiniToolbar>(
      browser_view, contents_view_));

  container_outline_ =
      AddChildView(std::make_unique<ContentsContainerOutline>(mini_toolbar_));

  capture_contents_border_view_ =
      AddChildView(std::make_unique<ContentsCaptureBorderView>(mini_toolbar_));

  view_bounds_observer_.Observe(contents_view_);
}

ContentsContainerView::~ContentsContainerView() {
  if (automation_marks_) {
    RemoveChildViewT(automation_marks_.get());
    automation_marks_ = nullptr;
  }
  indigo_overlay_view_ = nullptr;
  // read_anything_immersive_overlay_view_ holds a raw_ptr to
  // contents_view_. We need to make sure we destroy
  // read_anything_immersive_overlay_view_ first to avoid a dangling pointer.
  if (read_anything_immersive_overlay_view_) {
    auto overlay_view = RemoveChildViewT(read_anything_immersive_overlay_view_);
    read_anything_immersive_overlay_view_ = nullptr;
  }
}

std::vector<views::View*> ContentsContainerView::GetAccessiblePanes() {
  std::vector<views::View*> accessible_panes;
  if (contents_view_->GetVisible()) {
    accessible_panes.push_back(contents_view_);
  }
  if (devtools_web_view_->GetVisible()) {
    accessible_panes.push_back(devtools_web_view_);
  }
  if (devtools_scrim_view_->GetVisible()) {
    accessible_panes.push_back(devtools_scrim_view_);
  }
  return accessible_panes;
}

void ContentsContainerView::UpdateBorderAndOverlay(bool is_in_split,
                                                   bool is_active,
                                                   bool is_highlighted) {
  const bool split_changed = is_in_split != is_in_split_;
  is_in_split_ = is_in_split;

  if (!is_in_split) {
    if (split_changed) {
      SetBorder(nullptr);
      UpdateBorderRoundedCorners();

      mini_toolbar_->SetVisible(false);
      container_outline_->SetVisible(false);
      if (capture_contents_border_view_) {
        capture_contents_border_view_->SetIsInSplit(false);
      }
    }
  } else {
    if (split_changed) {
      SetBorder(views::CreateEmptyBorder(gfx::Insets(
          kSplitViewContentPadding + ContentsContainerOutline::kThickness)));
      UpdateBorderRoundedCorners();
    }

    container_outline_->UpdateState(is_active, is_highlighted);
    // Mini toolbar should only be visible for the inactive contents
    // container view or both depending on configuration.
    mini_toolbar_->UpdateState(is_active, is_highlighted);
    if (capture_contents_border_view_) {
      capture_contents_border_view_->SetIsInSplit(true);
    }
  }

#if BUILDFLAG(IS_CHROMEOS)
  if (split_changed) {
    // Ensures correct window rounded corners after updating contents rounded
    // corners in UpdateBorderRoundedCorners().
    GetWidget()->non_client_view()->frame_view()->UpdateWindowRoundedCorners();
  }
#endif  //  BUILDFLAG(IS_CHROMEOS)
}

void ContentsContainerView::SetBorderRoundedCornersFrom(
    const gfx::RoundedCornersF& corner_radii) {
  // Update devtools rounded corners. Note, devtools exists behind the contents
  // view so all devtools corners are rounded.
  devtools_web_view_->holder()->SetNativeViewCornerRadii(corner_radii);
  devtools_scrim_view_->SetRoundedCorners(corner_radii);

  const bool devtools_in_upper_left =
      devtools_web_view_->GetVisible() &&
      current_devtools_docked_placement_ == DevToolsDockedPlacement::kLeft;
  const bool devtools_in_upper_right =
      devtools_web_view_->GetVisible() &&
      current_devtools_docked_placement_ == DevToolsDockedPlacement::kRight;
  const bool devtools_in_lower_left =
      devtools_web_view_->GetVisible() &&
      (current_devtools_docked_placement_ == DevToolsDockedPlacement::kBottom ||
       current_devtools_docked_placement_ == DevToolsDockedPlacement::kLeft);
  const bool devtools_in_lower_right =
      devtools_web_view_->GetVisible() &&
      (current_devtools_docked_placement_ == DevToolsDockedPlacement::kBottom ||
       current_devtools_docked_placement_ == DevToolsDockedPlacement::kRight);

  const gfx::RoundedCornersF content_upper_rounded_corners =
      gfx::RoundedCornersF{
          devtools_in_upper_left ? 0 : corner_radii.upper_left(),
          devtools_in_upper_right ? 0 : corner_radii.upper_right(), 0, 0};
  const gfx::RoundedCornersF content_lower_rounded_corners =
      gfx::RoundedCornersF{
          0, 0, devtools_in_lower_right ? 0 : corner_radii.lower_right(),
          devtools_in_lower_left ? 0 : corner_radii.lower_left()};
  const gfx::RoundedCornersF content_rounded_corners = gfx::RoundedCornersF{
      devtools_in_upper_left ? 0 : corner_radii.upper_left(),
      devtools_in_upper_right ? 0 : corner_radii.upper_right(),
      devtools_in_lower_right ? 0 : corner_radii.lower_right(),
      devtools_in_lower_left ? 0 : corner_radii.lower_left()};

  auto radii = new_tab_footer_view_ && new_tab_footer_view_->GetVisible()
                   ? content_upper_rounded_corners
                   : content_rounded_corners;

  contents_view_->SetBackgroundRadii(radii);
  contents_view_->holder()->SetNativeViewCornerRadii(radii);
  contents_scrim_view_->SetRoundedCorners(corner_radii);

  if (new_tab_footer_view_) {
    new_tab_footer_view_->SetBackgroundRadii(content_lower_rounded_corners);
    new_tab_footer_view_->holder()->SetNativeViewCornerRadii(
        content_lower_rounded_corners);
  }

  if (actor_overlay_web_view_) {
    // ActorOverlayWebView should use the same radii as the contents view since
    // it acts as a full transparent layer directly over the main web content.
    actor_overlay_web_view_->holder()->SetNativeViewCornerRadii(radii);
  }

  if (ai_overlay_dialog_view_) {
    // ai_overlay_dialog_view_ should use the same radii as the contents view
    // since it acts as a layer directly over the main web content.
    ai_overlay_dialog_view_->holder()->SetNativeViewCornerRadii(radii);
  }

  if (glic_selection_overlay_view_) {
    glic_selection_overlay_view_->layer()->SetRoundedCornerRadius(radii);
  }

  if (glic_border_) {
    glic_border_->SetRoundedCorners(content_rounded_corners);
  }
}

void ContentsContainerView::UpdateBorderRoundedCorners() {
  SetBorderRoundedCornersFrom(rounded_corner_radii_);
}

void ContentsContainerView::ChildVisibilityChanged(View* child) {
  if ((child == new_tab_footer_view_ || child == devtools_web_view_) &&
      !rounded_corner_radii_.IsEmpty()) {
    UpdateBorderRoundedCorners();
  }
}

void ContentsContainerView::Layout(PassKey pass_key) {
  LayoutSuperclass<views::View>(this);

  UpdateContentsClip();
}

views::View::Views ContentsContainerView::GetChildrenInZOrder() {
#if DCHECK_IS_ON()
  auto ordered_children = views::View::GetChildrenInZOrder();
  // |capture_contents_border_view_| should have the highest z-order.
  CHECK(ordered_children.back() == capture_contents_border_view_,
        base::NotFatalUntil::M162);
  return ordered_children;
#else
  return views::View::GetChildrenInZOrder();
#endif
}

void ContentsContainerView::OnViewBoundsChanged(View* observed_view) {
  if (observed_view == contents_view_) {
    UpdateDevToolsDockedPlacement();
    if (!rounded_corner_radii_.IsEmpty()) {
      UpdateBorderRoundedCorners();
    }
  }
}

void ContentsContainerView::SetContentsResizingStrategy(
    const DevToolsContentsResizingStrategy& strategy) {
  if (strategy_.Equals(strategy)) {
    return;
  }

  strategy_.CopyFrom(strategy);
  InvalidateLayout();
}

void ContentsContainerView::ApplyWatermarkSettings(
    const std::string& watermark_text,
    SkColor fill_color,
    SkColor outline_color,
    int font_size) {
  data_protection_overlay_view_->SetWatermarkText(watermark_text, fill_color,
                                                  outline_color, font_size);
}

void ContentsContainerView::UpdateDevToolsDockedPlacement() {
  DevToolsDockedPlacement placement = DevToolsDockedPlacement::kUnknown;
  gfx::Rect contents_view_bounds = GetContentsViewBounds();
  const gfx::Rect& container_bounds = GetContentsBounds();

  // If contents_webview has the same bounds as webview_container, it either
  // means that devtools are not open or devtools are open in a separate
  // window (not docked).
  if (contents_view_bounds == container_bounds) {
    placement = DevToolsDockedPlacement::kNone;
  } else if (contents_view_bounds.x() > container_bounds.x() &&
             contents_view_bounds.y() == container_bounds.y() &&
             contents_view_bounds.height() == container_bounds.height()) {
    placement = DevToolsDockedPlacement::kLeft;
  } else if (contents_view_bounds.origin() == container_bounds.origin() &&
             contents_view_bounds.height() == container_bounds.height()) {
    placement = DevToolsDockedPlacement::kRight;
  } else if (contents_view_bounds.origin() == container_bounds.origin() &&
             contents_view_bounds.width() == container_bounds.width()) {
    placement = DevToolsDockedPlacement::kBottom;
  }

  // When browser window is resizing, the contents_container and web_contents
  // bounds can be out of sync, resulting in a state, where it is impossible to
  // infer docked placement based on contents webview bounds. In this case, use
  // the last known docked placement, since resizing a window does not change
  // the devtools dock placement.
  if (placement != DevToolsDockedPlacement::kUnknown) {
    current_devtools_docked_placement_ = placement;
  }
}

void ContentsContainerView::ShowCaptureContentsBorder() {
  if (capture_contents_border_view_) {
    capture_contents_border_view_->SetVisible(true);
  }
}

void ContentsContainerView::HideCaptureContentsBorder() {
  if (capture_contents_border_view_) {
    capture_contents_border_view_->SetVisible(false);
  }
}

void ContentsContainerView::SetCaptureContentsBorderLocation(
    std::optional<gfx::Rect> border_location) {
  if (capture_contents_border_view_) {
    capture_contents_border_view_->SetCaptureContentsBorderLocation(
        border_location);
  }
}

gfx::Rect ContentsContainerView::GetContentsViewBounds() const {
  gfx::Rect contents_view_bounds = contents_view_->bounds();
  if (new_tab_footer_view_ && new_tab_footer_view_->GetVisible()) {
    CHECK(new_tab_footer_view_separator_);
    contents_view_bounds.set_height(contents_view_bounds.height() +
                                    new_tab_footer_view_->height() +
                                    new_tab_footer_view_separator_->height());
  }

  return contents_view_bounds;
}

void ContentsContainerView::SetTargetContentBounds(
    std::optional<gfx::Outsets> target_content_bounds) {
  if (target_content_bounds_ == target_content_bounds) {
    return;
  }

  target_content_bounds_ = target_content_bounds;
  InvalidateLayout(/*avoid_propagate_during_layout=*/true);
}

void ContentsContainerView::SetRoundedCorners(
    const gfx::RoundedCornersF& corner_radii) {
  if (corner_radii == rounded_corner_radii_) {
    return;
  }

  rounded_corner_radii_ = corner_radii;
  UpdateBorderRoundedCorners();
}

void ContentsContainerView::UpdateContentsClip() {
  bool changed =
      contents_view_->holder()->SetNativeViewClipRect(contents_clip_rect_);
  if (auto* const layer = contents_view_->layer()) {
    if (layer->clip_rect() != contents_clip_rect_) {
      layer->SetClipRect(contents_clip_rect_);
      changed = true;
    }
  }
  if (changed) {
    contents_view_->SchedulePaint();
  }
}

views::ProposedLayout ContentsContainerView::CalculateProposedLayout(
    const views::SizeBounds& size_bounds) const {
  views::ProposedLayout layouts;
  if (!size_bounds.is_fully_bounded()) {
    return layouts;
  }

  int height = size_bounds.height().value();
  int width = size_bounds.width().value();

  if (width == 0 || height == 0) {
    // On Wayland we receive a resize to 0 width first before the actual
    // size bounds. Ignore such requests.
    return layouts;
  }

  gfx::Rect full_contents_bounds = GetContentsBounds();
  gfx::Rect devtools_bounds;
  // The area contents excluding devtools is drawn (ie |contents_view_|,
  // |new_tab_footer_view_|, etc).
  gfx::Rect non_devtools_contents_bounds;

  gfx::Rect pane_header_bounds;
  const bool show_pane_header =
      mini_toolbar_ && mini_toolbar_->GetVisible() &&
      mini_toolbar_->UsesPaneHeader();
  if (show_pane_header) {
    const int header_height = std::clamp(
        mini_toolbar_->GetHeightForWidth(full_contents_bounds.width()), 0,
        full_contents_bounds.height());
    pane_header_bounds = full_contents_bounds;
    pane_header_bounds.set_height(header_height);
    full_contents_bounds.Inset(gfx::Insets::TLBR(header_height, 0, 0, 0));
  }

  ApplyDevToolsContentsResizingStrategy(strategy_, full_contents_bounds,
                                        &devtools_bounds,
                                        &non_devtools_contents_bounds);
  gfx::Rect contents_view_bounds = non_devtools_contents_bounds;

  // DevTools cares about the specific position, so we have to compensate RTL
  // layout here.
  layouts.child_layouts.emplace_back(
      devtools_web_view_.get(), devtools_web_view_->GetVisible(),
      GetMirroredRect(devtools_bounds),
      views::SizeBounds(full_contents_bounds.size()));
  layouts.child_layouts.emplace_back(
      devtools_scrim_view_.get(), devtools_scrim_view_->GetVisible(),
      GetMirroredRect(devtools_bounds),
      views::SizeBounds(full_contents_bounds.size()));

  if (new_tab_footer_view_) {
    gfx::Rect footer_separator_rect, footer_rect;
    if (new_tab_footer_view_->GetVisible()) {
      // Shrink the rect for the contents view if the ntp footer is visible.
      contents_view_bounds.set_height(non_devtools_contents_bounds.height() -
                                      kNewTabFooterHeight -
                                      kNewTabFooterSeparatorHeight);
      footer_separator_rect =
          gfx::Rect(contents_view_bounds.x(), contents_view_bounds.bottom(),
                    contents_view_bounds.width(), kNewTabFooterSeparatorHeight);
      footer_rect =
          gfx::Rect(contents_view_bounds.x(), contents_view_bounds.bottom(),
                    contents_view_bounds.width(), kNewTabFooterHeight);
    }

    layouts.child_layouts.emplace_back(new_tab_footer_view_separator_.get(),
                                       new_tab_footer_view_->GetVisible(),
                                       footer_separator_rect);
    layouts.child_layouts.emplace_back(new_tab_footer_view_.get(),
                                       new_tab_footer_view_->GetVisible(),
                                       footer_rect);
  }

  const auto& contents_rect = GetMirroredRect(contents_view_bounds);
  layouts.child_layouts.emplace_back(
      contents_view_.get(), contents_view_->GetVisible(), contents_rect);
  layouts.child_layouts.emplace_back(
      automation_marks_.get(), contents_view_->GetVisible(), contents_rect);

  layouts.child_layouts.emplace_back(
      toast_anchor_view_.get(), toast_anchor_view_->GetVisible(),
      gfx::BoundingRect(contents_rect.origin(), contents_rect.top_right()));

  if (glic_border_) {
    // |glic_border_| should not be seen over devtools.
    layouts.child_layouts.emplace_back(glic_border_.get(),
                                       glic_border_->GetVisible(),
                                       non_devtools_contents_bounds);
  }

  // The content scrim view should cover the entire contents bounds.
  CHECK(contents_scrim_view_);
  layouts.child_layouts.emplace_back(contents_scrim_view_.get(),
                                     contents_scrim_view_->GetVisible(),
                                     full_contents_bounds);

  CHECK(data_protection_overlay_view_);
  layouts.child_layouts.emplace_back(
      data_protection_overlay_view_.get(),
      data_protection_overlay_view_->GetVisible(), full_contents_bounds);

  // Actor Overlay view bounds are the same as the contents view.
  if (actor_overlay_web_view_) {
    layouts.child_layouts.emplace_back(
        actor_overlay_web_view_.get(), actor_overlay_web_view_->GetVisible(),
        non_devtools_contents_bounds, size_bounds);
  }

  if (ai_overlay_dialog_view_) {
    // TODO(b/490458384): Look into whether the view can be transparent to hit
    // testing (in transparent parts) - otherwise autosize it to the inner web
    // content.
    gfx::Size size = ai_overlay_dialog_view_->GetPreferredSize();
    if (size.IsEmpty()) {
      int dialog_width = 200;
      int dialog_height = 200;
      if (!features::kAiOverlayDialogMockJsonPath.Get().empty()) {
        // 150px (buttons) + 20px (gap) + 100px (persona) = 270px
        dialog_width = 270;
        // 200px (max height of column)
        dialog_height = 200;
      }
      size = gfx::Size(dialog_width, dialog_height);
    }
    int x_margin = 15;
    gfx::Point top_left = non_devtools_contents_bounds.bottom_right() -
                          gfx::Vector2d(size.width() + x_margin, size.height());
    gfx::Rect rect(top_left, size);
    layouts.child_layouts.emplace_back(ai_overlay_dialog_view_.get(),
                                       ai_overlay_dialog_view_->GetVisible(),
                                       rect, views::SizeBounds(rect.size()));
  }

  if (glic_selection_overlay_view_) {
    layouts.child_layouts.emplace_back(
        glic_selection_overlay_view_.get(),
        glic_selection_overlay_view_->GetVisible(),
        non_devtools_contents_bounds, size_bounds);
  }

  // Reading Mode overlay view bounds are the same as the contents view.
  if (read_anything_immersive_overlay_view_) {
    layouts.child_layouts.emplace_back(
        read_anything_immersive_overlay_view_.get(),
        read_anything_immersive_overlay_view_->GetVisible(),
        non_devtools_contents_bounds, size_bounds);
  }

  if (indigo_overlay_view_) {
    layouts.child_layouts.emplace_back(indigo_overlay_view_.get(),
                                       indigo_overlay_view_->GetVisible(),
                                       non_devtools_contents_bounds);
  }

  if (show_pane_header) {
    layouts.child_layouts.emplace_back(mini_toolbar_.get(), true,
                                       pane_header_bounds);
  } else if (mini_toolbar_) {
    // |mini_toolbar_| should be offset in the bottom right corner, overlapping
    // the outline. Shrink the available space by corner radius to ensure we
    // have space to draw it at the corners.
    views::SizeBounds available_space(width, height);
    available_space.Enlarge(-ContentsContainerOutline::kCornerRadius,
                            -ContentsContainerOutline::kCornerRadius);
    gfx::Size mini_toolbar_size =
        mini_toolbar_->GetPreferredSize(available_space);
    const int offset_x = width - mini_toolbar_size.width();
    const int offset_y = height - mini_toolbar_size.height();
    const gfx::Rect mini_toolbar_rect =
        gfx::Rect(offset_x, offset_y, mini_toolbar_size.width(),
                  mini_toolbar_size.height());
    layouts.child_layouts.emplace_back(
        mini_toolbar_.get(), mini_toolbar_->GetVisible(), mini_toolbar_rect);
  }

  if (container_outline_) {
    layouts.child_layouts.emplace_back(container_outline_.get(),
                                       container_outline_->GetVisible(),
                                       gfx::Rect(0, 0, width, height));
  }

  if (capture_contents_border_view_) {
    gfx::Rect rect;
    if (auto capture_location =
            capture_contents_border_view_->capture_location();
        capture_location) {
      rect = *capture_location;
      rect.Offset(contents_view_bounds.OffsetFromOrigin());
    } else {
      rect = contents_view_bounds;
    }

#if BUILDFLAG(IS_CHROMEOS)
    // Immersive top container might overlap with the blue border in fullscreen
    // mode - see crbug.com/40880524. By insetting the bounds rectangle we
    // ensure that the blue border is always placed below the top container.
    if (ImmersiveModeController::From(browser_view_->browser())->IsRevealed()) {
      const int delta =
          browser_view_->top_container()->bounds().bottom() - rect.y();
      if (delta > 0) {
        rect.Inset(gfx::Insets().set_top(delta));
      }
    }
#endif

    bool visible = capture_contents_border_view_->GetVisible();
#if BUILDFLAG(IS_MAC)
    // Zero sized view should not be shown.
    if (rect.IsEmpty()) {
      visible = false;
    }
#endif  // BUILDFLAG(IS_MAC)

    layouts.child_layouts.emplace_back(capture_contents_border_view_.get(),
                                       visible, rect,
                                       views::SizeBounds(rect.size()));
  }

  auto* const content_layout = layouts.GetLayoutFor(contents_view_);
  if (target_content_bounds_) {
    content_layout->bounds.Outset(*target_content_bounds_);
    contents_clip_rect_ =
        gfx::Rect(gfx::Point(), content_layout->bounds.size());
    gfx::Insets insets = -target_content_bounds_->ToInsets();
    // Rendering layer isn't mirrored, so need to manually mirror insets.
    if (base::i18n::IsRTL()) {
      insets.set_left_right(insets.right(), insets.left());
    }
    contents_clip_rect_.Inset(insets);
  } else {
    contents_clip_rect_ = gfx::Rect();
  }

  layouts.host_size = gfx::Size(width, height);
  return layouts;
}

BEGIN_METADATA(ContentsContainerView)
END_METADATA
