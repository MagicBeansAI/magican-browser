// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_CAPTURE_H_
#define CHROME_BROWSER_MAGICAN_OS_CAPTURE_H_

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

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

// One encoded screen frame from Capture::CaptureScreen.
struct ScreenCapture {
  ScreenCapture();
  ScreenCapture(ScreenCapture&&);
  ScreenCapture& operator=(ScreenCapture&&);
  ~ScreenCapture();

  std::vector<uint8_t> png;
  int width = 0;
  int height = 0;
};

class Capture {
 public:
  virtual ~Capture() = default;
  virtual OsAvailability Availability() const;

  using WindowReply = base::OnceCallback<void(OsResult<WindowCapture>)>;
  using ScreenReply = base::OnceCallback<void(OsResult<ScreenCapture>)>;

  // Browser host route. Display and region are already validated by the
  // caller. Its worker owns the output bounds and the process runner.
  virtual OsResult<Command> ScreenCommand(const base::FilePath& output,
                                          std::optional<int> display,
                                          std::string_view region) const;
  // In-process capture, for a platform with no capture command (Linux). The
  // host calls it when ScreenCommand answers kUnsupported. Display and
  // region are validated as for ScreenCommand; display is 1-based and region
  // is "x,y,w,h". The default replies kUnsupported at once. The adapter
  // documents its reply sequence.
  virtual void CaptureScreen(std::optional<int> display,
                             std::string_view region,
                             ScreenReply reply) const;
  // Accessory. Sample on the AppKit main sequence before hiding the HUD.
  virtual OsResult<base::ProcessId> FrontmostWindowOwner() const;
  // Capture only the supplied process's current eligible onscreen window.
  // The caller retains consent, lease and publication checks.
  virtual void CaptureFrontWindow(base::ProcessId pid, WindowReply reply) const;
};

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_CAPTURE_H_
