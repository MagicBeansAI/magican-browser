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
  EXPECT_FALSE(LifecycleCommandFromName("uninstall").has_value());
  EXPECT_FALSE(LifecycleCommandFromName("Get_Status").has_value());
  EXPECT_FALSE(LifecycleCommandFromName("").has_value());
}

TEST(MagicanLifecycleCommands, OnlyStatusIsReadOnly) {
  EXPECT_FALSE(IsStateChanging(LifecycleCommand::kGetStatus));
  EXPECT_TRUE(IsStateChanging(LifecycleCommand::kStartContainer));
  EXPECT_TRUE(IsStateChanging(LifecycleCommand::kStopContainer));
  EXPECT_TRUE(IsStateChanging(LifecycleCommand::kRestartContainer));
}

TEST(MagicanLifecycleCommands, StatusNeedsNoActivation) {
  Activation activation{.granted = false};
  EXPECT_EQ(Decide("get_status", nullptr, activation),
            LifecycleCommand::kGetStatus);
  EXPECT_EQ(activation.consumed, 0);
}

TEST(MagicanLifecycleCommands, StateChangesConsumeOneActivation) {
  Activation activation;
  EXPECT_EQ(Decide("restart_container", nullptr, activation),
            LifecycleCommand::kRestartContainer);
  EXPECT_EQ(activation.consumed, 1);

  activation.granted = false;
  EXPECT_EQ(Decide("stop_container", nullptr, activation),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
  EXPECT_EQ(activation.consumed, 2);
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

TEST(MagicanLifecycleCommands, ArgumentsAreRefusedBeforeTheClickIsSpent) {
  Activation activation;
  const base::Value none;
  const base::Value empty(base::Value::Type::DICT);
  const base::Value given(base::DictValue().Set("name", "x"));
  const base::Value list(base::Value::Type::LIST);
  EXPECT_TRUE(Decide("start_container", &none, activation).has_value());
  EXPECT_TRUE(Decide("start_container", &empty, activation).has_value());
  EXPECT_EQ(activation.consumed, 2);
  EXPECT_EQ(Decide("start_container", &given, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(Decide("get_status", &list, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(activation.consumed, 2);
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
