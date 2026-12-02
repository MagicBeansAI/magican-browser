// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_cdp_tunnel.h"

#include <optional>
#include <string>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/time/time.h"
#include "base/values.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::edge {
namespace {

base::Value Json(std::string_view json) {
  std::optional<base::Value> value = base::JSONReader::Read(json);
  EXPECT_TRUE(value) << json;
  return value ? std::move(*value) : base::Value();
}

base::DictValue JsonDict(std::string_view json) {
  return Json(json).TakeDict();
}

std::string ToJson(const base::Value& value) {
  return base::WriteJson(value).value_or("");
}

TEST(MagicanEdgeCdpTunnelTest, HandlesAreStableOpaqueAndLaneLocal) {
  HandleTable lane;
  const std::string handle = lane.HandleFor("REAL-TARGET-1");
  EXPECT_TRUE(base::StartsWith(handle, "mh-")) << handle;
  EXPECT_EQ(std::string::npos, handle.find("REAL"));
  EXPECT_EQ(handle, lane.HandleFor("REAL-TARGET-1"));
  EXPECT_EQ("REAL-TARGET-1", lane.RealFor(handle));
  EXPECT_FALSE(lane.RealFor("REAL-TARGET-1"));

  HandleTable other;
  EXPECT_FALSE(other.RealFor(handle));
  EXPECT_NE(handle, other.HandleFor("REAL-TARGET-1"));
}

TEST(MagicanEdgeCdpTunnelTest, OutboundLearnsIdsAndRewritesEveryCopy) {
  HandleTable lane;
  base::Value reply = Json(R"({"targetInfo":{"targetId":"T1","openerId":"T0"},
      "sessionId":"S1","frameTree":{"frame":{"id":"T1","parentId":"X"}},
      "text":"T1 is a prefix, not the whole string"})");
  lane.ToHandles(reply);
  const std::string json = ToJson(reply);
  EXPECT_EQ(std::string::npos, json.find("\"T1\"")) << json;
  EXPECT_EQ(std::string::npos, json.find("\"T0\"")) << json;
  EXPECT_EQ(std::string::npos, json.find("\"S1\"")) << json;
  const std::string target =
      *reply.GetDict().FindStringByDottedPath("targetInfo.targetId");
  // The main frame's id is the target id: the same handle.
  EXPECT_EQ(target,
            *reply.GetDict().FindStringByDottedPath("frameTree.frame.id"));
  EXPECT_EQ("X",
            *reply.GetDict().FindStringByDottedPath("frameTree.frame.parentId"));
  EXPECT_EQ("T1 is a prefix, not the whole string",
            *reply.GetDict().FindString("text"));
}

TEST(MagicanEdgeCdpTunnelTest, InboundMapsOnlyThisLanesHandles) {
  HandleTable lane;
  const std::string handle = lane.HandleFor("T1");
  HandleTable other;
  const std::string foreign = other.HandleFor("T9");
  base::Value params(base::DictValue()
                         .Set("targetId", handle)
                         .Set("frameId", handle)
                         .Set("foreign", foreign)
                         .Set("expression", "document.title"));
  lane.ToReal(params);
  EXPECT_EQ("T1", *params.GetDict().FindString("targetId"));
  EXPECT_EQ("T1", *params.GetDict().FindString("frameId"));
  EXPECT_EQ(foreign, *params.GetDict().FindString("foreign"));
  EXPECT_EQ("document.title", *params.GetDict().FindString("expression"));
}

TEST(MagicanEdgeCdpTunnelTest, OldestHandleGoesPastTheCap) {
  HandleTable lane;
  const std::string first = lane.HandleFor("T0");
  for (size_t i = 1; i <= HandleTable::kMaxHandles; ++i) {
    lane.HandleFor("T" + base::NumberToString(i));
  }
  EXPECT_EQ(HandleTable::kMaxHandles, lane.size());
  EXPECT_FALSE(lane.RealFor(first));
}

