// Copyright 2012 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/browser_widget.h"

#include <memory>
#include <utility>

#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/metrics/user_metrics.h"
#include "base/trace_event/trace_event.h"
#include "build/build_config.h"
#include "chrome/browser/app_mode/app_mode_utils.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/themes/custom_theme_supplier.h"
#include "chrome/browser/themes/theme_service.h"
#include "chrome/browser/themes/theme_service_factory.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_manager_service.h"
#include "chrome/browser/ui/browser_window/public/browser_window_features.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window_state.h"
#include "chrome/browser/ui/immersive/immersive_mode_controller.h"
#include "chrome/browser/ui/sessions/session_service_browser_helper.h"
#include "chrome/browser/ui/unload_controller.h"
#include "chrome/browser/ui/views/frame/browser_frame_view.h"
#include "chrome/browser/ui/views/frame/browser_native_widget.h"
#include "chrome/browser/ui/views/frame/browser_native_widget_factory.h"
#include "chrome/browser/ui/views/frame/browser_root_view.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/glass_frame_service.h"
#include "chrome/browser/ui/views/frame/system_menu_model_builder.h"
#include "chrome/browser/ui/views/frame/top_container_view.h"
#include "chrome/browser/ui/web_applications/app_browser_controller.h"
#include "chrome/common/chrome_switches.h"
#include "ui/base/hit_test.h"
#include "ui/base/mojom/menu_source_type.mojom-shared.h"
#include "ui/base/mojom/window_show_state.mojom.h"
#include "ui/base/ui_base_features.h"
#include "ui/color/color_provider_key.h"
#include "ui/views/controls/menu/menu_runner.h"
#include "ui/views/input_protection/widget_stationarity_monitor.h"
#include "ui/views/widget/native_widget.h"

#if BUILDFLAG(IS_CHROMEOS)
#include "chromeos/ui/base/window_properties.h"
#include "chromeos/ui/base/window_state_type.h"
#include "chromeos/ui/wm/desks/desks_helper.h"
#include "components/user_manager/user_manager.h"
#include "ui/aura/window.h"
#endif

#if BUILDFLAG(IS_LINUX)
#include "ui/linux/linux_ui.h"
#endif

#if BUILDFLAG(IS_WIN)
#include "base/feature_list.h"
#include "content/public/browser/desktop_capture_pip_utils.h"
#include "media/base/media_switches.h"
#include "media/capture/capture_switches.h"
#include "ui/wm/core/window_properties.h"
#endif

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

#include "base/auto_reset.h"
#include "base/feature_list.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/magican/theme/magican_frame_palette.h"
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/magican/theme/magican_theme_preview.h"
#include "chrome/browser/ui/views/toolbar/magican_theme_picker_button.h"
#include "chrome/browser/ui/views/toolbar/toolbar_view.h"
#include "chrome/common/magican_features.h"
#include "components/prefs/pref_service.h"
#include "third_party/skia/include/core/SkRRect.h"
#include "third_party/skia/include/core/SkPath.h"
#include "ui/color/color_provider_manager.h"
#include "ui/compositor/canvas_painter.h"
#include "ui/compositor/layer.h"
#include "ui/compositor/layer_delegate.h"
#include "ui/compositor/layer_solid_color.h"
#include "ui/compositor/paint_recorder.h"
#include "ui/compositor/transform_recorder.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/animation/animation_delegate.h"
#include "ui/gfx/animation/linear_animation.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rounded_corners_f.h"
#include "ui/gfx/geometry/transform.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/views/paint_info.h"
#include "ui/views/widget/widget_observer.h"
#endif

namespace {

// Helper to track whether a ThemeChange event has been received by the widget.
class ThemeChangedObserver : public views::WidgetObserver {
 public:
  explicit ThemeChangedObserver(views::Widget* widget) {
    widget_observation.Observe(widget);
  }
  ThemeChangedObserver(const ThemeChangedObserver&) = delete;
  ThemeChangedObserver& operator=(const ThemeChangedObserver&) = delete;
  ~ThemeChangedObserver() override = default;

  // views::WidgetObserver:
  void OnWidgetThemeChanged(views::Widget* widget) override {
    theme_changed_ = true;
  }

  bool theme_changed() const { return theme_changed_; }

