// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings/settings_service.h"

#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/scoped_environment_variable_override.h"
#include "base/test/scoped_command_line.h"
#include "base/test/task_environment.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "ui/gfx/switches.h"

namespace magican::settings {
namespace {

// T5: a --headless browser (the fenced instance) never binds the user's
// settings socket; the user's own browser owns it.
TEST(MagicanSettingsServiceTest, HeadlessBrowserDoesNotListen) {
  base::ScopedTempDir temp;
  ASSERT_TRUE(temp.CreateUniqueTempDir());
  const base::FilePath run =
      base::MakeAbsoluteFilePath(temp.GetPath()).Append("ipc");
  base::ScopedEnvironmentVariableOverride override_path("MAGICIAN_RUN_DIR",
                                                        run.value());
  base::test::ScopedCommandLine command_line;
  command_line.GetProcessCommandLine()->AppendSwitch(switches::kHeadless);
  base::test::TaskEnvironment task_environment;

  MaybeStartSettingsBridge();
  EXPECT_FALSE(base::PathExists(run));
}

}  // namespace
}  // namespace magican::settings
