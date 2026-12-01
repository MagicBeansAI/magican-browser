// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/lifecycle_commands.h"

#include <algorithm>
#include <utility>

#include "chrome/browser/magican/runtime/port_check.h"
#include "chrome/browser/magican/runtime/setup_plan.h"

namespace magican::runtime {
namespace {

constexpr std::array<std::pair<std::string_view, LifecycleCommand>, 10>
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
    case LifecycleCommand::kGetStatus:
    case LifecycleCommand::kStartContainer:
    case LifecycleCommand::kStopContainer:
    case LifecycleCommand::kRestartContainer:
    case LifecycleCommand::kCheckPorts:
    case LifecycleCommand::kGetSetupOptions:
      return NoArguments(args);
  }
  return false;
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

bool NeedsUserActivation(LifecycleCommand command) {
  switch (command) {
    case LifecycleCommand::kFreePorts:
    case LifecycleCommand::kApproveSetup:
    // It saves the existing local or remote placement, and starts the
    // install plan of the others.
    case LifecycleCommand::kApplySetupSelection:
      return true;
    // Q7 lists approve_setup, install, uninstall, free_ports and
    // restart_with_new_config; start/stop/restart are not on it. Gating them
    // would also break Settings' free-ports-then-start sequence, where
    // free_ports spends the one click (self r1 M1, Settings.svelte:1256-1260).
    case LifecycleCommand::kGetStatus:
    case LifecycleCommand::kStartContainer:
    case LifecycleCommand::kStopContainer:
    case LifecycleCommand::kRestartContainer:
    case LifecycleCommand::kCheckPorts:
    case LifecycleCommand::kGetSetupOptions:
    // Not on Q7. In the browser it only closes the page, or refuses.
    case LifecycleCommand::kFinishSetup:
      return false;
  }
  return true;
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
    base::FunctionRef<bool()> consume_activation) {
  const std::optional<LifecycleCommand> command =
      LifecycleCommandFromName(name);
  if (!command || !std::ranges::contains(allowed, *command)) {
    return base::unexpected(InvokeRefusal::kNotAvailable);
  }
  if (!ArgumentsValid(*command, args)) {
    return base::unexpected(InvokeRefusal::kBadArguments);
  }
  if (NeedsUserActivation(*command) && !consume_activation()) {
    return base::unexpected(InvokeRefusal::kNeedsUserActivation);
  }
  return *command;
}

}  // namespace magican::runtime
