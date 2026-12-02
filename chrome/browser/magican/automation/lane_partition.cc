// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/lane_partition.h"

#include <memory>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/weak_ptr.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "chrome/browser/magican/automation/tabless_policy.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/navigation_throttle.h"
#include "content/public/browser/navigation_throttle_registry.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/storage_partition.h"
#include "content/public/browser/storage_partition_config.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_user_data.h"

namespace magican::automation {

namespace {

// Marks a window a lane page opened into another partition.
class LaneEscapedPopup
    : public content::WebContentsUserData<LaneEscapedPopup> {
 public:
  ~LaneEscapedPopup() override = default;

 private:
  friend class content::WebContentsUserData<LaneEscapedPopup>;
  explicit LaneEscapedPopup(content::WebContents* contents)
      : content::WebContentsUserData<LaneEscapedPopup>(*contents) {}

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(LaneEscapedPopup);

// A blank window whose load was cancelled before its tab existed is closed
// once it has one; a few short retries cover the insertion.
constexpr int kCloseAttempts = 10;
constexpr base::TimeDelta kCloseRetry = base::Milliseconds(100);

void CloseEscapedPopup(base::WeakPtr<content::WebContents> contents,
                       int attempts_left) {
  if (!contents) {
    return;
  }
  if (tabs::TabInterface* tab =
          tabs::TabInterface::MaybeGetFromContents(contents.get())) {
    tab->Close();
    return;
  }
  if (attempts_left > 0) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE,
        base::BindOnce(&CloseEscapedPopup, contents, attempts_left - 1),
        kCloseRetry);
  }
}

class LanePopupNavigationThrottle : public content::NavigationThrottle {
 public:
  explicit LanePopupNavigationThrottle(
      content::NavigationThrottleRegistry& registry)
      : content::NavigationThrottle(registry) {}
  LanePopupNavigationThrottle(const LanePopupNavigationThrottle&) = delete;
  LanePopupNavigationThrottle& operator=(const LanePopupNavigationThrottle&) =
      delete;
  ~LanePopupNavigationThrottle() override = default;

  // content::NavigationThrottle:
  ThrottleCheckResult WillStartRequest() override { return Cancel(); }
  ThrottleCheckResult WillRedirectRequest() override { return Cancel(); }
  ThrottleCheckResult WillCommitWithoutUrlLoader() override {
    return Cancel();
  }
  const char* GetNameForLogging() override {
    return "MagicanLanePopupNavigationThrottle";
  }

 private:
  ThrottleCheckResult Cancel() {
    // The window was shown before its first navigation started: close its
    // tab once this navigation has unwound.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE,
        base::BindOnce(&CloseEscapedPopup,
                       navigation_handle()->GetWebContents()->GetWeakPtr(),
                       kCloseAttempts));
    return CANCEL_AND_IGNORE;
  }
};

}  // namespace

content::StoragePartition* PartitionOf(content::WebContents* contents) {
  content::RenderFrameHost* frame =
      contents ? contents->GetPrimaryMainFrame() : nullptr;
  return frame ? frame->GetStoragePartition() : nullptr;
}

bool InLanePartition(content::WebContents* contents) {
  content::StoragePartition* partition = PartitionOf(contents);
  return partition &&
         partition->GetConfig().partition_domain() == tabless::kPartitionDomain;
}

void BlockLaneEscapedPopup(content::WebContents* popup) {
  if (popup) {
    LaneEscapedPopup::CreateForWebContents(popup);
  }
}

void MaybeAddLanePopupNavigationThrottle(
    content::NavigationThrottleRegistry& registry) {
  if (!LaneEscapedPopup::FromWebContents(
          registry.GetNavigationHandle().GetWebContents())) {
    return;
  }
  registry.AddThrottle(
      std::make_unique<LanePopupNavigationThrottle>(registry));
}

}  // namespace magican::automation
