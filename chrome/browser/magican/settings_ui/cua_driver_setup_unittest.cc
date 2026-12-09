// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings_ui/cua_driver_setup.h"

#include <optional>
#include <string>
#include <utility>

#include "base/files/file_path.h"
#include "base/memory/ref_counted.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "base/uuid.h"
#include "chrome/browser/magican/credential/credential_request.h"
#include "chrome/browser/magican/edge/selected_engine.h"
#include "chrome/browser/magican/startup/startup_custody.h"
#include "chrome/common/magican_ui_origin.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican::settings_ui {
namespace {

class SessionTransport : public credential::FetchTransport {
 public:
  base::expected<credential::InboundHttp, std::string> Send(
      const credential::OutboundHttp& request) override {
    ++calls;
    EXPECT_EQ(request.method, "GET");
    EXPECT_EQ(request.url,
              "http://127.0.0.1:3002/api/magician/v2/auth/session");
    EXPECT_TRUE(request.headers.size() == 1 &&
                request.headers.front().first == "authorization" &&
                request.headers.front().second ==
                    "Bearer mag_" + std::string(43, 'A'));
    return credential::InboundHttp{
        .status = 200,
        .headers = {},
        .body = R"({"principal":"owner","workspace":"default"})"};
  }

  int calls = 0;
};

TEST(CuaDriverSetupTest, UsesHealthyPackagedHttpSessionWithoutLegacyKeychain) {
  const GURL engine(chrome::kMagicianEngineOrigin);
  const auto owner = startup::MakeCustodyOwner(base::FilePath("/test/profile"));
  auto revision =
      base::MakeRefCounted<startup::CustodyRevision>(std::in_place, 1u);
  const startup::CustodyTicket ticket{revision, 1u, nullptr};
  std::optional<edge::SelectedEngineRoute> route =
      edge::SelectedEngineRoute{engine, 17u};
  auto read_route = [&] { return route; };
  auto record = base::Uuid::GenerateRandomV4();
  bool route_changes_during_read = false;
  auto read_custody = [&](const startup::CustodyOwner& actual_owner,
                          const GURL& actual_engine)
      -> base::expected<startup::CustodySession, startup::CustodyResult> {
    EXPECT_EQ(actual_owner.path, owner.path);
    EXPECT_EQ(actual_owner.stable_id, owner.stable_id);
    EXPECT_EQ(actual_engine, engine);
    if (route_changes_during_read) {
      route->revision++;
    }
    return startup::CustodySession(engine, record,
                                   base::Time::Now() + base::Hours(1),
                                   "mag_" + std::string(43, 'A'));
  };
  const auto active = ReadPackagedCuaDriverSession(owner, ticket, engine,
                                                   read_route, read_custody);
  ASSERT_TRUE(active);
  SessionTransport transport;
  const auto scope = startup::VerifyCustodySession(active->custody, transport);
  EXPECT_EQ(scope, (startup::Scope{"owner", "default"}));
  EXPECT_EQ(transport.calls, 1);

  route->revision++;
  auto moved = ReadPackagedCuaDriverSession(owner, ticket, engine, read_route,
                                            read_custody);
  ASSERT_TRUE(moved);
  EXPECT_FALSE(active->Matches(*moved));
  route->revision--;
  record = base::Uuid::GenerateRandomV4();
  auto replaced = ReadPackagedCuaDriverSession(owner, ticket, engine,
                                               read_route, read_custody);
  ASSERT_TRUE(replaced);
  EXPECT_FALSE(active->Matches(*replaced));

  route_changes_during_read = true;
  EXPECT_FALSE(ReadPackagedCuaDriverSession(owner, ticket, engine, read_route,
                                            read_custody));
  route_changes_during_read = false;

  revision->data.store(2u);
  EXPECT_FALSE(ReadPackagedCuaDriverSession(owner, ticket, engine, read_route,
                                            read_custody));
}

TEST(CuaDriverSetupTest, PackagedAdmissionExcludesOtherLoopbackAndLegacyHttps) {
  EXPECT_TRUE(IsPackagedCuaDriverEngine(GURL(chrome::kMagicianEngineOrigin)));
  for (const char* origin : {"http://127.0.0.1:3003", "http://localhost:3002",
                             "https://127.0.0.1:3002", "https://example.com"}) {
    EXPECT_FALSE(IsPackagedCuaDriverEngine(GURL(origin)));
  }
}

}  // namespace
}  // namespace magican::settings_ui
