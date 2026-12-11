// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/magican_selection_controls.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/task/sequenced_task_runner.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/everyday_magic/em_profile_service.h"
#include "chrome/browser/magican/menus/menu_actions.h"
#include "chrome/browser/magican/menus/thread_ask_handler.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/sessions/content/session_tab_helper.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/web_contents.h"
#include "ui/color/color_id.h"
#include "ui/events/event.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/views/background.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/event_monitor.h"
#include "ui/views/layout/box_layout_view.h"
#include "ui/views/widget/widget.h"

namespace magican::em {

MagicanSelectionControls::MagicanSelectionControls(BrowserView& browser_view)
    : browser_view_(browser_view) {
  if (auto* service = EmProfileService::Get(browser_view.GetProfile())) {
    subscription_ = service->AddSelectionListener(base::BindRepeating(
        &MagicanSelectionControls::OnSelection, weak_factory_.GetWeakPtr()));
  }
}

MagicanSelectionControls::~MagicanSelectionControls() = default;

void MagicanSelectionControls::OnSelection(content::WeakDocumentPtr document,
                                           const SelectionResult& result) {
  if (result.stage == SelectionStage::kRetired && result.moment_id == moment_) {
    Dismiss();
    return;
  }
  if (result.stage != SelectionStage::kSelected) {
    return;
  }
  auto* frame = document.AsRenderFrameHostIfValid();
  if (frame && content::WebContents::FromRenderFrameHost(frame) ==
                   browser_view_->GetActiveWebContents()) {
    Show(*frame, result.moment_id);
  }
}

void MagicanSelectionControls::Show(content::RenderFrameHost& frame,
                                    std::string moment) {
  Dismiss();
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  auto* window = browser_view_->GetWidget();
  auto* view = frame.GetView();
  if (!window || !window->IsActive() || !contents || !view) {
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
  views::Widget::InitParams params(
      views::Widget::InitParams::CLIENT_OWNS_WIDGET,
      views::Widget::InitParams::TYPE_POPUP);
  params.name = "MagicanSelectionActions";
  params.parent = window->GetNativeView();
  params.bounds = bounds;
  params.activatable = views::Widget::InitParams::Activatable::kNo;
  params.opacity = views::Widget::InitParams::WindowOpacity::kTranslucent;
  menu_ = std::make_unique<views::Widget>();
  menu_->Init(std::move(params));
  menu_->SetContentsView(std::move(row));
  menu_->ShowInactive();
  monitor_ = views::EventMonitor::CreateApplicationMonitor(
      this, window->GetNativeWindow(),
      {ui::EventType::kMousePressed, ui::EventType::kKeyPressed});
}

void MagicanSelectionControls::Dismiss() {
  monitor_.reset();
  menu_.reset();
  document_ = content::WeakDocumentPtr();
  moment_.clear();
}

void MagicanSelectionControls::OnEvent(const ui::Event& event) {
  const bool escape = event.IsKeyEvent() &&
                      event.AsKeyEvent()->key_code() == ui::VKEY_ESCAPE;
  const bool outside = event.IsMouseEvent() && menu_ && monitor_ &&
      !menu_->GetWindowBoundsInScreen().Contains(monitor_->GetLastMouseLocation());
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
  if (!menu_ || !menu_->IsVisible() || !contents || !frame ||
      frame != contents->GetPrimaryMainFrame() || !frame->IsActive() ||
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
  } else if (!menus::ThreadAskHandler::TryOpen(contents, frame,
                                              /*require_selection=*/true)) {
    menus::RunAskFromMenu(std::move(click), frame_id);
  }
}

}  // namespace magican::em
