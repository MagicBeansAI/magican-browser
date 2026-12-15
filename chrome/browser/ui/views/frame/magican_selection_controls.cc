// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/magican_selection_controls.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_writer.h"
#include "base/location.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/values.h"
#include "build/build_config.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/magican/browser_ui/browser_ui.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/everyday_magic/em_profile_service.h"
#include "chrome/browser/magican/menus/menu_actions.h"
#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/startup/workspace_session.h"
#endif
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/common/chrome_isolated_world_ids.h"
#include "chrome/common/magican_ui_origin.h"
#include "components/prefs/pref_service.h"
#include "components/sessions/content/session_tab_helper.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/web_contents.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/color/color_id.h"
#include "ui/color/color_provider.h"
#include "ui/events/event.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/views/background.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/webview/web_contents_set_background_color.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/event_monitor.h"
#include "ui/views/layout/box_layout_view.h"
#include "ui/views/widget/widget.h"

namespace magican::em {
namespace {

constexpr auto kNoticeDelay = base::Seconds(1);
constexpr auto kShimmerDuration = base::Milliseconds(900);
constexpr auto kLineStagger = base::Milliseconds(60);
constexpr auto kPendingTimeout = base::Seconds(40);
constexpr auto kEmptyDuration = base::Milliseconds(2400);
constexpr int kChipWidth = 388;
constexpr int kChipHeight = 174;

class SelectionShimmer : public views::View {
 public:
  SelectionShimmer(std::vector<gfx::Rect> lines, bool calm)
      : lines_(std::move(lines)), calm_(calm), start_(base::TimeTicks::Now()) {
    timer_.Start(FROM_HERE, base::Milliseconds(16), this,
                 &SelectionShimmer::Tick);
  }

  void OnPaint(gfx::Canvas* canvas) override {
    auto elapsed = base::TimeTicks::Now() - start_;
    const auto accent = GetColorProvider()->GetColor(ui::kColorAccent);
    for (auto rect : lines_) {
      const double phase = elapsed / kShimmerDuration;
      elapsed -= kLineStagger;
      if (phase < 0 || phase >= 1) {
        continue;
      }
      gfx::RectF paint(rect);
      if (!calm_) {
        const float width = paint.width();
        paint.set_x(paint.x() + (phase * 1.45 - 0.45) * width);
        paint.set_width(width * 0.45);
        paint.Intersect(gfx::RectF(rect));
      }
      cc::PaintFlags flags;
      flags.setAntiAlias(true);
      flags.setColor(SkColorSetA(
          accent, static_cast<uint8_t>(52 * (1.0 - 2 * std::abs(phase - 0.5)))));
      canvas->DrawRoundRect(paint, 3, flags);
    }
  }

 private:
  void Tick() { SchedulePaint(); }

