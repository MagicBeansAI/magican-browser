// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_SUPERVISOR_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_SUPERVISOR_H_

#include <memory>

#include "base/values.h"

namespace magican::helpers {

// Lives on the browser UI sequence and stops before ThreadPool shutdown.
class Supervisor {
 public:
  static std::unique_ptr<Supervisor> MaybeStart();
  virtual ~Supervisor() = default;

  // UI-sequence surface for the trusted This Mac hotkey settings.
  virtual base::DictValue GetGestureMapping() const = 0;
  virtual void SetShortcutRecording(bool recording) = 0;

 protected:
  Supervisor() = default;
};

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_SUPERVISOR_H_
