// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_protocol.h"

#include <variant>

#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/json/json_reader.h"
#include "chrome/browser/magican/edge/edge_host.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::edge {
namespace {

constexpr char kInvoke[] = R"({
  "type":"invoke","body":{
    "session_id":"session","session_generation":3,"request_id":"id",
    "idempotency_key":"once","deadline_at_ms":1700000001000,"grant":{
      "grant_id":"grant","workspace_id":"workspace","device_id":"desktop",
      "execution_id":"execution","execution_epoch":1,"capability":"host.imessage",
      "capability_generation":2,"operation":"query","issued_at_ms":1700000000000,
      "expires_at_ms":1700000002000,"max_request_bytes":65536,
      "max_response_bytes":2097152},
    "capability":"host.imessage","operation":"query","payload":{}
  }})";

TEST(EdgeProtocolTest, BindsGrantToSessionDeviceWorkspaceAndManifest) {
  auto frame = DecodeServerMessage(kInvoke, 1700000000000);
  ASSERT_TRUE(frame);
  auto* invoke = std::get_if<Invocation>(&*frame);
  ASSERT_TRUE(invoke);
  EXPECT_EQ("once", invoke->idempotency_key);
  EXPECT_EQ(1700000001000, invoke->deadline_ms);
  EXPECT_EQ(1700000002000, invoke->grant_expires_at_ms);
  EXPECT_EQ("execution", invoke->execution_id);
  EXPECT_EQ(1u, invoke->execution_epoch);
  const Session session{"session", 3, 1000, 5000, 1};
  Capability messages{"host.imessage", 2, {"query"}, 65536, 2097152, 2};
  EXPECT_TRUE(CanDispatch(*invoke, session, "desktop", "workspace", messages));
  EXPECT_FALSE(CanDispatch(*invoke, session, "desktop", "other", messages));
  const auto epoch = invoke->execution_epoch;
  invoke->execution_epoch = 0;
  EXPECT_FALSE(CanDispatch(*invoke, session, "desktop", "workspace", messages));
  invoke->execution_epoch = epoch;
  ++messages.generation;
  EXPECT_FALSE(CanDispatch(*invoke, session, "desktop", "workspace", messages));
  EXPECT_FALSE(DecodeServerMessage(kInvoke, 1700000001000));
}

TEST(EdgeProtocolTest, ANewRequestIdCannotRepeatAnActiveOperation) {
  auto first = DecodeServerMessage(kInvoke, 1700000000000);
  auto retry = DecodeServerMessage(kInvoke, 1700000000000);
  ASSERT_TRUE(first);
  ASSERT_TRUE(retry);
  const auto& original = std::get<Invocation>(*first);
  auto& repeated = std::get<Invocation>(*retry);
  repeated.request_id = "new-request";
  EXPECT_TRUE(IsSameInFlightOperation(original, repeated));
  ++repeated.execution_epoch;
  EXPECT_FALSE(IsSameInFlightOperation(original, repeated));
  --repeated.execution_epoch;
  ++repeated.capability_generation;
  EXPECT_FALSE(IsSameInFlightOperation(original, repeated));
}

TEST(EdgeProtocolTest, HelloKeepsBrowserCapabilityOff) {
  const std::vector<Capability> capabilities = {
      {"browser.cdp", 2, {"command"}, 65536, 2097152, 1},
      {"browser.control", 2, {"command"}, 65536, 2097152, 1},
      {"host.imessage", 2, {"query"}, 65536, 2097152, 2}};
  const auto hello = base::JSONReader::ReadDict(
      EncodeHello("desktop", "workspace", "1", "instance", capabilities),
      base::JSON_PARSE_RFC);
  ASSERT_TRUE(hello);
  const auto* body = hello->FindDict("body");
  ASSERT_TRUE(body);
  const auto* manifest = body->FindList("capabilities");
  ASSERT_TRUE(manifest);
  ASSERT_EQ(1u, manifest->size());
  EXPECT_EQ("host.imessage",
            *(*manifest)[0].GetDict().FindString("capability"));
  EXPECT_EQ(2, (*manifest)[0].GetDict().FindInt("generation"));
}

TEST(EdgeProtocolTest, HeartbeatEncodesLargeTimestampAsAnInteger) {
  const Session session{"session", 3, 1000, 5000, 1};
  const std::string heartbeat = EncodeHeartbeat(session, 1700000000000);
  auto message = base::JSONReader::ReadDict(heartbeat, base::JSON_PARSE_RFC);
  ASSERT_TRUE(message);
  const auto* body = message->FindDict("body");
  ASSERT_TRUE(body);
  EXPECT_EQ(1700000000000.0, body->FindDouble("sent_at_ms"));
  EXPECT_EQ(std::string::npos, heartbeat.find("1700000000000.0"));
}

TEST(EdgeProtocolTest, DeadlineExpiryIsNonRetryable) {
  auto frame = DecodeServerMessage(kInvoke, 1700000000000);
  ASSERT_TRUE(frame);
  auto* invoke = std::get_if<Invocation>(&*frame);
  ASSERT_TRUE(invoke);
  auto result = base::JSONReader::ReadDict(
      EncodeResult(*invoke, std::nullopt, kDeadlineExceeded),
      base::JSON_PARSE_RFC);
  ASSERT_TRUE(result);
  const auto* body = result->FindDict("body");
  ASSERT_TRUE(body);
  const auto* status = body->FindString("status");
  ASSERT_TRUE(status);
  EXPECT_EQ("cancelled", *status);
  const auto* error = body->FindDict("error");
  ASSERT_TRUE(error);
  const auto* code = error->FindString("code");
  ASSERT_TRUE(code);
  EXPECT_EQ("deadline_exceeded", *code);
  EXPECT_EQ(false, error->FindBool("retryable"));
}

TEST(EdgeOwnershipTest, RequiresOperatorMarkerAndAnExclusiveLease) {
  base::ScopedTempDir root;
  ASSERT_TRUE(root.CreateUniqueTempDir());
  const auto run = root.GetPath().AppendASCII("run");
  ASSERT_TRUE(base::CreateDirectory(run));
  const auto marker = run.AppendASCII("edge-client.owner");
  auto unselected = AcquireEdgeOwnership(root.GetPath());
  EXPECT_FALSE(unselected.browser_selected);
  EXPECT_FALSE(unselected.lease.is_valid());
  EXPECT_FALSE(base::PathExists(marker));
  ASSERT_TRUE(base::WriteFile(marker, "browser\n"));
  ASSERT_TRUE(base::SetPosixFilePermissions(marker, 0600));
  auto first = AcquireEdgeOwnership(root.GetPath());
  ASSERT_TRUE(first.browser_selected);
  ASSERT_TRUE(first.lease.is_valid());
  auto busy = AcquireEdgeOwnership(root.GetPath());
  EXPECT_TRUE(busy.browser_selected);
  EXPECT_FALSE(busy.lease.is_valid());
  first.lease.reset();
  EXPECT_TRUE(AcquireEdgeOwnership(root.GetPath()).lease.is_valid());
}

}  // namespace
}  // namespace magican::edge
