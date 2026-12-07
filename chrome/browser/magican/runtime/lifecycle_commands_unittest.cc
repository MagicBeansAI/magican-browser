// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/lifecycle_commands.h"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/time/time.h"
#include "base/values.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

// Counts consumptions and answers with `granted`.
struct Activation {
  bool granted = true;
  int consumed = 0;
};

base::expected<LifecycleCommand, InvokeRefusal> DecideOn(
    std::string_view name,
    const base::Value* args,
    Activation& activation,
    base::span<const LifecycleCommand> allowed,
    base::span<const SetupPlacement> placements) {
  StartContinuation none;
  return DecideInvoke(
      name, args, allowed, placements,
      [&activation] {
        ++activation.consumed;
        return activation.granted;
      },
      none, base::TimeTicks());
}

// On Run Magician on this Mac's list, the fixture's default page.
base::expected<LifecycleCommand, InvokeRefusal> Decide(
    std::string_view name,
    const base::Value* args,
    Activation& activation,
    base::span<const LifecycleCommand> allowed = kRunPageCommands,
    base::span<const SetupPlacement> placements = kRunPlacements) {
  return DecideOn(name, args, activation, allowed, placements);
}

// On This Mac's list, which offers no setup placement.
base::expected<LifecycleCommand, InvokeRefusal> DecideOnThisMac(
    std::string_view name,
    const base::Value* args,
    Activation& activation) {
  return DecideOn(name, args, activation, kThisMacCommands, kNoPlacements);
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
  EXPECT_EQ(LifecycleCommandFromName("activate_onboarding"),
            LifecycleCommand::kActivateOnboarding);
  EXPECT_EQ(LifecycleCommandFromName("check_for_updates"),
            LifecycleCommand::kCheckForUpdates);
  EXPECT_EQ(LifecycleCommandFromName("restart_with_new_config"),
            LifecycleCommand::kRestartWithNewConfig);
  EXPECT_EQ(LifecycleCommandFromName("recreate_loopback"),
            LifecycleCommand::kRecreateLoopback);
  EXPECT_EQ(LifecycleCommandFromName("uninstall"),
            LifecycleCommand::kUninstall);
  EXPECT_EQ(LifecycleCommandFromName("get_uninstall_data_paths"),
            LifecycleCommand::kGetUninstallDataPaths);
  EXPECT_EQ(LifecycleCommandFromName("get_environment_snapshot"),
            LifecycleCommand::kGetEnvironmentSnapshot);
  EXPECT_EQ(LifecycleCommandFromName("save_environment_value"),
            LifecycleCommand::kSaveEnvironmentValue);
  EXPECT_EQ(LifecycleCommandFromName("perform_update"),
            LifecycleCommand::kPerformUpdate);
  EXPECT_EQ(LifecycleCommandFromName("perform_app_update"),
            LifecycleCommand::kPerformAppUpdate);
  // It answers a value whole, so it is not ported (env_file.h).
  EXPECT_FALSE(
      LifecycleCommandFromName("reveal_environment_value").has_value());
  EXPECT_FALSE(LifecycleCommandFromName("enroll_edge_client").has_value());
  EXPECT_FALSE(LifecycleCommandFromName("Get_Status").has_value());
  EXPECT_FALSE(LifecycleCommandFromName("").has_value());
}

// C1's Q7 gate covers approve_setup, install, uninstall, free_ports and
// restart_with_new_config, and C1's disposition of X1 r1 I4 every other
// state-changing command: start, stop and restart too. finish_setup opens
// the server's /setup in a foreground tab, so it needs a click too.
TEST(MagicanLifecycleCommands, StateChangingCommandsNeedAClick) {
  EXPECT_TRUE(NeedsUserActivation(LifecycleCommand::kApproveSetup));
  EXPECT_TRUE(NeedsUserActivation(LifecycleCommand::kApplySetupSelection));
  EXPECT_FALSE(NeedsUserActivation(LifecycleCommand::kGetSetupOptions));
  EXPECT_TRUE(NeedsUserActivation(LifecycleCommand::kFinishSetup));
  EXPECT_FALSE(NeedsUserActivation(LifecycleCommand::kGetStatus));
  EXPECT_TRUE(NeedsUserActivation(LifecycleCommand::kStartContainer));
  EXPECT_TRUE(NeedsUserActivation(LifecycleCommand::kStopContainer));
  EXPECT_TRUE(NeedsUserActivation(LifecycleCommand::kRestartContainer));
  EXPECT_FALSE(NeedsUserActivation(LifecycleCommand::kCheckPorts));
  EXPECT_TRUE(NeedsUserActivation(LifecycleCommand::kFreePorts));
  EXPECT_TRUE(NeedsUserActivation(LifecycleCommand::kActivateOnboarding));
  EXPECT_FALSE(NeedsUserActivation(LifecycleCommand::kCheckForUpdates));
  EXPECT_TRUE(NeedsUserActivation(LifecycleCommand::kRestartWithNewConfig));
  EXPECT_TRUE(NeedsUserActivation(LifecycleCommand::kRecreateLoopback));
  EXPECT_TRUE(NeedsUserActivation(LifecycleCommand::kUninstall));
  // It only reads the folders an uninstall would remove.
  EXPECT_FALSE(NeedsUserActivation(LifecycleCommand::kGetUninstallDataPaths));
  EXPECT_FALSE(NeedsUserActivation(LifecycleCommand::kGetEnvironmentSnapshot));
  EXPECT_TRUE(NeedsUserActivation(LifecycleCommand::kSaveEnvironmentValue));
  // It pulls an image and replaces the managed backend.
  EXPECT_TRUE(NeedsUserActivation(LifecycleCommand::kPerformUpdate));
  // It downloads or restarts the release the page showed.
  EXPECT_TRUE(NeedsUserActivation(LifecycleCommand::kPerformAppUpdate));
}