 private:
  bool theme_changed_ = false;
  base::ScopedObservation<views::Widget, views::WidgetObserver>
      widget_observation{this};
};

bool IsUsingLinuxSystemTheme(Profile* profile) {
#if BUILDFLAG(IS_LINUX)
  return ThemeServiceFactory::GetForProfile(profile)->UsingSystemTheme();
#else
  return false;
#endif
}

}  // namespace

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
namespace {

constexpr char kThemeFrameSnapshotLayer[] = "MagicanThemeFrameSnapshot";

void PaintSnapshotView(const ui::PaintContext& context,
                       const views::View& root,
                       views::View& view) {
  const auto* origin_view = view.layer() ? &view : view.parent();
  gfx::Point origin;
  views::View::ConvertPointToTarget(origin_view, &root, &origin);
  ui::TransformRecorder recorder(context);
  gfx::Transform transform;
  transform.Translate(origin.x(), origin.y());
  recorder.Transform(transform);
  // A View with a layer-based solid background
  // (views::CreateLayerBasedSolidBackground) draws through a SOLID_COLOR
  // layer; its Background::Paint() is NOTREACHED(), so View::Paint() would
  // abort the browser (theme picker preview crash, 12 Dec). Such a layer has
  // no painted content, only a colour and corner radii, so draw exactly that.
  // Layer-backed children are still painted by PaintSnapshotLayers().
  if (const ui::LayerSolidColor* layer =
          view.layer() ? view.layer()->AsSolidColor() : nullptr) {
    ui::PaintRecorder paint(context, view.size());
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(layer->background_color());
    const gfx::RoundedCornersF& radii = layer->rounded_corner_radii();
    const SkVector corners[4] = {{radii.upper_left(), radii.upper_left()},
                                 {radii.upper_right(), radii.upper_right()},
                                 {radii.lower_right(), radii.lower_right()},
                                 {radii.lower_left(), radii.lower_left()}};
    SkRRect rrect;
    rrect.setRectRadii(SkRect::MakeWH(view.width(), view.height()), corners);
    paint.canvas()->sk_canvas()->drawRRect(rrect, flags);
    return;
  }
  view.Paint(
      views::PaintInfo::CreateRootPaintInfo(context, origin_view->size()));
}

// View::Paint skips layer-backed children. Paint those native Views explicitly,
// without reading the compositor output or a WebContents surface.
void PaintSnapshotLayers(const ui::PaintContext& context,
                         const views::View& root,
                         views::View& view) {
  for (views::View* child : view.children()) {
    if (!child->GetVisible()) {
      continue;
    }
    if (child->layer()) {
      PaintSnapshotView(context, root, *child);
    }
    PaintSnapshotLayers(context, root, *child);
  }
}

}  // namespace

class BrowserWidget::ThemeFrameCrossFade final : private ui::LayerDelegate,
                                                 private views::WidgetObserver,
                                                 private gfx::AnimationDelegate {
 public:
  explicit ThemeFrameCrossFade(BrowserWidget& widget) : reveal_(this) {
    observation_.Observe(&widget);
  }
  ~ThemeFrameCrossFade() override { Clear(); }

  const std::optional<ui::ColorProviderKey>& previous_key() const {
    return previous_key_;
  }

  void SetThemeKey(ui::ColorProviderKey key) { previous_key_ = std::move(key); }

  bool UpdateCommittedPalette(const magican::theme::FramePalette* palette) {
    return std::exchange(committed_palette_, palette) != palette;
  }

  void CaptureAndFade(ui::Layer& parent,
                      const views::View& root,
                      views::View& frame,
                      views::View& top,
                      const gfx::Rect& bounds,
                      base::TimeDelta duration,
                      std::optional<gfx::Point> origin) {
    if (bounds.IsEmpty()) {
      Clear();
      return;
    }
    const bool blend_previous = layer_ && layer_->bounds() == bounds;
    if (blend_previous) {
      StopReveal();
    }
    SkBitmap bitmap;
    const float scale = parent.device_scale_factor();
    {
      ui::CanvasPainter painter(&bitmap, bounds.size(), scale,
                                SK_ColorTRANSPARENT, /*is_pixel_canvas=*/false);
      const ui::PaintContext context(
          painter.context(), ui::PaintContext::CLONE_WITHOUT_INVALIDATION);
      PaintSnapshotView(context, root, frame);
      PaintSnapshotLayers(context, root, frame);
      PaintSnapshotView(context, root, top);
      PaintSnapshotLayers(context, root, top);
      if (blend_previous) {
        // A fast second hover begins with the old snapshot composited over
        // the currently applied native artwork, as on the screen.
        ui::PaintRecorder recorder(context, bounds.size());
        if (origin_) {
          recorder.canvas()->Save();
          recorder.canvas()->ClipPath(RevealedCircle(), true,
                                      SkClipOp::kDifference);
          recorder.canvas()->DrawImageInt(image_, 0, 0);
          recorder.canvas()->Restore();
        } else {
          recorder.canvas()->DrawImageInt(
              image_, 0, 0, static_cast<uint8_t>((1.0 - progress_) * 255.0));
        }
      }
    }
    Clear();
    if (bitmap.drawsNothing()) {
      return;
    }
    bitmap.setImmutable();
    image_ = gfx::ImageSkia::CreateFromBitmap(bitmap, scale);
    layer_ = ui::Layer::Create(ui::LAYER_TEXTURED);
    layer_->set_delegate(this);
    layer_->SetName(kThemeFrameSnapshotLayer);
    layer_->SetFillsBoundsOpaquely(false);
    layer_->SetAcceptEvents(false);
    layer_->SetBounds(bounds);
    parent.Add(layer_.get());
    parent.StackAtTop(layer_.get());
    layer_->SchedulePaint(gfx::Rect(bounds.size()));

    origin_ = origin;
    progress_ = 0.0;
    reveal_.SetDuration(duration);
    reveal_.Start();
  }

  void Clear() {
    StopReveal();
    layer_.reset();
    origin_.reset();
    image_ = {};
  }

 private:
  void OnPaintLayer(const ui::PaintContext& context) override {
    ui::PaintRecorder recorder(context, layer_->size());
    if (origin_) {
      recorder.canvas()->ClipPath(RevealedCircle(), true, SkClipOp::kDifference);
      recorder.canvas()->DrawImageInt(image_, 0, 0);
    } else {
      recorder.canvas()->DrawImageInt(
          image_, 0, 0, static_cast<uint8_t>((1.0 - progress_) * 255.0));
    }
  }

  SkPath RevealedCircle() const {
    const float dx = std::max(std::abs(origin_->x()),
                              std::abs(layer_->bounds().width() - origin_->x()));
    const float dy = std::max(std::abs(origin_->y()),
                              std::abs(layer_->bounds().height() - origin_->y()));
    return SkPath::Circle(origin_->x(), origin_->y(),
                          static_cast<float>(std::hypot(dx, dy) * progress_));
  }

  void AnimationProgressed(const gfx::Animation*) override {
    progress_ = magican::motion::EaseSettle(reveal_.GetCurrentValue());
    if (layer_) {
      layer_->SchedulePaint(gfx::Rect(layer_->size()));
    }
  }

  void AnimationEnded(const gfx::Animation*) override {
    if (!stopping_) {
      Clear();
    }
  }

  void StopReveal() {
    base::AutoReset stopping(&stopping_, true);
    reveal_.Stop();
  }

  void OnDeviceScaleFactorChanged(float, float) override {}

  void OnWidgetBoundsChanged(views::Widget*, const gfx::Rect&) override {
    Clear();
  }

  void OnWidgetVisibilityChanged(views::Widget*, bool visible) override {
    if (!visible) {
      Clear();
    }
  }

  void OnWidgetDestroying(views::Widget*) override {
    observation_.Reset();
    Clear();
  }

  gfx::LinearAnimation reveal_;
  std::optional<gfx::Point> origin_;
  double progress_ = 0.0;
  bool stopping_ = false;
  std::optional<ui::ColorProviderKey> previous_key_;
  raw_ptr<const magican::theme::FramePalette> committed_palette_ = nullptr;
  gfx::ImageSkia image_;
  std::unique_ptr<ui::Layer> layer_;
  base::ScopedObservation<views::Widget, views::WidgetObserver> observation_{
      this};
};
#endif

