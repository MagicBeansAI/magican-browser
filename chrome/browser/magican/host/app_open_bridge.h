// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HOST_APP_OPEN_BRIDGE_H_
#define CHROME_BROWSER_MAGICAN_HOST_APP_OPEN_BRIDGE_H_

#include <string_view>

#include "base/functional/callback.h"

namespace magican::host {

// What the opener did with a path. ReplyForAppOpen maps each outcome to
// one fixed reply.
enum class AppOpenResult {
  // The open was posted to the UI thread. 200 {"ok":true}.
  kPosted,
  // The shell is running but would refuse this path. Nothing was posted.
  // 400 {"error":"refused","ok":false}, with no detail of why.
  kRefused,
  // The shell is absent, or the post failed. Nothing was posted. 503.
  kShellAbsent,
};

// Shell startup installs the opener. The gateway accept thread runs it.
// Decide kRefused there, without waiting on the UI thread. Otherwise copy
// `path` before posting (the view dies with this call), post to the UI
// thread and return without waiting.
//
// `path` is trimmed, non-empty, at most 2048 bytes, and free of ASCII
// controls. `/attention` and `/approvals`, including attention_item,
// approval_id, or correlation_id, open the attention window. Every
// other path opens a tab.
//
// An empty callback clears the hook. The route then uses the stand-in,
// which returns kShellAbsent and posts nothing. This target does not
// define magican::shell::OpenAppPath.
using OpenAppPathHandler =
    base::RepeatingCallback<AppOpenResult(std::string_view path)>;

void SetOpenAppPathHandler(OpenAppPathHandler handler);

// ServeChecked passes this to ReplyForAppOpen.
AppOpenResult OpenRegisteredAppPath(std::string_view path);

// The count of approvals waiting for the user, pushed by the engine for the
// shell's tray and notification (P7-linux: nothing else produces it there; on
// macOS the notify overlay does). Same contract as the app-open hook: the
// shell installs it, the gateway accept thread runs it and never waits, an
// empty callback clears it. kPosted means the count was handed to the UI
// thread; kShellAbsent means no shell is running.
using PendingApprovalsHandler =
    base::RepeatingCallback<AppOpenResult(unsigned int count)>;

void SetPendingApprovalsHandler(PendingApprovalsHandler handler);

// ServeChecked passes this to ReplyForPendingApprovals.
AppOpenResult ReportRegisteredPendingApprovals(unsigned int count);

}  // namespace magican::host

#endif  // CHROME_BROWSER_MAGICAN_HOST_APP_OPEN_BRIDGE_H_
