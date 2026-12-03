// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_URL_HANDLER_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_URL_HANDLER_LINUX_H_

#include "chrome/browser/magican/os/url_handler.h"

// The Linux UrlHandler (P7-linux L12, plans/work/out/design-C1impl-p7-linux.md
// §1). It hands a URL to the desktop's default handler through
// platform_util::OpenExternal, which tries the OpenURI portal first and then
// xdg-open. That function lives in //chrome/browser, which depends on this
// target, so the browser registers it at startup instead of this target
// depending on it.
namespace magican::os {

// Opens `url` in the desktop's default manner. UI thread only.
using ExternalUrlOpener = void (*)(const GURL& url);

// Registers the opener (platform_util::OpenExternal). Called once, on the UI
// thread, from the browser's main parts. Null clears it.
void SetExternalUrlOpener(ExternalUrlOpener opener);

class LinuxUrlHandler final : public UrlHandler {
 public:
  // kSupported once an opener is registered.
  OsAvailability Availability() const override;
  // The destination is the caller's to admit. An invalid URL is refused.
  // The opener reports no result, so a handler that fails to launch is not
  // seen here; nothing about the URL is logged.
  OsResult<void> Open(const GURL& url) override;
};

LinuxUrlHandler& BrowserUrlHandler();

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_URL_HANDLER_LINUX_H_