  const std::vector<gfx::Rect> lines_;
  const bool calm_;
  const base::TimeTicks start_;
  base::RepeatingTimer timer_;
};

std::unique_ptr<views::Widget> CreatePopup(views::Widget& owner,
                                           const gfx::Rect& bounds,
                                           bool accepts_input) {
  views::Widget::InitParams params(
      views::Widget::InitParams::CLIENT_OWNS_WIDGET,
      views::Widget::InitParams::TYPE_POPUP);
  params.name = "MagicanSelection";
  params.parent = owner.GetNativeView();
  params.bounds = bounds;
  params.activatable = views::Widget::InitParams::Activatable::kNo;
  params.opacity = views::Widget::InitParams::WindowOpacity::kTranslucent;
  params.shadow_type = views::Widget::InitParams::ShadowType::kNone;
  params.accept_events = accepts_input;
  auto widget = std::make_unique<views::Widget>();
  widget->Init(std::move(params));
  return widget;
}

}  // namespace

MagicanSelectionControls::MagicanSelectionControls(BrowserView& browser_view)
    : browser_view_(browser_view) {
  if (auto* service = EmProfileService::Get(browser_view.GetProfile())) {
    subscription_ = service->AddSelectionListener(base::BindRepeating(
        &MagicanSelectionControls::OnSelection, weak_factory_.GetWeakPtr()));
    capture_subscription_ = service->AddListener(base::BindRepeating(
        &MagicanSelectionControls::OnCaptureStateChanged,
        weak_factory_.GetWeakPtr()));
  }
}

MagicanSelectionControls::~MagicanSelectionControls() {
  subscription_ = {};
  capture_subscription_ = {};
  Dismiss();
}

void MagicanSelectionControls::OnSelection(content::WeakDocumentPtr document,
                                           const SelectionResult& result) {
  if (result.stage == SelectionStage::kRetired && result.moment_id == moment_) {
    Dismiss();
    return;
  }
  if (result.stage == SelectionStage::kSelected) {
    auto* frame = document.AsRenderFrameHostIfValid();
    if (frame && content::WebContents::FromRenderFrameHost(frame) ==
                     browser_view_->GetActiveWebContents()) {
      Show(*frame, result.moment_id);
      if (!menu_) {
        document_ = std::move(document);
        moment_ = result.moment_id;
        // Selection text and selection bounds arrive on separate paths.
        base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
            FROM_HERE,
            base::BindOnce(
                [](base::WeakPtr<MagicanSelectionControls> controls,
                   const std::string& moment) {
                  if (!controls || controls->moment_ != moment) {
                    return;
                  }
                  auto* frame = controls->document_.AsRenderFrameHostIfValid();
                  if (frame &&
                      content::WebContents::FromRenderFrameHost(frame) ==
                          controls->browser_view_->GetActiveWebContents()) {
                    controls->Show(*frame, moment);
                  }
                },
                weak_factory_.GetWeakPtr(), moment_),
            base::Milliseconds(32));
      }
    }
    return;
  }
  if (result.moment_id != moment_ || !menu_ ||
      document.AsRenderFrameHostIfValid() != CurrentFrame()) {
    return;
  }
  switch (result.stage) {
    case SelectionStage::kQueued: {
      line_rects_ = result.line_rects;
      auto* service = EmProfileService::Get(browser_view_->GetProfile());
      auto* frame = CurrentFrame();
      if (service && frame) {
        loudness_ = service->selection_loudness();
        result_reserved_ = loudness_ != Loudness::kQuiet &&
                           !ResultBounds(*frame).IsEmpty();
        if (result_reserved_) {
          service->SetSelectionPresented(moment_, true);
        }
      }
      shimmer_timer_.Start(
          FROM_HERE,
          std::max(base::TimeDelta(),
                   selected_at_ + kNoticeDelay - base::TimeTicks::Now()),
          base::BindOnce(&MagicanSelectionControls::ShowShimmer,
                         weak_factory_.GetWeakPtr()));
      pending_timer_.Start(FROM_HERE, kPendingTimeout,
                           base::BindOnce(&MagicanSelectionControls::OnPendingTimeout,
                                          weak_factory_.GetWeakPtr()));
      break;
    }
    case SelectionStage::kJudging:
      candidates_ = result.candidate_count;
      break;
    case SelectionStage::kRanked:
      candidates_ = result.candidate_count;
      picked_ = result.picked_count;
      break;
    case SelectionStage::kWaitingForConsent:
      hold_ = true;
      break;
    case SelectionStage::kEmpty:
      hold_ = false;
      empty_ = true;
      pending_timer_.Stop();
      break;
    case SelectionStage::kOffer:
      hold_ = false;
      if (result.offer && result.offer->card &&
          result.offer->placement == SelectionPlacement::kChip) {
        offers_.push_back(*result.offer);
        pending_timer_.Stop();
      }
      break;
    case SelectionStage::kSelected:
    case SelectionStage::kRetired:
      return;
  }
  ShowResult();
}

