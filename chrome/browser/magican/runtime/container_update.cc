// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/container_update.h"

#include <stdint.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/functional/function_ref.h"
#include "base/json/json_reader.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/types/expected.h"
#include "base/uuid.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/container_create.h"
#include "chrome/browser/magican/runtime/container_create_internal.h"
#include "chrome/browser/magican/runtime/container_update_internal.h"
#include "chrome/browser/magican/runtime/port_check.h"
#include "crypto/hash.h"
#include "url/gurl.h"

namespace magican::runtime {
namespace {

void NoProgress(double, std::string_view) {}

ContainerUpdateProgress Finished(ContainerResult answer) {
  ContainerUpdateProgress progress;
  progress.answer = std::move(answer);
  return progress;
}

// tag_image (docker.rs:384-388; apple.rs:408-413, which starts the system
// first). The tag touches images only, never the managed container or the
// env-file, so like the pull its failure keeps the CLI's first stderr line
// (ToolCommandFailure). Tauri's own exec passed the whole stderr on.
ContainerResult TagImage(ContainerCli& cli,
                         std::string_view image,
                         std::string_view tag) {
  if (cli.tool() == ContainerTool::kAppleContainer) {
    if (ContainerResult started = EnsureAppleSystemStarted(cli, &NoProgress);
        !started.has_value()) {
      return started;
    }
  }
  const std::vector<std::string> args = TagArgs(cli.tool(), image, tag);
  const ToolResult result = cli.Run(args, kContainerCommandTimeout);
  if (!result.success()) {
    return base::unexpected(
        ToolCommandFailure(cli.tool(), args, result, kContainerCommandTimeout));
  }
  return base::ok();
}

// A step of the recovery on the managed container, whose environment holds
// the API keys: a failure is KeyedContainerFailure's fixed text.
ContainerResult RunKeyed(ContainerCli& cli,
                         std::string_view operation,
                         const std::vector<std::string>& args) {
  const ToolResult result = cli.Run(args, kContainerCommandTimeout);
  if (!result.success()) {
    return base::unexpected(
        KeyedContainerFailure(operation, result, kContainerCommandTimeout));
  }
  return base::ok();
}

constexpr char kChangedContainer[] =
    "A different backend container appeared during the update";

bool HasContainerIdentity(ContainerTool tool, const ContainerRecord& record) {
  return tool == ContainerTool::kDocker
             ? !record.container_id.empty()
             : !record.created_at.empty() || !record.update_label.empty();
}

bool SameContainer(ContainerTool tool,
                   const ContainerRecord& expected,
                   const ContainerRecord& actual) {
  return actual.status != ContainerStatus::kNotFound &&
         HasContainerIdentity(tool, expected) &&
         expected.container_id == actual.container_id &&
         expected.created_at == actual.created_at &&
         expected.update_label == actual.update_label &&
         expected.image_id == actual.image_id && expected.image == actual.image;
}

std::string_view CommandTarget(ContainerTool tool,
                               std::string_view name,
                               const ContainerRecord& record) {
  return tool == ContainerTool::kDocker ? std::string_view(record.container_id)
                                        : name;
}

// Compare the exact index descriptor, not a variant digest or the tag name.
bool AppleImageMatches(ContainerCli& cli,
                       std::string_view reference,
                       std::string_view digest) {
  const ToolResult result =
      cli.Run(AppleImageInspectArgs(reference), kInspectTimeout);
  if (!result.success()) {
    return false;
  }
  const auto json = base::JSONReader::Read(result.out, base::JSON_PARSE_RFC);
  if (!json || !json->is_list() || json->GetList().size() != 1) {
    return false;
  }
  const auto& image = json->GetList().front();
  const auto* actual = image.is_dict() ? image.GetDict().FindStringByDottedPath(
                                             "configuration.descriptor.digest")
                                       : nullptr;
  return actual && *actual == digest;
}

bool DockerImageMatches(ContainerCli& cli,
                        std::string_view reference,
                        std::string_view configured_image,
                        std::string_view digest) {
  const auto image = cli.Run(DockerImageDigestArgs(reference), kInspectTimeout);
  return image.success() &&
         LocalDigestFor(DockerLocalDigests(image.out, configured_image),
                        digest) == digest;
}

// Apple deletion addresses a name. Re-check the stopped object before removing
// it. Docker can address the original object's immutable ID throughout.
ContainerResult StopAndRemove(ContainerCli& cli,
                              std::string_view name,
                              const ContainerRecord& record,
                              std::string_view stop_operation,
                              std::string_view remove_operation) {
  const std::string_view target = CommandTarget(cli.tool(), name, record);
  if (record.status == ContainerStatus::kRunning ||
      record.status == ContainerStatus::kRestarting) {
    if (auto stopped = RunKeyed(cli, stop_operation, StopArgs(target));
        !stopped.has_value()) {
      return stopped;
    }
    if (cli.tool() == ContainerTool::kAppleContainer) {
      const auto stopped_record = ReadContainerRecord(cli, name);
      if (!stopped_record ||
          !SameContainer(cli.tool(), record, *stopped_record)) {
        return base::unexpected(std::string(kChangedContainer));
      }
    }
  }
  return RunKeyed(cli, remove_operation, {"rm", std::string(target)});
}

// restored (updater.rs:230-259) for `state`, whose update_error is the
// failure being recovered from. It ends in one of Tauri's three sentences
// (updater.rs:262-264), or in the restored backend's health wait. Blocking.
ContainerUpdateProgress RestorePreviousContainer(
    ContainerCli& cli,
    ContainerCreateHost& host,
    const ContainerCreateConfig& create,
    ContainerUpdateState state,
    ContainerUpdateKeysReader read_keys) {
  const std::string& name = create.name;
  const auto recovery_failed = [&state](std::string_view error) {
    return Finished(base::unexpected(base::StrCat(
        {"Backend update failed: ", state.update_error,
         ". Recovery also failed: ", error,
         ". Previous image: ", state.rollback_tag})));
  };
  // The configured reference gets its previous image back, first and always
  // (updater.rs:231-233): the pull may have moved the reference to the new
  // image, and a later start or recreate must not run one that never passed
  // the health check. So ownership checks and retries see the restored
  // image, not a container launched under a rollback tag.
  const bool apple = cli.tool() == ContainerTool::kAppleContainer;
  if (apple &&
      !AppleImageMatches(cli, state.rollback_tag, state.previous.image_id)) {
    return recovery_failed("The saved backend image changed during the update");
  }
  const std::string_view rollback_source =
      apple ? state.rollback_tag : state.previous.image_id;
  if (ContainerResult tagged = TagImage(cli, rollback_source, create.image);
      !tagged.has_value()) {
    return recovery_failed(tagged.error());
  }
  if (apple && !AppleImageMatches(cli, create.image, state.previous.image_id)) {
    return recovery_failed("The configured image could not be restored");
  }
  if (!state.touched) {
    return Finished(base::unexpected(base::StrCat(
        {"Backend update stopped during preparation: ", state.update_error})));
  }
  const base::expected<ContainerRecord, std::string> current =
      ReadContainerRecord(cli, name);
  if (!current.has_value()) {
    return recovery_failed(current.error());
  }
  ContainerRecord health_target = *current;
  if (current->status != ContainerStatus::kNotFound) {
    if (state.removed) {
      if (!HasContainerIdentity(cli.tool(), *current) ||
          state.replacement_label.empty() ||
          current->update_label != state.replacement_label ||
          (state.health_target.status != ContainerStatus::kNotFound &&
           !SameContainer(cli.tool(), state.health_target, *current))) {
        return recovery_failed(kChangedContainer);
      }
      if (auto removed = StopAndRemove(cli, name, *current,
                                       "Stopping the updated container",
                                       "Removing the updated container");
          !removed.has_value()) {
        return recovery_failed(removed.error());
      }
    } else if (!SameContainer(cli.tool(), state.previous, *current)) {
      return recovery_failed(kChangedContainer);
    }
  }
  if (state.removed || current->status == ContainerStatus::kNotFound) {
    // rt.start: a create from the configured reference, which is the
    // previous image again since the tag above. Tauri's start has no port
    // pre-flight, and neither does this one.
    base::expected<ContainerApiKeys, std::string> keys = read_keys();
    if (!keys.has_value()) {
      return recovery_failed(keys.error());
    }
    ContainerCreateConfig recovery = create;
    recovery.update_label = base::Uuid::GenerateRandomV4().AsLowercaseString();
    if (ContainerResult created = CreateContainer(cli, host, recovery, *keys);
        !created.has_value()) {
      return recovery_failed(created.error());
    }
    const auto restored = ReadContainerRecord(cli, name);
    if (!restored || !HasContainerIdentity(cli.tool(), *restored) ||
        restored->update_label != recovery.update_label ||
        restored->image_id != state.previous.image_id) {
      return recovery_failed("Could not verify the restored backend container");
    }
    health_target = *restored;
  } else if (state.was_active &&
             current->status == ContainerStatus::kStopped) {
    // start_existing (updater.rs:252-253): the previous container itself,
    // which the update failed to remove.
    if (ContainerResult started = RunKeyed(
            cli, "Starting the container",
            StartExistingArgs(CommandTarget(cli.tool(), name, *current)));
        !started.has_value()) {
      return recovery_failed(started.error());
    }
  }
  ContainerUpdateProgress progress;
  if (state.was_active || state.removed) {
    progress.step = ContainerUpdateStep::kAwaitingRecoveryHealth;
    state.health_target = std::move(health_target);
    progress.state = std::move(state);
    return progress;
  }
  // The container was stopped before the update and still is: it is as it
  // was, and nothing waits for its health (updater.rs:255).
  progress.answer = base::unexpected(base::StrCat(
      {"Backend update failed: ", state.update_error,
       ". Restored the previous version."}));
  return progress;
}

base::expected<bool, std::string> WaitForContainerHealth(
    ContainerCli& cli,
    ContainerCreateHost& host,
    const RuntimeConfig& config,
    const ContainerRecord& expected) {
  const std::string& name = config.container_name;
  const std::string url = base::StrCat(
      {"http://127.0.0.1:", base::NumberToString(kMagicianContainerPort),
       "/health"});
  const std::vector<std::string> probe = {
      "exec",
      std::string(CommandTarget(cli.tool(), name, expected)),
      "/usr/bin/curl",
      "-q",
      "--noproxy",
      "*",
      "--silent",
      "--max-time",
      "3",
      "--output",
      "/dev/null",
      "--write-out",
      "%{http_code}",
      url};
  const base::TimeTicks deadline =
      base::TimeTicks::Now() + kImageUpdateHealthTimeout;
  while (base::TimeTicks::Now() < deadline) {
    const auto before = ReadContainerRecord(cli, name);
    if (!before || !SameContainer(cli.tool(), expected, *before)) {
      return base::unexpected(std::string(kChangedContainer));
    }
    if (before->status == ContainerStatus::kRunning) {
      const ToolResult result = cli.Run(probe, base::Seconds(4));
      int code = 0;
      if (result.success() && base::StringToInt(result.out, &code) &&
          code >= 200 && code < 300) {
        const auto publishes =
            ReadPublishedPorts(cli, name, ContainerPublishes(config));
        const auto after = ReadContainerRecord(cli, name);
        if (!after || after->status != ContainerStatus::kRunning ||
            !SameContainer(cli.tool(), expected, *after)) {
          return base::unexpected(std::string(kChangedContainer));
        }
        if (publishes.state == PublishedPorts::kCovered) {
          return true;
        }
      }
    }
    host.Pause(base::Seconds(2));
  }
  return base::unexpected(std::string("Health check timed out after 120s"));
}

}  // namespace

std::string ImageUpdateRollbackTag(std::string_view container_name) {
  std::string key = base::HexEncodeLower(crypto::hash::Sha256(container_name));
  key.resize(12);
  return base::StrCat({"magician:previous-", key});
}

std::string RecoveredContainerUpdateText(
    const ContainerUpdateState& state,
    const base::expected<bool, std::string>& health) {
  if (health.has_value()) {
    return base::StrCat({"Backend update failed: ", state.update_error,
                         ". Restored the previous version."});
  }
  return base::StrCat({"Backend update failed: ", state.update_error,
                       ". Recovery also failed: ", health.error(),
                       ". Previous image: ", state.rollback_tag});
}

ContainerUpdateProgress StartContainerUpdate(
    ContainerCli& cli,
    ContainerCreateHost& host,
    PortOps& ports,
    const RuntimeConfig& config,
    const ContainerCreateConfig& create,
    const ContainerRecord& previous,
    ContainerUpdateKeysReader read_keys,
    std::string_view expected_digest) {
  const GURL origin(EngineBaseUrl(config));
  if (!origin.SchemeIs("http") ||
      origin.EffectiveIntPort() != config.magician_port) {
    return Finished(base::unexpected(
        std::string("The configured engine URL does not use the managed "
                    "backend's published HTTP port")));
  }
  // A port the probe cannot check would fail the pre-flight after the
  // removal, as in the recreate (RecreateContainer; C1, 3 Dec 00:05): it is
  // refused before anything is tagged or pulled, so nothing is touched.
  if (const std::optional<uint16_t> unknown =
          ports.FirstUnknown(ContainerPublishes(config))) {
    return Finished(base::unexpected(CantCheckPortError(*unknown)));
  }
  const std::string& name = create.name;
  ContainerUpdateState state;
  state.previous = previous;
  state.rollback_tag = ImageUpdateRollbackTag(name);
  state.was_active = previous.status == ContainerStatus::kRunning ||
                     previous.status == ContainerStatus::kRestarting;
  const bool apple = cli.tool() == ContainerTool::kAppleContainer;
  if (!HasContainerIdentity(cli.tool(), previous) ||
      previous.image_id.empty() ||
      (apple && (!IsSha256Digest(previous.image_id) || previous.image.empty() ||
                 !AppleImageMatches(cli, previous.image, previous.image_id)))) {
    return Finished(base::unexpected(std::string(
        "Could not identify the backend container and its previous image")));
  }
  const std::string_view source = apple ? previous.image : previous.image_id;
  if (ContainerResult tagged = TagImage(cli, source, state.rollback_tag);
      !tagged.has_value()) {
    return Finished(base::unexpected(base::StrCat(
        {"Could not save the previous backend image: ", tagged.error()})));
  }
  if (apple && !AppleImageMatches(cli, state.rollback_tag, previous.image_id)) {
    return Finished(base::unexpected(
        std::string("Could not verify the saved backend image")));
  }
  // update (updater.rs:202-224). `state` records how far this went, for the
  // recovery.
  const auto update = [&]() -> ContainerResult {
    if (ContainerResult pulled =
            PullContainerImage(cli, create.image, &NoProgress);
        !pulled.has_value()) {
      return pulled;
    }
    if (!expected_digest.empty() &&
        !(apple ? AppleImageMatches(cli, create.image, expected_digest)
                : DockerImageMatches(cli, create.image, create.image,
                                     expected_digest))) {
      return base::unexpected(
          std::string("The pulled backend image does not match the offer"));
    }
    // prepare_keyring, and all else the create needs, staged while the old
    // container is intact (X1 r2 I2).
    base::expected<ContainerApiKeys, std::string> keys = read_keys();
    if (!keys.has_value()) {
      return base::unexpected(std::move(keys.error()));
    }
    ContainerCreateConfig replacement = create;
    state.replacement_label =
        base::Uuid::GenerateRandomV4().AsLowercaseString();
    replacement.update_label = state.replacement_label;
    base::expected<std::unique_ptr<ContainerCreateStage>, std::string> stage =
        StageContainerCreate(cli, host, replacement, *keys);
    if (!stage.has_value()) {
      return base::unexpected(std::move(stage.error()));
    }
    // The record once more, right before the old container is touched
    // (updater.rs:205-212).
    const base::expected<ContainerRecord, std::string> current =
        ReadContainerRecord(cli, name);
    if (!current.has_value()) {
      return base::unexpected(current.error());
    }
    if (!SameContainer(cli.tool(), previous, *current)) {
      return base::unexpected(
          std::string("The backend container changed during update "
                      "preparation"));
    }
    state.touched = true;
    if (ContainerResult removed =
            StopAndRemove(cli, name, *current, "Stopping the old container",
                          "Removing the old container");
        !removed.has_value()) {
      return removed;
    }
    state.removed = true;
    ContainerStartResult replaced = RunStagedCreateAfterRemoval(
        cli, host, ports, config, std::move(*stage));
    if (!replaced.result.has_value()) {
      return std::move(replaced.result);
    }
    if (replaced.already_running) {
      return base::unexpected(std::string(kChangedContainer));
    }
    const auto after_create = ReadContainerRecord(cli, name);
    if (!after_create || !HasContainerIdentity(cli.tool(), *after_create) ||
        after_create->update_label != state.replacement_label ||
        after_create->image_id.empty()) {
      return base::unexpected(std::string(kChangedContainer));
    }
    state.health_target = *after_create;
    if (!expected_digest.empty() &&
        !(apple ? after_create->image_id == expected_digest
                : DockerImageMatches(cli, after_create->image_id, create.image,
                                     expected_digest))) {
      return base::unexpected(std::string(
          "The replacement backend image does not match the offer"));
    }
    return base::ok();
  };
  if (ContainerResult result = update(); !result.has_value()) {
    state.update_error = std::move(result.error());
    return RestorePreviousContainer(cli, host, create, std::move(state),
                                    read_keys);
  }
  ContainerUpdateProgress progress;
  progress.step = ContainerUpdateStep::kAwaitingHealth;
  progress.state = std::move(state);
  return progress;
}

ContainerUpdateProgress RecoverContainerUpdate(
    ContainerCli& cli,
    ContainerCreateHost& host,
    const ContainerCreateConfig& create,
    ContainerUpdateState replaced,
    std::string health_error,
    ContainerUpdateKeysReader read_keys) {
  // The replace ran whole before its health wait: the old container is gone
  // and the new one was created.
  replaced.touched = true;
  replaced.removed = true;
  replaced.update_error = std::move(health_error);
  return RestorePreviousContainer(cli, host, create, std::move(replaced),
                                  read_keys);
}

ContainerResult SettleContainerUpdate(ContainerCli& cli,
                                      ContainerCreateHost& host,
                                      const RuntimeConfig& config,
                                      const ContainerCreateConfig& create,
                                      ContainerUpdateProgress progress,
                                      ContainerUpdateKeysReader read_keys) {
  if (progress.step == ContainerUpdateStep::kAwaitingHealth) {
    auto health =
        WaitForContainerHealth(cli, host, config, progress.state.health_target);
    if (health.has_value()) {
      return base::ok();
    }
    progress =
        RecoverContainerUpdate(cli, host, create, std::move(progress.state),
                               std::move(health.error()), read_keys);
  }
  if (progress.step == ContainerUpdateStep::kAwaitingRecoveryHealth) {
    return base::unexpected(RecoveredContainerUpdateText(
        progress.state, WaitForContainerHealth(cli, host, config,
                                               progress.state.health_target)));
  }
  return std::move(progress.answer);
}

}  // namespace magican::runtime