////////////////////////////////////////////////////////////////////////////////
// BrowserWidget, public:

BrowserWidget::BrowserWidget(BrowserView* browser_view)
    : browser_native_widget_(nullptr),
      root_view_(nullptr),
      browser_frame_view_(nullptr),
      browser_view_(browser_view) {
  // Don't focus anything on creation, selecting a tab will set the focus.
  set_focus_on_creation(false);
  views::WidgetStationarityMonitor::GetInstance().TrackWidget(*this);
}

BrowserWidget::~BrowserWidget() {
  set_widget_closed();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  picker_preview_subscription_ = {};
#endif

  // Synchronously destroy owned Widgets, which are typically owned by the
  // BrowserWidget's NativeWidget, to mitigate the risk of dangling pointers to
  // Browser and related objects during destruction.
  views::Widget::ForEachOwnedWidget(GetNativeView(),
                                    [this](views::Widget* widget) {
                                      if (widget != this) {
                                        widget->CloseNow();
                                      }
                                    });

  // Invoke the pre-window-destruction lifecycle hook before the owned
  // BrowserView is destroyed.
  // Do this here and not in ~BrowserView() as BrowserWindowFeatures may attempt
  // to read state on the BrowserWidget as they undergo destruction, and
  // BrowserWidget state is destroyed at the end of this scope.
  browser_view_->browser()->GetFeatures().TearDownPreBrowserWindowDestruction();
}