void MagicanSelectionControls::Show(content::RenderFrameHost& frame,
                                    std::string moment) {
  Dismiss();
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  auto* window = browser_view_->GetWidget();
  auto* view = frame.GetView();
  if (!window || !window->IsActive() || !contents || !view ||
      &frame != contents->GetPrimaryMainFrame() || !frame.IsActive() ||
      contents->GetVisibility() != content::Visibility::VISIBLE ||
      NoAiTab(contents) || HasNoAiSiteRule(contents)) {
    return;
  }
  const auto selection = contents->GetTextSelectionBounds(&frame);
  const gfx::Rect viewport = view->GetViewBounds();
  if (!selection || selection->IsEmpty() || !viewport.Intersects(*selection)) {
    return;
  }
  auto row = std::make_unique<views::BoxLayoutView>();
  row->SetInsideBorderInsets(gfx::Insets::VH(2, 4));
  row->SetBetweenChildSpacing(4);
  row->SetBackground(
      views::CreateRoundedRectBackground(ui::kColorMenuBackground, 10));
  row->AddChildView(std::make_unique<views::LabelButton>(
      base::BindRepeating(&MagicanSelectionControls::PostAction,
                          weak_factory_.GetWeakPtr(), false),
      u"Ask"));
  row->AddChildView(std::make_unique<views::LabelButton>(
      base::BindRepeating(&MagicanSelectionControls::PostAction,
                          weak_factory_.GetWeakPtr(), true),
      u"Save"));

  const auto size = row->GetPreferredSize();
  if (size.width() > viewport.width() || size.height() > viewport.height()) {
    return;
  }
  const int above = selection->y() - size.height() - 4;
  gfx::Rect bounds({selection->x(), above < viewport.y()
                                        ? selection->bottom() + 4 : above},
                   size);
  bounds.AdjustToFit(viewport);

  document_ = frame.GetWeakDocumentPtr();
  selection_bounds_ = *selection;
  moment_ = std::move(moment);
  selected_at_ = base::TimeTicks::Now();
  menu_ = CreatePopup(*window, bounds, /*accepts_input=*/true);
  menu_->SetContentsView(std::move(row));
  menu_->ShowInactive();
  bounds_subscription_ = contents->RegisterFocusSelectionBoundsChanged(
      base::BindRepeating(&MagicanSelectionControls::OnSelectionBoundsChanged,
                          weak_factory_.GetWeakPtr()));
  monitor_ = views::EventMonitor::CreateApplicationMonitor(
      this, window->GetNativeWindow(),
      {ui::EventType::kMousePressed, ui::EventType::kKeyPressed});
}

void MagicanSelectionControls::OnSelectionBoundsChanged(
    content::RenderWidgetHostView* view) {
  auto* frame = document_.AsRenderFrameHostIfValid();
  if (frame && frame->GetView() == view && !CurrentFrame()) {
    Dismiss();
  }
}

void MagicanSelectionControls::ShowShimmer() {
  auto* frame = CurrentFrame();
  auto* service = EmProfileService::Get(browser_view_->GetProfile());
  if (frame && service && service->SettingsReadInFlight()) {
    notice_ready_ = true;
    return;
  }
  if (!frame || !frame->GetView() || !service || !service->CaptureEnabled()) {
    ReleaseResult();
    return;
  }
  auto* owner = browser_view_->GetWidget();
  const gfx::Rect viewport = frame->GetView()->GetViewBounds();
  std::vector<gfx::Rect> lines;
  gfx::Rect area;
  for (auto line : line_rects_) {
    line.Intersect(gfx::Rect(viewport.size()));
    if (!line.IsEmpty()) {
      line.Offset(viewport.OffsetFromOrigin());
      area.Union(line);
      lines.push_back(line);
    }
  }
  const PrefService* prefs = browser_view_->GetProfile()->GetPrefs();
  const magican::motion::Level motion_level =
      magican::motion::MotionLevelFor(prefs);
  if (owner && !area.IsEmpty() &&
      motion_level != magican::motion::Level::kStill) {
    for (auto& line : lines) {
      line.Offset(-area.OffsetFromOrigin());
    }
    const auto duration = kShimmerDuration + kLineStagger * (lines.size() - 1);
    shimmer_ = CreatePopup(*owner, area, /*accepts_input=*/false);
    shimmer_->SetContentsView(
        std::make_unique<SelectionShimmer>(
            std::move(lines),
            motion_level == magican::motion::Level::kCalm));
    shimmer_->ShowInactive();
    shimmer_hide_timer_.Start(
        FROM_HERE, duration,
        base::BindOnce([](base::WeakPtr<MagicanSelectionControls> controls) {
          if (controls) {
            controls->shimmer_.reset();
          }
        }, weak_factory_.GetWeakPtr()));
  }
  notice_ready_ = true;
  ShowResult();
}

