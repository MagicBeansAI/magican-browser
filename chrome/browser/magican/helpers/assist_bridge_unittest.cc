// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/assist_bridge.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/test/bind.h"
#include "base/uuid.h"
#include "chrome/browser/magican/helpers/desktop_duties.h"
#include "content/public/test/browser_task_environment.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::helpers {
namespace {

TEST(AssistBridgeTest, PassesTheBrowserProbeAndRepliesToTheSamePresentation) {
  content::BrowserTaskEnvironment tasks;
  auto queue = base::MakeRefCounted<DesktopDutyQueue>("", "");
  PublishDesktopDutyQueue(queue);
  base::ScopedClosureRunner cleanup(base::BindOnce(
      &PublishDesktopDutyQueue, scoped_refptr<DesktopDutyQueue>()));
  const std::string presentation = queue->BeginAssistPresentation();
  ASSERT_TRUE(queue->InstallAssistProbe(
      presentation, base::DictValue()
                        .Set("tabId", 12)
                        .Set("documentId", "pinned-browser-document")));
  const std::string id = base::Uuid::GenerateRandomV4().AsLowercaseString();
  auto helper_event = MakeAssistGenerateEvent(
      "invoke_contextual_assist_action", queue->SurfaceLease(true),
      presentation, id, "draft", "active", "Be concise");
  ASSERT_TRUE(helper_event);
  auto encoded = Encode(*helper_event);
  ASSERT_TRUE(encoded);
  ASSERT_EQ(encoded->back(), '\0');
  encoded->pop_back();
  auto incoming = Decode(*encoded);
  ASSERT_TRUE(incoming);

  DispatchDesktopAssistEvent(
      *incoming,
      base::BindLambdaForTesting([](base::DictValue probe, std::string action,
                                    std::string personality, std::string prompt,
                                    AssistValidity current, AssistReply reply) {
        EXPECT_EQ(probe.FindInt("tabId"), 12);
        ASSERT_TRUE(probe.FindString("documentId"));
        EXPECT_EQ(*probe.FindString("documentId"), "pinned-browser-document");
        EXPECT_EQ("draft", action);
        EXPECT_EQ("active", personality);
        EXPECT_EQ("Be concise", prompt);
        EXPECT_TRUE(current.Run());
        std::move(reply).Run(base::DictValue().Set("draftText", "A draft."));
      }));
  tasks.RunUntilIdle();
  auto completed = queue->Take();
  ASSERT_TRUE(completed);
  EXPECT_EQ(kAssistComplete, completed->method);
  ASSERT_TRUE(completed->body.FindString("id"));
  EXPECT_EQ(id, *completed->body.FindString("id"));
  ASSERT_TRUE(completed->body.FindString("presentation"));
  EXPECT_EQ(presentation, *completed->body.FindString("presentation"));
  const auto* result = completed->body.FindDict("result");
  ASSERT_TRUE(result);
  ASSERT_TRUE(result->FindString("draftText"));
  EXPECT_EQ("A draft.", *result->FindString("draftText"));

  queue->BeginAssistPresentation();
  EXPECT_FALSE(queue->TakeAssistRequest(*incoming));
}

}  // namespace
}  // namespace magican::helpers
