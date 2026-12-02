// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_URL_H_
#define CHROME_BROWSER_MAGICAN_URL_H_

class GURL;

namespace chrome {

// Magican: Desktop actions are reserved outside the web UI.
bool IsMagicanDesktopLink(const GURL& url);

}  // namespace chrome

#endif  // CHROME_BROWSER_MAGICAN_URL_H_
