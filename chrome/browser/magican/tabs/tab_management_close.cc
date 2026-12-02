// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/tabs/tab_management_close.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/task/single_thread_task_runner.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/toasts/api/toast_id.h"
#include "chrome/browser/ui/toasts/toast_controller.h"
#include "chrome/grit/generated_resources.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/base_window.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view.h"

namespace magican::tabs_ui {

namespace {

class CloseBubbleDelegate : public views::BubbleDialogDelegate {
 public:
  explicit CloseBubbleDelegate(views::View* anchor)
      : views::BubbleDialogDelegate(views::BubbleAnchor(anchor),
                                    views::BubbleBorder::TOP_CENTER) {}

  gfx::Rect GetAnchorRect() const override {
    const gfx::Rect bounds = BubbleDialogDelegate::GetAnchorRect();
    return bounds.IsEmpty()
               ? bounds
               : gfx::Rect(bounds.CenterPoint().x(), bounds.y() + 36, 1, 1);
  }
};

void AppendOutcome(base::ListValue& outcomes,
                   const std::string& id,
                   std::string_view status,
                   std::optional<bool> undo_available = std::nullopt) {
  base::DictValue item;
  item.Set("tabId", id);
  item.Set("status", status);
  if (undo_available.has_value()) {
    item.Set("undoAvailable", *undo_available);
  }
  outcomes.Append(std::move(item));
}

}  // namespace

TabManagementClose::TabManagementClose(std::vector<Row> rows,
                                       base::ListValue excluded,
                                       ResolveTab resolve_tab,
                                       FindUndoWindow find_undo_window,
                                       Revalidate revalidate,
                                       Finished finished)
    : rows_(std::move(rows)),
      excluded_count_(excluded.size()),
      resolve_tab_(std::move(resolve_tab)),
      find_undo_window_(std::move(find_undo_window)),
      revalidate_(std::move(revalidate)),
      finished_(std::move(finished)),
      outcomes_(std::move(excluded)) {}

TabManagementClose::~TabManagementClose() {
  weak_factory_.InvalidateWeakPtrs();
  StopObserving();
  bubble_.reset();
}

void TabManagementClose::Show(BrowserWindowInterface& anchor,
                              base::TimeDelta remaining) {
  auto* window = anchor.GetWindow();
  if (!window || remaining <= base::TimeDelta()) {
    Finish("unavailable");
    return;
  }
  auto* parent =
      views::Widget::GetWidgetForNativeWindow(window->GetNativeWindow());
  if (!parent || !parent->GetContentsView()) {
    Finish("unavailable");
    return;
  }
  auto list = std::make_unique<views::View>();
  list->SetLayoutManager(std::make_unique<views::BoxLayout>(
      views::BoxLayout::Orientation::kVertical, gfx::Insets(8), 10));
  for (const Row& row : rows_) {
    auto label = std::make_unique<views::Label>(row.preview);
    label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    label->SetMultiLine(true);
    label->SetMaximumWidth(420);
    list->AddChildView(std::move(label));
  }
  auto scroll = std::make_unique<views::ScrollView>();
  scroll->SetContents(std::move(list));
  scroll->ClipHeightTo(0, 300);

  delegate_ = std::make_unique<CloseBubbleDelegate>(parent->GetContentsView());
  delegate_->SetContentsView(std::move(scroll));
  delegate_->SetTitle(l10n_util::GetStringUTF16(IDS_MAGICAN_TABS_CLOSE_TITLE));
  if (excluded_count_ > 0) {
    delegate_->SetSubtitle(l10n_util::GetPluralStringFUTF16(
        IDS_MAGICAN_TABS_CLOSE_EXCLUDED, static_cast<int>(excluded_count_)));
  }
  delegate_->SetButtons(static_cast<int>(ui::mojom::DialogButton::kOk) |
                        static_cast<int>(ui::mojom::DialogButton::kCancel));
  delegate_->SetButtonLabel(
      ui::mojom::DialogButton::kOk,
      l10n_util::GetStringUTF16(IDS_MAGICAN_TABS_CLOSE_CONFIRM));
  delegate_->SetDefaultButton(
      static_cast<int>(ui::mojom::DialogButton::kCancel));
  // Browser activation can finish asynchronously on macOS. Keep the
  // confirmation tied to the caller and snapshot through that transition.
  delegate_->set_close_on_deactivate(false);
  delegate_->set_accept_drag_drop(false);
  delegate_->SetAcceptCallback(base::BindOnce(&TabManagementClose::OnAccepted,
                                              weak_factory_.GetWeakPtr()));
  bubble_ = views::BubbleDialogDelegate::CreateBubble(
      delegate_.get(), base::BindOnce(&TabManagementClose::OnBubbleClosed,
                                      weak_factory_.GetWeakPtr()));
  delegate_->TriggerInputProtection(/*force_early=*/true);
  timer_.Start(FROM_HERE, remaining, this,
               &TabManagementClose::CancelIfUnconfirmed);
  window->Activate();
  if (bubble_) {
    bubble_->Show();
  }
}

void TabManagementClose::CancelIfUnconfirmed() {
  if (!accepted_ && bubble_) {
    bubble_->CloseWithReason(views::Widget::ClosedReason::kCancelButtonClicked);
  }
}

void TabManagementClose::OnAccepted() {
  accepted_ = true;
  timer_.Stop();
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(
                     [](base::WeakPtr<TabManagementClose> close) {
                       if (!close) {
                         return;
                       }
                       if (!close->revalidate_.Run()) {
                         close->Finish("unavailable");
                         return;
                       }
                       close->StartNext();
                     },
                     weak_factory_.GetWeakPtr()));
}

