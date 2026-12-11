// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_STRIP_PRESENTER_H_
#define CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_STRIP_PRESENTER_H_

#include <memory>
#include <optional>
#include <string>

#include "base/callback_list.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "chrome/browser/magican/automation/lane_observers.h"
#include "chrome/browser/magican/automation/tab_key.h"
#include "chrome/browser/magican/wheel/wheel_strip_model.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/views/widget/widget_delegate.h"

class BrowserWindowInterface;

namespace content {
class WebContents;
}  // namespace content

namespace views {
class View;
class Widget;
}  // namespace views

namespace magican::wheel {

class WheelStripView;

// Owns the status.wheel strip. The strip is not a toolbar child: the toolbar
// layout manager would place it in the button row. A child popup follows the
// toolbar's screen bounds instead. It does not approve, deny, or release a
// hold.
class WheelStripPresenter : public views::WidgetDelegate,
                            public automation::LaneStatusObserver {
 public:
  WheelStripPresenter(BrowserWindowInterface* browser, views::View* anchor);
  WheelStripPresenter(const WheelStripPresenter&) = delete;
  WheelStripPresenter& operator=(const WheelStripPresenter&) = delete;
  ~WheelStripPresenter() override;

  void OnToolbarLaidOut();

  // views::WidgetDelegate:
  bool CanActivate() const override;

  // automation::LaneStatusObserver:
  void OnLaneStatusChanged(const automation::LaneStatus& status) override;
  void OnLaneStatusCleared(const std::string& lane) override;
  void OnLaneRevoked(const std::string& lane) override;
  void OnLaneRunEnded(const std::string& lane) override;

 private:
  void Refresh();
  void EnsureWidget();
  void EnsureStatusObserver();
  void WatchTab(automation::TabKey tab);
  bool WatchForeignControl(content::WebContents* contents);
  void OnWheelChanged();
  void OnStripCall(WheelStripCall call);
  gfx::Rect StripBounds() const;

  const raw_ptr<BrowserWindowInterface> browser_;
  const raw_ptr<views::View> anchor_;
  std::unique_ptr<views::Widget> widget_;
  raw_ptr<WheelStripView> strip_ = nullptr;
  std::optional<automation::TabKey> tab_key_;
  std::optional<WheelStripTarget> target_;
  WheelStripDecision decision_;
  std::unique_ptr<WheelStateObservation> wheel_watch_;
  base::CallbackListSubscription control_connection_;
  base::CallbackListSubscription window_activated_;
  base::CallbackListSubscription window_deactivated_;
  base::WeakPtr<content::WebContents> foreign_contents_;
  base::CallbackListSubscription active_tab_subscription_;
  base::CallbackListSubscription foreign_subscription_;
  bool refreshing_ = false;
  bool observing_status_ = false;
};

}  // namespace magican::wheel

#endif  // CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_STRIP_PRESENTER_H_
