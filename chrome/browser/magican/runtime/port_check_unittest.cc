// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/port_check.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/files/scoped_file.h"
#include "base/json/json_writer.h"
#include "base/time/time.h"
#include "base/values.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

using Args = std::vector<std::string>;

TEST(MagicanPortCheck, ArgvIsTauris) {
  EXPECT_EQ(LsofArgs(3002), (Args{"-i", ":3002", "-t", "-sTCP:LISTEN"}));
  EXPECT_EQ(PsArgs(42), (Args{"-p", "42", "-o", "comm="}));
  EXPECT_EQ(KillArgs(42, /*force=*/false), (Args{"42"}));
  EXPECT_EQ(KillArgs(42, /*force=*/true), (Args{"-9", "42"}));
}

TEST(MagicanPortCheck, HostPortsComeFromTheNetworkSection) {
  RuntimeConfig config;
  config.magician_port = 4002;
  config.magicutor_port = 4003;
  EXPECT_EQ(ContainerHostPorts(config), (std::vector<uint16_t>{4002, 4003}));
}

// X3 r1 P1: Magician's port is published on every interface, Magicutor's
// on loopback only; `-p` and the probe both read this.
TEST(MagicanPortCheck, PublishesSayWhereEachPortIsBound) {
  EXPECT_EQ(ContainerPublishes(4002, 4003),
            (std::array<ContainerPublish, 2>{
                {{.host_port = 4002,
                  .container_port = 3002,
                  .address = PublishAddress::kAllInterfaces},
                 {.host_port = 4003,
                  .container_port = 3003,
                  .address = PublishAddress::kLoopback}}}));
}

TEST(MagicanPortCheck, LsofOutputGivesTheFirstPid) {
  EXPECT_EQ(ParseLsofPid("1234\n5678\n"), 1234u);
  EXPECT_EQ(ParseLsofPid("  77  \n"), 77u);
  EXPECT_EQ(ParseLsofPid("99"), 99u);
  EXPECT_FALSE(ParseLsofPid("").has_value());
  EXPECT_FALSE(ParseLsofPid("\n1234\n").has_value());
  EXPECT_FALSE(ParseLsofPid("abc\n").has_value());
  EXPECT_FALSE(ParseLsofPid("-5\n").has_value());
  EXPECT_FALSE(ParseLsofPid("4294967296\n").has_value());
}

TEST(MagicanPortCheck, ProcessNameIsTrimmedAndNonEmpty) {
  EXPECT_EQ(ParseProcessName("  /usr/bin/node \n"), "/usr/bin/node");
  EXPECT_FALSE(ParseProcessName(" \n").has_value());
}

TEST(MagicanPortCheck, OwnHoldersMatchTauri) {
  EXPECT_TRUE(IsOwnHolder("com.docker.docker-proxy", "magician"));
  EXPECT_TRUE(IsOwnHolder("/usr/libexec/com.apple.container.x", "magician"));
  EXPECT_TRUE(IsOwnHolder("magician-relay", "magician"));
  EXPECT_FALSE(IsOwnHolder("node", "magician"));
  EXPECT_FALSE(IsOwnHolder(std::nullopt, "magician"));
}

// Self r1 m1: an empty container name does not match every holder.
TEST(MagicanPortCheck, EmptyContainerNameMatchesNoHolder) {
  EXPECT_FALSE(IsOwnHolder("node", ""));
  EXPECT_FALSE(IsOwnHolder("/Users/me/magician/target/debug/magician", ""));
  EXPECT_TRUE(IsOwnHolder("com.docker.docker-proxy", ""));
  EXPECT_TRUE(IsOwnHolder("/usr/libexec/com.apple.container.x", ""));
}

TEST(MagicanPortCheck, NeverSignalsInitOurselvesOrANonPid) {
  EXPECT_FALSE(MayKill(0, 500));
  EXPECT_FALSE(MayKill(1, 500));
  EXPECT_FALSE(MayKill(500, 500));
  EXPECT_FALSE(MayKill(0x80000000u, 500));
  EXPECT_TRUE(MayKill(501, 500));
}

