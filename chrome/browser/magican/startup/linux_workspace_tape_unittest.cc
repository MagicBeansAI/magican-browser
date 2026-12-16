// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/linux_workspace_tape.h"

#include "base/json/json_reader.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::startup {
namespace {

using credential::InboundHttp;

TEST(LinuxWorkspaceTapeTest, PageIssuesOnlyTheExactRunCursorAndFrame) {
  LinuxWorkspaceTape tape("task_one", "run_one");
  EXPECT_TRUE(tape.FramePath("shot_one", "child_one").empty());
  constexpr char cursor[] =
      R"({"run_id":"run_one","execution_id":"child_one","observation_id":"shot_one"})";
  EXPECT_TRUE(tape.PagePath(cursor).empty());
  EXPECT_EQ(tape.PagePath(""),
            "/api/magician/v3/tasks/task_one/executions/run_one/tape");

  InboundHttp page{.status = 200, .body = R"({
    "execution_id": "another_run",
    "observations": [
      {"execution_id":"child_one","observation_id":"shot_one","captured_at":1,"has_tape_preview":true}
    ],
    "next_before": null
  })"};
  EXPECT_TRUE(tape.Page(page).empty());
  EXPECT_TRUE(tape.FramePath("shot_one", "child_one").empty());

  page.body = R"({
    "execution_id": "run_one",
    "observations": [
      {"execution_id":"child_one","observation_id":"shot_one","captured_at":1,
       "has_tape_preview":true,"url":"https://example.test/private"}
    ],
    "next_before":
      {"run_id":"run_one","execution_id":"child_one","observation_id":"shot_one"}
  })";
  auto reply =
      base::JSONReader::ReadDict(tape.Page(page), base::JSON_PARSE_RFC);
  ASSERT_TRUE(reply);
  ASSERT_TRUE(reply->FindDict("next_before"));
  ASSERT_TRUE(reply->FindList("observations"));
  EXPECT_FALSE((*reply->FindList("observations"))[0].GetDict().contains("url"));
  EXPECT_TRUE(tape.PagePath(cursor).starts_with(
      "/api/magician/v3/tasks/task_one/executions/run_one/tape?before=%7B"));
  EXPECT_TRUE(
      tape.PagePath(
              R"({"run_id":"run_one","execution_id":"child_one","observation_id":"unseen"})")
          .empty());
  EXPECT_EQ(tape.FramePath("shot_one", "child_one"),
            "/api/magician/v3/executions/child_one/tape/shot_one");
  EXPECT_TRUE(tape.FramePath("shot_one", "").empty());
  EXPECT_TRUE(tape.FramePath("shot_other", "child_one").empty());
}

TEST(LinuxWorkspaceTapeTest, ARedactedDuplicateWithdrawsPreviousFrameProof) {
  LinuxWorkspaceTape tape("task_one", "run_one");
  auto clear = base::JSONReader::ReadList(R"([
    {"execution_id":"run_one","observation_id":"shot_one","captured_at":1,"has_tape_preview":true}
  ])",
                                          base::JSON_PARSE_RFC);
  ASSERT_TRUE(clear);
  base::DictValue panel;
  tape.Snapshot(panel, *clear);
  EXPECT_FALSE(tape.FramePath("shot_one", "").empty());

  InboundHttp page{.status = 200, .body = R"({
    "execution_id":"run_one",
    "observations":[
      {"execution_id":"run_one","observation_id":"shot_one","captured_at":1,"has_tape_preview":true},
      {"execution_id":"run_one","observation_id":"shot_one","captured_at":1,
       "has_tape_preview":true,"driver":"you","step_id":"hidden"}
    ],
    "next_before":null
  })"};
  auto reply =
      base::JSONReader::ReadDict(tape.Page(page), base::JSON_PARSE_RFC);
  ASSERT_TRUE(reply);
  const auto* observations = reply->FindList("observations");
  ASSERT_TRUE(observations);
  ASSERT_EQ(observations->size(), 2u);
  for (const auto& row : *observations) {
    EXPECT_EQ(row.GetDict().FindBool("redacted"), true);
    EXPECT_EQ(row.GetDict().FindBool("has_tape_preview"), false);
    EXPECT_FALSE(row.GetDict().contains("step_id"));
  }
  tape.Snapshot(panel, *clear);
  EXPECT_TRUE(tape.FramePath("shot_one", "").empty());
}