void BrowserWidget::InitBrowserWidget() {
  browser_native_widget_ =
      BrowserNativeWidgetFactory::CreateBrowserNativeWidget(this,
                                                            browser_view_);
  views::Widget::InitParams params = browser_native_widget_->GetWidgetParams(
      views::Widget::InitParams::CLIENT_OWNS_WIDGET);
  params.name = "BrowserWidget";
  params.delegate = browser_view_;

  BrowserWindowInterface* browser = browser_view_->browser();
  if (browser->GetType() == BrowserWindowInterface::Type::TYPE_FLOATING) {
    params.z_order = ui::ZOrderLevel::kFloatingWindow;
    params.visible_on_all_workspaces = true;
#if !BUILDFLAG(IS_WIN)
    // This has the side-effect of keeping the pip window in the tab order.
    //
    // On all platforms, except for Windows, this doesn't change anything
    // visually. If this is set for the Windows platform, the UI will be
    // affected. Specifically, the title bar will not render correctly, see
    // https://crbug.com/40273014 for more details.
    params.remove_standard_frame = true;
#endif  // !BUILDFLAG(IS_WIN)

#if BUILDFLAG(IS_WIN)
    // Apply screen capture exclusion at initialization. Note that while this
    // uses Aura window properties, the underlying behavior is currently
    // Windows-only.
    if (base::FeatureList::IsEnabled(features::kExcludePipFromScreenCapture) &&
        content::desktop_capture::IsPipExcludedFromScreenCapture()) {
      params.init_properties_container.SetProperty(
          wm::kExcludeFromScreenCaptureKey, true);
    }
#endif
  }

#if BUILDFLAG(IS_LINUX)
  params.startup_id =
      BrowserInitState::From(browser)->create_params().startup_id;
#endif

#if BUILDFLAG(IS_OZONE)
  params.inhibit_keyboard_shortcuts =
      browser->GetType() == BrowserWindowInterface::Type::TYPE_APP ||
      browser->GetType() == BrowserWindowInterface::Type::TYPE_APP_POPUP;

  params.session_data =
      SessionServiceBrowserHelper::From(browser)->platform_session_data();
#endif

  if (browser_native_widget_->ShouldRestorePreviousBrowserWidgetState()) {
    if (browser->GetType() == BrowserWindowInterface::Type::TYPE_NORMAL ||
        browser->GetType() == BrowserWindowInterface::Type::TYPE_DEVTOOLS ||
        browser->GetType() == BrowserWindowInterface::Type::TYPE_APP) {
      // Typed panel/popup can only return a size once the widget has been
      // created.
      // DevTools counts as a popup, but DevToolsWindow::CreateDevToolsBrowser
      // ensures there is always a size available. Without this, the tools
      // launch on the wrong display and can have sizing issues when
      // repositioned to the saved bounds in Widget::SetInitialBounds.
      chrome::GetSavedWindowBoundsAndShowState(browser, &params.bounds,
                                               &params.show_state);

      params.workspace = BrowserInitState::From(browser)->initial_workspace();
      if (browser_native_widget_->ShouldUseInitialVisibleOnAllWorkspaces()) {
        params.visible_on_all_workspaces =
            BrowserInitState::From(browser)
                ->initial_visible_on_all_workspaces_state();
      }
      const base::CommandLine& parsed_command_line =
          *base::CommandLine::ForCurrentProcess();

      if (parsed_command_line.HasSwitch(switches::kWindowWorkspace)) {
        params.workspace =
            parsed_command_line.GetSwitchValueASCII(switches::kWindowWorkspace);
      }
    }
  }

  if (auto* const glass_frame_service = GlassFrameService::GetInstance()) {
    if (glass_frame_service->IsBrowserWindowEligible(
            browser_view_->browser())) {
      params.opacity = views::Widget::InitParams::WindowOpacity::kTranslucent;
    }
  }

  Init(std::move(params));

#if BUILDFLAG(IS_LINUX)
  SelectNativeTheme();
#else
  SetNativeTheme(ui::NativeTheme::GetInstanceForNativeUi());
#endif

  if (!browser_native_widget_->UsesNativeSystemMenu()) {
    CHECK(non_client_view(), base::NotFatalUntil::M162);
    non_client_view()->set_context_menu_controller(this);
  }
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (browser->GetType() == BrowserWindowInterface::Type::TYPE_NORMAL &&
      browser->GetProfile()->IsRegularProfile() &&
      !browser->GetProfile()->IsOffTheRecord() &&
      base::FeatureList::IsEnabled(chrome::features::kMagicanPhase3) &&
      base::FeatureList::IsEnabled(chrome::features::kMagicanThemePicker)) {
    theme_frame_fade_ = std::make_unique<ThemeFrameCrossFade>(*this);
    UpdateFrameTheme(/*allow_fade=*/false);
    picker_preview_subscription_ =
        magican::theme::ThemePickerSession::Observe(base::BindRepeating(
            &BrowserWidget::OnPickerPreviewChanged, base::Unretained(this)));
  }
#endif
}

BrowserFrameView* BrowserWidget::GetFrameView() const {
  return browser_frame_view_;
}

bool BrowserWidget::ShouldSaveWindowPlacement() const {
  return browser_native_widget_ &&
         browser_native_widget_->ShouldSaveWindowPlacement();
}

void BrowserWidget::GetWindowPlacement(
    gfx::Rect* bounds,
    ui::mojom::WindowShowState* show_state) const {
  if (browser_native_widget_) {
    browser_native_widget_->GetWindowPlacement(bounds, show_state);
  }
}

content::KeyboardEventProcessingResult BrowserWidget::PreHandleKeyboardEvent(
    const input::NativeWebKeyboardEvent& event) {
  return browser_native_widget_
             ? browser_native_widget_->PreHandleKeyboardEvent(event)
             : content::KeyboardEventProcessingResult::NOT_HANDLED;
}

bool BrowserWidget::HandleKeyboardEvent(
    const input::NativeWebKeyboardEvent& event) {
  return browser_native_widget_ &&
         browser_native_widget_->HandleKeyboardEvent(event);
}