// Settings' Environment card (Settings.svelte:1069,1171,1190,1217): the
// snapshot takes no arguments and no click; a save takes the request and a
// click, and only a valid one spends it.
TEST(MagicanLifecycleCommands, EnvironmentCommands) {
  Activation activation{.granted = false};
  EXPECT_EQ(Decide("get_environment_snapshot", nullptr, activation),
            LifecycleCommand::kGetEnvironmentSnapshot);
  const base::Value request(base::DictValue().Set(
      "request", base::DictValue().Set("key", "FOO").Set("value", "bar")));
  EXPECT_EQ(Decide("get_environment_snapshot", &request, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(activation.consumed, 0);

  const base::Value bad_key(base::DictValue().Set(
      "request", base::DictValue().Set("key", "1FOO").Set("value", "bar")));
  EXPECT_EQ(Decide("save_environment_value", nullptr, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(Decide("save_environment_value", &bad_key, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  // The server setup's keys are not the client's (C1, 2 Dec 16:40).
  const base::Value tunnel(base::DictValue().Set(
      "request",
      base::DictValue().Set("key", "CLOUDFLARE_API_TOKEN").Set("value", "x")));
  EXPECT_EQ(Decide("save_environment_value", &tunnel, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  // Nor a value dotenvy cannot load.
  const base::Value newline(base::DictValue().Set(
      "request", base::DictValue().Set("key", "FOO").Set("value", "a\nb")));
  EXPECT_EQ(Decide("save_environment_value", &newline, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(activation.consumed, 0);
  EXPECT_EQ(Decide("save_environment_value", &request, activation),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
  EXPECT_EQ(activation.consumed, 1);
  activation.granted = true;
  EXPECT_EQ(Decide("save_environment_value", &request, activation),
            LifecycleCommand::kSaveEnvironmentValue);
  EXPECT_EQ(activation.consumed, 2);

  // reveal_environment_value is refused as unknown, before any click.
  const base::Value key(base::DictValue().Set("key", "FOO"));
  EXPECT_EQ(Decide("reveal_environment_value", &key, activation),
            base::unexpected(InvokeRefusal::kNotAvailable));
  EXPECT_EQ(activation.consumed, 2);
}

// Q7 names uninstall. Only a known mode passes, with the review as This Mac
// sends it (uninstall_plan.h), and only a valid call spends the click
// (Settings.svelte:1341-1351). The word and the review are checked when
// uninstall runs, under the lease (uninstall_runner.h). This Mac is its page
// now; the Run page refuses it before any click.
TEST(MagicanLifecycleCommands, UninstallTakesAModeAndAClick) {
  Activation activation;
  const base::Value unknown(base::DictValue().Set("mode", "everything"));
  const base::Value extra(
      base::DictValue().Set("mode", "only-data").Set("force", true));
  EXPECT_EQ(DecideOnThisMac("uninstall", nullptr, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(DecideOnThisMac("uninstall", &unknown, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(DecideOnThisMac("uninstall", &extra, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(activation.consumed, 0);
  const base::Value args(base::DictValue().Set("mode", "tools-and-data"));
  EXPECT_EQ(DecideOnThisMac("uninstall", &args, activation),
            LifecycleCommand::kUninstall);
  EXPECT_EQ(activation.consumed, 1);
  // The reviewed call, as the dialog sends it once the user typed DELETE.
  const base::Value reviewed(
      base::DictValue()
          .Set("mode", "tools-and-data")
          .Set("confirmation", "DELETE")
          .Set("approvedDataPaths",
               base::ListValue().Append("/Users/me/MagicianNotes")));
  EXPECT_EQ(DecideOnThisMac("uninstall", &reviewed, activation),
            LifecycleCommand::kUninstall);
  EXPECT_EQ(activation.consumed, 2);
  // A review of the wrong shape spends no click.
  const base::Value wrong_shape(base::DictValue()
                                    .Set("mode", "tools-and-data")
                                    .Set("approvedDataPaths", 1));
  EXPECT_EQ(DecideOnThisMac("uninstall", &wrong_shape, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(activation.consumed, 2);
  activation.granted = false;
  EXPECT_EQ(DecideOnThisMac("uninstall", &args, activation),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
  EXPECT_EQ(activation.consumed, 3);
  // Run Magician on this Mac no longer carries it.
  activation.granted = true;
  EXPECT_EQ(Decide("uninstall", &args, activation),
            base::unexpected(InvokeRefusal::kNotAvailable));
  EXPECT_EQ(activation.consumed, 3);
}

// The review takes no arguments and no click, and only a valid call is
// admitted.
TEST(MagicanLifecycleCommands, TheReviewTakesNothingAndNoClick) {
  Activation activation{.granted = false};
  constexpr std::array<LifecycleCommand, 1> kReview = {
      LifecycleCommand::kGetUninstallDataPaths};
  EXPECT_EQ(Decide("get_uninstall_data_paths", nullptr, activation, kReview),
            LifecycleCommand::kGetUninstallDataPaths);
  const base::Value empty(base::Value::Type::DICT);
  EXPECT_EQ(Decide("get_uninstall_data_paths", &empty, activation, kReview),
            LifecycleCommand::kGetUninstallDataPaths);
  const base::Value args(base::DictValue().Set("mode", "only-data"));
  EXPECT_EQ(Decide("get_uninstall_data_paths", &args, activation, kReview),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(activation.consumed, 0);
}

base::Value PortsArgs() {
  return base::Value(
      base::DictValue().Set("ports", base::ListValue().Append(3002)));
}

TEST(MagicanLifecycleCommands, FreePortsWithoutAClickIsRefused) {
  Activation activation{.granted = false};
  const base::Value args = PortsArgs();
  EXPECT_EQ(Decide("free_ports", &args, activation),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
  EXPECT_EQ(activation.consumed, 1);
  EXPECT_FALSE(InvokeRefusalText(InvokeRefusal::kNeedsUserActivation).empty());
}

TEST(MagicanLifecycleCommands, FreePortsWithAClickSpendsIt) {
  Activation activation;
  const base::Value args = PortsArgs();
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
  const base::Value args = PortsArgs();
  EXPECT_EQ(Decide("free_ports", &args, activation, kStatusOnly),
            base::unexpected(InvokeRefusal::kNotAvailable));
  EXPECT_EQ(activation.consumed, 0);
}

// Q7: a config that serde would refuse spends no click; a valid one needs
// one. restart_with_new_config is This Mac's, its only caller; the Run page
// refuses it before any click. The slice 4 commands without arguments
// refuse any.
TEST(MagicanLifecycleCommands, RestartWithNewConfigTakesTheConfigAndAClick) {
  Activation activation;
  const base::Value wrong_type(base::DictValue().Set(
      "config",
      base::DictValue().Set("general",
                            base::DictValue().Set("launch_at_login", "yes"))));
  EXPECT_EQ(DecideOnThisMac("restart_with_new_config", &wrong_type, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(DecideOnThisMac("restart_with_new_config", nullptr, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(activation.consumed, 0);
  const base::Value config(base::DictValue().Set("config", base::DictValue()));
  EXPECT_EQ(DecideOnThisMac("restart_with_new_config", &config, activation),
            LifecycleCommand::kRestartWithNewConfig);
  EXPECT_EQ(activation.consumed, 1);
  activation.granted = false;
  EXPECT_EQ(DecideOnThisMac("restart_with_new_config", &config, activation),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
  EXPECT_EQ(Decide("check_for_updates", &config, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(Decide("activate_onboarding", &config, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(activation.consumed, 2);
  activation.granted = true;
  EXPECT_EQ(Decide("restart_with_new_config", &config, activation),
            base::unexpected(InvokeRefusal::kNotAvailable));
  EXPECT_EQ(activation.consumed, 2);
}

// C1, 2 Dec 20:50: "Recreate on this Mac only (loopback)" is a mutation on
// the setup page, next to restart_with_new_config. It takes no arguments,
// and only a valid invoke spends a click; without one it is refused.
TEST(MagicanLifecycleCommands, RecreateLoopbackTakesNothingButAClick) {
  Activation activation{.granted = false};
  const base::Value config(base::DictValue().Set("config", base::DictValue()));
  EXPECT_EQ(Decide("recreate_loopback", &config, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  const base::Value list(base::ListValue().Append(1));
  EXPECT_EQ(Decide("recreate_loopback", &list, activation),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(activation.consumed, 0);
  EXPECT_EQ(Decide("recreate_loopback", nullptr, activation),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
  EXPECT_EQ(activation.consumed, 1);
  activation.granted = true;
  EXPECT_EQ(Decide("recreate_loopback", nullptr, activation),
            LifecycleCommand::kRecreateLoopback);
  const base::Value empty(base::DictValue{});
  EXPECT_EQ(Decide("recreate_loopback", &empty, activation),
            LifecycleCommand::kRecreateLoopback);
  EXPECT_EQ(activation.consumed, 3);
  // Not on a page whose list leaves it out.
  constexpr std::array<LifecycleCommand, 1> kStatusOnly = {
      LifecycleCommand::kGetStatus};
  EXPECT_EQ(Decide("recreate_loopback", nullptr, activation, kStatusOnly),
            base::unexpected(InvokeRefusal::kNotAvailable));
  EXPECT_EQ(activation.consumed, 3);
}

// perform_update {updateType} (commands.rs:1530-1537): "container", "app"
// or "all". container is one key. app and all also carry the verified
// offer. A click is spent only by a valid call. Both apply commands are
// This Mac's: Run and Connect refuse them before a click.
TEST(MagicanLifecycleCommands, PerformUpdateTakesItsTypeAndAClick) {
  const auto typed = [](const char* word) {
    return base::Value(base::DictValue().Set("updateType", word));
  };
  const base::Value container = typed("container");
  const base::Value app = typed("app");
  const base::Value all = typed("all");
  EXPECT_EQ(ParseUpdateTypeArgs(&container), UpdateType::kContainer);
  EXPECT_EQ(ParseUpdateTypeArgs(&app), UpdateType::kApp);
  EXPECT_EQ(ParseUpdateTypeArgs(&all), UpdateType::kAll);
  const base::Value empty(base::Value::Type::DICT);
  EXPECT_FALSE(ParseUpdateTypeArgs(nullptr).has_value());
  EXPECT_FALSE(ParseUpdateTypeArgs(&empty).has_value());
  // Another word, in any case; Tauri's snake_case key; a second key; a value
  // that is not a string; a list.
  EXPECT_FALSE(ParseUpdateTypeArgs(&typed("Container")).has_value());
  EXPECT_FALSE(ParseUpdateTypeArgs(&typed("images")).has_value());
  EXPECT_FALSE(ParseUpdateTypeArgs(&typed("")).has_value());
  const base::Value snake(base::DictValue().Set("update_type", "container"));
  EXPECT_FALSE(ParseUpdateTypeArgs(&snake).has_value());
  const base::Value twice(base::DictValue()
                              .Set("updateType", "all")
                              .Set("extra", 1));
  EXPECT_FALSE(ParseUpdateTypeArgs(&twice).has_value());
  const base::Value number(base::DictValue().Set("updateType", 1));
  EXPECT_FALSE(ParseUpdateTypeArgs(&number).has_value());
  const base::Value list(base::ListValue().Append("container"));
  EXPECT_FALSE(ParseUpdateTypeArgs(&list).has_value());

  const base::Value offer(
      base::DictValue()
          .Set("version", "158.0.8127.89")
          .Set("url", "https://downloads.example/Magican.dmg")
          .Set("size", "42")
          .Set("sha256", std::string(64, 'a')));
  const base::Value app_offer(
      base::DictValue()
          .Set("updateType", "app")
          .Set("version", "158.0.8127.89")
          .Set("url", "https://downloads.example/Magican.dmg")
          .Set("size", "42")
          .Set("sha256", std::string(63, 'a')));
  // One digit short of a digest. It must not parse.
  EXPECT_FALSE(ParseAppUpdateOfferArgs(&app_offer).has_value());
  const base::Value all_offer(
      base::DictValue()
          .Set("updateType", "all")
          .Set("version", "158.0.8127.89")
          .Set("url", "https://downloads.example/Magican.dmg")
          .Set("size", "42")
          .Set("sha256", std::string(64, 'a')));
  EXPECT_TRUE(ParseAppUpdateOfferArgs(&offer).has_value());
  EXPECT_TRUE(ParseAppUpdateOfferArgs(&all_offer).has_value());
  EXPECT_FALSE(ParseAppUpdateOfferArgs(&app).has_value());
  EXPECT_FALSE(ParseAppUpdateOfferArgs(&container).has_value());

  // Run refuses both apply commands, offer or not, and spends nothing.
  Activation run{.granted = true};
  EXPECT_EQ(Decide("perform_update", nullptr, run),
            base::unexpected(InvokeRefusal::kNotAvailable));
  EXPECT_EQ(Decide("perform_update", &container, run),
            base::unexpected(InvokeRefusal::kNotAvailable));
  EXPECT_EQ(Decide("perform_update", &all_offer, run),
            base::unexpected(InvokeRefusal::kNotAvailable));
  EXPECT_EQ(Decide("perform_app_update", &offer, run),
            base::unexpected(InvokeRefusal::kNotAvailable));
  EXPECT_EQ(Decide("perform_update", &container, run, kConnectPageCommands,
                   kConnectPlacements),
            base::unexpected(InvokeRefusal::kNotAvailable));
  EXPECT_EQ(Decide("perform_app_update", &offer, run, kConnectPageCommands,
                   kConnectPlacements),
            base::unexpected(InvokeRefusal::kNotAvailable));
  EXPECT_EQ(run.consumed, 0);

  // This Mac: a missing offer does not spend the click. A complete one does.
  Activation unclicked{.granted = false};
  EXPECT_EQ(DecideOnThisMac("perform_update", nullptr, unclicked),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(DecideOnThisMac("perform_update", &empty, unclicked),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(DecideOnThisMac("perform_update", &app, unclicked),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(DecideOnThisMac("perform_update", &all, unclicked),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(DecideOnThisMac("perform_app_update", nullptr, unclicked),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(DecideOnThisMac("perform_app_update", &app_offer, unclicked),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(unclicked.consumed, 0);
  EXPECT_EQ(DecideOnThisMac("perform_update", &container, unclicked),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
  EXPECT_EQ(DecideOnThisMac("perform_update", &all_offer, unclicked),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
  EXPECT_EQ(DecideOnThisMac("perform_app_update", &offer, unclicked),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
  EXPECT_EQ(unclicked.consumed, 3);
  unclicked.granted = true;
  EXPECT_EQ(DecideOnThisMac("perform_update", &container, unclicked),
            LifecycleCommand::kPerformUpdate);
  EXPECT_EQ(DecideOnThisMac("perform_update", &all_offer, unclicked),
            LifecycleCommand::kPerformUpdate);
  EXPECT_EQ(DecideOnThisMac("perform_app_update", &offer, unclicked),
            LifecycleCommand::kPerformAppUpdate);
  EXPECT_EQ(unclicked.consumed, 6);
}

// Every command by its invoke name, once each.
constexpr auto kEveryCommand =
    std::to_array<std::pair<std::string_view, LifecycleCommand>>({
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
        {"get_uninstall_data_paths",
         LifecycleCommand::kGetUninstallDataPaths},
        {"get_environment_snapshot", LifecycleCommand::kGetEnvironmentSnapshot},
        {"save_environment_value", LifecycleCommand::kSaveEnvironmentValue},
        {"perform_update", LifecycleCommand::kPerformUpdate},
    });

// Each page's list holds its commands once, and each name maps to its
// command. What both pages change or read is on two lists; every other
// command is on one. restart_with_new_config, uninstall, perform_update
// and perform_app_update are This Mac's only.
TEST(MagicanLifecycleCommands, EachPageHoldsItsCommandsOnce) {
  static_assert(kRunPageCommands.size() == 15);
  static_assert(kThisMacCommands.size() == 9);
  static_assert(kEveryCommand.size() == 20);
  for (const auto& [name, command] : kEveryCommand) {
    EXPECT_EQ(LifecycleCommandFromName(name), command) << name;
    const size_t on_run = std::ranges::count(kRunPageCommands, command);
    const size_t on_this_mac =
        std::ranges::count(kThisMacCommands, command);
    EXPECT_LE(on_run, 1u) << name;
    EXPECT_LE(on_this_mac, 1u) << name;
    const bool both = command == LifecycleCommand::kGetStatus ||
                      command == LifecycleCommand::kStopContainer ||
                      command == LifecycleCommand::kRestartContainer ||
                      command == LifecycleCommand::kCheckForUpdates;
    EXPECT_EQ(on_run + on_this_mac, both ? 2u : 1u) << name;
  }
}

// This Mac (parity lane D, D2): only its runtime management. Status and the
// review need no click; stop, restart, restart_with_new_config, uninstall
// and perform_update need one. Everything else, a start and its port
// commands included, is refused before any click, as is any setup placement.
TEST(MagicanLifecycleCommands, ThisMacAllowsOnlyItsRuntimeManagement) {
  EXPECT_EQ(kThisMacCommands,
            (std::array<LifecycleCommand, 9>{
                LifecycleCommand::kGetStatus,
                LifecycleCommand::kStopContainer,
                LifecycleCommand::kRestartContainer,
                LifecycleCommand::kRestartWithNewConfig,
                LifecycleCommand::kUninstall,
                LifecycleCommand::kGetUninstallDataPaths,
                LifecycleCommand::kCheckForUpdates,
                LifecycleCommand::kPerformAppUpdate,
                LifecycleCommand::kPerformUpdate}));
  for (std::string_view name :
       {"start_container", "check_ports", "free_ports", "get_setup_options",
        "apply_setup_selection", "approve_setup", "finish_setup",
        "activate_onboarding", "recreate_loopback",
        "get_environment_snapshot", "save_environment_value"}) {
    Activation activation;
    EXPECT_EQ(DecideOnThisMac(name, nullptr, activation),
              base::unexpected(InvokeRefusal::kNotAvailable))
        << name;
    EXPECT_EQ(activation.consumed, 0) << name;
  }
  const base::Value selection(base::DictValue().Set(
      "selection", base::DictValue().Set("placement", "managed_container")));
  Activation none;
  EXPECT_EQ(DecideOnThisMac("apply_setup_selection", &selection, none),
            base::unexpected(InvokeRefusal::kNotAvailable));
  EXPECT_EQ(none.consumed, 0);

  Activation unclicked{.granted = false};
  EXPECT_EQ(DecideOnThisMac("get_status", nullptr, unclicked),
            LifecycleCommand::kGetStatus);
  const base::Value empty(base::Value::Type::DICT);
  EXPECT_EQ(DecideOnThisMac("get_uninstall_data_paths", &empty, unclicked),
            LifecycleCommand::kGetUninstallDataPaths);
  EXPECT_EQ(unclicked.consumed, 0);
  // Stop and restart take nothing but a click.
  for (std::string_view name : {"stop_container", "restart_container"}) {
    EXPECT_EQ(DecideOnThisMac(name, nullptr, unclicked),
              base::unexpected(InvokeRefusal::kNeedsUserActivation))
        << name;
  }
  const base::Value config(base::DictValue().Set("config", base::DictValue()));
  const base::Value mode(base::DictValue().Set("mode", "only-tools"));
  EXPECT_EQ(DecideOnThisMac("restart_with_new_config", &config, unclicked),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
  EXPECT_EQ(DecideOnThisMac("uninstall", &mode, unclicked),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
  EXPECT_EQ(unclicked.consumed, 4);
  unclicked.granted = true;
  EXPECT_EQ(DecideOnThisMac("stop_container", nullptr, unclicked),
            LifecycleCommand::kStopContainer);
  EXPECT_EQ(DecideOnThisMac("restart_container", nullptr, unclicked),
            LifecycleCommand::kRestartContainer);
  EXPECT_EQ(unclicked.consumed, 6);
  // perform_update replaces this Mac's backend, from a click (R1 design,
  // section 4).
  const base::Value update(base::DictValue().Set("updateType", "container"));
  EXPECT_EQ(DecideOnThisMac("perform_update", &update, unclicked),
            LifecycleCommand::kPerformUpdate);
  EXPECT_EQ(unclicked.consumed, 7);
}

// Connect to a Magician's allowlist (C2 review I-1): reads, the connect
// selection and finish_setup. Nothing that changes this Mac's runtime,
// and never the environment editor.
TEST(MagicanLifecycleCommands, TheConnectPageAllowsOnlyWhatConnectingNeeds) {
  EXPECT_EQ(kConnectPageCommands, (std::array<LifecycleCommand, 4>{
                                      LifecycleCommand::kGetStatus,
                                      LifecycleCommand::kGetSetupOptions,
                                      LifecycleCommand::kApplySetupSelection,
                                      LifecycleCommand::kFinishSetup}));
  for (std::string_view name :
       {"start_container", "stop_container", "restart_container", "check_ports",
        "free_ports", "approve_setup", "activate_onboarding",
        "check_for_updates", "perform_app_update", "restart_with_new_config",
        "recreate_loopback", "uninstall", "get_environment_snapshot",
        "save_environment_value", "perform_update"}) {
    Activation activation;
    EXPECT_EQ(Decide(name, nullptr, activation, kConnectPageCommands,
                     kConnectPlacements),
              base::unexpected(InvokeRefusal::kNotAvailable))
        << name;
    EXPECT_EQ(activation.consumed, 0) << name;
  }
}

// Each page's setup commands take only its own placements, refused before
// a click is spent.
TEST(MagicanLifecycleCommands, EachPageTakesOnlyItsPlacements) {
  const auto selection = [](std::string_view placement,
                            std::optional<std::string_view> url) {
    base::DictValue chosen;
    chosen.Set("placement", placement);
    if (url) {
      chosen.Set("engine_url", *url);
    }
    return base::Value(base::DictValue().Set("selection", std::move(chosen)));
  };
  const base::Value managed = selection("managed_container", std::nullopt);
  const base::Value native = selection("native_install", std::nullopt);
  const base::Value local =
      selection("existing_local", "http://127.0.0.1:3002");
  const base::Value remote = selection("remote", "https://engine.example");

  Activation run;
  EXPECT_EQ(Decide("apply_setup_selection", &managed, run),
            LifecycleCommand::kApplySetupSelection);
  EXPECT_EQ(Decide("apply_setup_selection", &native, run),
            LifecycleCommand::kApplySetupSelection);
  EXPECT_EQ(Decide("approve_setup", &managed, run),
            LifecycleCommand::kApproveSetup);
  EXPECT_EQ(run.consumed, 3);
  for (const base::Value* refused : {&local, &remote}) {
    EXPECT_EQ(Decide("apply_setup_selection", refused, run),
              base::unexpected(InvokeRefusal::kBadArguments));
    EXPECT_EQ(Decide("approve_setup", refused, run),
              base::unexpected(InvokeRefusal::kBadArguments));
  }
  EXPECT_EQ(run.consumed, 3);

  Activation connect;
  for (const base::Value* offered : {&local, &remote}) {
    EXPECT_EQ(Decide("apply_setup_selection", offered, connect,
                     kConnectPageCommands, kConnectPlacements),
              LifecycleCommand::kApplySetupSelection);
  }
  EXPECT_EQ(connect.consumed, 2);
  for (const base::Value* refused : {&managed, &native}) {
    EXPECT_EQ(Decide("apply_setup_selection", refused, connect,
                     kConnectPageCommands, kConnectPlacements),
              base::unexpected(InvokeRefusal::kBadArguments));
  }
  EXPECT_EQ(connect.consumed, 2);
}

// Every command goes through DecideInvoke's switches (arguments, click):
// with a click and no arguments it is admitted, or refused only for its
// arguments, never as unknown. The state-changing ones spend the click. On
// a list of every command, so a page's allowlist is not what refuses it.
TEST(MagicanLifecycleCommands, EveryCommandIsDecided) {
  std::vector<LifecycleCommand> every;
  for (const auto& [name, command] : kEveryCommand) {
    every.push_back(command);
  }
  for (const auto& [name, command] : kEveryCommand) {
    Activation activation;
    const base::expected<LifecycleCommand, InvokeRefusal> decided =
        Decide(name, nullptr, activation, every);
    if (decided.has_value()) {
      EXPECT_EQ(*decided, command) << name;
      EXPECT_EQ(activation.consumed, NeedsUserActivation(command) ? 1 : 0)
          << name;
    } else {
      EXPECT_EQ(decided.error(), InvokeRefusal::kBadArguments) << name;
      EXPECT_EQ(activation.consumed, 0);
    }
  }
  // Admitted without arguments: exactly those that take none.
  Activation activation;
  for (std::string_view name :
       {"get_status", "start_container", "stop_container", "restart_container",
        "check_ports", "get_setup_options", "activate_onboarding",
        "check_for_updates", "recreate_loopback", "get_environment_snapshot",
        "get_uninstall_data_paths"}) {
    EXPECT_TRUE(Decide(name, nullptr, activation, every).has_value()) << name;
  }
}

// Counts clicks: `clicks` are available, each consumption spends one.
struct Clicks {
  int clicks = 0;
  int consumed = 0;
};

class MagicanStartContinuationTest : public testing::Test {
 protected:
  base::expected<LifecycleCommand, InvokeRefusal> Invoke(
      std::string_view name,
      const base::Value* args = nullptr) {
    return DecideInvoke(
        name, args, kRunPageCommands, kRunPlacements,
        [this] {
          ++clicks_.consumed;
          return clicks_.clicks-- > 0;
        },
        continuation_, now_);
  }

  // One click, free_ports, and its answer after `took`.
  void FreePortsWithAClick(bool freed_every_port = true,
                           base::TimeDelta took = base::Seconds(2)) {
    clicks_.clicks = 1;
    const base::Value args(
        base::DictValue().Set("ports", base::ListValue().Append(3002)));
    ASSERT_EQ(Invoke("free_ports", &args), LifecycleCommand::kFreePorts);
    now_ += took;
    continuation_.OnFreePortsAnswered(freed_every_port, now_);
  }

  Clicks clicks_;
  StartContinuation continuation_;
  base::TimeTicks now_ = base::TimeTicks() + base::Hours(1);
};

// X1 r1 I4: standalone start, stop and restart need a click.
TEST_F(MagicanStartContinuationTest, StandaloneStartStopRestartNeedAClick) {
  for (const char* name :
       {"start_container", "stop_container", "restart_container"}) {
    clicks_.clicks = 0;
    EXPECT_EQ(Invoke(name),
              base::unexpected(InvokeRefusal::kNeedsUserActivation))
        << name;
    clicks_.clicks = 1;
    EXPECT_TRUE(Invoke(name).has_value()) << name;
  }
  EXPECT_EQ(clicks_.consumed, 6);
}

// Settings.svelte:1251-1260: one click runs free_ports, which spends it,
// then start_container after an await with no click left. The grant admits
// that one start.
TEST_F(MagicanStartContinuationTest, FreePortsThenStartWorksOnce) {
  FreePortsWithAClick();
  now_ += base::Milliseconds(5);
  EXPECT_EQ(Invoke("start_container"), LifecycleCommand::kStartContainer);
  EXPECT_EQ(clicks_.consumed, 1);
  // A second start needs a new click.
  EXPECT_EQ(Invoke("start_container"),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
  // So does a second free_ports from the same click.
  const base::Value args(
      base::DictValue().Set("ports", base::ListValue().Append(3002)));
  EXPECT_EQ(Invoke("free_ports", &args),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
}

TEST_F(MagicanStartContinuationTest, TheWindowIsTenSeconds) {
  FreePortsWithAClick();
  now_ += kStartContinuationWindow;
  EXPECT_EQ(Invoke("start_container"), LifecycleCommand::kStartContainer);

  FreePortsWithAClick();
  now_ += kStartContinuationWindow + base::Milliseconds(1);
  EXPECT_EQ(Invoke("start_container"),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
}

// The window runs from free_ports' answer, not its click: freeing a port
// can take a few seconds.
TEST_F(MagicanStartContinuationTest, TheWindowStartsAtTheAnswer) {
  FreePortsWithAClick(true, base::Seconds(8));
  now_ += base::Seconds(9);
  EXPECT_EQ(Invoke("start_container"), LifecycleCommand::kStartContainer);
}

TEST_F(MagicanStartContinuationTest, ADifferentCommandClearsTheGrant) {
  for (const char* other : {"stop_container", "restart_container", "uninstall",
                            "save_environment_value", "recreate_loopback",
                            "perform_app_update", "perform_update"}) {
    FreePortsWithAClick();
    clicks_.clicks = 0;
    EXPECT_NE(Invoke(other), LifecycleCommand::kStartContainer) << other;
    EXPECT_EQ(Invoke("start_container"),
              base::unexpected(InvokeRefusal::kNeedsUserActivation))
        << other;
  }
}

// X1-fix r1 m1: Settings polls while free_ports runs; a read-only invoke,
// before or after the answer, neither uses nor clears the grant.
TEST_F(MagicanStartContinuationTest, ReadOnlyInvokesLeaveTheGrant) {
  clicks_.clicks = 1;
  const base::Value args(
      base::DictValue().Set("ports", base::ListValue().Append(3002)));
  ASSERT_EQ(Invoke("free_ports", &args), LifecycleCommand::kFreePorts);
  EXPECT_EQ(Invoke("get_status"), LifecycleCommand::kGetStatus);
  continuation_.OnFreePortsAnswered(true, now_);
  EXPECT_EQ(Invoke("check_ports"), LifecycleCommand::kCheckPorts);
  EXPECT_EQ(Invoke("get_setup_options"), LifecycleCommand::kGetSetupOptions);
  EXPECT_EQ(Invoke("check_for_updates"), LifecycleCommand::kCheckForUpdates);
  EXPECT_EQ(Invoke("get_environment_snapshot"),
            LifecycleCommand::kGetEnvironmentSnapshot);
  EXPECT_EQ(Invoke("start_container"), LifecycleCommand::kStartContainer);
  EXPECT_EQ(clicks_.consumed, 1);
}

// get_uninstall_data_paths is a read-only invoke too (it is on no list this
// fixture invokes through): a poll of it between free_ports and its answer
// neither uses nor clears the start grant.
TEST_F(MagicanStartContinuationTest, TheReviewLeavesTheGrant) {
  FreePortsWithAClick();
  EXPECT_FALSE(continuation_.Take(LifecycleCommand::kGetUninstallDataPaths,
                                  now_));
  EXPECT_EQ(Invoke("start_container"), LifecycleCommand::kStartContainer);
  EXPECT_EQ(clicks_.consumed, 1);
}

TEST_F(MagicanStartContinuationTest, TheGrantDoesNotCoverStopOrRestart) {
  FreePortsWithAClick();
  EXPECT_EQ(Invoke("restart_container"),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
  FreePortsWithAClick();
  EXPECT_EQ(Invoke("activate_onboarding"),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
  FreePortsWithAClick();
  EXPECT_EQ(Invoke("stop_container"),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
}

// Settings starts only when free_ports answers no blocked ports.
TEST_F(MagicanStartContinuationTest, PortsStillBlockedGrantNothing) {
  FreePortsWithAClick(false);
  EXPECT_EQ(Invoke("start_container"),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
}

// An invoke between free_ports and its answer cancels the grant to come,
// and an answer nothing awaits grants nothing.
TEST_F(MagicanStartContinuationTest, AnInvokeBeforeTheAnswerCancelsIt) {
  clicks_.clicks = 1;
  const base::Value args(
      base::DictValue().Set("ports", base::ListValue().Append(3002)));
  ASSERT_EQ(Invoke("free_ports", &args), LifecycleCommand::kFreePorts);
  EXPECT_FALSE(Invoke("uninstall").has_value());
  continuation_.OnFreePortsAnswered(true, now_);
  EXPECT_EQ(Invoke("start_container"),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));

  continuation_.OnFreePortsAnswered(true, now_);
  EXPECT_EQ(Invoke("start_container"),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
}

TEST_F(MagicanStartContinuationTest, NavigationClearsTheGrant) {
  FreePortsWithAClick();
  continuation_.Clear();
  EXPECT_EQ(Invoke("start_container"),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
}

// A granted start with bad arguments is refused and still spends the grant.
TEST_F(MagicanStartContinuationTest, ARefusedStartSpendsTheGrant) {
  FreePortsWithAClick();
  const base::Value given(base::DictValue().Set("name", "x"));
  EXPECT_EQ(Invoke("start_container", &given),
            base::unexpected(InvokeRefusal::kBadArguments));
  EXPECT_EQ(Invoke("start_container"),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
}

TEST(MagicanLifecycleCommands, CheckPortsTakesNoArguments) {
  Activation activation{.granted = false};
  const base::Value args = PortsArgs();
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

TEST(MagicanLifecycleCommands, UnknownAndUnlistedAreRefusedAlike) {
  Activation activation;
  constexpr std::array<LifecycleCommand, 1> kStatusOnly = {
      LifecycleCommand::kGetStatus};
  EXPECT_EQ(Decide("reveal_environment_value", nullptr, activation),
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
  // The two admitted starts each spent a click; the refused one did not.
  EXPECT_EQ(activation.consumed, 2);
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
  EXPECT_EQ(activation.consumed, 2);
  // finish_setup opens a foreground tab, so it spends a click (C2 swap r1
  // M-4).
  EXPECT_EQ(Decide("finish_setup", nullptr, activation),
            LifecycleCommand::kFinishSetup);
  EXPECT_EQ(activation.consumed, 3);
  activation.granted = false;
  EXPECT_EQ(Decide("approve_setup", &selection, activation),
            base::unexpected(InvokeRefusal::kNeedsUserActivation));
  EXPECT_EQ(Decide("finish_setup", nullptr, activation),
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
