// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_URL_POLICY_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_URL_POLICY_H_

class GURL;

namespace magican::automation {

// Whether the restricted client may attach to, list, or let a tab navigate
// to `url`. This copies what chrome.debugger allowed an extension
// (chrome/browser/extensions/api/debugger/debugger_api.cc:197-249 and
// PermissionsData::IsRestrictedUrl), without the //extensions dependency
// (spec §5, SD6). It is an allowlist: web schemes are allowed, and WebUI,
// DevTools, extension pages, local files, the Web Store and anything else
// are refused.
bool MayAttachToURL(const GURL& url, bool is_webui);

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_URL_POLICY_H_
