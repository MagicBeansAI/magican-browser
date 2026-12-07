// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/lifecycle_commands.h"

#include <algorithm>
#include <utility>

#include "base/strings/string_number_conversions.h"
#include "chrome/browser/magican/runtime/desktop_config.h"
#include "chrome/browser/magican/runtime/env_file.h"
#include "chrome/browser/magican/runtime/port_check.h"
#include "chrome/browser/magican/runtime/setup_plan.h"
#include "chrome/browser/magican/runtime/uninstall_plan.h"

namespace magican::runtime {
namespace {

constexpr std::array<std::pair<std::string_view, LifecycleCommand>, 20>
    kCommandNames = {{
        {"get_status", LifecycleCommand::kGetStatus},
        {"start_container", LifecycleCommand::kStartContainer},
        {"stop_container", LifecycleCommand::kStopContainer},
        {"restart_container", LifecycleCommand::kRestartContainer},
        {"check_ports", LifecycleCommand::kCheckPorts},
        {"free_ports", LifecycleCommand::kFreePorts},
        {"get_setup_options", LifecycleCommand::kGetSetupOptions},
        {"apply_setup_selection", LifecycleCommand::kApplySetupSelection},
        {"approve_setup", LifecycleCommand::kApproveSetup},
        {"finish_setup", LifecycleCommand::kFinishSetup},
        {"activate_onboarding", LifecycleCommand::kActivateOnboarding},
        {"check_for_updates", LifecycleCommand::kCheckForUpdates},
        {"perform_app_update", LifecycleCommand::kPerformAppUpdate},
        {"restart_with_new_config", LifecycleCommand::kRestartWithNewConfig},
        {"recreate_loopback", LifecycleCommand::kRecreateLoopback},
        {"uninstall", LifecycleCommand::kUninstall},
        {"get_uninstall_data_paths", LifecycleCommand::kGetUninstallDataPaths},
        {"get_environment_snapshot", LifecycleCommand::kGetEnvironmentSnapshot},
        {"save_environment_value", LifecycleCommand::kSaveEnvironmentValue},
        {"perform_update", LifecycleCommand::kPerformUpdate},
    }};

bool NoArguments(const base::Value* args) {
  return !args || args->is_none() ||
         (args->is_dict() && args->GetDict().empty());
}

bool ArgumentsValid(LifecycleCommand command, const base::Value* args) {
  switch (command) {
    case LifecycleCommand::kFreePorts:
      return ParseFreePortsArgs(args).has_value();
    case LifecycleCommand::kApplySetupSelection:
      return ParseApplySetupArgs(args).has_value();
    case LifecycleCommand::kApproveSetup:
      return ParseApproveSetupArgs(args).has_value();
    case LifecycleCommand::kFinishSetup:
      return ParseFinishSetupArgs(args).has_value();
    case LifecycleCommand::kRestartWithNewConfig:
      return ParseRestartWithNewConfigArgs(args).has_value();
    case LifecycleCommand::kUninstall:
      return ParseUninstallArgs(args).has_value();
    case LifecycleCommand::kSaveEnvironmentValue:
      return ParseSaveEnvironmentValueArgs(args).has_value();
    case LifecycleCommand::kPerformUpdate: {
      const std::optional<UpdateType> type = ParseUpdateTypeArgs(args);
      if (!type || !args || !args->is_dict()) {
        return false;
      }
      if (*type == UpdateType::kContainer) {
        return args->GetDict().size() == 1;
      }
      // app and all install the release the page showed. A type alone does
      // not spend the click.
      return ParseAppUpdateOfferArgs(args).has_value();
    }
    case LifecycleCommand::kPerformAppUpdate:
      return ParseAppUpdateOfferArgs(args).has_value() && args &&
             args->is_dict() && args->GetDict().size() == 4;
    case LifecycleCommand::kGetEnvironmentSnapshot:
    case LifecycleCommand::kGetUninstallDataPaths:
    case LifecycleCommand::kGetStatus:
    case LifecycleCommand::kStartContainer:
    case LifecycleCommand::kStopContainer:
    case LifecycleCommand::kRestartContainer:
    case LifecycleCommand::kCheckPorts:
    case LifecycleCommand::kActivateOnboarding:
    case LifecycleCommand::kCheckForUpdates:
    case LifecycleCommand::kGetSetupOptions:
    case LifecycleCommand::kRecreateLoopback:
      return NoArguments(args);
  }
  return false;
}

// The placement apply_setup_selection or approve_setup names is one the
// page offers. Arguments already checked by ArgumentsValid.
bool PlacementOffered(LifecycleCommand command,
                      const base::Value* args,
                      base::span<const SetupPlacement> placements) {
  std::optional<SetupPlacement> placement;
  if (command == LifecycleCommand::kApplySetupSelection) {
    if (std::optional<SetupSelection> selection = ParseApplySetupArgs(args)) {
      placement = selection->placement;
    }
  } else if (command == LifecycleCommand::kApproveSetup) {
    if (std::optional<ApproveSetupArgs> approve = ParseApproveSetupArgs(args)) {
      placement = approve->selection.placement;
    }
  } else {
    return true;
  }
  return placement && std::ranges::contains(placements, *placement);
}

}  // namespace

std::optional<LifecycleCommand> LifecycleCommandFromName(
    std::string_view name) {
  for (const auto& [known, command] : kCommandNames) {
    if (name == known) {
      return command;
    }
  }
  return std::nullopt;
}

std::optional<UpdateType> ParseUpdateTypeArgs(const base::Value* args) {
  if (!args || !args->is_dict()) {
    return std::nullopt;
  }
  const base::DictValue& dict = args->GetDict();
  const std::string* type = dict.FindString("updateType");
  if (!type) {
    return std::nullopt;
  }
  std::optional<UpdateType> parsed;
  if (*type == "container") {
    parsed = UpdateType::kContainer;
  } else if (*type == "app") {
    parsed = UpdateType::kApp;
  } else if (*type == "all") {
    parsed = UpdateType::kAll;
  }
  if (!parsed) {
    return std::nullopt;
  }
  for (const auto [key, unused] : dict) {
    if (key != "updateType" && key != "version" && key != "url" &&
        key != "size" && key != "sha256") {
      return std::nullopt;
    }
  }
  // container stays one key. app and all may carry the offer; ArgumentsValid
  // requires it.
  if (*parsed == UpdateType::kContainer && dict.size() != 1) {
    return std::nullopt;
  }
  return parsed;
}

std::optional<AppUpdateOfferMatch> ParseAppUpdateOfferArgs(
    const base::Value* args) {
  if (!args || !args->is_dict()) {
    return std::nullopt;
  }
  const base::DictValue& dict = args->GetDict();
  const bool typed = dict.FindString("updateType") != nullptr;
  if (dict.size() != (typed ? 5u : 4u)) {
    return std::nullopt;
  }
  const std::string* version = dict.FindString("version");
  const std::string* url_text = dict.FindString("url");
  const std::string* size_text = dict.FindString("size");
  const std::string* sha256 = dict.FindString("sha256");
  if (!version || version->empty() || version->size() > 128 || !url_text ||
      url_text->size() > 2048 || !size_text || !sha256) {
    return std::nullopt;
  }
  const GURL url(*url_text);
  if (!IsAppUpdateHttpsUrl(url) || url.spec() != *url_text) {
    return std::nullopt;
  }
  int64_t size = 0;
  if (!base::StringToInt64(*size_text, &size) || size <= 0 ||
      base::NumberToString(size) != *size_text) {
    return std::nullopt;
  }
  AppUpdateOfferMatch offer;
  offer.version = *version;
  offer.url = url;
  offer.size = size;
  if (sha256->size() != offer.sha256.size() * 2 ||
      !base::HexStringToSpan(*sha256, offer.sha256)) {
    return std::nullopt;
  }
  return offer;
}

bool NeedsUserActivation(LifecycleCommand command) {
  switch (command) {
    case LifecycleCommand::kFreePorts:
    case LifecycleCommand::kApproveSetup:
    // It saves the existing local or remote placement, and starts the
    // install plan of the others.
    case LifecycleCommand::kApplySetupSelection:
    // State-changing (X1 r1 I4). Settings' start after free_ports goes
    // through StartContinuation instead of a second click.
    case LifecycleCommand::kStartContainer:
    case LifecycleCommand::kStopContainer:
    case LifecycleCommand::kRestartContainer:
    // Restarts the backend (its engine-side half is not ported).
    case LifecycleCommand::kActivateOnboarding:
    // On Q7: it saves magician.toml, then restarts the native backend or
    // recreates the managed container.
    case LifecycleCommand::kRestartWithNewConfig:
    // Stops, removes and recreates the managed container (C1, 2 Dec 20:50:
    // never silently).
    case LifecycleCommand::kRecreateLoopback:
    // It opens the server's /setup in a foreground tab (C2 swap r1 M-4).
    case LifecycleCommand::kFinishSetup:
    // On Q7: it deletes user data and installed tools.
    case LifecycleCommand::kUninstall:
    // It writes the runtime .env, provider keys included.
    case LifecycleCommand::kSaveEnvironmentValue:
    case LifecycleCommand::kPerformAppUpdate:
    // It pulls an image and replaces the managed backend (updater.rs:111).
    case LifecycleCommand::kPerformUpdate:
      return true;
    case LifecycleCommand::kGetStatus:
    case LifecycleCommand::kCheckPorts:
    case LifecycleCommand::kGetSetupOptions:
    // Reads digests only; it updates nothing.
    case LifecycleCommand::kCheckForUpdates:
    // Reads the .env; values of secret keys are masked.
    case LifecycleCommand::kGetEnvironmentSnapshot:
    // Reads the manifest and the data folders; it removes nothing.
    case LifecycleCommand::kGetUninstallDataPaths:
      return false;
  }
  return true;
}

StartContinuation::StartContinuation() = default;
StartContinuation::~StartContinuation() = default;

bool StartContinuation::Take(std::optional<LifecycleCommand> command,
                             base::TimeTicks now) {
  // Read-only invokes neither use nor clear it: Settings polls while
  // free_ports runs, and a poll must not cost the user a second click
  // (X1-fix r1 m1). They cannot change anything.
  if (command == LifecycleCommand::kGetStatus ||
      command == LifecycleCommand::kCheckPorts ||
      command == LifecycleCommand::kGetSetupOptions ||
      command == LifecycleCommand::kCheckForUpdates ||
      command == LifecycleCommand::kGetEnvironmentSnapshot ||
      command == LifecycleCommand::kGetUninstallDataPaths) {
    return false;
  }
  const bool open = granted_at_ && now >= *granted_at_ &&
                    now - *granted_at_ <= kStartContinuationWindow;
  Clear();
  return open && command == LifecycleCommand::kStartContainer;
}

void StartContinuation::ExpectFreePortsAnswer() {
  awaiting_free_ports_ = true;
}

void StartContinuation::OnFreePortsAnswered(bool freed_every_port,
                                            base::TimeTicks now) {
  if (awaiting_free_ports_ && freed_every_port) {
    granted_at_ = now;
  }
  awaiting_free_ports_ = false;
}

void StartContinuation::Clear() {
  awaiting_free_ports_ = false;
  granted_at_.reset();
}

std::string_view InvokeRefusalText(InvokeRefusal refusal) {
  switch (refusal) {
    case InvokeRefusal::kNotAvailable:
      return "This command is not available here.";
    case InvokeRefusal::kBadArguments:
      return "This command does not take these arguments.";
    case InvokeRefusal::kNeedsUserActivation:
      return "Click the action again to continue.";
  }
  return "This command is not available here.";
}

base::expected<LifecycleCommand, InvokeRefusal> DecideInvoke(
    std::string_view name,
    const base::Value* args,
    base::span<const LifecycleCommand> allowed,
    base::span<const SetupPlacement> placements,
    base::FunctionRef<bool()> consume_activation,
    StartContinuation& continuation,
    base::TimeTicks now) {
  const std::optional<LifecycleCommand> command =
      LifecycleCommandFromName(name);
  // Every invoke, refused or not, reaches the continuation first: a
  // read-only one leaves it, any other spends or clears it.
  const bool continued = continuation.Take(command, now);
  if (!command || !std::ranges::contains(allowed, *command)) {
    return base::unexpected(InvokeRefusal::kNotAvailable);
  }
  if (!ArgumentsValid(*command, args) ||
      !PlacementOffered(*command, args, placements)) {
    return base::unexpected(InvokeRefusal::kBadArguments);
  }
  if (NeedsUserActivation(*command) && !continued && !consume_activation()) {
    return base::unexpected(InvokeRefusal::kNeedsUserActivation);
  }
  if (*command == LifecycleCommand::kFreePorts) {
    continuation.ExpectFreePortsAnswer();
  }
  return *command;
}

}  // namespace magican::runtime