TEST(MagicanEdgeCdpTunnelTest, ParsesTheLegacyCommandPayload) {
  auto browser = ParseTunnelCommand(
      Json(R"({"target":"browser","method":"Target.getTargets"})"));
  ASSERT_TRUE(browser.has_value());
  EXPECT_FALSE(browser->page);
  EXPECT_EQ("Target.getTargets", browser->method);
  EXPECT_TRUE(browser->params.empty());

  auto page = ParseTunnelCommand(Json(
      R"({"target":"page","target_id":" mh-1 ","method":"Runtime.evaluate",
          "params":{"expression":"1"}})"));
  ASSERT_TRUE(page.has_value());
  EXPECT_TRUE(page->page);
  EXPECT_EQ("mh-1", page->target);
  EXPECT_EQ("1", *page->params.FindString("expression"));

  auto null_target = ParseTunnelCommand(Json(
      R"({"target":"browser","target_id":null,"method":"Browser.getVersion"})"));
  EXPECT_TRUE(null_target.has_value());
}

TEST(MagicanEdgeCdpTunnelTest, RefusesWhatTheLegacyDispatcherRefused) {
  struct Case {
    const char* payload;
    std::string_view error;
  } cases[] = {
      {R"([])", "invalid_browser_payload"},
      {R"({"target":"browser","method":"A.b","extra":1})",
       "invalid_browser_payload"},
      {R"({"method":"A.b"})", "invalid_browser_payload"},
      {R"({"target":"browser"})", "invalid_browser_payload"},
      {R"({"target":"page","target_id":7,"method":"A.b"})",
       "invalid_browser_payload"},
      {R"({"target":"browser","method":"A.b","params":null})",
       "invalid_browser_params"},
      {R"({"target":"browser","method":"A.b","params":[]})",
       "invalid_browser_params"},
      {R"({"target":"browser","method":"A b"})", "invalid_browser_method"},
      {R"({"target":"browser","method":""})", "invalid_browser_method"},
      {R"({"target":"tab","method":"A.b"})", "invalid_browser_target"},
      {R"({"target":"page","method":"A.b"})", "browser_target_required"},
      {R"({"target":"page","target_id":"  ","method":"A.b"})",
       "browser_target_required"},
      {R"({"target":"page","target_id":"a/b","method":"A.b"})",
       "invalid_browser_target"},
  };
  for (const Case& test : cases) {
    auto parsed = ParseTunnelCommand(Json(test.payload));
    ASSERT_FALSE(parsed.has_value()) << test.payload;
    EXPECT_EQ(test.error, parsed.error()) << test.payload;
  }
}

TEST(MagicanEdgeCdpTunnelTest, ShapesTheCommandReply) {
  HandleTable lane;
  base::Value result = ShapeCommandReply(
      JsonDict(R"({"id":42,"sessionId":"S1","result":{"targetId":"T1"}})"),
      lane);
  const base::DictValue& dict = result.GetDict();
  EXPECT_EQ(1, dict.FindInt("id"));
  EXPECT_FALSE(dict.Find("sessionId"));
  EXPECT_EQ(lane.HandleFor("T1"),
            *dict.FindStringByDottedPath("result.targetId"));

  base::Value error = ShapeCommandReply(
      JsonDict(R"({"id":3,"error":{"code":-32601,"message":"method not )"
               R"(allowed: Page.crash"}})"),
      lane);
  EXPECT_EQ(-32601, error.GetDict().FindIntByDottedPath("error.code"));
  EXPECT_FALSE(error.GetDict().Find("result"));

  EXPECT_EQ(R"({"error":{"code":-32000,"message":"invalid targetId"},"id":1})",
            ToJson(UnknownTargetReply()));
}

