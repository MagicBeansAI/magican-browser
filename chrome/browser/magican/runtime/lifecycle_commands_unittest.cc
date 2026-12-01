// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/lifecycle_commands.h"

#include <array>

#include "base/values.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

// Counts consumptions and answers with `granted`.
struct Activation {
  bool granted = true;
  int consumed = 0;
};

base::expected<LifecycleCommand, InvokeRefusal> Decide(
    std::string_view name,
    const base::Value* args,
    Activation& activation,
    base::span<const LifecycleCommand> allowed = kSetupPageCommands) {
  return DecideInvoke(name, args, allowed, [&activation] {
    ++activation.consumed;
    return activation.granted;
  });
}

TEST(MagicanLifecycleCommands, NamesAreTauriInvokeNames) {
  EXPECT_EQ(LifecycleCommandFromName("get_status"),
            LifecycleCommand::kGetStatus);
  EXPECT_EQ(LifecycleCommandFromName("start_container"),
            LifecycleCommand::kStartContainer);
  EXPECT_EQ(LifecycleCommandFromName("stop_container"),
            LifecycleCommand::kStopContainer);
  EXPECT_EQ(LifecycleCommandFromName("restart_container"),
            LifecycleCommand::kRestartContainer);
  EXPECT_EQ(LifecycleCommandFromName("check_ports"),
            LifecycleCommand::kCheckPorts);
  EXPECT_EQ(LifecycleCommandFromName("free_ports"),
            LifecycleCommand::kFreePorts);
  EXPECT_EQ(LifecycleCommandFromName("get_setup_options"),
            LifecycleCommand::kGetSetupOptions);
  EXPECT_EQ(LifecycleCommandFromName("apply_setup_selection"),
            LifecycleCommand::kApplySetupSelection);
  EXPECT_EQ(LifecycleCommandFromName("approve_setup"),
            LifecycleCommand::kApproveSetup);
  EXPECT_EQ(LifecycleCommandFromName("finish_setup"),
            LifecycleCommand::kFinishSetup);
  EXPECT_FALSE(LifecycleCommandFromName("enroll_edge_client").has_value());
  EXPECT_FALSE(LifecycleCommandFromName("uninstall").has_value());
  EXPECT_FALSE(LifecycleCommandFromName("Get_Status").has_value());
  EXPECT_FALSE(LifecycleCommandFromName("").has_value());
}

// C1's Q7 gate covers approve_setup, install, uninstall, free_ports and
// restart_with_new_config. Of the ported commands free_ports, approve_setup
// and apply_setup_selection are on it; start, stop and restart stay ungated
// (self r1 M1).
TEST(MagicanLifecycleCommands, TheQ7CommandsNeedAClick) {
  EXPECT_TRUE(NeedsUserActivation(LifecycleCommand::kApproveSetup));
  EXPECT_TRUE(NeedsUserActivation(LifecycleCommand::kApplySetupSelection));
  EXPECT_FALSE(NeedsUserActivation(LifecycleCommand::kGetSetupOptions));
  EXPECT_FALSE(NeedsUserActivation(LifecycleCommand::kFinishSetup));
  EXPECT_FALSE(NeedsUserActivation(LifecycleCommand::kGetStatus));
  EXPECT_FALSE(NeedsUserActivation(LifecycleCommand::kStartContainer));
  EXPECT_FALSE(NeedsUserActivation(LifecycleCommand::kStopContainer));
  EXPECT_FALSE(NeedsUserActivation(LifecycleCommand::kRestartContainer));
  EXPECT_FALSE(NeedsUserActivation(LifecycleCommand::kCheckPorts));
  EXPECT_TRUE(NeedsUserActivation(LifecycleCommand::kFreePorts));
}

base::Value PidsArgs() {
  return base::Value(
      base::DictValue().Set("pids", base::ListValue().Append(4242)));
}