void MagicanSelectionControls::OnPendingTimeout() {
  hold_ = false;
  empty_ = true;
  ShowResult();
}

void MagicanSelectionControls::ShowResult() {
  if (!notice_ready_ || offer_open_ || loudness_ == Loudness::kQuiet ||
      (!empty_ && !hold_ && offers_.empty())) {
    return;
  }
  auto* frame = CurrentFrame();
  auto* owner = browser_view_->GetWidget();
  auto* service = EmProfileService::Get(browser_view_->GetProfile());
  if (!frame || !frame->GetView() || !owner || !service ||
      !service->CaptureEnabled()) {
    return;
  }
  if (!chip_) {
    gfx::Rect bounds = ResultBounds(*frame);
    if (bounds.IsEmpty()) {
      ReleaseResult();
      return;
    }
    chip_ = CreatePopup(*owner, bounds, /*accepts_input=*/true);
    auto view = std::make_unique<views::WebView>(browser_view_->GetProfile());
    const GURL url = GURL(chrome::kPackagedMagicanUiOrigin)
                         .Resolve(browser_ui::kEverydayMagicSelectionPath);
    auto* chip_contents = view->GetWebContents(url);
    browser_ui::MarkEverydayMagicSelection(*chip_contents);
#if BUILDFLAG(IS_MAC)
    startup::RegisterWorkspaceHostedView(*chip_contents,
                                         *browser_view_->browser());
#endif
    views::WebContentsSetBackgroundColor::CreateForWebContentsWithColor(
        chip_contents, SK_ColorTRANSPARENT);
    Observe(chip_contents);
    chip_->SetContentsView(std::move(view))->LoadInitialURL(url);
  }
  service->SetSelectionPresented(moment_, true);
  result_reserved_ = true;
  PushResult();
}

gfx::Rect MagicanSelectionControls::ResultBounds(
    content::RenderFrameHost& frame) const {
  auto* view = frame.GetView();
  if (!view || !menu_) {
    return {};
  }
  const gfx::Rect viewport = view->GetViewBounds();
  if (viewport.width() < kChipWidth || viewport.height() < kChipHeight) {
    return {};
  }
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  const gfx::Point end = contents->GetFocusSelectionBounds(&frame)
                             .value_or(selection_bounds_).bottom_right();
  gfx::Rect bounds(end.x() - 20, end.y() + 6, kChipWidth, kChipHeight);
  if (bounds.right() > viewport.right()) {
    bounds.set_x(end.x() - kChipWidth + 20);
  }
  bounds.AdjustToFit(viewport);
  return bounds.Intersects(menu_->GetWindowBoundsInScreen()) ? gfx::Rect()
                                                             : bounds;
}

