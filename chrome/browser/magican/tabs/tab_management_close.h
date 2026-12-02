// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_TABS_TAB_MANAGEMENT_CLOSE_H_
#define CHROME_BROWSER_MAGICAN_TABS_TAB_MANAGEMENT_CLOSE_H_

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "components/sessions/core/session_id.h"
#include "content/public/browser/web_contents_observer.h"
#include "ui/views/widget/widget.h"

class BrowserWindowInterface;

namespace views {
class BubbleDialogDelegate;
}

namespace magican::tabs_ui {

// One browser-owned confirmation and the actual close outcomes. Initiates
// each close individually so beforeunload dialogs remain Chrome-owned.
class TabManagementClose : public TabStripModelObserver,
                           public content::WebContentsObserver {
 public:
  struct Row {
    std::string tab_id;
    std::u16string preview;
  };

  using ResolveTab = base::RepeatingCallback<tabs::TabInterface*(size_t)>;
  using FindUndoWindow = base::RepeatingCallback<BrowserWindowInterface*()>;
  using Revalidate = base::RepeatingCallback<bool()>;
  using Finished = base::OnceCallback<void(base::DictValue)>;

  TabManagementClose(std::vector<Row> rows,
                     base::ListValue excluded,
                     ResolveTab resolve_tab,
                     FindUndoWindow find_undo_window,
                     Revalidate revalidate,
                     Finished finished);
  ~TabManagementClose() override;

  void Show(BrowserWindowInterface& anchor, base::TimeDelta remaining);
  void CancelIfUnconfirmed();

 private:
  friend class TabManagementBrowserTest;

  void OnAccepted();
  void OnBubbleClosed(views::Widget::ClosedReason reason);
  void StartNext();
  void CompleteCurrent(std::string_view status,
                       std::optional<SessionID> receipt = std::nullopt);
  void Finish(std::string_view remaining_status);
  void StopObserving();

  void OnTabStripModelChanged(
      TabStripModel* strip,
      const TabStripModelChange& change,
      const TabStripSelectionChange& selection) override;
  void OnTabCloseCancelled(const tabs::TabInterface* tab) override;
  void OnTabCloseHistoryUnavailable(const tabs::TabInterface* tab) override;
  void OnTabStripModelDestroyed(TabStripModel* strip) override;
  void BeforeUnloadDialogCancelled() override;
  void WebContentsDestroyed() override;

  const std::vector<Row> rows_;
  const size_t excluded_count_;
  const ResolveTab resolve_tab_;
  const FindUndoWindow find_undo_window_;
  const Revalidate revalidate_;
  Finished finished_;
  bool accepted_ = false;
  size_t current_ = 0;
  raw_ptr<TabStripModel> strip_ = nullptr;
  base::ListValue outcomes_;
  base::ListValue receipts_;
  std::unique_ptr<views::BubbleDialogDelegate> delegate_;
  std::unique_ptr<views::Widget> bubble_;
  base::OneShotTimer timer_;
  base::WeakPtrFactory<TabManagementClose> weak_factory_{this};
};

}  // namespace magican::tabs_ui

#endif  // CHROME_BROWSER_MAGICAN_TABS_TAB_MANAGEMENT_CLOSE_H_