TEST(MagicanLifecycleCommands, FreePortsWithoutAClickIsRefused) {
  Activation activation{.granted = false};
  const base::Value args = PidsArgs();
  EXPECT_EQ(Decide("free_ports", &args, activation),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
  EXPECT_EQ(activation.consumed, 1);
  EXPECT_FALSE(InvokeRefusalText(InvokeRefusal::kNeedsUserActivation).empty());
}

TEST(MagicanLifecycleCommands, FreePortsWithAClickSpendsIt) {
  Activation activation;
  const base::Value args = PidsArgs();
  EXPECT_EQ(Decide("free_ports", &args, activation),
            LifecycleCommand::kFreePorts);
  EXPECT_EQ(activation.consumed, 1);
}

TEST(MagicanLifecycleCommands, RefusedFreePortsSpendsNoClick) {
  Activation activation;
  const base::Value empty(base::Value::Type::DICT);
  EXPECT_EQ(Decide("free_ports", nullptr, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(Decide("free_ports", &empty, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  constexpr std::array<LifecycleCommand, 1> kStatusOnly = {
      LifecycleCommand::kGetStatus};
  const base::Value args = PidsArgs();
  EXPECT_EQ(Decide("free_ports", &args, activation, kStatusOnly),
            base::unexpected(InvokeRefusal::kNotAvailable));
  EXPECT_EQ(activation.consumed, 0);
}

// Settings.svelte:1251-1260: one click runs free_ports, which spends it,
// then start_container after an await with no click left. Start is not
// gated, so the retry still runs.
TEST(MagicanLifecycleCommands, SettingsFreePortsThenStartStillWorks) {
  int clicks = 1;
  int consumed = 0;
  const auto consume = [&clicks, &consumed] {
    ++consumed;
    return clicks-- > 0;
  };
  const base::Value args = PidsArgs();
  EXPECT_EQ(DecideInvoke("free_ports", &args, kSetupPageCommands, consume),
            LifecycleCommand::kFreePorts);
  EXPECT_EQ(
      DecideInvoke("start_container", nullptr, kSetupPageCommands, consume),
      LifecycleCommand::kStartContainer);
  EXPECT_EQ(consumed, 1);
  // A second free_ports from the same click is refused.
  EXPECT_EQ(DecideInvoke("free_ports", &args, kSetupPageCommands, consume),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
}

TEST(MagicanLifecycleCommands, CheckPortsTakesNoArguments) {
  Activation activation{.granted = false};
  const base::Value args = PidsArgs();
  EXPECT_EQ(Decide("check_ports", nullptr, activation),
            LifecycleCommand::kCheckPorts);
  EXPECT_EQ(Decide("check_ports", &args, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(activation.consumed, 0);
}

TEST(MagicanLifecycleCommands, StatusNeedsNoActivation) {
  Activation activation{.granted = false};
  EXPECT_EQ(Decide("get_status", nullptr, activation),
            LifecycleCommand::kGetStatus);
  EXPECT_EQ(activation.consumed, 0);
}

TEST(MagicanLifecycleCommands, StartStopRestartSpendNoClick) {
  Activation activation{.granted = false};
  EXPECT_EQ(Decide("restart_container", nullptr, activation),
            LifecycleCommand::kRestartContainer);
  EXPECT_EQ(Decide("stop_container", nullptr, activation),
            LifecycleCommand::kStopContainer);
  EXPECT_EQ(Decide("start_container", nullptr, activation),
            LifecycleCommand::kStartContainer);
  EXPECT_EQ(activation.consumed, 0);
}

TEST(MagicanLifecycleCommands, UnknownAndUnlistedAreRefusedAlike) {
  Activation activation;
  constexpr std::array<LifecycleCommand, 1> kStatusOnly = {
      LifecycleCommand::kGetStatus};
  EXPECT_EQ(Decide("uninstall", nullptr, activation),
            base::unexpected(InvokeRefusal::kNotAvailable));
  EXPECT_EQ(Decide("start_container", nullptr, activation, kStatusOnly),
            base::unexpected(InvokeRefusal::kNotAvailable));
  EXPECT_EQ(activation.consumed, 0);
}

TEST(MagicanLifecycleCommands, ArgumentsMustBeEmpty) {
  Activation activation;
  const base::Value none;
  const base::Value empty(base::Value::Type::DICT);
  const base::Value given(base::DictValue().Set("name", "x"));
  const base::Value list(base::Value::Type::LIST);
  EXPECT_TRUE(Decide("start_container", &none, activation).has_value());
  EXPECT_TRUE(Decide("start_container", &empty, activation).has_value());
  EXPECT_EQ(Decide("start_container", &given, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(Decide("get_status", &list, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(activation.consumed, 0);
}

TEST(MagicanLifecycleCommands, SetupCommandsTakeTheScreensArguments) {
  Activation activation;
  const base::Value selection(base::DictValue().Set(
      "selection", base::DictValue().Set("placement", "native_install")));
  EXPECT_EQ(Decide("apply_setup_selection", &selection, activation),
            LifecycleCommand::kApplySetupSelection);
  EXPECT_EQ(activation.consumed, 1);
  EXPECT_EQ(Decide("approve_setup", &selection, activation),
            LifecycleCommand::kApproveSetup);
  EXPECT_EQ(activation.consumed, 2);
  // Bad arguments spend no click.
  const base::Value empty(base::Value::Type::DICT);
  EXPECT_EQ(Decide("apply_setup_selection", &empty, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(Decide("get_setup_options", &selection, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(activation.consumed, 2);
  // Read-only on mount: no click.
  EXPECT_EQ(Decide("get_setup_options", nullptr, activation),
            LifecycleCommand::kGetSetupOptions);
  EXPECT_EQ(Decide("finish_setup", nullptr, activation),
            LifecycleCommand::kFinishSetup);
  EXPECT_EQ(activation.consumed, 2);
  activation.granted = false;
  EXPECT_EQ(Decide("approve_setup", &selection, activation),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
}

TEST(MagicanLifecycleCommands, RefusalTextNeverEchoes) {
  for (InvokeRefusal refusal :
       {InvokeRefusal::kNotAvailable, InvokeRefusal::kBadArguments,
        InvokeRefusal::kNeedsUserActivation}) {
    EXPECT_FALSE(InvokeRefusalText(refusal).empty());
  }
}

}  // namespace
}  // namespace magican::runtime