void BrowserWidget::UserChangedTheme(BrowserThemeChangeType theme_change_type) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  UpdateFrameTheme(theme_change_type == BrowserThemeChangeType::kBrowserTheme);
#endif
  if (base::FeatureList::IsEnabled(features::kThemeChangeOptimization)) {
    ResetLastColorProviderKey();
  }

  // kWebAppTheme is triggered by web apps and will only change colors, not the
  // frame type; just refresh the theme on all views in the browser window.
  if (theme_change_type == BrowserThemeChangeType::kWebAppTheme) {
    ThemeChanged();
    return;
  }

  // RegenerateFrameOnThemeChange() may or may not result in an implicit call to
  // ThemeChanged(), regardless of whether the frame was regenerated or not.
  // Ensure that ThemeChanged() is called for this Widget if no implicit call
  // occurred.
  // TODO(crbug.com/40280130): The entire theme propagation system needs to be
  // moved to scheduling theme changes rather than synchronously demanding a
  // ThemeChange() event take place. This will reduce a ton of churn resulting
  // from independent clients increasingly issuing theme change requests.
  ThemeChangedObserver theme_changed_observer(this);
  RegenerateFrameOnThemeChange(theme_change_type);

  if (theme_change_type == BrowserThemeChangeType::kBrowserTheme) {
    // When the browser theme changes, the NativeTheme may also change.
    SelectNativeTheme();

    if (!base::FeatureList::IsEnabled(features::kThemeChangeOptimization)) {
      // Browser theme changes are directly observed by the BrowserWidget.
      // However the other Widgets in the frame's hierarchy may inherit this new
      // theme information in their ColorProviderKeys and thus should also be
      // forwarded theme change notifications.
      Widget::Widgets widgets = GetAllOwnedWidgets(GetNativeView());
      for (Widget* widget : widgets) {
        widget->ThemeChanged();
      }
    }
  }

  if (!theme_changed_observer.theme_changed()) {
    ThemeChanged();
  }
}

///////////////////////////////////////////////////////////////////////////////
// BrowserWidget, views::Widget overrides:

views::internal::RootView* BrowserWidget::CreateRootView() {
  root_view_ = new BrowserRootView(browser_view_, this);
  return root_view_;
}

std::unique_ptr<views::FrameView> BrowserWidget::CreateFrameView() {
  auto browser_frame_view = chrome::CreateBrowserFrameView(this, browser_view_);
  browser_frame_view_ = browser_frame_view.get();
  return browser_frame_view;
}

bool BrowserWidget::GetAccelerator(int command_id,
                                   ui::Accelerator* accelerator) const {
  return browser_view_->GetAccelerator(command_id, accelerator);
}

const ui::ThemeProvider* BrowserWidget::GetThemeProvider() const {
  // If there is a user color override (e.g., Focus Mode is active),
  // fallback to the un-themed baseline provider so custom extension
  // theme images are suppressed.
  if (user_color_override().has_value()) {
    Profile* profile = browser_view_->browser()->GetProfile();
    return &ThemeServiceFactory::GetForProfile(profile)
                ->GetDefaultThemeProvider();
  }
  return GetBaseThemeProvider();
}

const ui::ThemeProvider* BrowserWidget::GetBaseThemeProvider() const {
  BrowserWindowInterface* browser = browser_view_->browser();
  auto* app_controller = web_app::AppBrowserController::From(browser);
  // Ignore the system theme for web apps with window-controls-overlay as the
  // display_override so the web contents can blend with the overlay by using
  // the developer-provided theme color for a better experience. Context:
  // https://crbug.com/40771982.
  if (app_controller && (!IsUsingLinuxSystemTheme(browser->GetProfile()) ||
                         app_controller->AppUsesWindowControlsOverlay())) {
    return app_controller->GetThemeProvider();
  }
  return &ThemeService::GetThemeProviderForProfile(browser->GetProfile());
}

ui::ColorProviderKey::ThemeInitializerSupplier* BrowserWidget::GetCustomTheme()
    const {
  // Do not return any custom theme if this is an incognito browser, an
  // enterprise isolated mode browser, or if there is a user color override
  // (e.g. Focus Mode).
  if (IsIncognitoBrowser() || IsEnterpriseIsolatedModeBrowser() ||
      user_color_override().has_value()) {
    return nullptr;
  }

  BrowserWindowInterface* browser = browser_view_->browser();
  auto* app_controller = web_app::AppBrowserController::From(browser);
  // Ignore the system theme for web apps with window-controls-overlay as the
  // display_override so the web contents can blend with the overlay by using
  // the developer-provided theme color for a better experience. Context:
  // https://crbug.com/40771982.
  if (app_controller && (!IsUsingLinuxSystemTheme(browser->GetProfile()) ||
                         app_controller->AppUsesWindowControlsOverlay())) {
    return app_controller->GetThemeSupplier();
  }
  auto* theme_service =
      ThemeServiceFactory::GetForProfile(browser->GetProfile());
  // Apps, focus mode, incognito and isolated already returned. A normal
  // window paints the baked frame while that supplier is active.
  auto* paint_theme = theme_service->GetPaintThemeSupplier();
  if (theme_service->UsingDeviceTheme() &&
      paint_theme == theme_service->GetThemeSupplier()) {
    return nullptr;
  }
  return paint_theme;
}

void BrowserWidget::OnNativeWidgetWorkspaceChanged() {
  chrome::SaveWindowWorkspace(browser_view_->browser(), GetWorkspace());
  chrome::SaveWindowVisibleOnAllWorkspaces(browser_view_->browser(),
                                           IsVisibleOnAllWorkspaces());
  Widget::OnNativeWidgetWorkspaceChanged();
}

