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

// `ports`, each published on every interface.
std::vector<ContainerPublish> OnAllInterfaces(
    base::span<const uint16_t> ports) {
  std::vector<ContainerPublish> publishes;
  for (uint16_t port : ports) {
    publishes.push_back({.host_port = port,
                         .container_port = port,
                         .address = PublishAddress::kAllInterfaces});
  }
  return publishes;
}

TEST(MagicanPortCheck, ArgvIsTauris) {
  EXPECT_EQ(LsofArgs(3002), (Args{"-i", ":3002", "-t", "-sTCP:LISTEN"}));
  EXPECT_EQ(PsArgs(42), (Args{"-p", "42", "-o", "comm="}));
  EXPECT_EQ(KillArgs(42, /*force=*/false), (Args{"42"}));
  EXPECT_EQ(KillArgs(42, /*force=*/true), (Args{"-9", "42"}));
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
      OnAllInterfaces(kPorts), "magician",
      [](uint16_t port, PublishAddress) { return port == 3004; },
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
      [](uint16_t port, PublishAddress) { return port != 3006; });
  EXPECT_EQ(signalled, (std::vector<uint32_t>{10, 20, 30}));
  EXPECT_EQ(still, (std::vector<uint16_t>{3004, 3005, 3006}));
}

// X3 r1 P1: Check probes each port at its publish's address, and Free
// rechecks a conflict at the address Check probed.
TEST(MagicanPortCheck, CheckAndFreeProbeEachPortWhereItIsPublished) {
  using Probe = std::pair<uint16_t, PublishAddress>;
  std::vector<Probe> checked;
  const PortConflicts conflicts = CheckPortsWith(
      ContainerPublishes(3002, 3003), "magician",
      [&checked](uint16_t port, PublishAddress address) {
        checked.emplace_back(port, address);
        return false;
      },
      [](uint16_t port) -> std::optional<PortHolder> {
        return PortHolder(port, std::string("docker-proxy"));
      });
  EXPECT_EQ(checked, (std::vector<Probe>{{3002, PublishAddress::kAllInterfaces},
                                         {3003, PublishAddress::kLoopback}}));
  ASSERT_EQ(conflicts.size(), 2u);
  EXPECT_EQ(conflicts[0].address, PublishAddress::kAllInterfaces);
  EXPECT_EQ(conflicts[1].address, PublishAddress::kLoopback);

  std::vector<Probe> rechecked;
  const std::vector<uint16_t> still = FreeConflictsWith(
      conflicts, [](uint16_t, uint32_t) { return true; },
      [](uint32_t) { return true; },
      [&rechecked](uint16_t port, PublishAddress address) {
        rechecked.emplace_back(port, address);
        return true;
      });
  EXPECT_TRUE(still.empty());
  EXPECT_EQ(rechecked, checked);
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
      [](uint16_t port, PublishAddress) { return port != 3003; });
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

// C1 15:30: the page names ports, never pids.
TEST(MagicanPortCheck, FreePortsTakesOnlyAPortList) {
  const base::Value good(base::DictValue().Set(
      "ports", base::ListValue().Append(3002).Append(65535)));
  EXPECT_EQ(ParseFreePortsArgs(&good), (std::vector<uint16_t>{3002, 65535}));
  const base::Value empty(base::DictValue().Set("ports", base::ListValue()));
  EXPECT_EQ(ParseFreePortsArgs(&empty), std::vector<uint16_t>());

  // Tauri's pid list is refused.
  const base::Value pids(
      base::DictValue().Set("pids", base::ListValue().Append(10)));
  const base::Value extra(base::DictValue()
                              .Set("ports", base::ListValue().Append(3002))
                              .Set("pids", base::ListValue().Append(10)));
  const base::Value zero(
      base::DictValue().Set("ports", base::ListValue().Append(0)));
  const base::Value negative(
      base::DictValue().Set("ports", base::ListValue().Append(-1)));
  const base::Value too_big(
      base::DictValue().Set("ports", base::ListValue().Append(65536)));
  const base::Value text(
      base::DictValue().Set("ports", base::ListValue().Append("3002")));
  const base::Value not_list(base::DictValue().Set("ports", 3002));
  base::ListValue many;
  for (int i = 0; i < 65; ++i) {
    many.Append(i + 3000);
  }
  const base::Value too_many(base::DictValue().Set("ports", std::move(many)));
  const base::Value none;
  for (const base::Value* args : {&pids, &extra, &zero, &negative, &too_big,
                                  &text, &not_list, &too_many, &none}) {
    EXPECT_FALSE(ParseFreePortsArgs(args).has_value());
  }
  EXPECT_FALSE(ParseFreePortsArgs(nullptr).has_value());
}

