// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_BROWSER_UI_VIBEDEV_PREVIEW_FRAME_H_
#define CHROME_BROWSER_MAGICAN_BROWSER_UI_VIBEDEV_PREVIEW_FRAME_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/functional/callback_forward.h"
#include "content/public/browser/url_data_source.h"

class GURL;

namespace content {
class BrowserContext;
class NavigationThrottleRegistry;
class RenderFrameHost;
}  // namespace content

namespace magican::browser_ui {

bool IsVibeDevPreviewFramePath(std::string_view path);

// The caller must already have verified this exact endpoint for the current
// Studio document. The scope check runs on UI, and the listener check runs on
// a worker and must verify the original project, engine and generation.
GURL IssueVibeDevPreviewFrame(content::RenderFrameHost& owner,
                              const GURL& endpoint,
                              std::string identity,
                              base::RepeatingCallback<bool()> scope_current,
                              base::RepeatingCallback<bool()> listener_current);

std::optional<content::URLDataSource::HtmlDocument> ReadVibeDevPreviewFrame(
    const GURL& url,
    content::BrowserContext* context);

struct VibeDevPickedElement {
  std::string frame_url;
  std::string tag;
  std::string selector;
  std::string text;
};

// Only called from the trusted Studio host after consuming a user gesture.
// The point is relative to the viewport of the browser-owned preview.
void PickVibeDevPreviewElement(content::RenderFrameHost& owner,
                               double x,
                               double y,
                               base::OnceCallback<void(bool)> done);

std::optional<VibeDevPickedElement> ReadVibeDevPickedElement(
    content::RenderFrameHost& owner);

void MaybeAddVibeDevPreviewFrameThrottle(
    content::NavigationThrottleRegistry& registry);

}  // namespace magican::browser_ui

#endif  // CHROME_BROWSER_MAGICAN_BROWSER_UI_VIBEDEV_PREVIEW_FRAME_H_
