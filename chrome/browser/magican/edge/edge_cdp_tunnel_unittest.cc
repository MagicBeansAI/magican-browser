// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_cdp_tunnel.h"

#include <optional>
#include <string>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/time/time.h"
#include "base/values.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::edge {
namespace {

base::Value Json(std::string_view json) {
  std::optional<base::Value> value = base::JSONReader::Read(json, base::JSON_PARSE_RFC);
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

TEST(MagicanEdgeCdpTunnelTest, OutboundTranslatesOnlyRoutingFields) {
  HandleTable lane;
  base::DictValue targets = JsonDict(R"({"targetInfos":[
      {"targetId":"T1","openerId":"T0","type":"page","title":"T1"}]})");
  TranslateResult("Target.getTargets", /*browser_level=*/true, targets, lane);
  const std::string target = lane.HandleFor("T1");
  const base::DictValue& info = targets.FindList("targetInfos")->front().GetDict();
  EXPECT_EQ(target, *info.FindString("targetId"));
  EXPECT_EQ(lane.HandleFor("T0"), *info.FindString("openerId"));
  // A title that happens to equal an ID is page data.
  EXPECT_EQ("T1", *info.FindString("title"));

  // A main frame's ID is its target's: the same handle. A child frame's ID
  // is not a target this lane knows, and stays.
  base::DictValue tree = JsonDict(R"({"frameTree":{"frame":{"id":"T1"},
      "childFrames":[{"frame":{"id":"F2","parentId":"T1"}}]}})");
  TranslateResult("Page.getFrameTree", /*browser_level=*/false, tree, lane);
  EXPECT_EQ(target, *tree.FindStringByDottedPath("frameTree.frame.id"));
  const base::DictValue& child =
      tree.FindListByDottedPath("frameTree.childFrames")->front().GetDict();
  EXPECT_EQ("F2", *child.FindStringByDottedPath("frame.id"));
  EXPECT_EQ(target, *child.FindStringByDottedPath("frame.parentId"));
}

// X3 r1 I4: page data is never routing data.
TEST(MagicanEdgeCdpTunnelTest, PageResultsAreNeverRewrittenNorLearned) {
  HandleTable lane;
  const std::string target = lane.HandleFor("T1");
  const size_t before = lane.size();
  base::Value reply = ShapeCommandReply(
      "Runtime.evaluate", /*browser_level=*/false,
      JsonDict(R"({"id":4,"sessionId":"S1","result":{"result":{
          "type":"object","value":{"targetId":"T1","sessionId":"S9",
          "openerId":"T7","list":["T1","T1"]}}}})"),
      lane);
  EXPECT_EQ(
      R"({"id":1,"result":{"result":{"type":"object","value":{"list":)"
      R"(["T1","T1"],"openerId":"T7","sessionId":"S9","targetId":"T1"}}}})",
      ToJson(reply));
  EXPECT_EQ(before, lane.size());
  // Many such records cannot evict the lane's real handles.
  for (size_t i = 0; i < 2 * HandleTable::kMaxHandles; ++i) {
    ShapeCommandReply("Runtime.callFunctionOn", /*browser_level=*/false,
                      JsonDict(base::StrCat(
                          {R"({"result":{"result":{"value":{"targetId":"X)",
                           base::NumberToString(i), R"("}}}})"})),
                      lane);
  }
  EXPECT_EQ("T1", lane.RealFor(target));
}

