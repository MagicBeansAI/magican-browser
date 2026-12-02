// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HOST_TOKEN_FILES_H_
#define CHROME_BROWSER_MAGICAN_HOST_TOKEN_FILES_H_

#include <optional>
#include <string>

#include "base/files/file_path.h"

namespace magican::host {

struct GatewayTokens {
  std::string host;
  std::string messages;
};

base::FilePath ResolveGatewayRuntimeRoot();
bool BrowserOwnsHostGateway(const base::FilePath& root);

// Call only once the public listener has bound successfully.
std::optional<GatewayTokens> PublishGatewayTokens(const base::FilePath& root);

}  // namespace magican::host

#endif  // CHROME_BROWSER_MAGICAN_HOST_TOKEN_FILES_H_
