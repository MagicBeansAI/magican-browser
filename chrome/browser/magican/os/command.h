// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_COMMAND_H_
#define CHROME_BROWSER_MAGICAN_OS_COMMAND_H_

#include "base/command_line.h"
#include "base/time/time.h"

namespace magican::os {

// Description only. The original caller's runner owns spawning, timeout,
// cancellation and reaping.
struct Command {
  base::CommandLine argv;
  base::TimeDelta timeout;
};

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_COMMAND_H_
