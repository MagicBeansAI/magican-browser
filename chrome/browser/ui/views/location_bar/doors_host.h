// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_LOCATION_BAR_DOORS_HOST_H_
#define CHROME_BROWSER_UI_VIEWS_LOCATION_BAR_DOORS_HOST_H_

#include <memory>
#include <string>

#include "base/callback_list.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "build/build_config.h"
#include "content/public/browser/web_contents_observer.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/views/view_tracker.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_delegate.h"
#include "ui/views/widget/widget_observer.h"
#include "url/gurl.h"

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

// Browser-owned Loom peek for narrow windows while the docked host is
// unavailable. The same shortcut and Escape close the peek and restore focus.
class DoorsHost : public views::WidgetDelegate,
                  public views::WidgetObserver,
                  public content::WebContentsObserver,
                  public ui::AcceleratorTarget {
 public:
  // An identifier for the popup only. It does not authorize the document.
  static constexpr char kFrameName[] = "magican-doors";

  static void ShowLoomPeek(BrowserWindowInterface* browser);
  static bool CloseIfOpen(BrowserWindowInterface* browser);
  static ui::Accelerator LoomShortcut();

  static DoorsHost* GetForTesting(BrowserWindowInterface* browser);
  const GURL& document_url_for_testing() const { return document_url_; }
  content::WebContents* web_contents_for_testing() { return web_contents(); }
  void CloseForTesting();

  DoorsHost(const DoorsHost&) = delete;
  DoorsHost& operator=(const DoorsHost&) = delete;
  ~DoorsHost() override;

 private:
  explicit DoorsHost(BrowserView* browser_view);

  void Open();
  void LoadDocument();
  // Posted so a document action does not run inside DidFinishNavigation.
  void CloseFromDocument();
  void LeaveLoomPeek(const GURL& destination);
  void RestoreFocus();
  bool CloseForShortcut();
  void OnClose(views::Widget::ClosedReason reason);

  // views::WidgetDelegate:
  std::u16string GetWindowTitle() const override;
  views::View* GetContentsView() override;
  void WidgetIsZombie(views::Widget* widget) override;

  // views::WidgetObserver:
  void OnWidgetDestroying(views::Widget* widget) override;
  void OnWidgetActivationChanged(views::Widget* widget, bool active) override;
  void OnWidgetBoundsChanged(views::Widget* widget,
                             const gfx::Rect& new_bounds) override;

  // ui::AcceleratorTarget:
  bool AcceleratorPressed(const ui::Accelerator& accelerator) override;
  bool CanHandleAccelerators() const override;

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
  base::ScopedObservation<views::Widget, views::WidgetObserver>
      peek_widget_observation_{this};
#if BUILDFLAG(IS_MAC)
  base::CallbackListSubscription workspace_fence_subscription_;
#endif
  GURL document_url_;
  bool closing_ = false;
  base::WeakPtrFactory<DoorsHost> weak_factory_{this};
};

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_LOCATION_BAR_DOORS_HOST_H_
