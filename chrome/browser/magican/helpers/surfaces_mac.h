// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_SURFACES_MAC_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_SURFACES_MAC_H_

#include <sys/types.h>

#include <string>

#include "base/functional/callback.h"
#include "chrome/browser/magican/helpers/wire.h"

namespace magican::helpers {

using SurfaceStateCallback = base::RepeatingCallback<
    void(std::string label, std::string lease, std::string state)>;

// Called only by the helper, on the AppKit thread, after the browser's
// handshake. All surfaces and their leases die with that connection.
Message HandleSurfaceRequest(
    const Message& request,
    const SurfaceStateCallback& emit_state,
    const base::RepeatingCallback<void(Message)>& emit_event);
// Configured on the AppKit sequence after mutual peer authentication.
void SetSurfaceBrowserPid(pid_t pid);
void CloseSurfaces();

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_SURFACES_MAC_H_
