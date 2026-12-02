// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/container_keyring.h"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "chrome/browser/magican/runtime/container_keyring_script.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

using Args = std::vector<std::string>;

ToolResult Exited(int code, std::string out = "", std::string err = "") {
  ToolResult result;
  result.launched = true;
  result.exit_code = code;
  result.out = std::move(out);
  result.err = std::move(err);
  return result;
}

TEST(MagicanContainerKeyring, ArgvIsTaurisWithoutTheMigrationAnchor) {
  const Args args = KeyringProvisionerArgs(
      ContainerTool::kAppleContainer,
      base::FilePath("/opt/homebrew/bin/container"),
      base::FilePath("/Users/u/MagicianNotes"), "magician", "img:1");
  EXPECT_EQ(args,
            (Args{"-c", kContainerKeyringProvisioner, "--data-dir",
                  "/Users/u/MagicianNotes", "--runtime", "apple-container",
                  "--engine", "/opt/homebrew/bin/container", "--container",
                  "magician", "--image", "img:1"}));
  EXPECT_EQ(KeyringProvisionerArgs(ContainerTool::kDocker,
                                   base::FilePath("/usr/local/bin/docker"),
                                   base::FilePath("/d"), "m", "i")[5],
            "docker");
}

// The embedded copy never selects the macOS Keychain migration.
TEST(MagicanContainerKeyring, TheEmbeddedScriptNeverMigratesTheKeychain) {
  const std::string_view script = kContainerKeyringProvisioner;
  EXPECT_NE(script.find("        migration_source = None  # Magican Browser: "
                        "no macOS Keychain migration.\n"),
            std::string_view::npos);
  EXPECT_EQ(script.find("\"macos-keychain\" if sys.platform"),
            std::string_view::npos);
  // The rest is the original's: its entry point and refusals are there.
  EXPECT_TRUE(script.starts_with("#!/usr/bin/env python3\n"));
  EXPECT_TRUE(script.ends_with("    sys.exit(main())\n"));
  EXPECT_NE(script.find("explicitly migrate its existing keyring"),
            std::string_view::npos);
}

TEST(MagicanContainerKeyring, ReadsThePlansLaunchArgs) {
  const auto plan = KeyringPlanFrom(Exited(
      0,
      "{\"version\": 1, \"runtime_root\": \"/d\", \"state_dir\": \"/k/s\", "
      "\"password_file\": \"/k/p\", \"launch_args\": [\"-v\", \"/d:/data\", "
      "\"-e\", \"MAGICIAN_KEYRING_STATE_DIR=/keyring\"]}\n"));
  ASSERT_TRUE(plan.has_value());
  EXPECT_EQ(*plan, (Args{"-v", "/d:/data", "-e",
                         "MAGICIAN_KEYRING_STATE_DIR=/keyring"}));
}

TEST(MagicanContainerKeyring, BadPlansAreTaurisError) {
  for (const char* out : {"", "not json", "{}", "{\"launch_args\": \"-v\"}",
                          "{\"launch_args\": [\"-v\", 1]}", "[]"}) {
    EXPECT_EQ(KeyringPlanFrom(Exited(0, out)),
              base::unexpected(std::string(kKeyringBadPlan)))
        << out;
  }
}

TEST(MagicanContainerKeyring, FailuresAreTaurisTexts) {
  EXPECT_EQ(KeyringPlanFrom(ToolResult()),
            base::unexpected(std::string(kKeyringNeedsPython)));
  ToolResult hung = Exited(-1);
  hung.timed_out = true;
  EXPECT_EQ(KeyringPlanFrom(hung),
            base::unexpected(std::string(kKeyringTimedOut)));
  EXPECT_EQ(KeyringPlanFrom(Exited(
                1, "", "Container keyring provisioning failed: KeyError\n")),
            base::unexpected(std::string(
                "Container keyring provisioning failed: KeyError")));
  EXPECT_EQ(
      KeyringPlanFrom(Exited(1)),
      base::unexpected(std::string("Container keyring provisioning failed")));
}

// X1 r2 I1: a line the provisioner did not write itself may carry what it
// read from the old container's environment, so it is never passed on.
TEST(MagicanContainerKeyring, OnlyTheProvisionersOwnLineIsPassedOn) {
  for (const char* err :
       {"Traceback (most recent call last):\n  File \"<string>\"\n",
        "OPENAI_API_KEY=sk-open-123\n", "sk-open-1\n",
        "container keyring provisioning failed: sk-open-123\n"}) {
    EXPECT_EQ(KeyringPlanFrom(Exited(1, "sk-open-123", err)),
              base::unexpected(std::string(
                  "Container keyring provisioning failed (exit 1)")))
        << err;
  }
}

TEST(MagicanContainerKeyring, AKeychainMigrationSaysToUseMagicanDesktop) {
  for (const char* reason :
       {"Runtime already has system state; restore or explicitly migrate its "
        "existing keyring",
        "Runtime keyring migration is incomplete; retry it before starting "
        "the service"}) {
    const std::string line =
        std::string("Container keyring provisioning failed: ") + reason;
    EXPECT_EQ(KeyringPlanFrom(Exited(1, "", line + "\n")),
              base::unexpected(line + " " + kKeyringNeedsDesktopMigration));
  }
}

}  // namespace
}  // namespace magican::runtime
