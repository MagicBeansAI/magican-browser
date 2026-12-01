// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_LIFECYCLE_COMMANDS_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_LIFECYCLE_COMMANDS_H_

#include <array>
#include <optional>
#include <string_view>

#include "base/containers/span.h"
#include "base/functional/function_ref.h"
#include "base/types/expected.h"
#include "base/values.h"

namespace magican::runtime {

// The Tauri commands this lane has ported, by their `invoke` names
// (commands.rs:192,293,298,303,1569,1623,1634; setup.rs:242,272,311).
enum class LifecycleCommand {
  kGetStatus,
  kStartContainer,
  kStopContainer,
  kRestartContainer,
  kCheckPorts,
  kFreePorts,
  kGetSetupOptions,
  kApplySetupSelection,
  kApproveSetup,
  kFinishSetup,
};

std::optional<LifecycleCommand> LifecycleCommandFromName(std::string_view name);

// Whether `command` needs a transient user activation in the page: C1's Q7
// list (approve_setup, install, uninstall, free_ports,
// restart_with_new_config). Of the ported commands free_ports, approve_setup
// and apply_setup_selection, which saves the placement or starts the install
// plan, are on it. The runtime-lifecycle owner marker (D2, D3) is checked
// separately, by the service, for every command that changes state.
bool NeedsUserActivation(LifecycleCommand command);

// What chrome://magican-setup may invoke: the runtime commands, and the
// setup commands Setup.svelte and App.svelte call (Setup.svelte:137,185,243;
// App.svelte:95). open_remote_enrollment_page and enroll_edge_client stay
// Tauri's with Edge enrollment.
inline constexpr std::array<LifecycleCommand, 10> kSetupPageCommands = {
    LifecycleCommand::kGetStatus,       LifecycleCommand::kStartContainer,
    LifecycleCommand::kStopContainer,   LifecycleCommand::kRestartContainer,
    LifecycleCommand::kCheckPorts,      LifecycleCommand::kFreePorts,
    LifecycleCommand::kGetSetupOptions, LifecycleCommand::kApplySetupSelection,
    LifecycleCommand::kApproveSetup,    LifecycleCommand::kFinishSetup,
};

enum class InvokeRefusal {
  // Unknown, or not on this page's allowlist. One answer for both.
  kNotAvailable,
  kBadArguments,
  kNeedsUserActivation,
};

// Error text for the page. It never repeats the command or its arguments.
std::string_view InvokeRefusalText(InvokeRefusal refusal);

// `args` is the optional third element of the invoke message. free_ports
// takes exactly {"pids": [...]} (ParseFreePortsArgs), and the setup commands
// their screens' arguments (setup_plan.h); every other command takes none,
// so only absent, null and an empty dictionary pass.
// `consume_activation` runs only for an allowed gated command with valid
// arguments, so one click cannot be spent on a refused command.
base::expected<LifecycleCommand, InvokeRefusal> DecideInvoke(
    std::string_view name,
    const base::Value* args,
    base::span<const LifecycleCommand> allowed,
    base::FunctionRef<bool()> consume_activation);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_LIFECYCLE_COMMANDS_H_