void TabManagementClose::OnBubbleClosed(views::Widget::ClosedReason reason) {
  auto closed = std::move(bubble_);
  if (!accepted_) {
    Finish("cancelled");
  }
}

void TabManagementClose::StartNext() {
  while (current_ < rows_.size()) {
    auto* tab = resolve_tab_.Run(current_);
    auto* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
    auto* strip = window ? window->GetTabStripModel() : nullptr;
    const int index = strip ? strip->GetIndexOfTab(tab) : -1;
    if (index < 0 || !strip->IsTabClosable(tab)) {
      AppendOutcome(outcomes_, rows_[current_++].tab_id, "unavailable");
      continue;
    }

    strip_ = strip;
    strip_->AddObserver(this);
    Observe(tab->GetContents());
    strip_->CloseWebContents(web_contents(),
                             TabCloseTypes::CLOSE_USER_GESTURE |
                                 TabCloseTypes::CLOSE_REQUIRE_HISTORICAL_TAB);
    return;
  }
  Finish("unavailable");
}

void TabManagementClose::OnTabStripModelChanged(
    TabStripModel* strip,
    const TabStripModelChange& change,
    const TabStripSelectionChange& selection) {
  if (change.type() != TabStripModelChange::kRemoved) {
    return;
  }
  for (const auto& removed : change.GetRemove()->contents) {
    if (removed.contents != web_contents()) {
      continue;
    }
    const bool deleted = removed.remove_reason == TabRemovedReason::kDeleted;
    CompleteCurrent(deleted ? "closed" : "unavailable",
                    deleted ? removed.session_id : std::nullopt);
    return;
  }
}

void TabManagementClose::OnTabCloseCancelled(const tabs::TabInterface* tab) {
  if (tab && tab->GetContents() == web_contents()) {
    CompleteCurrent("cancelled");
  }
}

void TabManagementClose::OnTabCloseHistoryUnavailable(
    const tabs::TabInterface* tab) {
  if (tab && tab->GetContents() == web_contents()) {
    CompleteCurrent("unavailable");
  }
}

void TabManagementClose::OnTabStripModelDestroyed(TabStripModel* strip) {
  strip_ = nullptr;
  CompleteCurrent("unavailable");
}

void TabManagementClose::BeforeUnloadDialogCancelled() {
  CompleteCurrent("cancelled");
}

void TabManagementClose::WebContentsDestroyed() {
  CompleteCurrent("unavailable");
}

void TabManagementClose::CompleteCurrent(std::string_view status,
                                         std::optional<SessionID> receipt) {
  StopObserving();
  const bool has_receipt = receipt && receipt->is_valid();
  AppendOutcome(
      outcomes_, rows_[current_++].tab_id, status,
      status == "closed" ? std::make_optional(has_receipt) : std::nullopt);
  if (has_receipt) {
    receipts_.Append(receipt->id());
  }
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&TabManagementClose::StartNext,
                                weak_factory_.GetWeakPtr()));
}

void TabManagementClose::StopObserving() {
  Observe(nullptr);
  if (strip_) {
    auto* strip = strip_.get();
    strip_ = nullptr;
    strip->RemoveObserver(this);
  }
}

void TabManagementClose::Finish(std::string_view remaining_status) {
  if (!finished_) {
    return;
  }
  timer_.Stop();
  while (current_ < rows_.size()) {
    AppendOutcome(outcomes_, rows_[current_++].tab_id, remaining_status);
  }
  bool undo_available = false;
  if (!receipts_.empty()) {
    if (auto* window = find_undo_window_.Run()) {
      if (auto* toasts = ToastController::From(window)) {
        ToastParams params(ToastId::kMagicanTabsClosed);
        params.action_button_callback_data = base::Value(std::move(receipts_));
        undo_available = toasts->MaybeShowToast(std::move(params));
      }
    }
  }
  if (!undo_available) {
    for (auto& outcome : outcomes_) {
      if (outcome.GetDict().contains("undoAvailable")) {
        outcome.GetDict().Set("undoAvailable", false);
      }
    }
  }
  base::DictValue result;
  result.Set("tabs", std::move(outcomes_));
  result.Set("undoAvailable", undo_available);
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(std::move(finished_), std::move(result)));
}

}  // namespace magican::tabs_ui