// X3 r2 I3: captureSnapshot's documents name their frame through the
// string table; the primary frame's ID is the target's and never leaves,
// even where page data shares that string.
TEST(MagicanEdgeCdpTunnelTest, DomSnapshotDisclosesNoTargetId) {
  HandleTable lane;
  const std::string handle = lane.HandleFor("T1");
  base::DictValue snapshot = JsonDict(R"({
      "documents":[{"documentURL":1,"frameId":0,"nodes":{"nodeValue":[2]}},
                   {"documentURL":1,"frameId":3}],
      "strings":["T1","https://a.test/","T1","F-CHILD"]})");
  TranslateResult("DOMSnapshot.captureSnapshot", /*browser_level=*/false,
                  snapshot, lane);
  const base::ListValue& strings = *snapshot.FindList("strings");
  EXPECT_EQ(handle, strings[0].GetString());
  EXPECT_EQ("https://a.test/", strings[1].GetString());
  EXPECT_EQ(handle, strings[2].GetString());
  // A child frame's ID is no target of this lane.
  EXPECT_EQ("F-CHILD", strings[3].GetString());
  EXPECT_EQ(0, snapshot.FindList("documents")->front().GetDict().FindInt(
                   "frameId"));
  EXPECT_EQ(std::string::npos,
            ToJson(base::Value(snapshot.Clone())).find("\"T1\""));

  base::DictValue legacy = JsonDict(
      R"({"domNodes":[{"nodeName":"T1","frameId":"T1"},{"frameId":"F2"}]})");
  TranslateResult("DOMSnapshot.getSnapshot", /*browser_level=*/false, legacy,
                  lane);
  EXPECT_EQ(handle, *legacy.FindList("domNodes")->front().GetDict().FindString(
                        "frameId"));
  EXPECT_EQ("F2", *(*legacy.FindList("domNodes"))[1].GetDict().FindString(
                      "frameId"));
}

TEST(MagicanEdgeCdpTunnelTest, InboundMapsOnlyRoutingFieldsToThisLane) {
  HandleTable lane;
  const std::string handle = lane.HandleFor("T1");
  HandleTable other;
  const std::string foreign = other.HandleFor("T9");

  base::DictValue close = base::DictValue().Set("targetId", handle);
  EXPECT_TRUE(TranslateParams("Target.closeTarget", true, close, lane));
  EXPECT_EQ("T1", *close.FindString("targetId"));
  base::DictValue foreign_close = base::DictValue().Set("targetId", foreign);
  EXPECT_FALSE(
      TranslateParams("Target.closeTarget", true, foreign_close, lane));
  base::DictValue real_close = base::DictValue().Set("targetId", "T1");
  EXPECT_FALSE(TranslateParams("Target.closeTarget", true, real_close, lane));

  base::DictValue navigate =
      base::DictValue().Set("url", handle).Set("frameId", handle);
  EXPECT_TRUE(TranslateParams("Page.navigate", false, navigate, lane));
  EXPECT_EQ("T1", *navigate.FindString("frameId"));
  EXPECT_EQ(handle, *navigate.FindString("url"));

  // A literal string equal to a handle is page data.
  base::DictValue evaluate = base::DictValue()
                                 .Set("expression", handle)
                                 .Set("frameId", handle)
                                 .Set("targetId", handle);
  EXPECT_TRUE(TranslateParams("Runtime.evaluate", false, evaluate, lane));
  EXPECT_EQ(handle, *evaluate.FindString("expression"));
  EXPECT_EQ(handle, *evaluate.FindString("frameId"));
  EXPECT_EQ(handle, *evaluate.FindString("targetId"));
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

// X3 r3 I2: a pinned ID is never forgotten for the cap; unpinned, it goes
// as before.
TEST(MagicanEdgeCdpTunnelTest, PinnedHandlesSurviveTheCap) {
  HandleTable lane;
  const std::string pinned = lane.HandleFor("T0");
  lane.Pin("T0");
  lane.Pin("T0");
  for (size_t i = 1; i <= HandleTable::kMaxHandles + 10; ++i) {
    lane.HandleFor("T" + base::NumberToString(i));
  }
  EXPECT_EQ("T0", lane.RealFor(pinned));
  EXPECT_EQ(HandleTable::kMaxHandles, lane.size());
  lane.Unpin("T0");
  lane.HandleFor("U1");
  EXPECT_EQ("T0", lane.RealFor(pinned));
  lane.Unpin("T0");
  lane.HandleFor("U2");
  EXPECT_FALSE(lane.RealFor(pinned));
  // Pinning an unknown ID does nothing.
  lane.Pin("never-seen");
  lane.Unpin("never-seen");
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
      "Target.createTarget", /*browser_level=*/true,
      JsonDict(R"({"id":42,"sessionId":"S1","result":{"targetId":"T1"}})"),
      lane);
  const base::DictValue& dict = result.GetDict();
  EXPECT_EQ(1, dict.FindInt("id"));
  EXPECT_FALSE(dict.Find("sessionId"));
  EXPECT_EQ(lane.HandleFor("T1"),
            *dict.FindStringByDottedPath("result.targetId"));

  base::Value error = ShapeCommandReply(
      "Page.crash", /*browser_level=*/false,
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
