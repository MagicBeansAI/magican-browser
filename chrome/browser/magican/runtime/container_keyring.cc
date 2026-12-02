// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/container_keyring.h"

#include <array>
#include <optional>
#include <utility>

#include "base/files/file_util.h"
#include "base/json/json_reader.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/container_keyring_script.h"
#include "chrome/browser/magican/runtime/host_prerequisites.h"

namespace magican::runtime {
namespace {

// The provisioner's refusals of a data folder that needs the Keychain
// migration (prepare-container-keyring.py:103,127).
constexpr std::array<std::string_view, 2> kMigrationRefusals = {
    "explicitly migrate its existing keyring",
    "Runtime keyring migration is incomplete"};

// The one line the provisioner prints on failure: a ProvisionError's fixed
// text or an exception's type name, never subprocess output
// (prepare-container-keyring.py:501-504).
constexpr std::string_view kKeyringFailurePrefix =
    "Container keyring provisioning failed: ";

}  // namespace

std::string_view KeyringRuntimeName(ContainerTool tool) {
  switch (tool) {
    case ContainerTool::kAppleContainer:
      return "apple-container";
    case ContainerTool::kDocker:
      return "docker";
  }
  return "docker";
}

std::vector<std::string> KeyringProvisionerArgs(ContainerTool tool,
                                                const base::FilePath& engine,
                                                const base::FilePath& data_dir,
                                                std::string_view container,
                                                std::string_view image) {
  return {"-c",          kContainerKeyringProvisioner,
          "--data-dir",  data_dir.value(),
          "--runtime",   std::string(KeyringRuntimeName(tool)),
          "--engine",    engine.value(),
          "--container", std::string(container),
          "--image",     std::string(image)};
}

base::expected<std::vector<std::string>, std::string> KeyringPlanFrom(
    const ToolResult& result) {
  if (!result.launched) {
    return base::unexpected(kKeyringNeedsPython);
  }
  if (result.timed_out) {
    return base::unexpected(kKeyringTimedOut);
  }
  if (result.exit_code != 0) {
    // The provisioner inspects the old container, whose environment holds
    // the API keys, so only its own credential-free line is passed on (X1
    // r2 I1). Anything else, such as a Python traceback, is a fixed text.
    std::string error(FirstLine(result.err));
    if (error.empty()) {
      error = "Container keyring provisioning failed";
    } else if (!error.starts_with(kKeyringFailurePrefix)) {
      error = base::StrCat({"Container keyring provisioning failed (exit ",
                            base::NumberToString(result.exit_code), ")"});
    }
    for (std::string_view refusal : kMigrationRefusals) {
      if (error.find(refusal) != std::string::npos) {
        base::StrAppend(&error, {" ", kKeyringNeedsDesktopMigration});
        break;
      }
    }
    return base::unexpected(std::move(error));
  }
  // serde's Plan { launch_args: Vec<String> } (keyring.rs:105-111).
  const std::optional<base::DictValue> plan =
      base::JSONReader::ReadDict(result.out, base::JSON_PARSE_RFC);
  const base::ListValue* args = plan ? plan->FindList("launch_args") : nullptr;
  if (!args) {
    return base::unexpected(kKeyringBadPlan);
  }
  std::vector<std::string> launch_args;
  for (const base::Value& arg : *args) {
    if (!arg.is_string()) {
      return base::unexpected(kKeyringBadPlan);
    }
    launch_args.push_back(arg.GetString());
  }
  return launch_args;
}

base::expected<std::vector<std::string>, std::string> PrepareContainerKeyring(
    ContainerTool tool,
    const base::FilePath& engine,
    const base::FilePath& data_dir,
    std::string_view container,
    std::string_view image) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (!base::CreateDirectory(data_dir)) {
    return base::unexpected("Cannot prepare runtime root");
  }
  SystemHostTools host;
  const base::FilePath python = FindProgramOnPath(host, "python3");
  if (python.empty()) {
    return base::unexpected(kKeyringNeedsPython);
  }
  ToolOptions options;
  options.new_process_group = true;
  return KeyringPlanFrom(RunToolWith(
      python, KeyringProvisionerArgs(tool, engine, data_dir, container, image),
      kKeyringTimeout, options));
}

}  // namespace magican::runtime
