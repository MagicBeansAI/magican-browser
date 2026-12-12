// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/workspace_menu_document.h"

#include <memory>
#include <utility>

#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/navigation_throttle.h"
#include "content/public/browser/navigation_throttle_registry.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_user_data.h"
#include "url/gurl.h"

namespace magican::startup {
namespace {

class WorkspaceMenuTag : public content::WebContentsUserData<WorkspaceMenuTag> {
 public:
  ~WorkspaceMenuTag() override = default;
  const WorkspaceMenuInvoke& invoke() const { return invoke_; }

 private:
  friend content::WebContentsUserData<WorkspaceMenuTag>;
  WorkspaceMenuTag(content::WebContents* contents, WorkspaceMenuInvoke invoke)
      : WebContentsUserData(*contents), invoke_(std::move(invoke)) {}
  WorkspaceMenuInvoke invoke_;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(WorkspaceMenuTag);

class WorkspaceMenuThrottle final : public content::NavigationThrottle {
 public:
  explicit WorkspaceMenuThrottle(content::NavigationThrottleRegistry& registry)
      : NavigationThrottle(registry) {}

 private:
  ThrottleCheckResult WillStartRequest() override { return Check(); }
  ThrottleCheckResult WillRedirectRequest() override { return Check(); }
  ThrottleCheckResult WillCommitWithoutUrlLoader() override { return Check(); }
  const char* GetNameForLogging() override { return "WorkspaceMenuThrottle"; }
  ThrottleCheckResult Check() {
    auto& handle = *navigation_handle();
    return handle.IsInPrimaryMainFrame() &&
                   handle.GetURL() == GURL(kWorkspaceMenuUrl)
               ? PROCEED
               : CANCEL_AND_IGNORE;
  }
};

}  // namespace

void RegisterWorkspaceMenu(content::WebContents& contents,
                           WorkspaceMenuInvoke invoke) {
  WorkspaceMenuTag::CreateForWebContents(&contents, std::move(invoke));
}

const WorkspaceMenuInvoke* GetWorkspaceMenu(content::RenderFrameHost& frame) {
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  if (!contents || contents->GetPrimaryMainFrame() != &frame ||
      !frame.IsActive() || !frame.GetWebUI() || frame.IsErrorDocument() ||
      frame.GetLastCommittedURL() != GURL(kWorkspaceMenuUrl) ||
      contents->GetController().GetPendingEntry()) {
    return nullptr;
  }
  auto* tag = WorkspaceMenuTag::FromWebContents(contents);
  return tag ? &tag->invoke() : nullptr;
}

void MaybeAddWorkspaceMenuThrottle(
    content::NavigationThrottleRegistry& registry) {
  if (WorkspaceMenuTag::FromWebContents(
          registry.GetNavigationHandle().GetWebContents())) {
    registry.AddThrottle(std::make_unique<WorkspaceMenuThrottle>(registry));
  }
}

}  // namespace magican::startup