void BrowserWidget::OnNativeWidgetDestroyed() {
  browser_native_widget_ = nullptr;
  BrowserWindowInterface* const browser = browser_view_->browser();

  // Current expectations are that the Browser is destroyed synchronously when
  // its NativeWidget is destroyed. Prepare Browser and request synchronous
  // destruction here.
  // TODO(crbug.com/413168662): Once clients have been migrated away from
  // closing Browsers via their NativeWidgets explore removing this completely.
  UnloadController::From(browser)->set_force_skip_warning_user_on_close(true);
  UnloadController::From(browser)->OnWindowClosing();
  Widget::OnNativeWidgetDestroyed();
  BrowserManagerService::SynchronouslyDestroyBrowser(browser);
}

void BrowserWidget::ShowContextMenuForViewImpl(
    views::View* source,
    const gfx::Point& p,
    ui::mojom::MenuSourceType source_type) {
  if (IsRunningInForcedAppMode()) {
    return;
  }

  // Do not show context menu for Document picture-in-picture browser. Context:
  // http://b/274862709.
  if (browser_view_->browser()->GetType() ==
      BrowserWindowInterface::Type::TYPE_FLOATING) {
    return;
  }

  // Don't show a menu if a tab drag is active. https://crbug.com/41490687
  if (tab_drag_kind_ != TabDragKind::kNone) {
    return;
  }

  // Only show context menu if point is in unobscured parts of browser, i.e.
  // if NonClientHitTest returns :
  // - HTCAPTION: in title bar or unobscured part of tabstrip
  // - HTNOWHERE: as the name implies.
  gfx::Point point_in_view_coords(p);
  views::View::ConvertPointFromScreen(non_client_view(), &point_in_view_coords);
  int hit_test = non_client_view()->NonClientHitTest(point_in_view_coords);
  if (source_type == ui::mojom::MenuSourceType::kKeyboard ||
      hit_test == HTCAPTION || hit_test == HTNOWHERE) {
    menu_runner_ = std::make_unique<views::MenuRunner>(
        GetSystemMenuModel(),
        views::MenuRunner::HAS_MNEMONICS | views::MenuRunner::CONTEXT_MENU,
        base::BindRepeating(&BrowserWidget::OnMenuClosed,
                            base::Unretained(this)));
    menu_runner_->RunMenuAt(source->GetWidget(), nullptr,
                            gfx::Rect(p, gfx::Size(0, 0)),
                            views::MenuAnchorPosition::kTopLeft, source_type);
    base::RecordAction(base::UserMetricsAction("SystemContextMenu_Opened"));
  }
}

bool BrowserWidget::IsMenuRunnerRunningForTesting() const {
  return menu_runner_ ? menu_runner_->IsRunning() : false;
}

ui::MenuModel* BrowserWidget::GetSystemMenuModel() {
  // TODO(b/271137301): Refactor this class to remove chromeos specific code to
  // subclasses.
  if (!menu_model_builder_.get()) {
    menu_model_builder_ = std::make_unique<SystemMenuModelBuilder>(
        browser_view_, browser_view_->browser());
  }
  menu_model_builder_->Init();
  return menu_model_builder_->menu_model();
}

void BrowserWidget::SetTabDragKind(TabDragKind tab_drag_kind) {
  if (tab_drag_kind_ == tab_drag_kind) {
    return;
  }

  if (browser_native_widget_) {
    browser_native_widget_->TabDraggingKindChanged(tab_drag_kind);
  }

  bool was_dragging_any = tab_drag_kind_ != TabDragKind::kNone;
  bool is_dragging_any = tab_drag_kind != TabDragKind::kNone;
  if (was_dragging_any != is_dragging_any) {
    browser_view_->TabDraggingStatusChanged(is_dragging_any);
  }

  tab_drag_kind_ = tab_drag_kind;
}

void BrowserWidget::OnNativeThemeUpdated(ui::NativeTheme* observed_theme) {
  UserChangedTheme(BrowserThemeChangeType::kNativeTheme);
}

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
const ui::ColorProvider* BrowserWidget::GetColorProvider() const {
  if (snapshot_color_key_) {
    return ui::ColorProviderManager::Get().GetColorProviderFor(
        *snapshot_color_key_);
  }
  if (!frame_preview_palette_) {
    return Widget::GetColorProvider();
  }
  return ui::ColorProviderManager::Get().GetColorProviderFor(
      GetColorProviderKeyForPalette(frame_preview_palette_));
}

const magican::theme::FramePalette* BrowserWidget::GetThemePreviewPalette()
    const {
  const auto* picker = magican::theme::ThemePickerSession::Get(
      browser_view_->browser()->GetUnownedUserDataHost());
  // SaveAppearance's regular theme notification already applies the commit.
  // Treat it as the end of this window's preview before notifying the tabs.
  return picker && !picker->is_applying() ? picker->palette() : nullptr;
}