TEST(MagicanPortCheck, CheckReportsBusyPortsWithTheirHolders) {
  constexpr std::array<uint16_t, 3> kPorts = {3002, 3003, 3004};
  const PortConflicts conflicts = CheckPortsWith(
      kPorts, "magician", [](uint16_t port) { return port == 3004; },
      [](uint16_t port) -> std::optional<PortHolder> {
        if (port == 3002) {
          return PortHolder(10, std::string("com.docker.backend"));
        }
        return std::nullopt;
      });
  ASSERT_EQ(conflicts.size(), 2u);
  EXPECT_EQ(conflicts[0].port, 3002);
  EXPECT_EQ(conflicts[0].pid, 10u);
  EXPECT_EQ(conflicts[0].process_name, "com.docker.backend");
  EXPECT_FALSE(conflicts[0].is_own_container);
  EXPECT_EQ(conflicts[1].port, 3003);
  EXPECT_FALSE(conflicts[1].pid.has_value());
  EXPECT_FALSE(conflicts[1].is_own_container);
}

TEST(MagicanPortCheck, FreeKillsEachPidOnceAndRechecks) {
  const PortConflicts conflicts = {
      {3002, 10, "docker-proxy", true},
      {3003, 10, "docker-proxy", true},
      {3004, std::nullopt, std::nullopt, false},
      {3005, 20, "stubborn", false},
      {3006, 30, "slow", false},
  };
  std::vector<uint32_t> signalled;
  const std::vector<uint16_t> still = FreeConflictsWith(
      conflicts, [](uint16_t, uint32_t) { return true; },
      [&signalled](uint32_t pid) {
        signalled.push_back(pid);
        return pid != 20;
      },
      [](uint16_t port) { return port != 3006; });
  EXPECT_EQ(signalled, (std::vector<uint32_t>{10, 20, 30}));
  EXPECT_EQ(still, (std::vector<uint16_t>{3004, 3005, 3006}));
}

// Self r1 m2: a pid is signalled only while lsof still lists it on the
// port. Otherwise the port is only rechecked.
TEST(MagicanPortCheck, FreeSkipsAPidThatNoLongerHoldsItsPort) {
  const PortConflicts conflicts = {
      {3002, 10, "gone", false},       {3003, 20, "reused", false},
      {3004, 30, "still here", false}, {3005, 40, "two ports", false},
      {3006, 40, "two ports", false},
  };
  std::vector<std::pair<uint16_t, uint32_t>> asked;
  std::vector<uint32_t> signalled;
  const std::vector<uint16_t> still = FreeConflictsWith(
      conflicts,
      [&asked](uint16_t port, uint32_t pid) {
        asked.emplace_back(port, pid);
        // 10 and 20 have left their ports; 40 has left only 3005.
        return pid == 30 || (pid == 40 && port == 3006);
      },
      [&signalled](uint32_t pid) {
        signalled.push_back(pid);
        return true;
      },
      // 3003 is held by whatever process now has it.
      [](uint16_t port) { return port != 3003; });
  EXPECT_EQ(asked,
            (std::vector<std::pair<uint16_t, uint32_t>>{
                {3002, 10}, {3003, 20}, {3004, 30}, {3005, 40}, {3006, 40}}));
  EXPECT_EQ(signalled, (std::vector<uint32_t>{30, 40}));
  EXPECT_EQ(still, (std::vector<uint16_t>{3003}));
}

TEST(MagicanPortCheck, LsofListsEveryPid) {
  EXPECT_TRUE(LsofListsPid("1234\n5678\n", 5678));
  EXPECT_TRUE(LsofListsPid("  77  \n", 77));
  EXPECT_FALSE(LsofListsPid("1234\n5678\n", 567));
  EXPECT_FALSE(LsofListsPid("", 0));
  EXPECT_FALSE(LsofListsPid("abc\n", 0));
}

