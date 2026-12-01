// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/lifecycle_commands.h"

#include <utility>

#include "base/containers/contains.h"

namespace magican::runtime {
namespace {

constexpr std::array<std::pair<std::string_view, LifecycleCommand>, 4>
    kCommandNames = {{
        {"get_status", LifecycleCommand::kGetStatus},
        {"start_container", LifecycleCommand::kStartContainer},
        {"stop_container", LifecycleCommand::kStopContainer},
        {"restart_container", LifecycleCommand::kRestartContainer},
    }};

bool NoArguments(const base::Value* args) {
  return !args || args->is_none() ||
         (args->is_dict() && args->GetDict().empty());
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
    // Q7 lists approve_setup, install, uninstall, free_ports and
    // restart_with_new_config; start/stop/restart are not on it. Gating them
    // would also break Settings' free-ports-then-start sequence, where
    // free_ports spends the one click (self r1 M1).
    case LifecycleCommand::kGetStatus:
    case LifecycleCommand::kStartContainer:
    case LifecycleCommand::kStopContainer:
    case LifecycleCommand::kRestartContainer:
      return false;
  }
  return true;
}

std::string_view InvokeRefusalText(InvokeRefusal refusal) {
  switch (refusal) {
    case InvokeRefusal::kNotAvailable:
      return "This command is not available here.";
    case InvokeRefusal::kBadArguments:
      return "This command takes no arguments.";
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
  if (!command || !base::Contains(allowed, *command)) {
    return base::unexpected(InvokeRefusal::kNotAvailable);
  }
  if (!NoArguments(args)) {
    return base::unexpected(InvokeRefusal::kBadArguments);
  }
  if (NeedsUserActivation(*command) && !consume_activation()) {
    return base::unexpected(InvokeRefusal::kNeedsUserActivation);
  }
  return *command;
}

}  // namespace magican::runtime