ui::ColorProviderKey BrowserWidget::GetColorProviderKeyForPalette(
    const magican::theme::FramePalette* palette) const {
  auto key = GetColorProviderKey();
  if (palette) {
    // The steady UI provider can preview the palette. Blink's renderer map
    // continues to use the committed color key.
    auto* service = ThemeServiceFactory::GetForProfile(
        browser_view_->browser()->GetProfile());
    key.custom_theme = service->GetMagicanPreviewSupplier(*palette);
    if (!color_mode_override().has_value() &&
        key.contrast_mode == ui::ColorProviderKey::ContrastMode::kNormal &&
        key.forced_colors == ui::ColorProviderKey::ForcedColors::kNone) {
      key.color_mode = palette->mode == magican::theme::FrameMode::kDark
                           ? ui::ColorProviderKey::ColorMode::kDark
                           : ui::ColorProviderKey::ColorMode::kLight;
    }
  }
  return key;
}

void BrowserWidget::UpdateFrameTheme(bool allow_fade) {
  if (!theme_frame_fade_ || IsClosed()) {
    return;
  }
  const auto* preview = GetThemePreviewPalette();
  const auto* picker = magican::theme::ThemePickerSession::Get(
      browser_view_->browser()->GetUnownedUserDataHost());
  const bool picker_change = preview || (picker && picker->is_applying());
  auto key = GetColorProviderKeyForPalette(preview);
  const auto* prefs = browser_view_->browser()->GetProfile()->GetPrefs();
  const bool committed_changed = theme_frame_fade_->UpdateCommittedPalette(
      magican::theme::FindFramePalette(
          prefs->GetString(magican::theme::kThemeIdPref)));
  const auto* motion_pref =
      prefs->FindPreference(magican::theme::kThemeMotionPref);
  const auto level = magican::motion::ResolveSavedLevel(
      prefs->GetString(magican::theme::kThemeMotionPref),
      !motion_pref || motion_pref->IsDefaultValue());
  const auto& old_key = theme_frame_fade_->previous_key();
  auto* frame = GetFrameView();
  auto* top = browser_view_->top_container();
  auto* contents = browser_view_->contents_container();
  auto* parent = GetLayer();
  const bool should_fade =
      allow_fade && (preview != frame_preview_palette_ || committed_changed) &&
      old_key && *old_key != key && IsVisible() && frame && top &&
      frame->GetWidget() == this && top->GetWidget() == this &&
      top->IsDrawn() && contents && parent && parent->GetCompositor() &&
      root_view_ && level != magican::motion::Level::kStill &&
      key.contrast_mode == ui::ColorProviderKey::ContrastMode::kNormal &&
      key.forced_colors == ui::ColorProviderKey::ForcedColors::kNone;
  if (should_fade) {
    const auto duration = magican::motion::DurationFor(
        level, picker_change ? (level == magican::motion::Level::kCalm
                              ? magican::motion::kDurBase
                              : magican::motion::kDurSlow)
                       : (level == magican::motion::Level::kCalm
                              ? magican::motion::kDurPress
                              : magican::motion::kDurQuick +
                                    magican::motion::kStagger / 2));
    if (duration.is_positive()) {
      const auto top_bounds = top->ConvertRectToWidget(top->GetLocalBounds());
      const auto contents_bounds =
          contents->ConvertRectToWidget(contents->GetLocalBounds());
      // Capture only native chrome above the page, even when the top controls
      // overlap the client area. The page itself handles its own transition.
      auto bounds = root_view_->GetLocalBounds();
      bounds.set_height(
          std::max(0, std::min({bounds.height(), top_bounds.bottom(),
                                contents_bounds.y()})));
      base::AutoReset color_key(&snapshot_color_key_, &*old_key);
      std::optional<gfx::Point> origin;
      if (picker_change && browser_view_->toolbar()) {
        if (auto* button = browser_view_->toolbar()->theme_picker_button();
            button && button->IsDrawn()) {
          auto point = button->GetBoundsInScreen().CenterPoint();
          views::View::ConvertPointFromScreen(root_view_, &point);
          point.Offset(-bounds.x(), -bounds.y());
          origin = point;
        }
      }
      theme_frame_fade_->CaptureAndFade(*parent, *root_view_, *frame, *top,
                                        bounds, duration, origin);
    } else {
      theme_frame_fade_->Clear();
    }
  } else if (!(allow_fade && picker && picker->is_applying() && old_key &&
               *old_key == key && IsVisible() &&
               level != magican::motion::Level::kStill &&
               key.contrast_mode == ui::ColorProviderKey::ContrastMode::kNormal &&
               key.forced_colors == ui::ColorProviderKey::ForcedColors::kNone)) {
    // Committing an already-previewed palette must not cut short its reveal.
    theme_frame_fade_->Clear();
  }
  frame_preview_palette_ = preview;
  theme_frame_fade_->SetThemeKey(std::move(key));
  // Capture used Views' paint caches for the old theme. Invalidate the
  // visible chrome once so its next paint uses the newly applied palette.
  if (frame) {
    frame->SchedulePaint();
  }
  if (top) {
    top->SchedulePaint();
  }
}

void BrowserWidget::OnPickerPreviewChanged() {
  if (IsClosed() || frame_preview_palette_ == GetThemePreviewPalette()) {
    return;
  }
  TRACE_EVENT("ui", "ThemePreview.UpdateNativeFrame");
  UpdateFrameTheme(/*allow_fade=*/true);
  ResetLastColorProviderKey();
  ThemeChanged();
}
#endif