// D6 = B: only the holders the page's last port check found on the ports
// it names are freed; their pids never came from the page.
TEST(MagicanPortCheck, FreePortsKeepsOnlyHoldersFromTheLastCheck) {
  const PortConflicts last = {{3002, 10, "node", false},
                              {3003, std::nullopt, std::nullopt, false},
                              {3004, 30, "python", false}};
  constexpr std::array<uint16_t, 3> kAsked = {3004, 3003, 4242};
  const PortConflicts chosen = ConflictsForPorts(kAsked, last);
  ASSERT_EQ(chosen.size(), 2u);
  EXPECT_EQ(chosen[0].port, 3003);
  EXPECT_FALSE(chosen[0].pid.has_value());
  EXPECT_EQ(chosen[1].port, 3004);
  EXPECT_EQ(chosen[1].pid, 30u);
  EXPECT_TRUE(ConflictsForPorts(kAsked, {}).empty());
  constexpr std::array<uint16_t, 0> kNone = {};
  EXPECT_TRUE(ConflictsForPorts(kNone, last).empty());
  // A holder lsof could not name is never signalled: Free answers its port
  // as still blocked.
  const std::vector<uint16_t> still = FreeConflictsWith(
      chosen, [](uint16_t, uint32_t) { return true; },
      [](uint32_t pid) {
        EXPECT_EQ(pid, 30u);
        return true;
      },
      [](uint16_t, PublishAddress) { return true; });
  EXPECT_EQ(still, (std::vector<uint16_t>{3003}));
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
      OnAllInterfaces(ports),
      [&probe](uint16_t port, PublishAddress) { return probe.InUse(port); },
      [&probe](base::TimeDelta delay) { probe.waits.push_back(delay); });
}