TEST(MagicanPortCheck, ResultJsonIsPortCheckResult) {
  const PortConflicts conflicts = {{3002, 10, "node", false},
                                   {3003, std::nullopt, std::nullopt, true}};
  const std::optional<std::string> json =
      base::WriteJson(PortCheckToValue(conflicts));
  EXPECT_EQ(json,
            "{\"conflicts\":[{\"is_own_container\":false,\"pid\":10,"
            "\"port\":3002,\"process_name\":\"node\"},"
            "{\"is_own_container\":true,\"pid\":null,\"port\":3003,"
            "\"process_name\":null}]}");
  constexpr std::array<uint16_t, 2> kPorts = {3002, 3003};
  EXPECT_EQ(base::WriteJson(PortsToValue(kPorts)), "[3002,3003]");
}

TEST(MagicanPortCheck, FreePortsTakesOnlyAPidList) {
  const base::Value good(
      base::DictValue().Set("pids", base::ListValue().Append(10).Append(20)));
  EXPECT_EQ(ParseFreePortsArgs(&good), (std::vector<uint32_t>{10, 20}));
  const base::Value empty(base::DictValue().Set("pids", base::ListValue()));
  EXPECT_EQ(ParseFreePortsArgs(&empty), std::vector<uint32_t>());

  const base::Value extra(base::DictValue()
                              .Set("pids", base::ListValue().Append(1))
                              .Set("ports", 3002));
  const base::Value negative(
      base::DictValue().Set("pids", base::ListValue().Append(-1)));
  const base::Value text(
      base::DictValue().Set("pids", base::ListValue().Append("10")));
  const base::Value not_list(base::DictValue().Set("pids", 10));
  base::ListValue many;
  for (int i = 0; i < 65; ++i) {
    many.Append(i + 2);
  }
  const base::Value too_many(base::DictValue().Set("pids", std::move(many)));
  const base::Value none;
  for (const base::Value* args :
       {&extra, &negative, &text, &not_list, &too_many, &none}) {
    EXPECT_FALSE(ParseFreePortsArgs(args).has_value());
  }
  EXPECT_FALSE(ParseFreePortsArgs(nullptr).has_value());
}

// D6 = B: only pids the page's last port check reported are signalled.
TEST(MagicanPortCheck, FreePortsKeepsOnlyPidsFromTheLastCheck) {
  const PortConflicts last = {{3002, 10, "node", false},
                              {3003, std::nullopt, std::nullopt, false},
                              {3004, 30, "python", false}};
  constexpr std::array<uint32_t, 3> kAsked = {30, 1, 4242};
  const PortConflicts chosen = ConflictsForPids(kAsked, last);
  ASSERT_EQ(chosen.size(), 1u);
  EXPECT_EQ(chosen[0].port, 3004);
  EXPECT_EQ(chosen[0].pid, 30u);
  EXPECT_TRUE(ConflictsForPids(kAsked, {}).empty());
  constexpr std::array<uint32_t, 0> kNone = {};
  EXPECT_TRUE(ConflictsForPids(kNone, last).empty());
}

TEST(MagicanPortCheck, StillBlockedErrorIsTauris) {
  constexpr std::array<uint16_t, 2> kPorts = {3002, 3003};
  EXPECT_EQ(StillBlockedError(kPorts),
            "Port(s) 3002, 3003 still in use after cleanup. Stop the "
            "conflicting process or change ports in Settings.");
}

// C1 12:25: one fixed text, with the port and nothing about the holder.
TEST(MagicanPortCheck, PortInUseErrorIsFixed) {
  EXPECT_EQ(PortInUseError(3002), "Port 3002 is already in use by another app");
  EXPECT_EQ(PortInUseError(65535),
            "Port 65535 is already in use by another app");
}

// Answers in use for each port's first `busy_answers` probes (-1: always).
struct ScriptedProbe {
  bool InUse(uint16_t port) {
    probed.push_back(port);
    auto it = busy_answers.find(port);
    if (it == busy_answers.end() || it->second == 0) {
      return false;
    }
    if (it->second > 0) {
      --it->second;
    }
    return true;
  }

  std::map<uint16_t, int> busy_answers;
  std::vector<uint16_t> probed;
  std::vector<base::TimeDelta> waits;
};

