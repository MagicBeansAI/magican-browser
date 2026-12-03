// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HOST_TOKEN_FILES_H_
#define CHROME_BROWSER_MAGICAN_HOST_TOKEN_FILES_H_

#include "build/build_config.h"

#if BUILDFLAG(IS_MAC)
#include <sys/mount.h>
#else
#include <sys/vfs.h>
#endif

#include <string>

#include "base/files/file_path.h"
#include "base/functional/function_ref.h"
#include "base/types/expected.h"

namespace magican::host {

struct GatewayTokens {
  std::string host;
  std::string messages;
};

base::FilePath ResolveGatewayRuntimeRoot();
bool BrowserOwnsHostGateway(const base::FilePath& root);

enum class TokenPublishError { kUnavailable, kOwnershipIgnored };

// Call only once the public listener has bound successfully. The statfs
// callback is injectable to exercise mount policy without remounting a disk.
base::expected<GatewayTokens, TokenPublishError> PublishGatewayTokens(
    const base::FilePath& root,
    base::FunctionRef<int(int, struct statfs*)> stat_volume = &fstatfs);

}  // namespace magican::host

#endif  // CHROME_BROWSER_MAGICAN_HOST_TOKEN_FILES_H_
