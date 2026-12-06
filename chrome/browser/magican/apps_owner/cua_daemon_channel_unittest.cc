// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/cua_daemon_channel.h"

#include <sys/socket.h>

#include <cerrno>
#include <string_view>
#include <utility>

#include "base/json/json_writer.h"
#include "base/posix/eintr_wrapper.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::apps_owner {
namespace {

TEST(CuaDaemonChannelTest, RequiresCompatibleMetadataAndFenceBeforeCall) {
  constexpr int kPeerPid = 42;
  constexpr std::string_view kMetadataRequest = "{\"method\":\"metadata\"}\n";
  auto metadata = base::DictValue()
                      .Set("driver_version", "1.0.0")
                      .Set("contract_version", "0.8.0")
                      .Set("tools_list_schema_version", "1")
                      .Set("capability_version", "1")
                      .Set("mcp_protocol_version", "2025-06-18")
                      .Set("pid", kPeerPid)
                      .Set("embedded", false);
  for (const std::string_view field :
       {"contract_version", "tools_list_schema_version", "capability_version",
        "mcp_protocol_version", "pid", "embedded", ""}) {
    SCOPED_TRACE(field);
    auto reported = metadata.Clone();
    if (field == "pid") {
      reported.Set(field, kPeerPid + 1);
    } else if (field == "embedded") {
      reported.Set(field, true);
    } else if (!field.empty()) {
      reported.Set(field, "incompatible");
    }
    auto response = base::WriteJson(base::DictValue()
                                        .Set("ok", true)
                                        .Set("result", std::move(reported)));
    ASSERT_TRUE(response);
    response->push_back('\n');

    int fds[2];
    ASSERT_EQ(0, socketpair(AF_UNIX, SOCK_STREAM, 0, fds));
    base::ScopedFD client(fds[0]);
    base::ScopedFD daemon(fds[1]);
    ASSERT_EQ(static_cast<ssize_t>(response->size()),
              HANDLE_EINTR(send(daemon.get(), response->data(), response->size(),
                                0)));

    bool fence_attempted = false;
    const auto result = ExchangeCompatibleCuaCall(
        client.get(), kPeerPid, base::TimeTicks::Now() + base::Seconds(1),
        [&] {
          fence_attempted = true;
          return false;
        },
        base::DictValue().Set("method", "call").Set("name", "click"), 4096,
        base::Seconds(1), -1);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(field.empty() ? CuaCallFailure::kFenceUnavailable
                            : CuaCallFailure::kIncompatibleDaemon,
              result.error());
    EXPECT_EQ(field.empty(), fence_attempted);

    char request[128];
    const ssize_t received = HANDLE_EINTR(
        recv(daemon.get(), request, kMetadataRequest.size(),
             MSG_DONTWAIT | MSG_WAITALL));
    ASSERT_EQ(static_cast<ssize_t>(kMetadataRequest.size()), received);
    EXPECT_EQ(kMetadataRequest, std::string_view(request, received));
    EXPECT_EQ(-1, HANDLE_EINTR(recv(daemon.get(), request, sizeof(request),
                                  MSG_DONTWAIT)));
    EXPECT_TRUE(errno == EAGAIN || errno == EWOULDBLOCK);
  }
}

}  // namespace
}  // namespace magican::apps_owner
