// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings/settings_service.h"

#include <unistd.h>

#include <memory>
#include <optional>
#include <string>

#include "base/command_line.h"
#include "base/environment.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/test/scoped_command_line.h"
#include "base/test/task_environment.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "ui/gfx/switches.h"

namespace magican::settings {
namespace {

// T5: a --headless browser (the fenced instance) never binds the user's
// settings socket; the user's own browser owns it.
TEST(MagicanSettingsServiceTest, HeadlessBrowserDoesNotListen) {
  // sun_path is 104 bytes: a short root, as settings_server_unittest.cc.
  const base::FilePath home(base::FilePath("/tmp").Append(
      "g2svc-" + std::to_string(getpid())));
  base::DeletePathRecursively(home);
  std::unique_ptr<base::Environment> env = base::Environment::Create();
  const std::optional<std::string> old_home = env->GetVar("HOME");
  ASSERT_TRUE(env->SetVar("HOME", home.value()));
  base::test::ScopedCommandLine command_line;
  command_line.GetProcessCommandLine()->AppendSwitch(switches::kHeadless);
  base::test::TaskEnvironment task_environment;

  MaybeStartSettingsBridge();
  EXPECT_FALSE(base::PathExists(SettingsSocketForHome(home, "macos")));

  if (old_home) {
    env->SetVar("HOME", *old_home);
  } else {
    env->UnSetVar("HOME");
  }
  base::DeletePathRecursively(home);
}

}  // namespace
}  // namespace magican::settings
