// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/connect_route.h"

#include <string>
#include <string_view>
#include <utility>

#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "chrome/browser/magican/runtime/connect_route_env.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

constexpr char kConnectHost[] = "connect.example.test";
constexpr char kOldService[] = "http://localhost:3002";
constexpr char kRemoteService[] = "https://remote.example.test";

base::DictValue Rule(std::string_view host,
                     std::string_view path,
                     std::string_view service) {
  return base::DictValue().Set("hostname", host).Set("path", path).Set(
      "service", service);
}

base::ListValue Ingress() {
  return base::ListValue()
      .Append(Rule(kConnectHost, "^/host(/.*)?$", "http://localhost:3017"))
      .Append(Rule(kConnectHost, "^/health/?$", kOldService))
      .Append(Rule(kConnectHost, "^/api(/.*)?$", kOldService))
      .Append(Rule("other.example.test", "^/api(/.*)?$", kOldService))
      .Append(base::DictValue().Set("service", "http_status:404"));
}

TEST(ConnectRouteTest, OnlyRewritesTheTwoManagedRules) {
  auto ingress = Ingress();
  const auto before = ingress.Clone();
  for (std::string_view service : {"http://localhost:13002",
                                   "https://remote.example.test",
                                   "http://localhost:3002"}) {
    ASSERT_TRUE(ConfigureConnectIngress(ingress, kConnectHost, service, true));
    EXPECT_TRUE(ConfigureConnectIngress(ingress, kConnectHost, service, false));
    EXPECT_EQ(before[0], ingress[0]);
    EXPECT_EQ(before[3], ingress[3]);
    EXPECT_EQ(before[4], ingress[4]);
  }
}

TEST(ConnectRouteTest, FollowsTheInstalledGoogleCallback) {
  auto ingress = Ingress();
  ingress.Insert(ingress.begin() + 3,
                 base::Value(Rule(kConnectHost, "^/oauth/google/callback$",
                                  kOldService)));
  const auto before = ingress.Clone();
  ASSERT_TRUE(ConfigureConnectIngress(ingress, kConnectHost, kRemoteService,
                                      true));
  EXPECT_TRUE(ConfigureConnectIngress(ingress, kConnectHost, kRemoteService,
                                      false));
  EXPECT_EQ(before[0], ingress[0]);
  EXPECT_EQ(before[4], ingress[4]);
  EXPECT_EQ(before[5], ingress[5]);
  ingress[3].GetDict().Set("service", kOldService);
  EXPECT_FALSE(ConfigureConnectIngress(ingress, kConnectHost, kRemoteService,
                                       false));
}

TEST(ConnectRouteTest, ReadbackMustRetainAnInitiallyInstalledCallback) {
  auto initial = Ingress();
  initial.Insert(initial.begin() + 3,
                 base::Value(Rule(kConnectHost, "^/oauth/google/callback$",
                                  kOldService)));
  const bool require_google_callback =
      HasConnectGoogleCallback(initial, kConnectHost);
  ASSERT_TRUE(require_google_callback);

  auto without_callback = Ingress();
  ASSERT_TRUE(ConfigureConnectIngress(without_callback, kConnectHost,
                                      kRemoteService, true));
  EXPECT_FALSE(ConfigureConnectIngress(without_callback, kConnectHost,
                                       kRemoteService, false,
                                       require_google_callback));
  EXPECT_TRUE(ConfigureConnectIngress(without_callback, kConnectHost,
                                      kRemoteService, false,
                                      /*require_google_callback=*/false));
}

TEST(ConnectRouteTest, ShadowedGoogleCallbackRefusesBeforeRewrite) {
  auto ingress = Ingress();
  ingress.Insert(ingress.begin() + 3,
                 base::Value(Rule(kConnectHost, "^/oauth(/.*)?$", kOldService)));
  ingress.Insert(ingress.begin() + 4,
                 base::Value(Rule(kConnectHost, "^/oauth/google/callback$",
                                  kOldService)));
  const auto before = ingress.Clone();
  EXPECT_FALSE(ConfigureConnectIngress(ingress, kConnectHost, kRemoteService,
                                       true));
  EXPECT_EQ(before, ingress);
}

TEST(ConnectRouteTest, WrongGatewayAndDuplicateRulesRefuseBeforeRewrite) {
  auto wrong_gateway = Ingress();
  wrong_gateway[0].GetDict().Set("service", "http://localhost:1999");
  EXPECT_FALSE(ConfigureConnectIngress(wrong_gateway, kConnectHost,
                                       kRemoteService, true));
  auto duplicate = Ingress();
  duplicate.Append(duplicate[1].Clone());
  const auto before = duplicate.Clone();
  EXPECT_FALSE(ConfigureConnectIngress(duplicate, kConnectHost, kRemoteService,
                                       true));
  EXPECT_EQ(before, duplicate);
}

