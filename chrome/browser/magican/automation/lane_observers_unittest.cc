// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/lane_observers.h"

#include <optional>
#include <string>
#include <vector>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/time/time.h"
#include "base/values.h"
#include "testing/gtest/include/gtest/gtest.h"

// Contract v1 §9 (plans/work/out/contract-browser-sock-v1.md).
namespace magican::automation {
namespace {

LaneCommand Fill(const std::string& method, const std::string& params_json) {
  std::optional<base::DictValue> params =
      base::JSONReader::ReadDict(params_json, base::JSON_PARSE_RFC);
  EXPECT_TRUE(params) << params_json;
  LaneCommand command;
  command.method = method;
  if (params) {
    FillCommandDetails(*params, command);
  }
  return command;
}

TEST(MagicanLaneObserversTest, PointFromTopLevelXY) {
  LaneCommand command = Fill("Input.dispatchMouseEvent",
                             R"({"type":"mousePressed","x":10,"y":20.5})");
  ASSERT_TRUE(command.point);
  EXPECT_EQ(gfx::PointF(10, 20.5f), *command.point);
  EXPECT_FALSE(command.rect);
  EXPECT_FALSE(command.navigate_url);
}

TEST(MagicanLaneObserversTest, PointerAndKeyDisplayCategories) {
  EXPECT_EQ(LanePointerEvent::kMove,
            Fill("Input.dispatchMouseEvent", R"({"type":"mouseMoved"})")
                .pointer_event);
  EXPECT_EQ(
      LanePointerEvent::kDrag,
      Fill("Input.dispatchMouseEvent", R"({"type":"mouseMoved","buttons":1})")
          .pointer_event);
  EXPECT_EQ(LanePointerEvent::kRelease,
            Fill("Input.dispatchMouseEvent", R"({"type":"mouseReleased"})")
                .pointer_event);
  EXPECT_EQ(LanePointerEvent::kWheel,
            Fill("Input.dispatchMouseEvent", R"({"type":"mouseWheel"})")
                .pointer_event);
  EXPECT_FALSE(
      Fill("Input.dispatchMouseEvent", R"({"type":"other"})").pointer_event);
  EXPECT_TRUE(
      Fill("Input.dispatchKeyEvent", R"({"type":"keyUp"})").key_release);
  EXPECT_FALSE(Fill("Input.insertText", R"({"type":"keyUp"})").key_release);
}

TEST(MagicanLaneObserversTest, PointNeedsBothCoordinates) {
  EXPECT_FALSE(Fill("Input.dispatchMouseEvent", R"({"x":10})").point);
  EXPECT_FALSE(Fill("Input.dispatchMouseEvent", R"({"x":"10","y":2})").point);
  // Beyond float's range.
  EXPECT_FALSE(Fill("Input.dispatchMouseEvent", R"({"x":1e300,"y":2})").point);
}

TEST(MagicanLaneObserversTest, GeometryFitsFloatStorage) {
  EXPECT_FALSE(Fill("Input.dispatchMouseEvent", R"({"x":1e100,"y":2})").point);
  EXPECT_FALSE(Fill("Page.captureScreenshot",
                    R"({"clip":{"x":1,"y":2,"width":3,"height":1e100}})")
                   .rect);
}

TEST(MagicanLaneObserversTest, RectFromClipOrRect) {
  LaneCommand clip = Fill("Page.captureScreenshot",
                          R"({"clip":{"x":1,"y":2,"width":3,"height":4,)"
                          R"("scale":1}})");
  ASSERT_TRUE(clip.rect);
  EXPECT_EQ(gfx::RectF(1, 2, 3, 4), *clip.rect);

  LaneCommand rect = Fill("DOM.scrollIntoViewIfNeeded",
                          R"({"rect":{"x":5,"y":6,"width":7,"height":8}})");
  ASSERT_TRUE(rect.rect);
  EXPECT_EQ(gfx::RectF(5, 6, 7, 8), *rect.rect);

  EXPECT_FALSE(
      Fill("Page.captureScreenshot", R"({"clip":{"x":1,"y":2,"width":3}})")
          .rect);
}

TEST(MagicanLaneObserversTest, NavigateUrlOnlyForPageNavigate) {
  EXPECT_EQ("https://a.example/",
            Fill("Page.navigate", R"({"url":"https://a.example/"})")
                .navigate_url.value_or(""));
  EXPECT_FALSE(Fill("Target.createTarget", R"({"url":"https://a.example/"})")
                   .navigate_url);
}

class StatusLog : public LaneStatusObserver {
 public:
  void OnLaneStatusChanged(const LaneStatus& status) override {
    seen.push_back(status.execution_id);
  }
  void OnLaneStatusCleared(const std::string& lane) override {
    seen.push_back("cleared " + lane);
  }

  std::vector<std::string> seen;
};

TEST(MagicanLaneObserversTest, PendingItemObserverHearsOnlyShownChanges) {
  LaneObservers observers;
  int heard = 0;
  auto subscription = observers.AddPendingItemObserver(
      base::BindRepeating([](int* count) { ++*count; }, &heard));
  auto status = [](LaneRunStatus run, std::optional<std::string> item) {
    LaneStatus s;
    s.lane = "a";
    s.execution_id = "e1";
    s.status = run;
    s.pending_item_id = std::move(item);
    return s;
  };
  // No item, or an item the run is not waiting on, is nothing to show.
  observers.SetStatus(status(LaneRunStatus::kRunning, std::nullopt));
  observers.SetStatus(status(LaneRunStatus::kRunning, "item-1"));
  EXPECT_EQ(heard, 0);
  // A paused escalation carries the engine's current id and is shown too.
  observers.SetStatus(status(LaneRunStatus::kPaused, "item-p"));
  EXPECT_EQ(heard, 1);
  EXPECT_EQ(LaneObservers::ShownPendingItem(observers.GetStatus("a")),
            std::optional<std::string>("item-p"));
  observers.ClearStatus("a");
  EXPECT_EQ(heard, 2);
  heard = 0;
  // Waiting with an item appears, a new item replaces it, the same one is quiet.
  observers.SetStatus(status(LaneRunStatus::kWaitingUser, "item-1"));
  EXPECT_EQ(heard, 1);
  observers.SetStatus(status(LaneRunStatus::kWaitingUser, "item-1"));
  EXPECT_EQ(heard, 1);
  observers.SetStatus(status(LaneRunStatus::kWaitingUser, "item-2"));
  EXPECT_EQ(heard, 2);
  // Clearing the status removes the shown item.
  observers.ClearStatus("a");
  EXPECT_EQ(heard, 3);
  observers.ClearStatus("a");
  EXPECT_EQ(heard, 3);
  // A dropped subscription stops hearing.
  subscription = {};
  observers.SetStatus(status(LaneRunStatus::kWaitingUser, "item-3"));
  EXPECT_EQ(heard, 3);
}

TEST(MagicanLaneObserversTest, NewExecutionReplacesStatus) {
  LaneObservers observers;
  StatusLog log;
  observers.AddStatusObserver(&log);
  LaneStatus first;
  first.lane = "a";
  first.execution_id = "e1";
  first.status = LaneRunStatus::kPaused;
  observers.SetStatus(first);
  LaneStatus second;
  second.lane = "a";
  second.execution_id = "e2";
  observers.SetStatus(second);
  ASSERT_TRUE(observers.GetStatus("a"));
  EXPECT_EQ("e2", observers.GetStatus("a")->execution_id);
  EXPECT_EQ(LaneRunStatus::kRunning, observers.GetStatus("a")->status);
  observers.ClearStatus("a");
  observers.ClearStatus("a");
  EXPECT_EQ(std::vector<std::string>({"e1", "e2", "cleared a"}), log.seen);
  observers.RemoveStatusObserver(&log);
}

// Contract v1 §5.2.
TEST(MagicanLaneObserversTest, ExecutionControlParams) {
  base::DictValue params = ExecutionControlParams(
      "r-1", "thread-1", "e1", ExecutionControlAction::kKeepTrying);
  EXPECT_EQ("r-1", *params.FindString("requestId"));
  EXPECT_EQ("thread-1", *params.FindString("lane"));
  EXPECT_EQ("e1", *params.FindString("executionId"));
  EXPECT_EQ("keep_trying", *params.FindString("action"));
  EXPECT_EQ(4u, params.size());
  EXPECT_FALSE(ExecutionControlParams("r-2", "thread-1", "e1",
                                     ExecutionControlAction::kResume)
                   .contains("humanWheelHandoff"));
  EXPECT_FALSE(ExecutionControlParams("r-3", "thread-1", "e1",
                                     ExecutionControlAction::kPause, true)
                   .contains("humanWheelHandoff"));
  EXPECT_EQ(ExecutionControlParams("r-4", "thread-1", "e1",
                                  ExecutionControlAction::kResume, true)
                .FindBool("humanWheelHandoff"),
            true);
  EXPECT_EQ("stop", ExecutionControlActionName(ExecutionControlAction::kStop));
  EXPECT_EQ("cancel",
            ExecutionControlActionName(ExecutionControlAction::kCancel));
  EXPECT_EQ("resume",
            ExecutionControlActionName(ExecutionControlAction::kResume));
  EXPECT_EQ("done", ExecutionControlActionName(ExecutionControlAction::kDone));
  EXPECT_EQ(ExecutionControlAction::kKeepTrying,
            ParseExecutionControlAction("keep_trying"));
  EXPECT_EQ(ExecutionControlAction::kStop, ParseExecutionControlAction("stop"));
  EXPECT_FALSE(ParseExecutionControlAction("Stop"));
  EXPECT_FALSE(ParseExecutionControlAction("keep-trying"));
  EXPECT_FALSE(ParseExecutionControlAction(""));
}

TEST(MagicanLaneObserversTest, StatusNames) {
  EXPECT_EQ(LaneRunStatus::kRunning, ParseLaneRunStatus("running"));
  EXPECT_EQ(LaneRunStatus::kWaitingUser, ParseLaneRunStatus("waiting_user"));
  EXPECT_EQ(LaneRunStatus::kPaused, ParseLaneRunStatus("paused"));
  EXPECT_EQ(LaneRunStatus::kWaitingChildren,
            ParseLaneRunStatus("waiting_children"));
  EXPECT_EQ(LaneRunStatus::kSucceeded, ParseLaneRunStatus("succeeded"));
  EXPECT_EQ(LaneRunStatus::kFailed, ParseLaneRunStatus("failed"));
  // Magician normalises; the browser takes only the six names.
  EXPECT_FALSE(ParseLaneRunStatus("cancelled"));
  EXPECT_FALSE(ParseLaneRunStatus("Running"));
  EXPECT_FALSE(ParseLaneRunStatus(""));
}

// Contract v1 §4.8, §9.2a.
class RecordingSink : public LaneTraceSink {
 public:
  void SendTraceFrame(std::string_view method,
                      base::DictValue params) override {
    frames.emplace_back(method);
  }
  void EndTrace(const std::string& lane, bool end_marker) override {
    ends.push_back(end_marker ? "end " + lane : "gap " + lane);
  }

  std::vector<std::string> frames;
  std::vector<std::string> ends;
};

TEST(MagicanLaneObserversTest, TraceFramesReachTheLanesSink) {
  LaneObservers observers;
  RecordingSink sink;
  observers.SendTraceFrame("a", "Magican.traceGap", base::DictValue());
  observers.SetTraceSink("a", &sink);
  EXPECT_TRUE(observers.IsObserved("a"));
  observers.SendTraceFrame("a", "Magican.traceEvent", base::DictValue());
  observers.SendTraceFrame("b", "Magican.traceEvent", base::DictValue());
  EXPECT_EQ(std::vector<std::string>({"Magican.traceEvent"}), sink.frames);

  observers.EndTrace("a", /*end_marker=*/true);
  observers.EndTrace("a", /*end_marker=*/true);  // Already ended.
  EXPECT_EQ(std::vector<std::string>({"end a"}), sink.ends);
  EXPECT_FALSE(observers.IsObserved("a"));
}

TEST(MagicanLaneObserversTest, ANewSinkReplacesTheOld) {
  LaneObservers observers;
  RecordingSink first;
  RecordingSink second;
  observers.SetTraceSink("a", &first);
  observers.SetTraceSink("a", &second);
  EXPECT_EQ(std::vector<std::string>({"gap a"}), first.ends);
  observers.SendTraceFrame("a", "Magican.traceEvent", base::DictValue());
  EXPECT_TRUE(first.frames.empty());
  EXPECT_EQ(1u, second.frames.size());

  observers.RemoveTraceSink(&second);
  EXPECT_FALSE(observers.IsObserved("a"));
  EXPECT_TRUE(second.ends.empty());
}

TEST(MagicanLaneObserversTest, IdsAreUnique) {
  LaneObservers observers;
  EXPECT_NE(observers.NextCommandId(), observers.NextCommandId());
  EXPECT_NE(observers.NextGeneration(), observers.NextGeneration());
  EXPECT_GT(observers.NextGeneration(), 0);
}

TEST(MagicanLaneObserversTest, BodyDeadlineClearsSourceBeforeEndingTrace) {
  base::test::SingleThreadTaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  LaneObservers observers;
  RecordingSink sink;
  observers.SetTraceSink("a", &sink);
  const uint64_t epoch = observers.BeginTraceBody("a");
  ASSERT_NE(0u, epoch);
  int cleared = 0;
  auto subscription = observers.RegisterTraceStoppedCallback(
      base::BindLambdaForTesting([&](const std::string& lane) {
        EXPECT_EQ("a", lane);
        EXPECT_FALSE(observers.IsObserved(lane));
        EXPECT_TRUE(sink.ends.empty());
        ++cleared;
      }));
  observers.EndTrace("a", /*end_marker=*/true);
  EXPECT_TRUE(sink.ends.empty());
  task_environment.FastForwardBy(base::Milliseconds(600));
  EXPECT_EQ(1, cleared);
  EXPECT_EQ(std::vector<std::string>({"end a"}), sink.ends);
  observers.CompleteTraceBody("a", epoch);
  EXPECT_EQ(1, cleared);
}

}  // namespace
}  // namespace magican::automation
