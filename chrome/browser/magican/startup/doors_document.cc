// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/doors_document.h"

#include "base/memory/weak_ptr.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/common/magican_ui_origin.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_user_data.h"
#include "url/origin.h"

namespace magican::startup {
namespace {

class DoorsDocumentOwner
    : public content::WebContentsUserData<DoorsDocumentOwner> {
 public:
  BrowserWindowInterface* window() const { return window_.get(); }

 private:
  friend class content::WebContentsUserData<DoorsDocumentOwner>;
  DoorsDocumentOwner(content::WebContents* contents,
                     BrowserWindowInterface& window)
      : WebContentsUserData(*contents), window_(window.GetWeakPtr()) {}

  const base::WeakPtr<BrowserWindowInterface> window_;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(DoorsDocumentOwner);

}  // namespace

void RegisterDoorsDocument(content::WebContents& contents,
                           BrowserWindowInterface& window) {
  DoorsDocumentOwner::CreateForWebContents(&contents, window);
}

BrowserWindowInterface* DoorsOwnerForDocument(content::RenderFrameHost& frame) {
  const auto& url = frame.GetLastCommittedURL();
  if (!frame.GetWebUI() || frame.IsErrorDocument() || !frame.IsActive() ||
      !chrome::IsPackagedMagicanUiUrl(url) ||
      url.GetWithoutRef() != GURL(chrome::kPackagedMagicanUiOrigin)
                                 .Resolve(chrome::kLoomPeekPath) ||
      !frame.GetLastCommittedOrigin().IsSameOriginWith(url)) {
    return nullptr;
  }
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  if (!contents || contents->GetPrimaryMainFrame() != &frame) {
    return nullptr;
  }
  const auto* owner = DoorsDocumentOwner::FromWebContents(contents);
  auto* window = owner ? owner->window() : nullptr;
  if (!window || window->IsDeleteScheduled() ||
      window->GetType() != BrowserWindowInterface::TYPE_NORMAL) {
    return nullptr;
  }
  auto* profile = window->GetProfile();
  return profile && profile == contents->GetBrowserContext() &&
                 profile->IsRegularProfile() && !profile->IsOffTheRecord()
             ? window
             : nullptr;
}

}  // namespace magican::startup