std::optional<uint16_t> FirstInUse(ScriptedProbe& probe,
                                   base::span<const uint16_t> ports) {
  return FirstPortInUseWith(
      ports, [&probe](uint16_t port) { return probe.InUse(port); },
      [&probe](base::TimeDelta delay) { probe.waits.push_back(delay); });
}

TEST(MagicanPortCheck, ClearPortsAreProbedOnceWithoutWaiting) {
  ScriptedProbe probe;
  constexpr std::array<uint16_t, 2> kPorts = {3002, 3003};
  EXPECT_EQ(FirstInUse(probe, kPorts), std::nullopt);
  EXPECT_EQ(probe.probed, (std::vector<uint16_t>{3002, 3003}));
  EXPECT_TRUE(probe.waits.empty());
}

// A port held for a moment (the managed container's own binding, just
// released) settles and does not count.
TEST(MagicanPortCheck, APortThatSettlesIsNotInUse) {
  ScriptedProbe probe;
  probe.busy_answers[3002] = 3;
  constexpr std::array<uint16_t, 2> kPorts = {3002, 3003};
  EXPECT_EQ(FirstInUse(probe, kPorts), std::nullopt);
  EXPECT_EQ(probe.probed,
            (std::vector<uint16_t>{3002, 3002, 3002, 3002, 3003}));
  EXPECT_EQ(probe.waits, std::vector<base::TimeDelta>(3, kPortSettleInterval));
}

// A port still held after kPortSettleTime is reported; later ports are not
// probed, and the wait is bounded.
TEST(MagicanPortCheck, APortStillHeldAfterTheSettleIsReported) {
  ScriptedProbe probe;
  probe.busy_answers[3003] = -1;
  constexpr std::array<uint16_t, 3> kPorts = {3002, 3003, 3004};
  EXPECT_EQ(FirstInUse(probe, kPorts), 3003);
  EXPECT_EQ(probe.probed.front(), 3002);
  EXPECT_FALSE(std::ranges::contains(probe.probed, 3004));
  const size_t settle_waits = static_cast<size_t>(
      kPortSettleTime.InMilliseconds() / kPortSettleInterval.InMilliseconds());
  EXPECT_EQ(probe.waits.size(), settle_waits);
  // The budget is shared: a second busy port gets no further wait.
  ScriptedProbe two;
  two.busy_answers[3002] = static_cast<int>(settle_waits);
  two.busy_answers[3003] = -1;
  EXPECT_EQ(FirstInUse(two, kPorts), 3003);
  EXPECT_EQ(two.waits.size(), settle_waits);
}

// Port 0 is never a fixed host port, so it is not probed.
TEST(MagicanPortCheck, PortZeroIsNotProbed) {
  ScriptedProbe probe;
  probe.busy_answers[0] = -1;
  constexpr std::array<uint16_t, 2> kPorts = {0, 3003};
  EXPECT_EQ(FirstInUse(probe, kPorts), std::nullopt);
  EXPECT_EQ(probe.probed, (std::vector<uint16_t>{3003}));
}

// The real probe: a listener on 127.0.0.1 holds its port.
TEST(MagicanPortCheck, ALoopbackListenerIsInUse) {
  base::ScopedFD listener(socket(AF_INET, SOCK_STREAM, 0));
  ASSERT_TRUE(listener.is_valid());
  sockaddr_in address = {};
  address.sin_len = sizeof(address);
  address.sin_family = AF_INET;
  address.sin_port = 0;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  ASSERT_EQ(bind(listener.get(), reinterpret_cast<const sockaddr*>(&address),
                 sizeof(address)),
            0);
  ASSERT_EQ(listen(listener.get(), 1), 0);
  socklen_t length = sizeof(address);
  ASSERT_EQ(getsockname(listener.get(), reinterpret_cast<sockaddr*>(&address),
                        &length),
            0);
  const uint16_t port = ntohs(address.sin_port);
  ASSERT_NE(port, 0);
  EXPECT_TRUE(IsLocalPortInUse(port));
  EXPECT_FALSE(IsPortAvailable(port));
}

}  // namespace
}  // namespace magican::runtime
