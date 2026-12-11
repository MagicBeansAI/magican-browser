// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_URL_H_
#define CHROME_BROWSER_MAGICAN_URL_H_

#include <string>

class GURL;

namespace chrome {

// Magican: Desktop actions are reserved outside the web UI.
bool IsMagicanDesktopLink(const GURL& url);

// The document path for an ordinary magican:// alias. Query and fragment
// remain on the source URL. Invalid aliases and desktop actions have no path.
std::string MagicanAppPathForAlias(const GURL& url);

// Returns the public URL of an app document or old alias. Other URLs are
// returned verbatim. This is for display and browser-initiated app openers.
GURL PublicMagicanAppUrl(const GURL& url);

// Matches both old packaged documents and public Feed aliases.
bool IsMagicanFeedTabUrl(const GURL& url);
bool IsPlainMagicanFeedTabUrl(const GURL& url);

}  // namespace chrome

#endif  // CHROME_BROWSER_MAGICAN_URL_H_
