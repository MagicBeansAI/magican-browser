// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WHEEL_WINDOW_OCCLUSION_WATCHER_H_
#define CHROME_BROWSER_MAGICAN_WHEEL_WINDOW_OCCLUSION_WATCHER_H_

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents_observer.h"

class BrowserWindowInterface;

namespace magican::wheel {

// Whether a tab's window is fully covered by other windows, from Chromium's
// own occlusion tracking: WebContentsOcclusionCheckerMac on macOS (NSWindow
// occlusionState plus its manual same-Space check) and the aura
// WindowOcclusionTracker elsewhere. Both report through the window's active
// WebContents, whose visibility becomes Visibility::OCCLUDED. A background
// tab's own WebContents is always HIDDEN, so this watches the active tab of
// the window the tab is in, and follows the tab across windows.
class WindowOcclusionWatcher : public content::WebContentsObserver {
 public:
  // `on_change` runs whenever the answer may have changed.
  WindowOcclusionWatcher(tabs::TabInterface& tab,
                         base::RepeatingClosure on_change);
  WindowOcclusionWatcher(const WindowOcclusionWatcher&) = delete;
  WindowOcclusionWatcher& operator=(const WindowOcclusionWatcher&) = delete;
  ~WindowOcclusionWatcher() override;

  // True only when the tracker reports the window occluded. Unknown (no
  // window, no active contents, tab gone) is not occluded.
  bool IsOccluded() const;

 private:
  void BindToWindow();
  void ObserveActiveTab(BrowserWindowInterface* window);
  void OnActiveTabChanged(BrowserWindowInterface* window);
  void OnDidInsert(tabs::TabInterface* tab);
  void OnWillDetach(tabs::TabInterface* tab,
                    tabs::TabInterface::DetachReason reason);

  // content::WebContentsObserver:
  void OnVisibilityChanged(content::Visibility visibility) override;
  void WebContentsDestroyed() override;

  raw_ptr<tabs::TabInterface> tab_;
  base::RepeatingClosure on_change_;
  base::CallbackListSubscription did_insert_;
  base::CallbackListSubscription will_detach_;
  base::CallbackListSubscription active_tab_changed_;
};

}  // namespace magican::wheel

#endif  // CHROME_BROWSER_MAGICAN_WHEEL_WINDOW_OCCLUSION_WATCHER_H_