void MagicanSelectionControls::PushResult() {
  auto* contents = web_contents();
  const auto* service = EmProfileService::Get(browser_view_->GetProfile());
  const auto scope = service ? service->SelectionScopeKey() : std::nullopt;
  if (!scope || !contents ||
      !browser_ui::IsEverydayMagicSelectionDocument(*contents)) {
    return;
  }
  base::ListValue lines;
  for (const auto& offer : offers_) {
    auto line = base::DictValue()
                    .Set("id", offer.id)
                    .Set("family", offer.family)
                    .Set("line", offer.line)
                    .Set("score", offer.score)
                    .Set("rare", offer.rare)
                    .Set("threadId", offer.thread_id)
                    .Set("savedContext", offer.saved_context)
                    .Set("connectionExtra", offer.connection_extra)
                    .Set("privateOffer", offer.private_offer);
    if (offer.measurements) {
      const auto display = [](const MeasurementSource& source) {
        return base::DictValue()
            .Set("label", source.label)
            .Set("value", source.value);
      };
      line.Set("measurements",
               base::DictValue()
                   .Set("selected", display(offer.measurements->selected))
                   .Set("saved", display(offer.measurements->saved)));
    }
    lines.Append(std::move(line));
  }
  const auto value = base::WriteJson(
      base::DictValue()
          .Set("id", moment_)
          .Set("scope", *scope)
          .Set("bold", loudness_ == Loudness::kBold)
          .Set("empty", empty_)
          .Set("hold", hold_)
          .Set("candidates", candidates_)
          .Set("picked", picked_)
          .Set("lines", std::move(lines)));
  const auto argument = value ? base::WriteJson(base::Value(*value)) : std::nullopt;
  if (!argument) {
    return;
  }
  contents->GetPrimaryMainFrame()->ExecuteJavaScriptInIsolatedWorld(
      base::UTF8ToUTF16("document.documentElement.setAttribute('data-em-selection', " +
                       *argument + ");"),
      {}, ISOLATED_WORLD_ID_CHROME_INTERNAL);
  chip_->ShowInactive();
  if (empty_ && !hold_) {
    pending_timer_.Start(
        FROM_HERE, kEmptyDuration,
        base::BindOnce(&MagicanSelectionControls::CloseResult,
                        weak_factory_.GetWeakPtr()));
  }
}

void MagicanSelectionControls::DidFinishNavigation(
    content::NavigationHandle* navigation) {
  if (!navigation->HasCommitted() || !navigation->IsInPrimaryMainFrame() ||
      navigation->IsErrorPage()) {
    return;
  }
  if (!navigation->IsSameDocument()) {
    return;
  }
  if (!navigation->HasUserGesture()) {
    return;
  }
  const auto ref = navigation->GetURL().ref();
  if (ref == "close") {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(
            [](base::WeakPtr<MagicanSelectionControls> controls,
               const std::string& moment) {
              if (controls && controls->moment_ == moment) {
                controls->Dismiss();
              }
            },
            weak_factory_.GetWeakPtr(), moment_));
    return;
  }
  if (!ref.starts_with("open-") || !CurrentFrame() || offer_open_) {
    return;
  }
  const auto offer = std::ranges::find(offers_, ref.substr(5), &SelectionOffer::id);
  if (offer == offers_.end()) {
    return;
  }
  auto* frame = CurrentFrame();
  auto* view = frame ? frame->GetView() : nullptr;
  auto* service = EmProfileService::Get(browser_view_->GetProfile());
  if (!view || !service || !service->CaptureEnabled()) {
    return;
  }
  offer_open_ = true;
  service->NoteSelectionOfferOpened(moment_, offer->id);
  menu_.reset();
  gfx::Rect expanded = chip_->GetWindowBoundsInScreen();
  expanded.set_width(520);
  expanded.set_height(490);
  expanded.AdjustToFit(view->GetViewBounds());
  chip_->SetBounds(expanded);
  const auto argument = base::WriteJson(base::Value(offer->id));
  if (argument) {
    web_contents()->GetPrimaryMainFrame()->ExecuteJavaScriptInIsolatedWorld(
        base::UTF8ToUTF16(
            "document.documentElement.setAttribute('data-em-opened', " +
            *argument + ");"),
        {}, ISOLATED_WORLD_ID_CHROME_INTERNAL);
  }
}

void MagicanSelectionControls::DOMContentLoaded(
    content::RenderFrameHost* frame) {
  if (web_contents() && frame == web_contents()->GetPrimaryMainFrame()) {
    PushResult();
  }
}

void MagicanSelectionControls::OnCaptureStateChanged() {
  auto* service = EmProfileService::Get(browser_view_->GetProfile());
  if (!service ||
      (!service->CaptureEnabled() && !service->SettingsReadInFlight())) {
    CloseResult();
  } else if (service->CaptureEnabled() && notice_ready_) {
    ShowResult();
  }
}

