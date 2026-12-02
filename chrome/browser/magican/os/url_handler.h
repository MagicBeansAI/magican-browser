// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_URL_HANDLER_H_
#define CHROME_BROWSER_MAGICAN_OS_URL_HANDLER_H_

#include "chrome/browser/magican/os/os_capability.h"
#include "url/gurl.h"

namespace magican::os {

class UrlHandler {
 public:
  virtual ~UrlHandler() = default;
  virtual OsAvailability Availability() const;
  // Existing AppKit UI callers only, after validating the destination.
  virtual OsResult<void> Open(const GURL& url);
};

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_URL_HANDLER_H_