// The pre-flight probes each port at its publish's address.
TEST(MagicanPortCheck, ThePreflightProbesEachPortWhereItIsPublished) {
  std::vector<std::pair<uint16_t, PublishAddress>> probed;
  EXPECT_EQ(FirstPortInUseWith(
                ContainerPublishes(3002, 3003),
                [&probed](uint16_t port, PublishAddress address) {
                  probed.emplace_back(port, address);
                  return false;
                },
                [](base::TimeDelta) { ADD_FAILURE() << "unexpected wait"; }),
            std::nullopt);
  EXPECT_EQ(probed, (std::vector<std::pair<uint16_t, PublishAddress>>{
                        {3002, PublishAddress::kAllInterfaces},
                        {3003, PublishAddress::kLoopback}}));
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

// The real probe, against listeners of this process: the probe's own uid,
// like a dev server the user runs on the port. Each helper opens a TCP
// listener on port 0 and answers the port the kernel chose, or 0 when a
// call failed.
uint16_t ListenOnIPv4(base::ScopedFD& listener, in_addr_t host) {
  listener.reset(socket(AF_INET, SOCK_STREAM, 0));
  sockaddr_in address = {};
  address.sin_len = sizeof(address);
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(host);
  socklen_t length = sizeof(address);
  if (!listener.is_valid() ||
      bind(listener.get(), reinterpret_cast<const sockaddr*>(&address),
           sizeof(address)) != 0 ||
      listen(listener.get(), 1) != 0 ||
      getsockname(listener.get(), reinterpret_cast<sockaddr*>(&address),
                  &length) != 0) {
    return 0;
  }
  return ntohs(address.sin_port);
}

// [::]:0, IPv6 only or dual-stack (Node's and Go's default listener).
uint16_t ListenOnIPv6Any(base::ScopedFD& listener, bool v6_only) {
  listener.reset(socket(AF_INET6, SOCK_STREAM, 0));
  const int only = v6_only ? 1 : 0;
  sockaddr_in6 address = {};
  address.sin6_len = sizeof(address);
  address.sin6_family = AF_INET6;
  address.sin6_addr = in6addr_any;
  socklen_t length = sizeof(address);
  if (!listener.is_valid() ||
      setsockopt(listener.get(), IPPROTO_IPV6, IPV6_V6ONLY, &only,
                 sizeof(only)) != 0 ||
      bind(listener.get(), reinterpret_cast<const sockaddr*>(&address),
           sizeof(address)) != 0 ||
      listen(listener.get(), 1) != 0 ||
      getsockname(listener.get(), reinterpret_cast<sockaddr*>(&address),
                  &length) != 0) {
    return 0;
  }
  return ntohs(address.sin6_port);
}

constexpr std::array<PublishAddress, 2> kBothAddresses = {
    PublishAddress::kAllInterfaces, PublishAddress::kLoopback};

// A listener on 127.0.0.1 holds its port wherever it is published.
TEST(MagicanPortCheck, ALoopbackListenerIsInUse) {
  base::ScopedFD listener;
  const uint16_t port = ListenOnIPv4(listener, INADDR_LOOPBACK);
  ASSERT_NE(port, 0);
  for (PublishAddress address : kBothAddresses) {
    EXPECT_TRUE(IsLocalPortInUse(port, address));
    EXPECT_FALSE(IsPortAvailable(port, address));
  }
}

// X3 r1 P1: a same-uid listener on 0.0.0.0, which a 127.0.0.1 bind with
// SO_REUSEADDR does not see, holds a port published on every interface.
TEST(MagicanPortCheck, AWildcardListenerIsInUse) {
  base::ScopedFD listener;
  const uint16_t port = ListenOnIPv4(listener, INADDR_ANY);
  ASSERT_NE(port, 0);
  EXPECT_TRUE(IsLocalPortInUse(port, PublishAddress::kAllInterfaces));
  EXPECT_FALSE(IsPortAvailable(port, PublishAddress::kAllInterfaces));
}

// X3 r1 P1: so does a dual-stack listener on [::].
TEST(MagicanPortCheck, ADualStackListenerIsInUse) {
  base::ScopedFD listener;
  const uint16_t port = ListenOnIPv6Any(listener, /*v6_only=*/false);
  ASSERT_NE(port, 0);
  EXPECT_TRUE(IsLocalPortInUse(port, PublishAddress::kAllInterfaces));
  EXPECT_FALSE(IsPortAvailable(port, PublishAddress::kAllInterfaces));
}

// X3 r1 P1: and an IPv6-only one, which only the [::] bind finds.
TEST(MagicanPortCheck, AnIPv6OnlyListenerIsInUse) {
  base::ScopedFD listener;
  const uint16_t port = ListenOnIPv6Any(listener, /*v6_only=*/true);
  ASSERT_NE(port, 0);
  EXPECT_TRUE(IsLocalPortInUse(port, PublishAddress::kAllInterfaces));
  EXPECT_FALSE(IsPortAvailable(port, PublishAddress::kAllInterfaces));
}

// A port whose listener has closed is free at either address: the probe's
// own binds leave nothing behind and a missing holder is not invented.
TEST(MagicanPortCheck, AClosedListenersPortIsFree) {
  base::ScopedFD listener;
  // A dual-stack listener, so the kernel picks a port free on both IPv4 and
  // IPv6; an IPv4-only pick could land on a port held IPv6-only elsewhere,
  // which the [::] probe would rightly report.
  const uint16_t port = ListenOnIPv6Any(listener, /*v6_only=*/false);
  ASSERT_NE(port, 0);
  listener.reset();
  for (PublishAddress address : kBothAddresses) {
    EXPECT_FALSE(IsLocalPortInUse(port, address));
    EXPECT_TRUE(IsPortAvailable(port, address));
    // Again, after the probe's own binds.
    EXPECT_FALSE(IsLocalPortInUse(port, address));
  }
}

}  // namespace
}  // namespace magican::runtime
