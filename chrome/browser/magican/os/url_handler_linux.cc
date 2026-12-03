// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/url_handler_linux.h"

#include "base/no_destructor.h"

namespace magican::os {

namespace {

ExternalUrlOpener g_opener = nullptr;

}  // namespace

void SetExternalUrlOpener(ExternalUrlOpener opener) {
  g_opener = opener;
}

OsAvailability LinuxUrlHandler::Availability() const {
  return g_opener ? OsAvailability::kSupported : OsAvailability::kUnsupported;
}

OsResult<void> LinuxUrlHandler::Open(const GURL& url) {
  if (!url.is_valid()) {
    return base::unexpected(OsFailure{OsError::kInvalidArgument, {}});
  }
  if (!g_opener) {
    return base::unexpected(OsFailure{OsError::kUnavailable, {}});
  }
  g_opener(url);
  return {};
}

LinuxUrlHandler& BrowserUrlHandler() {
  static base::NoDestructor<LinuxUrlHandler> handler;
  return *handler;
}

}  // namespace magican::os
