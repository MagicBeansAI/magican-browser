// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_URL_HANDLER_MAC_H_
#define CHROME_BROWSER_MAGICAN_OS_URL_HANDLER_MAC_H_

#include <sys/types.h>

#include "base/functional/callback_forward.h"
#include "chrome/browser/magican/os/url_handler.h"

#ifdef __OBJC__
@class NSURL;
#else
class NSURL;
#endif

namespace magican::os {

class MacUrlHandler final : public UrlHandler {
 public:
  using OpenReply = base::OnceCallback<void(OsResult<void>)>;

  OsAvailability Availability() const override;
  OsResult<void> Open(const GURL& url) override;

  // Forward the already-rewritten native URL without another canonicalization
  // pass. The caller admits the destination and owns any user-facing errors.
  void OpenAsync(NSURL* url, OpenReply reply);

};

// Whether `bundle` is Magican Desktop as Magic Beans signs it: anchored to
// Apple, Team ID 5DA85B4AXM, identifier ai.magicbeans.magican.desktop (the
// requirement contextual_assist_focus_mac.mm checks on a running process).
// A static check of the bundle's signature on disk (all architectures, no
// resource scan, no network access). Blocking, but short.
bool IsSignedDesktopBundle(NSURL* bundle);

// Whether the running process `pid` is Magican Desktop as Magic Beans signs
// it, checked on the live process (SecCodeCopyGuestWithAttributes), not on
// whatever is at its bundle path now: after a DMG drag that path holds the
// browser (Fable r3-1). A process whose bundle was replaced on disk may
// fail this check; callers then treat it as unverified, never as gone.
bool IsSignedDesktopProcess(pid_t pid);

MacUrlHandler& BrowserUrlHandler();

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_URL_HANDLER_MAC_H_