TEST(LinuxWorkspaceTapeTest, ProjectsOnlyRedactedTeachClicksAndReplaySteps) {
  LinuxWorkspaceTape tape("task_one", "run_one");
  InboundHttp page{.status = 200, .body = R"({
    "execution_id":"run_one",
    "observations":[
      {"execution_id":"run_one","observation_id":"teach_one","captured_at":1,
       "driver":"you","redacted":true,"tape_human_handoff":true,
       "tape_teach_click":true,"tape_lesson_id":"secret_lesson",
       "tape_tab_revision":"secret_revision","has_tape_preview":true},
      {"execution_id":"run_one","observation_id":"handoff_one","captured_at":2,
       "driver":"you","redacted":true,"tape_human_handoff":true,
       "tape_teach_click":false},
      {"execution_id":"run_one","observation_id":"spoofed_teach","captured_at":3,
       "driver":"agent","redacted":true,"tape_human_handoff":true,
       "tape_teach_click":true},
      {"execution_id":"run_one","observation_id":"api_one","captured_at":4,
       "driver":"agent","has_tape_preview":false,"tape_replay_step":"api"},
      {"execution_id":"run_one","observation_id":"browser_one","captured_at":5,
       "driver":"agent","has_tape_preview":true,"tape_replay_step":"browser"},
      {"execution_id":"run_one","observation_id":"unknown_one","captured_at":6,
       "driver":"agent","has_tape_preview":false,"tape_replay_step":"shell"}
    ],
    "next_before":null
  })"};
  auto reply =
      base::JSONReader::ReadDict(tape.Page(page), base::JSON_PARSE_RFC);
  ASSERT_TRUE(reply);
  const auto* rows = reply->FindList("observations");
  ASSERT_TRUE(rows);
  ASSERT_EQ(rows->size(), 6u);
  const auto& teach = (*rows)[0].GetDict();
  EXPECT_TRUE(teach.FindBool("redacted").value_or(false));
  EXPECT_EQ(teach.FindBool("tape_teach_click"), true);
  EXPECT_FALSE(teach.contains("tape_lesson_id"));
  EXPECT_FALSE(teach.contains("tape_tab_revision"));
  EXPECT_FALSE(teach.contains("has_tape_preview") &&
               teach.FindBool("has_tape_preview").value_or(false));
  EXPECT_FALSE((*rows)[1].GetDict().FindBool("tape_teach_click").value_or(false));
  EXPECT_FALSE((*rows)[2].GetDict().FindBool("tape_teach_click").value_or(false));
  EXPECT_EQ((*rows)[3].GetDict().FindString("tape_replay_step"), "api");
  EXPECT_EQ((*rows)[4].GetDict().FindString("tape_replay_step"), "browser");
  EXPECT_FALSE((*rows)[5].GetDict().contains("tape_replay_step"));
}

TEST(LinuxWorkspaceTapeTest, FrameRequiresPngContentTypeAndSignature) {
  InboundHttp frame{.status = 200,
                    .headers = {{"Content-Type", "image/png"}},
                    .body = "\x89PNG\r\n\x1a\n"};
  auto reply = base::JSONReader::ReadDict(LinuxWorkspaceTape::Frame(frame),
                                          base::JSON_PARSE_RFC);
  ASSERT_TRUE(reply);
  ASSERT_TRUE(reply->FindString("base64"));
  EXPECT_EQ(*reply->FindString("base64"), "iVBORw0KGgo=");
  frame.headers.front().second = "text/plain";
  EXPECT_TRUE(LinuxWorkspaceTape::Frame(frame).empty());
  frame.headers.front().second = "image/png";
  frame.body = "arbitrary bytes";
  EXPECT_TRUE(LinuxWorkspaceTape::Frame(frame).empty());
  frame.body = "\x89PNG\r\n\x1a\n";
  frame.body.resize(4 * 1024 * 1024 + 1);
  EXPECT_TRUE(LinuxWorkspaceTape::Frame(frame).empty());
}

TEST(LinuxWorkspaceTapeTest, KeepNeedsTheCurrentFinishedRunAndExactReceipt) {
  LinuxWorkspaceTape tape("task_one", "run_one");
  constexpr char request[] =
      R"({"task_id":"task_one","title":" Saved ","kind":"exact","request_id":"f81d4fae-7dec-4c37-a765-fca10396ad19"})";
  EXPECT_FALSE(tape.PrepareKeep(request));
  auto panel = base::JSONReader::ReadDict(
      R"({"debug":{"selected_execution":{"execution_id":"run_one","status":"completed"}},
          "tape_keep":{"exact_available":true}})",
      base::JSON_PARSE_RFC);
  ASSERT_TRUE(panel);
  tape.Snapshot(*panel, base::ListValue());
  const auto keep = tape.PrepareKeep(request);
  ASSERT_TRUE(keep);
  EXPECT_EQ(keep->path,
            "/api/magician/v3/executions/run_one/tape/keep-as-routine");
  EXPECT_TRUE(keep->exact);
  EXPECT_TRUE(keep->body.contains("f81d4fae-7dec-4c37-a765-fca10396ad19"));
  EXPECT_FALSE(tape.PrepareKeep(
      R"({"task_id":"another_task","title":"Saved","kind":"way","request_id":"f81d4fae-7dec-4c37-a765-fca10396ad19"})"));

  InboundHttp reply{.status = 201,
                    .body = R"({"kind":"recipe","id":"recipe_one","revision":1,
                                "source_execution_id":"run_one","app_source":{"private":"secret"}})"};
  const auto accepted = LinuxWorkspaceTape::KeepReply(reply, "run_one", true);
  EXPECT_TRUE(accepted.contains("recipe_one"));
  EXPECT_FALSE(accepted.contains("secret"));
  EXPECT_TRUE(
      LinuxWorkspaceTape::KeepReply(reply, "another_run", true).empty());
  EXPECT_TRUE(LinuxWorkspaceTape::KeepReply(reply, "run_one", false).empty());

  // A committed Exact Keep whose optional app_source exceeds 8 KiB still
  // reports its receipt on both 201 and the idempotent 200 retry.
  for (int status : {200, 201}) {
    InboundHttp large_reply{
        .status = status,
        .body = R"({"kind":"recipe","id":"recipe_one","revision":2,
                    "source_execution_id":"run_one","app_source":{"http_steps":[")" +
                std::string(16 * 1024, 'x') + R"("]}})"};
    ASSERT_GT(large_reply.body.size(), 8 * 1024u);
    const auto projected =
        LinuxWorkspaceTape::KeepReply(large_reply, "run_one", true);
    EXPECT_TRUE(projected.contains("recipe_one")) << status;
    EXPECT_FALSE(projected.contains("http_steps")) << status;
  }
}

}  // namespace
}  // namespace magican::startup
