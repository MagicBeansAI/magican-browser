// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_STRIP_PRESENTER_H_
#define CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_STRIP_PRESENTER_H_

#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "chrome/browser/magican/automation/lane_observers.h"
#include "chrome/browser/magican/automation/tab_key.h"
#include "chrome/browser/magican/wheel/wheel_strip_model.h"
#include "content/public/browser/weak_document_ptr.h"
#include "ui/views/view_tracker.h"

class BrowserWindowInterface;

namespace content {
class WebContents;
}  // namespace content

namespace views {
class View;
}  // namespace views

namespace magican::wheel {

// Presents the page's Wheel and Capture status under the toolbar. The
// browser layout owns the band's geometry and reserves its full height.
class WheelStripPresenter : public automation::LaneStatusObserver {
 public:
  WheelStripPresenter(
      BrowserWindowInterface* browser,
      views::View* parent,
      base::RepeatingCallback<bool()> runs_notifier_available,
      base::RepeatingCallback<void(const std::string&)> open_runs_item);
  WheelStripPresenter(const WheelStripPresenter&) = delete;
  WheelStripPresenter& operator=(const WheelStripPresenter&) = delete;
  ~WheelStripPresenter() override;

  void OnToolbarLaidOut();
  void SetCaptureStatus(std::u16string status,
                        std::u16string scope,
                        WheelEarCapture ear);
  void SetCaptureControls(bool paused,
                          base::RepeatingClosure toggle,
                          base::RepeatingClosure stop,
                          base::RepeatingClosure open_notes = {},
                          std::u16string_view toggle_label = {},
                          std::u16string_view stop_label = {});
  void SetCapturePick(base::RepeatingClosure pick_region);
  void SetCaptureNotesResult(bool opened);
  views::View* strip_view() { return strip_.view(); }

  // automation::LaneStatusObserver:
  void OnLaneStatusChanged(const automation::LaneStatus& status) override;
  void OnLaneStatusCleared(const std::string& lane) override;
  void OnLaneRevoked(const std::string& lane) override;
  void OnLaneRunEnded(const std::string& lane) override;

 private:
  void Refresh();
  void EnsureStatusObserver();
  void WatchTab(automation::TabKey tab);
  bool WatchForeignControl(content::WebContents* contents);
  void OnWheelChanged();
  void OnStripCall(WheelStripCall call);

  const raw_ptr<BrowserWindowInterface> browser_;
  const base::RepeatingCallback<bool()> runs_notifier_available_;
  const base::RepeatingCallback<void(const std::string&)> open_runs_item_;
  views::ViewTracker strip_;
  std::optional<automation::TabKey> capture_tab_;
  std::u16string capture_status_;
  std::u16string capture_scope_;
  WheelEarCapture ear_capture_ = WheelEarCapture::kPageActivity;
  bool capture_paused_ = false;
  base::RepeatingClosure capture_toggle_;
  base::RepeatingClosure capture_stop_;
  base::RepeatingClosure capture_pick_;
  base::RepeatingClosure capture_open_notes_;
  bool capture_notes_retry_ = false;
  std::u16string capture_toggle_label_;
  std::u16string capture_stop_label_;
  base::CallbackListSubscription live_media_capture_;
  std::optional<automation::TabKey> tab_key_;
  std::optional<WheelStripTarget> target_;
  std::optional<WheelStripTarget> revealed_review_;
  content::WeakDocumentPtr review_document_;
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
  base::WeakPtrFactory<WheelStripPresenter> weak_factory_{this};
};

}  // namespace magican::wheel

#endif  // CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_STRIP_PRESENTER_H_
