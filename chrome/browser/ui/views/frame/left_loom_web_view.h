// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_FRAME_LEFT_LOOM_WEB_VIEW_H_
#define CHROME_BROWSER_UI_VIEWS_FRAME_LEFT_LOOM_WEB_VIEW_H_

#include <memory>
#include <optional>

#include "base/functional/callback_forward.h"
#include "ui/views/controls/webview/webview.h"

class BrowserView;
class BrowserWindowInterface;

namespace content {
class NavigationThrottleRegistry;
}  // namespace content

namespace magican {

inline constexpr char kLeftLoomRunsPath[] = "/loom#loom-running-heading";

enum class LeftLoomDocumentEvent {
  kLoading,
  kUnavailable,
  kReady,
  kLiteDisplayMode,
  kWorkDisplayMode,
  kExpand,
  kFold,
  kToggle,
  kFullMotion,
  kCalmMotion,
  kStillMotion,
};

// Creates one packaged Loom document for its window. The callback is scoped
// to this WebContents and changes only browser chrome presentation.
std::unique_ptr<views::WebView> CreateLeftLoomWebView(
    BrowserWindowInterface& browser,
    BrowserView& browser_view,
    base::RepeatingCallback<void(LeftLoomDocumentEvent)> on_event);

void LoadLeftLoomDocument(views::WebView& view);
void ResetLeftLoomDocument(views::WebView& view);
bool ShowLeftLoomRuns(views::WebView& view);
void SetLeftLoomDocumentDockState(views::WebView& view,
                                 bool docked,
                                 std::optional<int> pin_width_shortfall);
void SetLeftLoomPanelChrome(views::View& view,
                            int preferred_width,
                            bool width_settled,
                            bool reveal_labels,
                            double peek_progress,
                            bool glass);
bool IsLeftLoomSkeletonVisibleForTesting(views::WebView& view);

void MaybeAddLeftLoomNavigationThrottle(
    content::NavigationThrottleRegistry& registry);

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_FRAME_LEFT_LOOM_WEB_VIEW_H_
