// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_BROWSER_UI_EVERYDAY_MAGIC_FRAMES_H_
#define CHROME_BROWSER_MAGICAN_BROWSER_UI_EVERYDAY_MAGIC_FRAMES_H_

#include <optional>
#include <string_view>

#include "content/public/browser/url_data_source.h"

class GURL;

namespace content {
class BrowserContext;
}

namespace magican::browser_ui {

// Reserves the wrapper namespace, including malformed paths, against SPA
// fallback. This accepts paths with or without a leading slash.
bool IsEverydayMagicFrameRoute(std::string_view path);

std::optional<content::URLDataSource::HtmlDocument>
ReadEverydayMagicFrameDocument(const GURL& url,
                               content::BrowserContext* context);

// Checks a throttled child navigation of the Ear WebContents. Chromium's
// synchronous initial empty document is created without a navigation throttle.
bool IsEverydayMagicEarChildNavigation(const GURL& parent,
                                       const GURL& child,
                                       content::BrowserContext* context);

}  // namespace magican::browser_ui

#endif  // CHROME_BROWSER_MAGICAN_BROWSER_UI_EVERYDAY_MAGIC_FRAMES_H_
