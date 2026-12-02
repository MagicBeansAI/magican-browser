// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/common/headless_gate.h"

#include "base/command_line.h"
#include "base/test/scoped_command_line.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "ui/gfx/switches.h"

namespace magican {
namespace {

TEST(MagicanHeadlessGateTest, SkipsOnlyOnAHeadlessBrowser) {
  base::test::ScopedCommandLine command_line;
  EXPECT_FALSE(SkipDesktopSingletonWhenHeadless("settings bridge"));
  command_line.GetProcessCommandLine()->AppendSwitch(switches::kHeadless);
  EXPECT_TRUE(SkipDesktopSingletonWhenHeadless("settings bridge"));
}

}  // namespace
}  // namespace magican
