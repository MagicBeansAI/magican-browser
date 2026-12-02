// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_URL_HANDLER_MAC_H_
#define CHROME_BROWSER_MAGICAN_OS_URL_HANDLER_MAC_H_

#include "base/functional/callback_forward.h"
#include "chrome/browser/magican/os/url_handler.h"

@class NSURL;

namespace magican::os {

class MacUrlHandler final : public UrlHandler {
 public:
  using OpenReply = base::OnceCallback<void(OsResult<void>)>;

  OsAvailability Availability() const override;
  OsResult<void> Open(const GURL& url) override;

  // Forward the already-rewritten native URL without another canonicalization
  // pass. The caller admits the destination and owns any user-facing errors.
  void OpenAsync(NSURL* url, OpenReply reply);

  // OpenAsync, but only with Magican Desktop itself
  // (ai.magicbeans.magican.desktop), never LaunchServices' default handler
  // for the scheme: a magican-desktop: link can carry a one-time enrollment
  // credential, and once Desktop is retired any app could register the
  // scheme. kUnavailable when no Desktop is installed.
  void OpenWithDesktopAsync(NSURL* url, OpenReply reply);
};

MacUrlHandler& BrowserUrlHandler();

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_URL_HANDLER_MAC_H_
