// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_CAPTURE_H_
#define CHROME_BROWSER_MAGICAN_OS_CAPTURE_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/process/process_handle.h"
#include "base/values.h"
#include "chrome/browser/magican/os/command.h"
#include "chrome/browser/magican/os/os_capability.h"

namespace magican::os {

struct WindowCapture {
  base::DictValue metadata;
  std::string base64;
};
class Capture {
 public:
  virtual ~Capture() = default;
  virtual OsAvailability Availability() const;

  using WindowReply = base::OnceCallback<void(OsResult<WindowCapture>)>;

  // Browser host route. Display and region are already validated by the
  // caller. Its worker owns the output bounds and the process runner.
  virtual OsResult<Command> ScreenCommand(const base::FilePath& output,
                                          std::optional<int> display,
                                          std::string_view region) const;
  // Accessory. Sample on the AppKit main sequence before hiding the HUD.
  virtual OsResult<base::ProcessId> FrontmostWindowOwner() const;
  // Capture only the supplied process's current eligible onscreen window.
  // The caller retains consent, lease and publication checks.
  virtual void CaptureFrontWindow(base::ProcessId pid, WindowReply reply) const;
};

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_CAPTURE_H_