void MagicanSelectionControls::CloseResult() {
  shimmer_timer_.Stop();
  shimmer_hide_timer_.Stop();
  pending_timer_.Stop();
  shimmer_.reset();
  Observe(nullptr);
  chip_.reset();
  notice_ready_ = false;
  offer_open_ = false;
  empty_ = false;
  hold_ = false;
  offers_.clear();
  candidates_ = 0;
  picked_ = 0;
  line_rects_.clear();
  ReleaseResult();
}

void MagicanSelectionControls::ReleaseResult() {
  if (std::exchange(result_reserved_, false)) {
    if (auto* service = EmProfileService::Get(browser_view_->GetProfile())) {
      service->SetSelectionPresented(moment_, false);
    }
  }
}

void MagicanSelectionControls::Dismiss() {
  bounds_subscription_ = {};
  monitor_.reset();
  menu_.reset();
  CloseResult();
  document_ = content::WeakDocumentPtr();
  moment_.clear();
}

void MagicanSelectionControls::OnEvent(const ui::Event& event) {
  const bool escape = event.IsKeyEvent() &&
                      event.AsKeyEvent()->key_code() == ui::VKEY_ESCAPE;
  const auto pointer = monitor_ ? monitor_->GetLastMouseLocation() : gfx::Point();
  const bool outside = event.IsMouseEvent() && monitor_ &&
      (!menu_ || !menu_->GetWindowBoundsInScreen().Contains(pointer)) &&
      (!chip_ || !chip_->GetWindowBoundsInScreen().Contains(pointer));
  if (escape || outside) {
    // Defer destroying the widget and monitor out of the event callback.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(
            [](base::WeakPtr<MagicanSelectionControls> controls,
               const std::string& moment) {
              if (controls && controls->moment_ == moment) {
                controls->Dismiss();
              }
            },
            weak_factory_.GetWeakPtr(), moment_));
  }
}

void MagicanSelectionControls::PostAction(bool save) {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&MagicanSelectionControls::PerformAction,
                                weak_factory_.GetWeakPtr(), moment_, save));
}

content::RenderFrameHost* MagicanSelectionControls::CurrentFrame() const {
  auto* contents = browser_view_->GetActiveWebContents();
  auto* frame = document_.AsRenderFrameHostIfValid();
  if ((!offer_open_ && (!menu_ || !menu_->IsVisible())) || !contents ||
      !frame || frame != contents->GetPrimaryMainFrame() ||
      !frame->IsActive() ||
      contents->GetVisibility() != content::Visibility::VISIBLE ||
      NoAiTab(contents) || HasNoAiSiteRule(contents) ||
      contents->GetTextSelectionBounds(frame) != selection_bounds_) {
    return nullptr;
  }
  return frame;
}

void MagicanSelectionControls::PerformAction(std::string moment, bool save) {
  if (moment != moment_) {
    return;
  }
  auto* frame = CurrentFrame();
  auto* view = frame ? frame->GetView() : nullptr;
  if (!view) {
    Dismiss();
    return;
  }
  auto* contents = content::WebContents::FromRenderFrameHost(frame);
  menus::MenuClick click;
  click.document = document_;
  click.selection_text = view->GetSelectedText();
  click.page_url = contents->GetLastCommittedURL();
  click.frame_url = frame->GetLastCommittedURL();
  click.tab_url = click.page_url;
  click.tab_title = contents->GetTitle();
  const auto tab = sessions::SessionTabHelper::IdForTab(contents);
  const auto window = sessions::SessionTabHelper::IdForWindowContainingTab(contents);
  if (tab.is_valid()) {
    click.tab_id = tab.id();
  }
  if (window.is_valid()) {
    click.window_id = window.id();
  }
  const auto frame_id = frame->GetGlobalId();
  Dismiss();
  if (click.selection_text.empty()) {
    return;
  }
  if (save) {
    menus::RunSaveSelectionToNotes(std::move(click));
  } else {
    menus::RunAskFromMenu(std::move(click), frame_id, /*open_menu=*/true);
  }
}

}  // namespace magican::em
