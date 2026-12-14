// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_TABS_TAB_OVERVIEW_HOST_H_
#define CHROME_BROWSER_UI_VIEWS_TABS_TAB_OVERVIEW_HOST_H_

#include <memory>
#include <string>
#include <string_view>

#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "build/build_config.h"
#include "content/public/browser/web_contents_observer.h"
#include "ui/views/view_tracker.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_delegate.h"
#include "ui/views/widget/widget_observer.h"
#include "url/gurl.h"

#if BUILDFLAG(IS_MAC)
#include "components/sessions/core/session_id.h"
#endif

class BrowserView;
class BrowserWindowInterface;

namespace content {
class NavigationHandle;
class WebContents;
}  // namespace content

namespace views {
class WebView;
}  // namespace views

namespace magican {

// Browser-owned window whose only document is
// chrome-untrusted://magican-app/tab-overview. The WebContents is created for
// this window. It is not the side panel's WebContents, and showing it does
// not change a committed Thread, Loom, or side panel.
class TabOverviewHost : public views::WidgetDelegate,
                        public views::WidgetObserver,
                        public content::WebContentsObserver {
 public:
  static void Show(BrowserWindowInterface* browser);
  static void ShowLastActive();

  static TabOverviewHost* GetForTesting(BrowserWindowInterface* browser);
  const GURL& document_url_for_testing() const { return document_url_; }
  void ConfirmLooseForTesting();
  void CloseForTesting();

  TabOverviewHost(const TabOverviewHost&) = delete;
  TabOverviewHost& operator=(const TabOverviewHost&) = delete;
  ~TabOverviewHost() override;

 private:
  explicit TabOverviewHost(BrowserView* browser_view);

  void Open();
  void Publish();
  void HandleRequest(const GURL& url);
  void ApplyRest(int32_t session_id);
  bool ApplyFocus(int32_t session_id);
  void ApplyConfirmLoose();
  // The group-wide Ask (AU1.shell.SC15): consume the one-time ticket,
  // revalidate the recorded membership against this window's live tabs and
  // each tab's AI admission, then stage one reviewed Composer draft.
  void ApplyAskAcross(std::string_view ticket);
  void OnAskAcrossDraftReply(bool delivered);
#if BUILDFLAG(IS_MAC)
  // The filing job can outlive the window. Look it up by session again.
  static void PublishOverviewIfOpen(SessionID session);
#endif
  void ScheduleCloseFromDocument();
  void CloseFromDocument();
  void RestoreFocus();
  void OnClose(views::Widget::ClosedReason reason);

  // views::WidgetDelegate:
  std::u16string GetWindowTitle() const override;
  views::View* GetContentsView() override;
  void WidgetIsZombie(views::Widget* widget) override;

  // views::WidgetObserver:
  void OnWidgetDestroying(views::Widget* widget) override;

  // content::WebContentsObserver:
  void DidFinishNavigation(
      content::NavigationHandle* navigation_handle) override;

  raw_ptr<BrowserView> browser_view_ = nullptr;
  raw_ptr<BrowserWindowInterface> browser_ = nullptr;
  std::unique_ptr<views::Widget> widget_;
  raw_ptr<views::View> contents_ = nullptr;
  raw_ptr<views::WebView> web_view_ = nullptr;
  views::ViewTracker focus_;
  base::ScopedObservation<views::Widget, views::WidgetObserver>
      browser_widget_observation_{this};
  GURL document_url_;
  std::string last_fragment_;
  bool closing_ = false;
  base::WeakPtrFactory<TabOverviewHost> weak_factory_{this};
};

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_TABS_TAB_OVERVIEW_HOST_H_
