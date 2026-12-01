// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_MAC_H_
#define CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_MAC_H_

#include <memory>

#include "chrome/browser/magican/credential/credential_request.h"

namespace magican::credential {

std::unique_ptr<SessionSource> CreateLoginKeychain();
std::unique_ptr<FetchTransport> CreateUrlSessionTransport();
std::unique_ptr<TccStatusSource> CreateMacTccStatus();

}  // namespace magican::credential

#endif  // CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_MAC_H_
