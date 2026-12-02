// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/port_check.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/files/scoped_temp_dir.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/time/time.h"
#include "base/values.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

using Args = std::vector<std::string>;

// A wildcard publish, as a LAN opt-in would make it, then a loopback one:
// the address each probe gets is the publish's.
constexpr std::array<ContainerPublish, 2> kMixedPublishes = {
    {{.host_port = 3002,
      .container_port = 3002,
      .address = PublishAddress::kAllInterfaces},
     {.host_port = 3003,
      .container_port = 3003,
      .address = PublishAddress::kLoopback}}};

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

// A holder lsof listed, with what the kernel would say of it.
PortHolder Holder(uint32_t pid,
                  std::string_view executable = "/usr/local/bin/node",
                  std::optional<std::string> app_name = std::nullopt) {
  PortHolder holder(pid);
  holder.executable = base::FilePath(executable);
  holder.app_name = std::move(app_name);
  return holder;
}

constexpr char kDockerBackend[] =
    "/Applications/Docker.app/Contents/MacOS/com.docker.backend";

TEST(MagicanPortCheck, ArgvIsTauris) {
  EXPECT_EQ(LsofArgs(3002), (Args{"-i", ":3002", "-t", "-sTCP:LISTEN"}));
  EXPECT_EQ(KillArgs(42, /*force=*/false), (Args{"42"}));
  EXPECT_EQ(KillArgs(42, /*force=*/true), (Args{"-9", "42"}));
}

// C1, 2 Dec 16:40: both ports are published on loopback by default (Tauri
// published Magician's on every interface); `-p` and the probe both read
// this.
TEST(MagicanPortCheck, PublishesSayWhereEachPortIsBound) {
  EXPECT_EQ(ContainerPublishes(4002, 4003, /*expose_lan=*/false),
            (std::array<ContainerPublish, 2>{
                {{.host_port = 4002,
                  .container_port = 3002,
                  .address = PublishAddress::kLoopback},
                 {.host_port = 4003,
                  .container_port = 3003,
                  .address = PublishAddress::kLoopback}}}));
}

// P4-setup-split: the default config publishes both ports on loopback; the
// LAN opt-in moves Magician's only, never Magicutor's.
TEST(MagicanPortCheck, ExposeLanMovesOnlyMagiciansPort) {
  RuntimeConfig config;
  config.magician_port = 4002;
  config.magicutor_port = 4003;
  EXPECT_FALSE(config.expose_lan);
  EXPECT_EQ(ContainerPublishes(config),
            ContainerPublishes(4002, 4003, /*expose_lan=*/false));

  config.expose_lan = true;
  EXPECT_EQ(ContainerPublishes(config),
            (std::array<ContainerPublish, 2>{
                {{.host_port = 4002,
                  .container_port = 3002,
                  .address = PublishAddress::kAllInterfaces},
                 {.host_port = 4003,
                  .container_port = 3003,
                  .address = PublishAddress::kLoopback}}}));
  EXPECT_EQ(ContainerPublishes(config)[1].address, PublishAddress::kLoopback);
}

// X3 r3 I6: every listener lsof lists counts, not only the first.
TEST(MagicanPortCheck, LsofOutputGivesEveryPid) {
  EXPECT_EQ(ParseLsofPids("1234\n5678\n"), (std::vector<uint32_t>{1234, 5678}));
  EXPECT_EQ(ParseLsofPids("  77  \n77\n"), (std::vector<uint32_t>{77}));
  EXPECT_EQ(ParseLsofPids("\n99"), (std::vector<uint32_t>{99}));
  EXPECT_TRUE(ParseLsofPids("").empty());
  EXPECT_EQ(ParseLsofPids("abc\n12\n-5\n4294967296\n"),
            (std::vector<uint32_t>{12}));
}

// C1 15:30: a runtime's forwarder is known by the kernel's executable
// path, never by a name a process gives itself or a substring of it.
TEST(MagicanPortCheck, RuntimeForwardersAreKnownByTheirExecutable) {
  for (const char* path :
       {kDockerBackend,
        "/Applications/Docker.app/Contents/MacOS/com.docker.vpnkit",
        "/Applications/Docker.app/Contents/Resources/bin/vpnkit-bridge",
        "/usr/bin/docker-proxy", "/opt/homebrew/Cellar/lima/1.0.0/bin/limactl",
        "/usr/local/libexec/container/plugins/container-runtime-linux/bin/"
        "container-runtime-linux",
        "/usr/local/bin/container-apiserver",
        "/usr/local/libexec/com.apple.container.helper"}) {
    EXPECT_TRUE(IsRuntimeForwarder(base::FilePath(path))) << path;
  }
  for (const char* path :
       {"", "/usr/local/bin/node", "/Users/me/bin/magician",
        "/Users/me/bin/my-docker-proxy", "/Users/me/bin/limactl-wrapper",
        "/Users/me/docker-proxy/node"}) {
    EXPECT_FALSE(IsRuntimeForwarder(base::FilePath(path))) << path;
  }
}

