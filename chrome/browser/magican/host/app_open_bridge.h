// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HOST_APP_OPEN_BRIDGE_H_
#define CHROME_BROWSER_MAGICAN_HOST_APP_OPEN_BRIDGE_H_

#include <string_view>

namespace magican::shell {

// One app-open from POST /host/app/open. Callable on the gateway
// accept thread. Copy `path` before posting: the view dies with this
// call. Post to the UI thread and return without waiting.
//
// `/attention` and `/approvals`, including attention_item, approval_id,
// or correlation_id, open the attention window. Every other path opens
// a tab. True means the open was posted. False means the shell
// controller is absent and nothing was posted.
//
// `path` is trimmed, non-empty, at most 2048 bytes, and free of ASCII
// controls. The .cc definition is weak. C2's strong OpenAppPath in
// magican_shell_controller.cc overrides it when the shell is linked.
bool OpenAppPath(std::string_view path);

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_HOST_APP_OPEN_BRIDGE_H_
