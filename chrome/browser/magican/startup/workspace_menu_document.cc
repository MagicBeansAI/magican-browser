// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/workspace_menu_document.h"

#include <memory>
#include <utility>

#include "base/location.h"
#include "base/task/sequenced_task_runner.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/navigation_throttle.h"
#include "content/public/browser/navigation_throttle_registry.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "url/gurl.h"

namespace magican::startup {
namespace {

class WorkspaceMenuTag : public content::WebContentsUserData<WorkspaceMenuTag>,
                         public content::WebContentsObserver {
 public:
  ~WorkspaceMenuTag() override = default;
  const WorkspaceMenuInvoke& invoke() const { return invoke_; }

 private:
  friend content::WebContentsUserData<WorkspaceMenuTag>;
  WorkspaceMenuTag(content::WebContents* contents,
                   WorkspaceMenuInvoke invoke,
                   base::RepeatingClosure clear_sheet)
      : WebContentsUserData(*contents),
        WebContentsObserver(contents),
        invoke_(std::move(invoke)),
        clear_sheet_(std::move(clear_sheet)) {}

  // The scrim belongs to the menu document that opened the sheet. Reloading
  // or losing its renderer must clear it even while the widget stays open.
  void PrimaryPageChanged(content::Page&) override { clear_sheet_.Run(); }
  void PrimaryMainFrameRenderProcessGone(base::TerminationStatus) override {
    clear_sheet_.Run();
  }

  WorkspaceMenuInvoke invoke_;
  base::RepeatingClosure clear_sheet_;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(WorkspaceMenuTag);

class TapeKeepSheetTag : public content::WebContentsUserData<TapeKeepSheetTag>,
                         public content::WebContentsObserver {
 public:
  const std::string& channel() const { return channel_; }

 private:
  friend content::WebContentsUserData<TapeKeepSheetTag>;
  TapeKeepSheetTag(content::WebContents* contents,
                   std::string channel,
                   base::OnceClosure dismiss)
      : WebContentsUserData(*contents),
        WebContentsObserver(contents),
        channel_(std::move(channel)),
        dismiss_(std::move(dismiss)) {}

  void PrimaryMainFrameRenderProcessGone(base::TerminationStatus) override {
    Dismiss();
  }
  void PrimaryPageChanged(content::Page&) override {
    if (committed_) {
      Dismiss();
    }
    committed_ = true;
  }

  void Dismiss() {
    if (dismiss_) {
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE, std::move(dismiss_));
    }
  }

  const std::string channel_;
  base::OnceClosure dismiss_;
  bool committed_ = false;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(TapeKeepSheetTag);

class WindowSheetThrottle final : public content::NavigationThrottle {
 public:
  WindowSheetThrottle(content::NavigationThrottleRegistry& registry,
                      const char* admitted_url)
      : NavigationThrottle(registry), admitted_url_(admitted_url) {}

 private:
  ThrottleCheckResult WillStartRequest() override { return Check(); }
  ThrottleCheckResult WillRedirectRequest() override { return Check(); }
  ThrottleCheckResult WillCommitWithoutUrlLoader() override { return Check(); }
  const char* GetNameForLogging() override { return "WindowSheetThrottle"; }
  ThrottleCheckResult Check() {
    auto& handle = *navigation_handle();
    return handle.IsInPrimaryMainFrame() &&
                   handle.GetURL() == GURL(admitted_url_)
               ? PROCEED
               : CANCEL_AND_IGNORE;
  }

  const char* const admitted_url_;
};

}  // namespace

void RegisterWorkspaceMenu(content::WebContents& contents,
                           WorkspaceMenuInvoke invoke,
                           base::RepeatingClosure clear_sheet) {
  WorkspaceMenuTag::CreateForWebContents(&contents, std::move(invoke),
                                         std::move(clear_sheet));
}

const WorkspaceMenuInvoke* GetWorkspaceMenu(content::RenderFrameHost& frame) {
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  if (!contents || contents->GetPrimaryMainFrame() != &frame ||
      !frame.IsActive() || !frame.IsRenderFrameLive() || !frame.GetWebUI() ||
      frame.IsErrorDocument() ||
      frame.GetLastCommittedURL() != GURL(kWorkspaceMenuUrl) ||
      contents->GetController().GetPendingEntry()) {
    return nullptr;
  }
  auto* tag = WorkspaceMenuTag::FromWebContents(contents);
  return tag ? &tag->invoke() : nullptr;
}

void RegisterTapeKeepSheet(content::WebContents& contents,
                           std::string channel,
                           base::OnceClosure dismiss) {
  TapeKeepSheetTag::CreateForWebContents(&contents, std::move(channel),
                                         std::move(dismiss));
}

const std::string* GetTapeKeepSheetChannel(content::RenderFrameHost& frame) {
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  if (!contents || contents->GetPrimaryMainFrame() != &frame ||
      !frame.IsActive() || !frame.IsRenderFrameLive() || !frame.GetWebUI() ||
      frame.IsErrorDocument() ||
      frame.GetLastCommittedURL() != GURL(kTapeKeepSheetUrl) ||
      !frame.GetLastCommittedOrigin().IsSameOriginWith(
          GURL(kTapeKeepSheetUrl)) ||
      contents->GetController().GetPendingEntry()) {
    return nullptr;
  }
  auto* tag = TapeKeepSheetTag::FromWebContents(contents);
  return tag ? &tag->channel() : nullptr;
}

void MaybeAddWorkspaceMenuThrottle(
    content::NavigationThrottleRegistry& registry) {
  auto* contents = registry.GetNavigationHandle().GetWebContents();
  if (WorkspaceMenuTag::FromWebContents(contents)) {
    registry.AddThrottle(
        std::make_unique<WindowSheetThrottle>(registry, kWorkspaceMenuUrl));
  } else if (TapeKeepSheetTag::FromWebContents(contents)) {
    registry.AddThrottle(
        std::make_unique<WindowSheetThrottle>(registry, kTapeKeepSheetUrl));
  }
}

}  // namespace magican::startup