TEST(MagicanPortCheck, NeverSignalsInitOurselvesOrANonPid) {
  EXPECT_FALSE(MayKill(0, 500));
  EXPECT_FALSE(MayKill(1, 500));
  EXPECT_FALSE(MayKill(500, 500));
  EXPECT_FALSE(MayKill(0x80000000u, 500));
  EXPECT_TRUE(MayKill(501, 500));
}

TEST(MagicanPortCheck, CheckReportsBusyPortsWithEveryHolder) {
  constexpr std::array<uint16_t, 4> kPorts = {3002, 3003, 3004, 3005};
  const PortConflicts conflicts = CheckPortsWith(
      OnAllInterfaces(kPorts),
      [](uint16_t port, PublishAddress) { return port == 3004; },
      [](uint16_t port) -> std::vector<PortHolder> {
        if (port == 3002) {
          return {Holder(10, kDockerBackend, "Docker")};
        }
        if (port == 3005) {
          return {Holder(10, kDockerBackend, "Docker"), Holder(11)};
        }
        return {};
      });
  ASSERT_EQ(conflicts.size(), 3u);
  EXPECT_EQ(conflicts[0].port, 3002);
  ASSERT_EQ(conflicts[0].holders.size(), 1u);
  EXPECT_EQ(conflicts[0].holders[0].pid, 10u);
  EXPECT_EQ(ConflictAppName(conflicts[0]), "Docker");
  EXPECT_TRUE(conflicts[0].is_own_container);
  // lsof named nobody: unverified.
  EXPECT_EQ(conflicts[1].port, 3003);
  EXPECT_TRUE(conflicts[1].holders.empty());
  EXPECT_FALSE(conflicts[1].is_own_container);
  EXPECT_FALSE(ConflictAppName(conflicts[1]).has_value());
  // A forwarder and another process share the port: not the runtime's.
  EXPECT_EQ(conflicts[2].port, 3005);
  EXPECT_EQ(conflicts[2].holders.size(), 2u);
  EXPECT_FALSE(conflicts[2].is_own_container);
  // The other app is the one named, not the forwarder beside it.
  EXPECT_FALSE(ConflictAppName(conflicts[2]).has_value());
}

TEST(MagicanPortCheck, FreeKillsEachPidOnceAndRechecks) {
  const PortConflicts conflicts = {
      {3002, {Holder(10)}}, {3003, {Holder(10)}},
      {3004, {}},           {3005, {Holder(20)}},
      {3006, {Holder(30)}}, {3007, {Holder(40), Holder(50)}},
  };
  std::vector<uint32_t> signalled;
  const std::vector<uint16_t> still = FreeConflictsWith(
      conflicts, [](uint16_t, uint32_t) { return true; },
      [&signalled](uint32_t pid) {
        signalled.push_back(pid);
        return pid != 20;
      },
      [](uint16_t port, PublishAddress) { return port != 3006; });
  EXPECT_EQ(signalled, (std::vector<uint32_t>{10, 20, 30, 40, 50}));
  EXPECT_EQ(still, (std::vector<uint16_t>{3004, 3005, 3006}));
}

// A container runtime's forwarder serves every container of the runtime
// (Docker Desktop itself, for one), so even the page's click never
// signals it; its port stays blocked.
TEST(MagicanPortCheck, FreeNeverSignalsARuntimeForwarder) {
  const PortConflicts conflicts = {
      {3002, {Holder(10, kDockerBackend, "Docker")}},
      {3003, {Holder(10, kDockerBackend, "Docker"), Holder(11)}},
  };
  std::vector<uint32_t> signalled;
  const std::vector<uint16_t> still = FreeConflictsWith(
      conflicts, [](uint16_t, uint32_t) { return true; },
      [&signalled](uint32_t pid) {
        signalled.push_back(pid);
        return true;
      },
      [](uint16_t, PublishAddress) { return true; });
  EXPECT_EQ(signalled, (std::vector<uint32_t>{11}));
  EXPECT_EQ(still, (std::vector<uint16_t>{3002, 3003}));
}