TEST(ConnectRouteTest, ShadowedRulesCannotBeRewrittenOrConfirmed) {
  const auto shadows =
      base::ListValue()
          .Append(base::DictValue()
                      .Set("hostname", kConnectHost)
                      .Set("service", kOldService))
          .Append(base::DictValue().Set("service", kOldService))
          .Append(Rule("*.example.test", "^/api/deep$", kOldService))
          .Append(Rule(kConnectHost, "^/(api|host)(/.*)?$", kOldService));
  for (const auto& shadow : shadows) {
    auto ingress = Ingress();
    ingress.Insert(ingress.begin(), shadow.Clone());
    const auto before = ingress.Clone();
    EXPECT_FALSE(ConfigureConnectIngress(ingress, kConnectHost,
                                         kRemoteService, true));
    EXPECT_FALSE(ConfigureConnectIngress(ingress, kConnectHost,
                                         kOldService, false));
    EXPECT_EQ(before, ingress);
  }
}

TEST(ConnectRouteTest, UnrelatedAndLaterRulesStayInPlace) {
  auto ingress = Ingress();
  ingress.Insert(ingress.begin(),
                 base::Value(Rule(kConnectHost, "^/webhook(/.*)?$",
                                  "http://localhost:3003")));
  ingress.Insert(ingress.begin(),
                 base::Value(Rule("*.another.test", "^/api(/.*)?$",
                                  "http://localhost:3004")));
  ingress.Insert(ingress.begin() + 3,
                 base::Value(Rule("*.example.test", "^/host(/.*)?$",
                                  "http://localhost:3018")));
  const auto before = ingress.Clone();
  ASSERT_TRUE(ConfigureConnectIngress(ingress, kConnectHost,
                                      kRemoteService, true));
  EXPECT_TRUE(ConfigureConnectIngress(ingress, kConnectHost,
                                      kRemoteService, false));
  for (size_t position : {0u, 1u, 2u, 3u, 6u, 7u}) {
    EXPECT_EQ(before[position], ingress[position]);
  }
}

TEST(ConnectRouteTest, RemoteOriginRefusesPublicLoopAndNonOriginInput) {
  EXPECT_EQ(GURL("https://remote.example.test:8443/"),
            ConnectRemoteOrigin("https://remote.example.test:8443", kConnectHost));
  for (std::string_view invalid : {"https://CoNnEcT.example.test.:8443",
                                   "http://remote.example.test",
                                   "https://remote.example.test/app",
                                   "https://user:pass@remote.example.test",
                                   "https://remote.example.test?q=1",
                                   "https://remote.example.test#x"}) {
    EXPECT_FALSE(ConnectRemoteOrigin(invalid, kConnectHost).is_valid());
  }
}

TEST(ConnectRouteTest, BothEnvEditsArePreparedAndChangedFilesArePreserved) {
  base::ScopedTempDir temp;
  ASSERT_TRUE(temp.CreateUniqueTempDir());
  const auto production = temp.GetPath().AppendASCII(".env");
  const auto development = temp.GetPath().AppendASCII(".env.development");
  constexpr char kOriginal[] = "OTHER_SETTING=keep\nMAGICIAN_CONNECT_BACKEND=local\n";
  constexpr char kConcurrent[] = "OTHER_SETTING=changed\n";
  ASSERT_TRUE(base::WriteFile(production, kOriginal));
  ASSERT_TRUE(base::WriteFile(development, kOriginal));
  auto pending = PrepareConnectRouteEnv(temp.GetPath(), "remote", kRemoteService);
  ASSERT_TRUE(pending.has_value());
  ASSERT_TRUE(base::WriteFile(development, kConcurrent));
  EXPECT_FALSE(std::move(pending).value().Run().has_value());
  std::string content;
  ASSERT_TRUE(base::ReadFileToString(production, &content));
  EXPECT_EQ(kOriginal, content);
  ASSERT_TRUE(base::ReadFileToString(development, &content));
  EXPECT_EQ(kConcurrent, content);

  pending = PrepareConnectRouteEnv(temp.GetPath(), "remote", kRemoteService);
  ASSERT_TRUE(pending.has_value());
  ASSERT_TRUE(std::move(pending).value().Run().has_value());
  for (const auto& path : {production, development}) {
    ASSERT_TRUE(base::ReadFileToString(path, &content));
    EXPECT_NE(std::string::npos, content.find("OTHER_SETTING="));
    EXPECT_NE(std::string::npos, content.find("MAGICIAN_CONNECT_BACKEND=remote"));
    EXPECT_NE(std::string::npos, content.find(kRemoteService));
  }
}

}  // namespace
}  // namespace magican::runtime
