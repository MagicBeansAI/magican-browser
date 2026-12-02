// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HOST_APP_OPEN_BRIDGE_H_
#define CHROME_BROWSER_MAGICAN_HOST_APP_OPEN_BRIDGE_H_

#include <string_view>

#include "base/functional/callback.h"

namespace magican::host {

// Shell startup installs the opener. The gateway accept thread runs it.
// Copy `path` before posting: the view dies with this call. Post to the
// UI thread and return without waiting. True means the open was posted.
// False means the shell is absent and nothing was posted.
//
// `path` is trimmed, non-empty, at most 2048 bytes, and free of ASCII
// controls. `/attention` and `/approvals`, including attention_item,
// approval_id, or correlation_id, open the attention window. Every
// other path opens a tab.
//
// An empty callback clears the hook. The route then uses the stand-in,
// which returns false and posts nothing. This target does not define
// magican::shell::OpenAppPath.
using OpenAppPathHandler =
    base::RepeatingCallback<bool(std::string_view path)>;

void SetOpenAppPathHandler(OpenAppPathHandler handler);

// ServeChecked passes this to ReplyForAppOpen.
bool OpenRegisteredAppPath(std::string_view path);

}  // namespace magican::host

#endif  // CHROME_BROWSER_MAGICAN_HOST_APP_OPEN_BRIDGE_H_