TEST(MagicanEdgeCdpTunnelTest, ShapesTargetsAsTheLegacyList) {
  HandleTable lane;
  std::optional<base::Value> targets = ShapeTargets(
      JsonDict(R"({"id":1,"result":{"targetInfos":[
        {"targetId":"T1","type":"page","title":"Docs","url":"https://a.test/",
         "attached":false,"canAccessOpener":false,"browserContextId":"default"},
        {"targetId":"T2","type":"page","title":"","url":"chrome://x",
         "attachable":false}]}})"),
      lane);
  ASSERT_TRUE(targets && targets->is_list());
  ASSERT_EQ(2u, targets->GetList().size());
  const base::DictValue& first = targets->GetList()[0].GetDict();
  EXPECT_EQ(lane.HandleFor("T1"), *first.FindString("id"));
  EXPECT_EQ("https://a.test/", *first.FindString("url"));
  EXPECT_FALSE(first.Find("webSocketDebuggerUrl"));
  EXPECT_FALSE(first.Find("browserContextId"));
  EXPECT_EQ(false, targets->GetList()[1].GetDict().FindBool("attachable"));
  EXPECT_EQ(std::string::npos, ToJson(*targets).find("\"T1\""));

  EXPECT_FALSE(ShapeTargets(
      JsonDict(R"({"id":1,"error":{"code":-32000,"message":"x"}})"), lane));
}

TEST(MagicanEdgeCdpTunnelTest, ShapesTheVersion) {
  std::optional<base::Value> version = ShapeVersion(
      JsonDict(R"({"id":1,"result":{"product":"Chrome/magicutor-bridge",
        "protocolVersion":"1.3","userAgent":"magicutor-cdp-proxy",
        "revision":"","jsVersion":""}})"));
  ASSERT_TRUE(version);
  EXPECT_EQ(
      R"({"Browser":"Chrome/magicutor-bridge","Protocol-Version":"1.3",)"
      R"("User-Agent":"magicutor-cdp-proxy"})",
      ToJson(*version));
  EXPECT_FALSE(ShapeVersion(JsonDict(R"({"id":1,"error":{}})")));
}

TEST(MagicanEdgeCdpTunnelTest, RateWindowBoundsEachWindow) {
  RateWindow rate(3, base::Seconds(1));
  const base::TimeTicks start = base::TimeTicks() + base::Seconds(10);
  EXPECT_TRUE(rate.Admit(start));
  EXPECT_TRUE(rate.Admit(start + base::Milliseconds(100)));
  EXPECT_TRUE(rate.Admit(start + base::Milliseconds(200)));
  EXPECT_FALSE(rate.Admit(start + base::Milliseconds(900)));
  EXPECT_TRUE(rate.Admit(start + base::Milliseconds(1000)));
  EXPECT_FALSE(rate.Admit(start + base::Milliseconds(1050)));
}

TEST(MagicanEdgeCdpTunnelTest, ReplayMatchesKeyOperationAndPayload) {
  ReplayCache cache;
  cache.Store("k1", "command", R"({"a":1})", base::Value("done"));
  EXPECT_EQ(base::Value("done"), cache.Find("k1", "command", R"({"a":1})"));
  EXPECT_FALSE(cache.Find("k1", "command", R"({"a":2})"));
  EXPECT_FALSE(cache.Find("k1", "targets", R"({"a":1})"));
  EXPECT_FALSE(cache.Find("k2", "command", R"({"a":1})"));

  // No key, or too large: not kept.
  cache.Store("", "command", "{}", base::Value("x"));
  EXPECT_FALSE(cache.Find("", "command", "{}"));
  cache.Store("big", "command", "{}",
              base::Value(std::string(ReplayCache::kMaxEntryBytes, 'x')));
  EXPECT_FALSE(cache.Find("big", "command", "{}"));

  for (size_t i = 0; i < ReplayCache::kMaxEntries; ++i) {
    cache.Store("n" + base::NumberToString(i), "command", "{}",
                base::Value(1));
  }
  EXPECT_FALSE(cache.Find("k1", "command", R"({"a":1})"));
  EXPECT_TRUE(cache.Find("n0", "command", "{}"));
}

}  // namespace
}  // namespace magican::edge
