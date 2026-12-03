// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_IMPORT_IMPORT_CONSTANTS_H_
#define CHROME_BROWSER_MAGICAN_IMPORT_IMPORT_CONSTANTS_H_

#include "url/gurl.h"

namespace magican::browser_import {

// The import page (design section 5, appendix A.1): its own WebUI host and
// message handler, reached as magican://import and through the redirects
// from chrome://settings/importData and the Import menu command.
inline constexpr char kImportHost[] = "magican-import";
inline constexpr char kImportUrl[] = "chrome://magican-import/";
inline constexpr char kImportAliasHost[] = "import";

inline GURL ImportFromWelcomeUrl() {
  return GURL(kImportUrl).Resolve("#from-welcome");
}

inline GURL SafariImportFromWelcomeUrl() {
  return GURL(kImportUrl).Resolve("#from-welcome-safari");
}

}  // namespace magican::browser_import

#endif  // CHROME_BROWSER_MAGICAN_IMPORT_IMPORT_CONSTANTS_H_
