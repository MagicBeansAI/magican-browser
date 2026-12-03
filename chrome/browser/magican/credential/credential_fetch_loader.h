// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_FETCH_LOADER_H_
#define CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_FETCH_LOADER_H_

#include <memory>

#include "base/time/time.h"
#include "chrome/browser/magican/credential/credential_request.h"

namespace magican::credential {

// FetchTransport over network::SimpleURLLoader on the browser's system
// network context (P7-linux L4; the macOS counterpart is credential_mac.mm's
// NSURLSession transport). The loader runs on the UI thread; Send blocks its
// worker on a WaitableEvent for at most `budget` plus a margin. It sends no
// cookies or other credentials, uses no cache, caps the body at
// kMaxResponseBodyBytes and does not follow a redirect: the 3xx status and
// its Location come back with an empty body. Loopback bypasses the proxy.
//
// Send must not run on the UI thread, and its task needs base::MayBlock()
// and base::WithBaseSyncPrimitives().
std::unique_ptr<FetchTransport> CreateUrlLoaderFetchTransport(
    base::TimeDelta budget);

}  // namespace magican::credential

#endif  // CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_FETCH_LOADER_H_
