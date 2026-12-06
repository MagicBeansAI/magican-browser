// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/desktop_duties.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/ref_counted.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/uuid.h"
#include "base/values.h"
#include "content/public/test/browser_task_environment.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::helpers {
namespace {

void ExpectShellCompletion(DesktopDutyQueue& queue,
                           const base::DictValue& request,
                           bool ok) {
  auto completion = queue.Take();
  ASSERT_TRUE(completion);
  EXPECT_EQ("desktop.shell.complete", completion->method);
  EXPECT_EQ(base::DictValue()
                .Set("label", *request.FindString("label"))
                .Set("lease", *request.FindString("lease"))
                .Set("id", *request.FindString("id"))
                .Set("ok", ok),
            completion->body);
}

TEST(DesktopDutiesTest, RegisteredShellHandlesOpenAppAndNotifyCount) {
  content::BrowserTaskEnvironment tasks;
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>(
      base::Uuid::GenerateRandomV4().AsLowercaseString(),
      base::Uuid::GenerateRandomV4().AsLowercaseString());
  std::optional<std::string> opened_path;
  std::optional<int> pending_count;
  RegisterDesktopShell({}, {});
  PublishDesktopDutyQueue(queue);
  base::ScopedClosureRunner cleanup(base::BindOnce([] {
    RegisterDesktopShell({}, {});
    PublishDesktopDutyQueue(nullptr);
  }));

  const auto open_request =
      base::DictValue()
          .Set("verb", "open")
          .Set("label", "magician-notch-orb")
          .Set("lease", queue->ShellLease(/*notify=*/false))
          .Set("id", base::Uuid::GenerateRandomV4().AsLowercaseString())
          .Set("path", "/approvals");
  const auto count_request =
      base::DictValue()
          .Set("verb", "count")
          .Set("label", "notify-overlay")
          .Set("lease", queue->ShellLease(/*notify=*/true))
          .Set("id", base::Uuid::GenerateRandomV4().AsLowercaseString())
          .Set("count", 7);

  const auto unregistered_request = open_request.Clone().Set(
      "id", base::Uuid::GenerateRandomV4().AsLowercaseString());
  DispatchDesktopShellRequest(unregistered_request);
  ASSERT_NO_FATAL_FAILURE(
      ExpectShellCompletion(*queue, unregistered_request, false));

  RegisterDesktopShell(base::BindLambdaForTesting([&](std::string_view path) {
                         opened_path = std::string(path);
                         return true;
                       }),
                       base::BindLambdaForTesting([&](int count) {
                         pending_count = count;
                         return true;
                       }));

  DispatchDesktopShellRequest(open_request);
  DispatchDesktopShellRequest(count_request);
  tasks.RunUntilIdle();

  ASSERT_NO_FATAL_FAILURE(ExpectShellCompletion(*queue, open_request, true));
  ASSERT_NO_FATAL_FAILURE(ExpectShellCompletion(*queue, count_request, true));
  EXPECT_EQ(opened_path, "/approvals");
  EXPECT_EQ(pending_count, 7);
  EXPECT_FALSE(queue->Take());
}

TEST(DesktopDutiesTest, BrowserAssistRequiresProofBeforeChangingPresentation) {
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>("", "");
  PublishDesktopDutyQueue(queue);
  base::ScopedClosureRunner cleanup(
      base::BindOnce(&PublishDesktopDutyQueue, nullptr));
  const auto current = queue->BeginAssistPresentation();
  ASSERT_TRUE(queue->InstallAssistProbe(current, base::DictValue()));

  EXPECT_FALSE(DispatchDesktopHelperRoute(
      "POST", "/host/contextual-assist/open", base::DictValue(), true,
      base::ListValue(), base::BindOnce([](DesktopRouteReply) {
        ADD_FAILURE() << "A request without a browser probe cannot open Assist";
      })));
  EXPECT_FALSE(DispatchDesktopHelperRoute(
      "POST", "/host/contextual-assist/open",
      base::DictValue().Set("browserAssistProbe", "fake").Set("state", "page"),
      true, base::ListValue(), base::BindOnce([](DesktopRouteReply) {
        ADD_FAILURE() << "Only the browser's pinned context may reach Assist";
      })));
  EXPECT_TRUE(queue->IsAssistCurrent(current));
  EXPECT_FALSE(queue->Take());
}

TEST(DesktopDutiesTest, RefusedBrowserAssistPreservesPreviousGenerate) {
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>("", "");
  const std::string previous = queue->BeginAssistPresentation();
  ASSERT_TRUE(queue->InstallAssistProbe(
      previous, base::DictValue().Set("contextText", "previous context")));
  bool published = false;
  ASSERT_TRUE(queue->PushBrowserAssist(
      base::DictValue(), base::DictValue().Set("contextText", "candidate"),
      base::BindLambdaForTesting([&] { published = true; }),
      base::TimeTicks::Now() + base::Seconds(3),
      base::BindOnce([](DesktopRouteReply result) {
        EXPECT_EQ(false, result.body.FindBool("ok"));
      })));

  auto request = queue->Take();
  ASSERT_TRUE(request);
  EXPECT_TRUE(queue->IsAssistCurrent(previous));
  std::move(request->reply)
      .Run({200,
            base::DictValue().Set("ok", false).Set("reason", "excluded_app")});
  EXPECT_FALSE(published);
  const auto generate = MakeAssistGenerateEvent(
      "invoke_contextual_assist_action", queue->SurfaceLease(true), previous,
      base::Uuid::GenerateRandomV4().AsLowercaseString(), "rewrite", "active", "");
  ASSERT_TRUE(generate);
  const auto probe = queue->TakeAssistRequest(*generate);
  ASSERT_TRUE(probe);
  ASSERT_TRUE(probe->FindString("contextText"));
  EXPECT_EQ("previous context", *probe->FindString("contextText"));
}

TEST(DesktopDutiesTest, BrowserAssistCanSucceedAfterItsQueueDeadline) {
  content::BrowserTaskEnvironment tasks{
      base::test::TaskEnvironment::TimeSource::MOCK_TIME};
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>("", "");
  const std::string previous = queue->BeginAssistPresentation();
  ASSERT_TRUE(queue->InstallAssistProbe(previous, base::DictValue()));
  bool published = false;
  ASSERT_TRUE(queue->PushBrowserAssist(
      base::DictValue(), base::DictValue(),
      base::BindLambdaForTesting([&] { published = true; }),
      base::TimeTicks::Now() + base::Seconds(3),
      base::BindOnce([](DesktopRouteReply result) {
        EXPECT_EQ(200, result.status);
        EXPECT_EQ(true, result.body.FindBool("ok"));
      })));

  tasks.AdvanceClock(base::Milliseconds(2800));
  auto request = queue->Take();
  ASSERT_TRUE(request);
  ASSERT_LT(base::TimeTicks::Now(), request->expires);
  const auto* candidate = request->body.FindString("assist_presentation");
  ASSERT_TRUE(candidate);
  EXPECT_FALSE(published);
  EXPECT_TRUE(queue->IsAssistCurrent(previous));
  EXPECT_FALSE(queue->IsAssistCurrent(*candidate));

  // The helper replaces the visible presentation before acknowledging the
  // open. The IPC took 250 ms, which crosses the queue deadline.
  tasks.AdvanceClock(base::Milliseconds(250));
  queue->DismissAssist(previous);
  ASSERT_GE(base::TimeTicks::Now(), request->expires);
  std::move(request->reply).Run({200, base::DictValue().Set("ok", true)});
  EXPECT_TRUE(published);
  EXPECT_FALSE(queue->IsAssistCurrent(previous));
  EXPECT_TRUE(queue->IsAssistCurrent(*candidate));
}

TEST(DesktopDutiesTest, BrowserAssistExpiredBeforeDispatchPreservesGenerate) {
  content::BrowserTaskEnvironment tasks{
      base::test::TaskEnvironment::TimeSource::MOCK_TIME};
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>("", "");
  const auto current = queue->BeginAssistPresentation();
  ASSERT_TRUE(queue->InstallAssistProbe(current, base::DictValue()));

  EXPECT_FALSE(queue->PushBrowserAssist(
      base::DictValue(), base::DictValue(), base::DoNothing(),
      base::TimeTicks::Now(), base::BindOnce([](DesktopRouteReply) {})));
  EXPECT_FALSE(queue->Take());

  bool published = false;
  ASSERT_TRUE(queue->PushBrowserAssist(
      base::DictValue(), base::DictValue(),
      base::BindLambdaForTesting([&] { published = true; }),
      base::TimeTicks::Now() + base::Seconds(3),
      base::BindOnce([](DesktopRouteReply result) {
        EXPECT_EQ(503, result.status);
      })));
  tasks.AdvanceClock(base::Seconds(3));
  auto queued = queue->Take();
  ASSERT_TRUE(queued);
  ASSERT_GE(base::TimeTicks::Now(), queued->expires);
  // This is the supervisor's timeout response before sending any IPC.
  std::move(queued->reply)
      .Run({503, base::DictValue().Set("error", "desktop_helper_timeout")});
  EXPECT_FALSE(published);
  EXPECT_TRUE(queue->IsAssistCurrent(current));
}

}  // namespace
}  // namespace magican::helpers