ui::ColorProviderKey BrowserWidget::GetColorProviderKey() const {
  auto key = Widget::GetColorProviderKey();

  Profile* profile = browser_view_->browser()->GetProfile();
  const auto* theme_service = ThemeServiceFactory::GetForProfile(profile);
  CHECK(theme_service);

  // Only a window painting the baked supplier takes the row's color mode.
  // Web apps, overlay apps and tab-group focus keep the user's.
  auto* const custom_theme = GetCustomTheme();
  const bool paints_magican_frame =
      custom_theme && custom_theme == theme_service->GetPaintThemeSupplier();
  key = theme_service->GetColorProviderKey(key, profile, paints_magican_frame);
  key.custom_theme = custom_theme;

  // Re-apply Widget overrides because GetColorProviderKey might have
  // overwritten them.
  if (color_mode_override().has_value()) {
    key.color_mode = color_mode_override().value();
  }
  if (user_color_override().has_value()) {
    key.user_color = user_color_override().value();
    key.user_color_source = ui::ColorProviderKey::UserColorSource::kAccent;
  }

  // Apply BrowserWidget overrides:
  if (auto* app_controller =
          web_app::AppBrowserController::From(browser_view_->browser())) {
    key.app_controller = app_controller;
    key.app_background_color = app_controller->GetBackgroundColor();
  }

#if BUILDFLAG(IS_CHROMEOS)
  // ChromeOS SystemWebApps use the OS theme all the time.
  if (web_app::GetSystemWebAppType(browser_view_->browser()).has_value()) {
    return key;
  }
#endif  // BUILDFLAG(IS_CHROMEOS)

  // frame_type.
  const bool use_custom_frame =
      browser_native_widget_ && browser_native_widget_->UseCustomFrame();
  key.frame_type = use_custom_frame ? ui::ColorProviderKey::FrameType::kChromium
                                    : ui::ColorProviderKey::FrameType::kNative;
#if BUILDFLAG(IS_WIN)
  if (theme_service->UsingDeviceTheme() && use_custom_frame) {
    key.frame_style = ui::ColorProviderKey::FrameStyle::kSystem;
  }
#endif

  return key;
}

void BrowserWidget::OnMenuClosed() {
  menu_runner_.reset();
}

void BrowserWidget::SelectNativeTheme() {
#if BUILDFLAG(IS_LINUX)
  // Use the regular NativeTheme instance if running incognito mode or
  // enterprise isolated mode, regardless of system theme (gtk, qt etc).
  ui::NativeTheme* native_theme = ui::NativeTheme::GetInstanceForNativeUi();
  if (IsIncognitoBrowser() || IsEnterpriseIsolatedModeBrowser()) {
    SetNativeTheme(native_theme);
    return;
  }

  // Ignore the system theme for web apps with window-controls-overlay as the
  // display_override so the web contents can blend with the overlay by using
  // the developer-provided theme color for a better experience. Context:
  // https://crbug.com/40771982.
  const auto* linux_ui_theme =
      ui::LinuxUiTheme::GetForWindow(GetNativeWindow());
  SetNativeTheme(linux_ui_theme &&
                         !browser_view_->AppUsesWindowControlsOverlay()
                     ? linux_ui_theme->GetNativeTheme()
                     : native_theme);
#endif
}

void BrowserWidget::OnTouchUiChanged() {
  client_view()->InvalidateLayout();

  // For standard browser frame, if we do not invalidate the FrameView
  // the client window bounds will not be properly updated which could cause
  // visual artifacts. See crbug.com/40112464 for details.
  if (non_client_view()->frame_view()) {
    // Note that invalidating a view invalidates all of its ancestors, so it is
    // not necessary to also invalidate the NonClientView or RootView here.
    non_client_view()->frame_view()->InvalidateLayout();
  } else {
    non_client_view()->InvalidateLayout();
  }
  GetRootView()->InvalidateLayout();
}

bool BrowserWidget::RegenerateFrameOnThemeChange(
    BrowserThemeChangeType theme_change_type) {
  bool need_regenerate = false;
#if BUILDFLAG(IS_LINUX)
  // System and user theme changes can both change frame buttons, so the frame
  // always needs to be regenerated on Linux.
  need_regenerate = true;
#elif BUILDFLAG(IS_WIN)
  need_regenerate |=
      (theme_change_type == BrowserThemeChangeType::kBrowserTheme) &&
      !IsFullscreen();
#else
  need_regenerate |= theme_change_type == BrowserThemeChangeType::kBrowserTheme;
#endif

  if (need_regenerate) {
    // This is a heavyweight theme change that requires regenerating the frame
    // as well as repainting the browser window.
    // Calling FrameTypeChanged() may or may not result in an implicit call to
    // ThemeChanged().
    FrameTypeChanged();
    return true;
  }

  return false;
}

bool BrowserWidget::IsIncognitoBrowser() const {
  return browser_view_->browser()->GetProfile()->IsIncognitoProfile();
}

bool BrowserWidget::IsEnterpriseIsolatedModeBrowser() const {
  return browser_view_->browser()
      ->GetProfile()
      ->IsEnterpriseIsolatedModeProfile();
}
