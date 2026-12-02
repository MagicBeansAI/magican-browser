// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/magican_attention_navigation_throttle.h"

#include <memory>

#include "chrome/browser/magican/shell/magican_attention_window.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/navigation_throttle.h"
#include "content/public/browser/navigation_throttle_registry.h"

namespace magican::shell {

namespace {

class AttentionNavigationThrottle : public content::NavigationThrottle {
 public:
  explicit AttentionNavigationThrottle(
      content::NavigationThrottleRegistry& registry)
      : content::NavigationThrottle(registry) {}

  AttentionNavigationThrottle(const AttentionNavigationThrottle&) = delete;
  AttentionNavigationThrottle& operator=(const AttentionNavigationThrottle&) =
      delete;
  ~AttentionNavigationThrottle() override = default;

  // content::NavigationThrottle:
  ThrottleCheckResult WillStartRequest() override {
    return Check(/*is_start=*/true);
  }
  ThrottleCheckResult WillRedirectRequest() override {
    return Check(/*is_start=*/false);
  }
  ThrottleCheckResult WillCommitWithoutUrlLoader() override {
    return Check(/*is_start=*/true);
  }
  const char* GetNameForLogging() override {
    return "MagicanAttentionNavigationThrottle";
  }

 private:
  ThrottleCheckResult Check(bool is_start) {
    content::NavigationHandle& handle = *navigation_handle();
    MagicanAttentionWindow* window =
        MagicanAttentionWindow::FromWebContents(handle.GetWebContents());
    if (!window || window->AllowNavigation(handle, is_start)) {
      return PROCEED;
    }
    return CANCEL_AND_IGNORE;
  }
};

}  // namespace

void MaybeAddAttentionNavigationThrottle(
    content::NavigationThrottleRegistry& registry) {
  content::NavigationHandle& handle = registry.GetNavigationHandle();
  // The window's main frame, including a prerendered one (activation runs no
  // throttles). Subframes of the page are its own business.
  if (!handle.IsInPrimaryMainFrame() && !handle.IsInPrerenderedMainFrame()) {
    return;
  }
  if (!MagicanAttentionWindow::FromWebContents(handle.GetWebContents())) {
    return;
  }
  registry.AddThrottle(std::make_unique<AttentionNavigationThrottle>(registry));
}

}  // namespace magican::shell