// X3 r1 P1: Check probes each port at its publish's address, and Free
// rechecks a conflict at the address Check probed.
TEST(MagicanPortCheck, CheckAndFreeProbeEachPortWhereItIsPublished) {
  using Probe = std::pair<uint16_t, PublishAddress>;
  std::vector<Probe> checked;
  const PortConflicts conflicts = CheckPortsWith(
      kMixedPublishes,
      [&checked](uint16_t port, PublishAddress address) {
        checked.emplace_back(port, address);
        return false;
      },
      [](uint16_t port) -> std::vector<PortHolder> { return {Holder(port)}; });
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
      {3002, {Holder(10)}}, {3003, {Holder(20)}}, {3004, {Holder(30)}},
      {3005, {Holder(40)}}, {3006, {Holder(40)}},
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

// C1 15:30, X3 r3 I7: what the page sees (the `port-conflict` event and
// check_ports' answer) holds the port and at most an app name: no pid,
// process name or path.
TEST(MagicanPortCheck, ResultJsonIsPortCheckResultWithoutPids) {
  const PortConflicts conflicts = {
      {3002, {Holder(10, kDockerBackend, "Docker")}},
      {3003, {Holder(4242, "/Users/me/secret/project/node")}},
      {3004, {}}};
  const std::optional<std::string> json =
      base::WriteJson(PortCheckToValue(conflicts));
  EXPECT_EQ(json,
            "{\"conflicts\":[{\"app_name\":\"Docker\",\"is_own_container\":"
            "true,\"port\":3002},{\"app_name\":null,\"is_own_container\":"
            "false,\"port\":3003},{\"app_name\":null,\"is_own_container\":"
            "false,\"port\":3004}]}");
  ASSERT_TRUE(json.has_value());
  for (const char* hidden : {"pid", "4242", "process_name", "secret", "/"}) {
    EXPECT_EQ(json->find(hidden), std::string::npos) << hidden;
  }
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
  const PortConflicts last = {
      {3002, {Holder(10)}}, {3003, {}}, {3004, {Holder(30)}}};
  constexpr std::array<uint16_t, 3> kAsked = {3004, 3003, 4242};
  const PortConflicts chosen = ConflictsForPorts(kAsked, last);
  ASSERT_EQ(chosen.size(), 2u);
  EXPECT_EQ(chosen[0].port, 3003);
  EXPECT_TRUE(chosen[0].holders.empty());
  EXPECT_EQ(chosen[1].port, 3004);
  ASSERT_EQ(chosen[1].holders.size(), 1u);
  EXPECT_EQ(chosen[1].holders[0].pid, 30u);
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

// C1 15:30: fixed text with the port and at most the holder's app name.
TEST(MagicanPortCheck, PortInUseErrorIsFixed) {
  EXPECT_EQ(PortInUseError(3002, std::nullopt),
            "Port 3002 is already in use by another app");
  EXPECT_EQ(PortInUseError(65535, std::nullopt),
            "Port 65535 is already in use by another app");
  EXPECT_EQ(PortInUseError(3002, "Docker"), "Port 3002 is in use by Docker");
}

TEST(MagicanPortCheck, AppNamesAreSanitized) {
  EXPECT_EQ(SanitizeAppName("Docker"), "Docker");
  EXPECT_EQ(SanitizeAppName("  Visual Studio Code \t"), "Visual Studio Code");
  // Control, zero-width and bidirectional formatting characters go.
  EXPECT_EQ(SanitizeAppName("Ev\x01il\nApp\x7f"), "EvilApp");
  EXPECT_EQ(SanitizeAppName("ab\xE2\x80\xAE"
                            "dc\xE2\x80\x8B"),
            "abdc");
  EXPECT_EQ(SanitizeAppName("\xE5\xBE\xAE\xE4\xBF\xA1"),
            "\xE5\xBE\xAE\xE4\xBF\xA1");
  // Self c1-1530 r1 nit: the other invisible characters go too. In order:
  // U+00AD, U+034F, U+115F, U+1160, U+180E, U+3164, U+FFA0, U+FFF9,
  // U+FFFB, U+FE00, U+FE0F, and the tag characters U+E0041 and U+E007F.
  EXPECT_EQ(SanitizeAppName("D\xC2\xAD"
                            "o\xCD\x8F"
                            "c\xE1\x85\x9F"
                            "k\xE1\x85\xA0"
                            "e\xE1\xA0\x8E"
                            "r\xE3\x85\xA4"
                            " \xEF\xBE\xA0"
                            "A\xEF\xBF\xB9"
                            "p\xEF\xBF\xBB"
                            "p\xEF\xB8\x80"
                            "!\xEF\xB8\x8F"
                            "\xF3\xA0\x81\x81"
                            "\xF3\xA0\x81\xBF"),
            "Docker App!");
  // A character outside the BMP that is not a tag stays.
  EXPECT_EQ(SanitizeAppName("a\xF0\x9F\x98\x80"), "a\xF0\x9F\x98\x80");
  // No path, nothing left, or not UTF-8: no name.
  EXPECT_FALSE(SanitizeAppName("/Users/me/App").has_value());
  EXPECT_FALSE(SanitizeAppName("a/b").has_value());
  EXPECT_FALSE(SanitizeAppName(" \xE2\x80\x8E ").has_value());
  EXPECT_FALSE(SanitizeAppName("").has_value());
  EXPECT_FALSE(SanitizeAppName("bad\xff").has_value());
  // At most kMaxAppNameLength UTF-16 units, never half a surrogate pair.
  const std::string long_name(100, 'x');
  EXPECT_EQ(SanitizeAppName(long_name), std::string(kMaxAppNameLength, 'x'));
  // 63 units, then U+1F600 (two units) straddling the cap.
  const std::string straddle = std::string(63, 'y') + "\U0001F600z";
  EXPECT_EQ(SanitizeAppName(straddle), std::string(63, 'y'));
}

// The outermost bundle is the app the user installed (justification in
// port_check.h).
TEST(MagicanPortCheck, TheAppIsTheOutermostBundle) {
  EXPECT_EQ(OutermostAppBundle(base::FilePath(kDockerBackend)),
            base::FilePath("/Applications/Docker.app"));
  EXPECT_EQ(OutermostAppBundle(base::FilePath(
                "/Applications/Code.app/Contents/Frameworks/Code Helper "
                "(Plugin).app/Contents/MacOS/Code Helper (Plugin)")),
            base::FilePath("/Applications/Code.app"));
  EXPECT_EQ(OutermostAppBundle(base::FilePath("/Users/me/Apps/X.APP/x")),
            base::FilePath("/Users/me/Apps/X.APP"));
  for (const char* path : {"/usr/local/bin/node", "/Applications/Docker.app",
                           "relative.app/x", "/Users/me/.app/x", ""}) {
    EXPECT_TRUE(OutermostAppBundle(base::FilePath(path)).empty()) << path;
  }
}

std::string InfoPlist(std::string_view dict) {
  return base::StrCat(
      {"<?xml version=\"1.0\" encoding=\"UTF-8\"?><plist version=\"1.0\">"
       "<dict>",
       dict, "</dict></plist>"});
}

void WriteFileAt(const base::FilePath& path, std::string_view text) {
  ASSERT_TRUE(base::CreateDirectory(path.DirName()));
  ASSERT_TRUE(base::WriteFile(path, text));
}

// The name is read in process from the outermost bundle's Info.plist:
// CFBundleDisplayName, else CFBundleName, else the folder's name.
TEST(MagicanPortCheck, TheAppNameComesFromTheBundlesInfoPlist) {
  base::ScopedTempDir temp;
  ASSERT_TRUE(temp.CreateUniqueTempDir());
  const std::vector<base::FilePath> roots = {temp.GetPath()};
  // The display name wins, and an inner helper bundle's name is not used.
  const base::FilePath outer = temp.GetPath().Append("Outer.app");
  WriteFileAt(outer.Append("Contents").Append("Info.plist"),
              InfoPlist("<key>CFBundleName</key><string>Short</string>"
                        "<key>CFBundleDisplayName</key><string>Outer "
                        "App</string>"));
  const base::FilePath helper =
      outer.Append("Contents").Append("Frameworks").Append("Helper.app");
  WriteFileAt(helper.Append("Contents").Append("Info.plist"),
              InfoPlist("<key>CFBundleName</key><string>Helper</string>"));
  EXPECT_EQ(
      AppNameForExecutable(
          helper.Append("Contents").Append("MacOS").Append("helper"), roots),
      "Outer App");
  // CFBundleName when there is no display name; a name that sanitizes to
  // nothing is skipped.
  const base::FilePath named = temp.GetPath().Append("Named.app");
  WriteFileAt(named.Append("Contents").Append("Info.plist"),
              InfoPlist("<key>CFBundleDisplayName</key><string>/x</string>"
                        "<key>CFBundleName</key><string>Named App</string>"));
  EXPECT_EQ(
      AppNameForExecutable(
          named.Append("Contents").Append("MacOS").Append("named"), roots),
      "Named App");
  // No Info.plist, or one that is not a property list: the folder's name.
  const base::FilePath bare = temp.GetPath().Append("Bare Tool.app");
  ASSERT_TRUE(base::CreateDirectory(bare.Append("Contents").Append("MacOS")));
  EXPECT_EQ(AppNameForExecutable(
                bare.Append("Contents").Append("MacOS").Append("tool"), roots),
            "Bare Tool");
  const base::FilePath broken = temp.GetPath().Append("Broken.app");
  WriteFileAt(broken.Append("Contents").Append("Info.plist"), "not a plist");
  EXPECT_EQ(AppNameForExecutable(
                broken.Append("Contents").Append("MacOS").Append("b"), roots),
            "Broken");
  // Not in a bundle.
  EXPECT_FALSE(
      AppNameForExecutable(temp.GetPath().Append("node"), roots).has_value());
  EXPECT_FALSE(AppNameForExecutable(base::FilePath(), roots).has_value());
}

// Self c1-1530 r1 m2: only apps in the application folders are named, and
// Info.plist is read only as a regular file of bounded size, never through
// a link, a FIFO or a device, so the lookup cannot block or prompt.
TEST(MagicanPortCheck, AppNamesComeOnlyFromAppFolders) {
  EXPECT_EQ(
      AppNameRoots(base::FilePath("/Users/me")),
      (std::vector<base::FilePath>{base::FilePath("/Applications"),
                                   base::FilePath("/System/Applications"),
                                   base::FilePath("/Users/me/Applications")}));
  EXPECT_EQ(AppNameRoots(base::FilePath()).size(), 2u);
  EXPECT_EQ(AppNameRoots(base::FilePath("me")).size(), 2u);

  base::ScopedTempDir temp;
  ASSERT_TRUE(temp.CreateUniqueTempDir());
  const base::FilePath apps = temp.GetPath().Append("Applications");
  const std::vector<base::FilePath> roots = {apps};
  const std::string plist =
      InfoPlist("<key>CFBundleName</key><string>Real Name</string>");
  const auto exe = [](const base::FilePath& bundle) {
    return bundle.Append("Contents").Append("MacOS").Append("x");
  };

  // A bundle outside the application folders gets no name at all, even
  // with a readable Info.plist.
  const base::FilePath elsewhere =
      temp.GetPath().Append("Desktop").Append("Elsewhere.app");
  WriteFileAt(elsewhere.Append("Contents").Append("Info.plist"), plist);
  EXPECT_FALSE(AppNameForExecutable(exe(elsewhere), roots).has_value());
  // Nor one reached through "..".
  const base::FilePath dotdot =
      apps.Append("..").Append("Desktop").Append("Elsewhere.app");
  EXPECT_FALSE(AppNameForExecutable(exe(dotdot), roots).has_value());
  // The same bundle in the folder is named.
  const base::FilePath real = apps.Append("Real.app");
  WriteFileAt(real.Append("Contents").Append("Info.plist"), plist);
  EXPECT_EQ(AppNameForExecutable(exe(real), roots), "Real Name");

  // A FIFO is never opened: no writer would ever come. The folder's name.
  const base::FilePath fifo = apps.Append("Fifo.app");
  ASSERT_TRUE(base::CreateDirectory(fifo.Append("Contents")));
  ASSERT_EQ(mkfifo(fifo.Append("Contents").Append("Info.plist").value().c_str(),
                   0600),
            0);
  EXPECT_EQ(AppNameForExecutable(exe(fifo), roots), "Fifo");
  // A link is never followed, even to a good property list.
  const base::FilePath linked = apps.Append("Linked.app");
  ASSERT_TRUE(base::CreateDirectory(linked.Append("Contents")));
  ASSERT_TRUE(
      base::CreateSymbolicLink(real.Append("Contents").Append("Info.plist"),
                               linked.Append("Contents").Append("Info.plist")));
  EXPECT_EQ(AppNameForExecutable(exe(linked), roots), "Linked");
  // More than kMaxInfoPlistBytes is not read, however valid.
  const base::FilePath big = apps.Append("Big.app");
  WriteFileAt(big.Append("Contents").Append("Info.plist"),
              plist + std::string(kMaxInfoPlistBytes, ' '));
  EXPECT_EQ(AppNameForExecutable(exe(big), roots), "Big");
}

// Answers free for each port's first `free_answers` probes, then held for
// its next `busy_answers` probes (-1: always), then `after_busy` (free when
// not set).
struct ScriptedProbe {
  PortProbe Probe(uint16_t port) {
    probed.push_back(port);
    auto free_first = free_answers.find(port);
    if (free_first != free_answers.end() && free_first->second > 0) {
      --free_first->second;
      return PortProbe::kFree;
    }
    auto it = busy_answers.find(port);
    if (it != busy_answers.end() && it->second != 0) {
      if (it->second > 0) {
        --it->second;
      }
      return PortProbe::kHeld;
    }
    auto then = after_busy.find(port);
    return then != after_busy.end() ? then->second : PortProbe::kFree;
  }

  std::map<uint16_t, int> free_answers;
  std::map<uint16_t, int> busy_answers;
  std::map<uint16_t, PortProbe> after_busy;
  std::vector<uint16_t> probed;
  std::vector<base::TimeDelta> waits;
};

std::optional<BlockedPort> FirstBlocked(ScriptedProbe& probe,
                                        base::span<const uint16_t> ports) {
  return FirstBlockedPortWith(
      OnAllInterfaces(ports),
      [&probe](uint16_t port, PublishAddress) { return probe.Probe(port); },
      [&probe](base::TimeDelta delay) { probe.waits.push_back(delay); });
}

BlockedPort Held(uint16_t port) {
  return {.port = port, .probe = PortProbe::kHeld};
}

BlockedPort Unknown(uint16_t port) {
  return {.port = port, .probe = PortProbe::kUnknown};
}

// The pre-flight probes each port at its publish's address.
TEST(MagicanPortCheck, ThePreflightProbesEachPortWhereItIsPublished) {
  std::vector<std::pair<uint16_t, PublishAddress>> probed;
  EXPECT_EQ(FirstBlockedPortWith(
                kMixedPublishes,
                [&probed](uint16_t port, PublishAddress address) {
                  probed.emplace_back(port, address);
                  return PortProbe::kFree;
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
  EXPECT_EQ(FirstBlocked(probe, kPorts), std::nullopt);
  EXPECT_EQ(probe.probed, (std::vector<uint16_t>{3002, 3003}));
  EXPECT_TRUE(probe.waits.empty());
}

// A port held for a moment (the managed container's own binding, just
// released) settles and does not count. Every port is probed once before
// any wait.
TEST(MagicanPortCheck, APortThatSettlesIsNotInUse) {
  ScriptedProbe probe;
  probe.busy_answers[3002] = 3;
  constexpr std::array<uint16_t, 2> kPorts = {3002, 3003};
  EXPECT_EQ(FirstBlocked(probe, kPorts), std::nullopt);
  // 3003 is probed again after the wait: its first answer is stale then.
  EXPECT_EQ(probe.probed,
            (std::vector<uint16_t>{3002, 3003, 3002, 3002, 3002, 3003}));
  EXPECT_EQ(probe.waits, std::vector<base::TimeDelta>(3, kPortSettleInterval));
}

// A later port taken while an earlier one settles counts: its answer from
// before the wait is not reused.
TEST(MagicanPortCheck, APortTakenDuringTheSettleIsReported) {
  ScriptedProbe probe;
  probe.busy_answers[3002] = 2;
  probe.free_answers[3003] = 1;
  probe.busy_answers[3003] = -1;
  constexpr std::array<uint16_t, 2> kPorts = {3002, 3003};
  EXPECT_EQ(FirstBlocked(probe, kPorts), Held(3003));
  const size_t settle_waits = static_cast<size_t>(
      kPortSettleTime.InMilliseconds() / kPortSettleInterval.InMilliseconds());
  EXPECT_EQ(probe.waits.size(), settle_waits);
}

// A port still held after kPortSettleTime is reported; later ports are
// probed once (could they be checked?) but not waited for, and the wait is
// bounded.
TEST(MagicanPortCheck, APortStillHeldAfterTheSettleIsReported) {
  ScriptedProbe probe;
  probe.busy_answers[3003] = -1;
  constexpr std::array<uint16_t, 3> kPorts = {3002, 3003, 3004};
  EXPECT_EQ(FirstBlocked(probe, kPorts), Held(3003));
  EXPECT_EQ(probe.probed.front(), 3002);
  EXPECT_EQ(std::ranges::count(probe.probed, 3004), 1);
  const size_t settle_waits = static_cast<size_t>(
      kPortSettleTime.InMilliseconds() / kPortSettleInterval.InMilliseconds());
  EXPECT_EQ(probe.waits.size(), settle_waits);
  // The budget is shared: a second busy port gets no further wait.
  ScriptedProbe two;
  two.busy_answers[3002] = static_cast<int>(settle_waits);
  two.busy_answers[3003] = -1;
  EXPECT_EQ(FirstBlocked(two, kPorts), Held(3003));
  EXPECT_EQ(two.waits.size(), settle_waits);
}

// Port 0 is never a fixed host port, so it is not probed.
TEST(MagicanPortCheck, PortZeroIsNotProbed) {
  ScriptedProbe probe;
  probe.busy_answers[0] = -1;
  probe.after_busy[0] = PortProbe::kUnknown;
  constexpr std::array<uint16_t, 2> kPorts = {0, 3003};
  EXPECT_EQ(FirstBlocked(probe, kPorts), std::nullopt);
  EXPECT_EQ(probe.probed, (std::vector<uint16_t>{3003}));
  EXPECT_EQ(FirstUnknownPortWith(OnAllInterfaces(kPorts),
                                 [&probe](uint16_t port, PublishAddress) {
                                   return probe.Probe(port);
                                 }),
            std::nullopt);
}

// C1, 3 Dec 00:05: a port the probe cannot check (EACCES below 1024, say)
// fails closed. It is answered at once, unknown, with no wait, even when an
// earlier port is held: no settle, inspect or lsof runs for that one.
TEST(MagicanPortCheck, APortThatCannotBeCheckedIsAnsweredAtOnce) {
  ScriptedProbe later;
  later.busy_answers[3002] = -1;
  later.after_busy[3003] = PortProbe::kUnknown;
  constexpr std::array<uint16_t, 3> kPorts = {3002, 3003, 3004};
  EXPECT_EQ(FirstBlocked(later, kPorts), Unknown(3003));
  EXPECT_EQ(later.probed, (std::vector<uint16_t>{3002, 3003}));
  EXPECT_TRUE(later.waits.empty());

  ScriptedProbe first;
  first.after_busy[3002] = PortProbe::kUnknown;
  first.after_busy[3003] = PortProbe::kUnknown;
  EXPECT_EQ(FirstBlocked(first, kPorts), Unknown(3002));
  EXPECT_EQ(first.probed, (std::vector<uint16_t>{3002}));
  EXPECT_TRUE(first.waits.empty());
}

// A held port that turns unknown while it settles is not waited for any
// longer: it is answered unknown at once.
TEST(MagicanPortCheck, APortThatTurnsUnknownStopsTheSettle) {
  ScriptedProbe probe;
  probe.busy_answers[3002] = 2;
  probe.after_busy[3002] = PortProbe::kUnknown;
  constexpr std::array<uint16_t, 2> kPorts = {3002, 3003};
  EXPECT_EQ(FirstBlocked(probe, kPorts), Unknown(3002));
  EXPECT_EQ(probe.probed, (std::vector<uint16_t>{3002, 3003, 3002, 3002}));
  EXPECT_EQ(probe.waits, std::vector<base::TimeDelta>(2, kPortSettleInterval));
}

// The check before a stop or rm: each port probed once, in order, at its
// address, never waited for. A held port is not its business (the managed
// container may hold it); only one that cannot be checked is answered.
TEST(MagicanPortCheck, FirstUnknownOnlyLooksForPortsThatCannotBeChecked) {
  std::vector<std::pair<uint16_t, PublishAddress>> probed;
  const auto answer = [&probed](uint16_t port, PublishAddress address) {
    probed.emplace_back(port, address);
    return port == 3002 ? PortProbe::kHeld : PortProbe::kFree;
  };
  EXPECT_EQ(FirstUnknownPortWith(kMixedPublishes, answer), std::nullopt);
  EXPECT_EQ(probed, (std::vector<std::pair<uint16_t, PublishAddress>>{
                        {3002, PublishAddress::kAllInterfaces},
                        {3003, PublishAddress::kLoopback}}));

  ScriptedProbe probe;
  probe.busy_answers[3002] = -1;
  probe.after_busy[3003] = PortProbe::kUnknown;
  probe.after_busy[3004] = PortProbe::kUnknown;
  constexpr std::array<uint16_t, 3> kPorts = {3002, 3003, 3004};
  EXPECT_EQ(FirstUnknownPortWith(OnAllInterfaces(kPorts),
                                 [&probe](uint16_t port, PublishAddress) {
                                   return probe.Probe(port);
                                 }),
            3003);
  EXPECT_EQ(probe.probed, (std::vector<uint16_t>{3002, 3003}));
}

// The refusal names the port and nothing else.
TEST(MagicanPortCheck, CantCheckPortIsAFixedText) {
  EXPECT_EQ(CantCheckPortError(80), "Can't check port 80");
  EXPECT_EQ(CantCheckPortError(3002), "Can't check port 3002");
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
    EXPECT_EQ(ProbeHostPort(port, address), PortProbe::kHeld);
    EXPECT_FALSE(IsPortAvailable(port, address));
  }
}

// X3 r1 P1: a same-uid listener on 0.0.0.0, which a 127.0.0.1 bind with
// SO_REUSEADDR does not see, holds its port. C1 15:30 (X3 r3 I6): strict,
// so also a port published on loopback only.
TEST(MagicanPortCheck, AWildcardListenerIsInUse) {
  base::ScopedFD listener;
  const uint16_t port = ListenOnIPv4(listener, INADDR_ANY);
  ASSERT_NE(port, 0);
  for (PublishAddress address : kBothAddresses) {
    EXPECT_EQ(ProbeHostPort(port, address), PortProbe::kHeld);
    EXPECT_FALSE(IsPortAvailable(port, address));
  }
}

// X3 r1 P1: so does a dual-stack listener on [::].
TEST(MagicanPortCheck, ADualStackListenerIsInUse) {
  base::ScopedFD listener;
  const uint16_t port = ListenOnIPv6Any(listener, /*v6_only=*/false);
  ASSERT_NE(port, 0);
  for (PublishAddress address : kBothAddresses) {
    EXPECT_EQ(ProbeHostPort(port, address), PortProbe::kHeld);
    EXPECT_FALSE(IsPortAvailable(port, address));
  }
}

// X3 r1 P1: and an IPv6-only one, which only the [::] bind finds.
TEST(MagicanPortCheck, AnIPv6OnlyListenerIsInUse) {
  base::ScopedFD listener;
  const uint16_t port = ListenOnIPv6Any(listener, /*v6_only=*/true);
  ASSERT_NE(port, 0);
  for (PublishAddress address : kBothAddresses) {
    EXPECT_EQ(ProbeHostPort(port, address), PortProbe::kHeld);
    EXPECT_FALSE(IsPortAvailable(port, address));
  }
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
    EXPECT_EQ(ProbeHostPort(port, address), PortProbe::kFree);
    EXPECT_TRUE(IsPortAvailable(port, address));
    // Again, after the probe's own binds.
    EXPECT_EQ(ProbeHostPort(port, address), PortProbe::kFree);
  }
}

// A second listener on exactly 127.0.0.1:<port>, beside one on every
// interface, as a server that sets SO_REUSEADDR (Go's and Node's do) can
// bind it. False when a call failed.
bool ListenOnLoopbackBeside(base::ScopedFD& listener, uint16_t port) {
  listener.reset(socket(AF_INET, SOCK_STREAM, 0));
  const int one = 1;
  sockaddr_in address = {};
  address.sin_len = sizeof(address);
  address.sin_family = AF_INET;
  address.sin_port = htons(port);
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  return listener.is_valid() &&
         setsockopt(listener.get(), SOL_SOCKET, SO_REUSEADDR, &one,
                    sizeof(one)) == 0 &&
         bind(listener.get(), reinterpret_cast<const sockaddr*>(&address),
              sizeof(address)) == 0 &&
         listen(listener.get(), 1) == 0;
}

// Self c1-2050 r1 I1: the kernel behaviour the 127.0.0.1 probe
// (ProbeLoopbackAddress, PortOps::ProbeLoopback) rests on. A listener
// bound to 127.0.0.1 itself holds that address, alone or beside a
// listener on every interface (a runtime's forwarder for a container
// published there).
TEST(MagicanPortCheck, ALoopbackListenerHoldsTheLoopbackAddress) {
  base::ScopedFD listener;
  const uint16_t port = ListenOnIPv4(listener, INADDR_LOOPBACK);
  ASSERT_NE(port, 0);
  EXPECT_EQ(ProbeLoopbackAddress(port), PortProbe::kHeld);
  SystemPortOps ops;
  EXPECT_EQ(ops.ProbeLoopback(port), PortProbe::kHeld);

  base::ScopedFD wildcard;
  const uint16_t shared = ListenOnIPv4(wildcard, INADDR_ANY);
  ASSERT_NE(shared, 0);
  EXPECT_EQ(ProbeLoopbackAddress(shared), PortProbe::kFree);
  base::ScopedFD beside;
  ASSERT_TRUE(ListenOnLoopbackBeside(beside, shared))
      << "127.0.0.1 could not be bound beside 0.0.0.0";
  EXPECT_EQ(ProbeLoopbackAddress(shared), PortProbe::kHeld);
  EXPECT_EQ(ops.ProbeLoopback(shared), PortProbe::kHeld);
}

// A listener on 0.0.0.0 does not: the probe's 127.0.0.1 bind with
// SO_REUSEADDR looks only for that exact address. The pre-flight's probe
// still finds the port in use.
TEST(MagicanPortCheck, AWildcardListenerDoesNotHoldTheLoopbackAddress) {
  base::ScopedFD listener;
  const uint16_t port = ListenOnIPv4(listener, INADDR_ANY);
  ASSERT_NE(port, 0);
  EXPECT_EQ(ProbeLoopbackAddress(port), PortProbe::kFree);
  SystemPortOps ops;
  EXPECT_EQ(ops.ProbeLoopback(port), PortProbe::kFree);
  EXPECT_EQ(ProbeHostPort(port, PublishAddress::kLoopback), PortProbe::kHeld);
  // The probe's own bind leaves nothing behind.
  EXPECT_EQ(ProbeLoopbackAddress(port), PortProbe::kFree);
}

// Nor does a dual-stack listener on [::], whose IPv4 side is 0.0.0.0.
TEST(MagicanPortCheck, ADualStackListenerDoesNotHoldTheLoopbackAddress) {
  base::ScopedFD listener;
  const uint16_t port = ListenOnIPv6Any(listener, /*v6_only=*/false);
  ASSERT_NE(port, 0);
  EXPECT_EQ(ProbeLoopbackAddress(port), PortProbe::kFree);
  SystemPortOps ops;
  EXPECT_EQ(ops.ProbeLoopback(port), PortProbe::kFree);
  EXPECT_EQ(ProbeHostPort(port, PublishAddress::kLoopback), PortProbe::kHeld);
}

}  // namespace
}  // namespace magican::runtime
