// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/magican_quick_box_navigation_throttle.h"

#include <memory>

#include "chrome/browser/magican/shell/magican_quick_box.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/navigation_throttle.h"
#include "content/public/browser/navigation_throttle_registry.h"

namespace magican::shell {

namespace {

class QuickBoxNavigationThrottle : public content::NavigationThrottle {
 public:
  explicit QuickBoxNavigationThrottle(
      content::NavigationThrottleRegistry& registry)
      : content::NavigationThrottle(registry) {}

  QuickBoxNavigationThrottle(const QuickBoxNavigationThrottle&) = delete;
  QuickBoxNavigationThrottle& operator=(const QuickBoxNavigationThrottle&) =
      delete;
  ~QuickBoxNavigationThrottle() override = default;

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
    return "MagicanQuickBoxNavigationThrottle";
  }

 private:
  ThrottleCheckResult Check(bool is_start) {
    content::NavigationHandle& handle = *navigation_handle();
    MagicanQuickBox* box =
        MagicanQuickBox::FromWebContents(handle.GetWebContents());
    if (!box || box->AllowNavigation(handle, is_start)) {
      return PROCEED;
    }
    return CANCEL_AND_IGNORE;
  }
};

}  // namespace

void MaybeAddQuickBoxNavigationThrottle(
    content::NavigationThrottleRegistry& registry) {
  content::NavigationHandle& handle = registry.GetNavigationHandle();
  // The box's main frame, including a prerendered one (activation runs no
  // throttles). Subframes of /hud are its own business.
  if (!handle.IsInPrimaryMainFrame() && !handle.IsInPrerenderedMainFrame()) {
    return;
  }
  if (!MagicanQuickBox::FromWebContents(handle.GetWebContents())) {
    return;
  }
  registry.AddThrottle(std::make_unique<QuickBoxNavigationThrottle>(registry));
}

}  // namespace magican::shell
