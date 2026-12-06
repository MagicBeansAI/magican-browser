// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_CUA_DAEMON_CHANNEL_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_CUA_DAEMON_CHANNEL_H_

#include <stddef.h>

#include <optional>

#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
#include "base/time/time.h"
#include "base/values.h"

namespace magican::apps_owner {

// Each request and response is one newline-terminated JSON object. The caller
// authenticates the socket and settles any dispatched work on a null result.
base::ScopedFD ConnectCuaDaemon(const base::FilePath& path,
                                base::TimeTicks deadline,
                                int wake_fd);

std::optional<base::DictValue> ExchangeCuaRequest(
    int socket,
    const base::DictValue& request,
    size_t response_limit,
    base::TimeTicks deadline,
    int wake_fd,
    int cancel_fd = -1);

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_CUA_DAEMON_CHANNEL_H_
