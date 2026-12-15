// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/desktop_duties.h"
#include "chrome/browser/magican/helpers/assist_target.h"
#include "chrome/browser/magican/host/token_files.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/ref_counted.h"
#include "base/test/bind.h"
#include "base/test/scoped_feature_list.h"
#include "base/test/task_environment.h"
#include "base/test/test_simple_task_runner.h"
#include "base/uuid.h"
#include "base/values.h"
#include "chrome/browser/magican/helpers/capture_upload.h"
#include "chrome/browser/magican/helpers/notch_answer_queue.h"
#include "chrome/common/magican_chrome_untrusted_scheme_for_test.h"
#include "chrome/common/magican_features.h"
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

TEST(DesktopDutiesTest, OrbTrayUsesTheSignedWindowAndItsCapabilities) {
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>("orb-lease", "");
  PublishOrbTrayQueue(queue);
  base::ScopedClosureRunner cleanup(
      base::BindOnce(&PublishOrbTrayQueue, nullptr));
  EXPECT_FALSE(GetOrbTrayStatus());
  EXPECT_FALSE(TriggerOrbTrayAction(OrbTrayAction::kTalk, "orb-lease", false));

  const auto snapshot = base::DictValue()
                            .Set("status", "Armed")
                            .Set("visible", true)
                            .Set("can_talk", true)
                            .Set("can_pause", true);
  queue->SetOrbTrayStatus(&snapshot, /*talk_ready=*/false,
                          /*wake_owned=*/true,
                          /*can_change_wake_preference=*/true);
  EXPECT_FALSE(TriggerOrbTrayAction(OrbTrayAction::kTalk, "orb-lease", false));
  EXPECT_FALSE(TriggerOrbTrayAction(OrbTrayAction::kToggleVisibility,
                                    "orb-lease", false));
  EXPECT_FALSE(TriggerOrbTrayAction(OrbTrayAction::kToggleVisibility,
                                    "old-lease", true));
  EXPECT_TRUE(TriggerOrbTrayAction(OrbTrayAction::kToggleVisibility,
                                   "orb-lease", true));
  auto request = queue->Take();
  ASSERT_TRUE(request);
  EXPECT_EQ(request->method, "surface.orb.tray");
  EXPECT_EQ(*request->body.FindString("lease"), "orb-lease");
  EXPECT_EQ(request->body.FindBool("expected"), true);

  auto composer_snapshot = snapshot.Clone();
  composer_snapshot.Set("visibility_locked", true);
  queue->SetOrbTrayStatus(&composer_snapshot, /*talk_ready=*/false,
                          /*wake_owned=*/true,
                          /*can_change_wake_preference=*/true);
  EXPECT_FALSE(TriggerOrbTrayAction(OrbTrayAction::kToggleVisibility,
                                    "orb-lease", true));

  queue->Disconnect();
  EXPECT_FALSE(GetOrbTrayStatus());
  EXPECT_FALSE(TriggerOrbTrayAction(OrbTrayAction::kToggleVisibility,
                                    "orb-lease", true));
}

TEST(DesktopDutiesTest, ComposerVoiceAcceptsOnlyTheCurrentOrbLease) {
  content::BrowserTaskEnvironment tasks;
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>("orb-lease", "");
  int toggles = 0;
  std::optional<OrbComposerAnchor> anchor;
  RegisterDesktopShell({}, {});
  PublishOrbTrayQueue(queue);
  RegisterDesktopComposer(
      base::BindLambdaForTesting([&](std::optional<OrbComposerAnchor> source) {
        ++toggles;
        anchor = source;
      }));
  base::ScopedClosureRunner cleanup(base::BindOnce([] {
    RegisterDesktopComposer({});
    RegisterDesktopShell({}, {});
    PublishOrbTrayQueue(nullptr);
  }));

  auto request = base::DictValue()
                     .Set("lease", "old-lease")
                     .Set("anchor_x", 1234)
                     .Set("anchor_y", 200);
  DispatchDesktopComposerVoice(request);
  tasks.RunUntilIdle();
  EXPECT_EQ(toggles, 0);

  request.Set("lease", "orb-lease");
  DispatchDesktopComposerVoice(request);
  tasks.RunUntilIdle();
  EXPECT_EQ(toggles, 1);
  ASSERT_TRUE(anchor);
  EXPECT_EQ(anchor->x, 1234);
  EXPECT_EQ(anchor->y, 200);

  ToggleDesktopComposerVoice();
  EXPECT_EQ(toggles, 2);
  EXPECT_FALSE(anchor);
}

TEST(DesktopDutiesTest, AssistComposerRefusesAnExpiredPresentation) {
  content::BrowserTaskEnvironment tasks;
  bool current = false;
  int requests = 0;
  std::optional<bool> opened;
  const base::FilePath profile(FILE_PATH_LITERAL("profile"));
  RegisterAssistComposer(base::BindLambdaForTesting(
      [&](const base::FilePath& target, AssistValidity valid,
          base::OnceCallback<void(bool)> reply) {
        ++requests;
        EXPECT_EQ(target, profile);
        EXPECT_TRUE(valid.Run());
        std::move(reply).Run(true);
      }));
  base::ScopedClosureRunner cleanup(
      base::BindOnce(&RegisterAssistComposer, AssistComposerOpener()));

  auto attempt = [&] {
    OpenAssistComposer(
        profile, base::BindLambdaForTesting([&] { return current; }),
        base::BindLambdaForTesting([&](bool ok) { opened = ok; }));
  };
  attempt();
  EXPECT_EQ(opened, false);
  EXPECT_EQ(requests, 0);

  current = true;
  attempt();
  EXPECT_EQ(opened, true);
  EXPECT_EQ(requests, 1);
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

TEST(DesktopDutiesTest, OrbToolsRequireARegisteredToolAndLiveOrbLease) {
  content::BrowserTaskEnvironment tasks;
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>(
      base::Uuid::GenerateRandomV4().AsLowercaseString(),
      base::Uuid::GenerateRandomV4().AsLowercaseString());
  PublishDesktopDutyQueue(queue);
  base::ScopedClosureRunner cleanup(base::BindOnce([] {
    RegisterDesktopShell({}, {});
    PublishDesktopDutyQueue(nullptr);
  }));
  std::vector<DesktopOrbTool> opened;
  RegisterDesktopShell({}, {}, {},
                       base::BindLambdaForTesting([&](DesktopOrbTool tool) {
                         opened.push_back(tool);
                         return true;
                       }));

  const auto request =
      base::DictValue()
          .Set("verb", "open_orb_tool")
          .Set("label", "magician-notch-orb")
          .Set("lease", queue->ShellLease(false))
          .Set("id", base::Uuid::GenerateRandomV4().AsLowercaseString())
          .Set("tool", "quick_automate");
  DispatchDesktopShellRequest(request.Clone().Set("tool", "/hud"));
  DispatchDesktopShellRequest(request.Clone()
                                  .Set("label", "notify-overlay")
                                  .Set("lease", queue->ShellLease(true)));
  tasks.RunUntilIdle();
  EXPECT_TRUE(opened.empty());
  EXPECT_FALSE(queue->Take());

  DispatchDesktopShellRequest(request);
  queue->SetNotchScopeSettled(false);
  tasks.RunUntilIdle();
  ASSERT_NO_FATAL_FAILURE(ExpectShellCompletion(*queue, request, false));
  EXPECT_TRUE(opened.empty());
  queue->SetNotchScopeSettled(true);

  DispatchDesktopShellRequest(request);
  tasks.RunUntilIdle();
  ASSERT_NO_FATAL_FAILURE(ExpectShellCompletion(*queue, request, true));
  EXPECT_EQ(opened, (std::vector{DesktopOrbTool::kQuickAutomate}));
}

TEST(DesktopDutiesTest, PackagedFloorOrbAssistOpensTheOneComposerBar) {
  [[maybe_unused]] magican::ScopedChromeUntrustedAuthorityForTest authority;
  base::test::ScopedFeatureList floor;
  floor.InitAndEnableFeature(chrome::features::kMagicanComposerBar);
  EXPECT_TRUE(ShouldRouteOrbAssistToFloor(
      /*floor_owns_chat=*/true, /*tool_opener_bound=*/true));
  EXPECT_FALSE(ShouldRouteOrbAssistToFloor(
      /*floor_owns_chat=*/false, /*tool_opener_bound=*/true));
  EXPECT_FALSE(ShouldRouteOrbAssistToFloor(
      /*floor_owns_chat=*/true, /*tool_opener_bound=*/false));

  content::BrowserTaskEnvironment tasks;
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>(
      base::Uuid::GenerateRandomV4().AsLowercaseString(),
      base::Uuid::GenerateRandomV4().AsLowercaseString());
  PublishDesktopDutyQueue(queue);
  base::ScopedClosureRunner cleanup(base::BindOnce([] {
    RegisterDesktopShell({}, {});
    PublishDesktopDutyQueue(nullptr);
  }));
  std::vector<DesktopOrbTool> opened;
  RegisterDesktopShell({}, {}, {},
                       base::BindLambdaForTesting([&](DesktopOrbTool tool) {
                         opened.push_back(tool);
                         return true;
                       }));

  const auto request =
      base::DictValue()
          .Set("verb", "open_orb_tool")
          .Set("label", "magician-notch-orb")
          .Set("lease", queue->ShellLease(false))
          .Set("id", base::Uuid::GenerateRandomV4().AsLowercaseString())
          .Set("tool", "assist");
  DispatchDesktopShellRequest(request);
  tasks.RunUntilIdle();
  ASSERT_NO_FATAL_FAILURE(ExpectShellCompletion(*queue, request, true));
  EXPECT_EQ(opened, (std::vector{DesktopOrbTool::kAssist}));
}

TEST(DesktopDutiesTest, LiveWorkOpensOnlyThroughTheCurrentOrbLease) {
  content::BrowserTaskEnvironment tasks;
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>(
      base::Uuid::GenerateRandomV4().AsLowercaseString(),
      base::Uuid::GenerateRandomV4().AsLowercaseString());
  PublishDesktopDutyQueue(queue);
  base::ScopedClosureRunner cleanup(base::BindOnce([] {
    RegisterDesktopShell({}, {});
    PublishDesktopDutyQueue(nullptr);
  }));

  std::optional<std::string> selected_item;
  RegisterDesktopShell(
      base::BindLambdaForTesting([](std::string_view) {
        ADD_FAILURE() << "Live Work took the ordinary app path";
        return false;
      }),
      {}, base::BindLambdaForTesting([&](std::string_view item) {
        selected_item = std::string(item);
        return true;
      }));

  const auto open =
      base::DictValue()
          .Set("verb", "open_live_work")
          .Set("label", "magician-notch-orb")
          .Set("lease", queue->ShellLease(false))
          .Set("id", base::Uuid::GenerateRandomV4().AsLowercaseString())
          .Set("item", "task:ship&test");
  DispatchDesktopShellRequest(open.Clone().Set(
      "lease", base::Uuid::GenerateRandomV4().AsLowercaseString()));
  DispatchDesktopShellRequest(open.Clone()
                                  .Set("label", "notify-overlay")
                                  .Set("lease", queue->ShellLease(true)));
  tasks.RunUntilIdle();
  EXPECT_FALSE(selected_item);
  EXPECT_FALSE(queue->Take());

  DispatchDesktopShellRequest(open);
  queue->SetNotchScopeSettled(false);
  tasks.RunUntilIdle();
  EXPECT_FALSE(selected_item);
  ASSERT_NO_FATAL_FAILURE(ExpectShellCompletion(*queue, open, false));

  queue->SetNotchScopeSettled(true);
  DispatchDesktopShellRequest(open);
  tasks.RunUntilIdle();
  EXPECT_EQ(selected_item, "task:ship&test");
  ASSERT_NO_FATAL_FAILURE(ExpectShellCompletion(*queue, open, true));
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

TEST(DesktopDutiesTest, AssistRetryReplacesProbeOnlyAfterCurrentHelperAck) {
  content::BrowserTaskEnvironment tasks;
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>("", "");
  PublishDesktopDutyQueue(queue);
  base::ScopedClosureRunner cleanup(
      base::BindOnce(&PublishDesktopDutyQueue, nullptr));
  const std::string presentation = queue->BeginAssistPresentation();
  ASSERT_TRUE(queue->InstallAssistProbe(
      presentation, base::DictValue().Set("state", "admission-failed")));

  for (bool accepted : {false, true}) {
    const auto retry = MakeAssistGenerateEvent(
        "invoke_contextual_assist_action", queue->SurfaceLease(true),
        presentation, base::Uuid::GenerateRandomV4().AsLowercaseString(),
        kAssistRetryAction, "active", "");
    ASSERT_TRUE(retry);
    DispatchDesktopAssistEvent(
        *retry,
        base::BindOnce([](base::DictValue probe, std::string action,
                          std::string, std::string, AssistValidity current,
                          AssistDraftDelta,
                          AssistGenerateReply reply) {
          const auto* state = probe.FindString("state");
          ASSERT_TRUE(state);
          EXPECT_EQ(*state, "admission-failed");
          EXPECT_EQ(action, kAssistRetryAction);
          ASSERT_TRUE(current.Run());
          std::move(reply).Run(AssistOutcome{
              base::DictValue().Set("retry_target", base::DictValue()),
              {},
              base::DictValue().Set("state", "selection"),
              std::move(current)});
        }));
    tasks.RunUntilIdle();

    auto complete = queue->Take();
    ASSERT_TRUE(complete);
    EXPECT_EQ(complete->method, kAssistComplete);
    ASSERT_TRUE(complete->authorize_data_reply.Run());
    EXPECT_FALSE(queue->TakeAssistRequest(*retry));
    std::move(complete->reply)
        .Run({200, base::DictValue().Set("accepted", accepted)});
    auto current = queue->CurrentAssistProbe(presentation);
    ASSERT_TRUE(current && current->FindString("state"));
    EXPECT_EQ(*current->FindString("state"),
              accepted ? "selection" : "admission-failed");
  }
}

TEST(DesktopDutiesTest, DeferredAssistDoesNotReplacePresentedMenu) {
  content::BrowserTaskEnvironment tasks;
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>("", "");
  const std::string visible = queue->BeginAssistPresentation();
  ASSERT_TRUE(queue->InstallAssistProbe(visible, base::DictValue()));
  ASSERT_TRUE(queue->PushBrowserAssist(
      base::DictValue(), base::DictValue(), base::DoNothing(),
      base::TimeTicks::Now() + base::Seconds(3),
      base::BindOnce([](DesktopRouteReply) {})));
  auto pending = queue->Take();
  ASSERT_TRUE(pending);
  std::move(pending->reply)
      .Run({200, base::DictValue().Set("ok", true).Set("deferred", true)});

  EXPECT_TRUE(queue->IsAssistCurrent(visible));
}

TEST(DesktopDutiesTest, ExcludedBrowserMenuDoesNotPublishContext) {
  content::BrowserTaskEnvironment tasks;
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>("", "");
  bool published_document = false;
  ASSERT_TRUE(queue->PushBrowserAssist(
      base::DictValue()
          .Set("excluded_apps", base::ListValue().Append("magican"))
          .Set("body", base::DictValue()
                           .Set("app", "Magican")
                           .Set("state", "selection")
                           .Set("contextText", "selection")),
      base::DictValue().Set("contextText", "selection"),
      base::BindLambdaForTesting([&] { published_document = true; }),
      base::TimeTicks::Now() + base::Seconds(3),
      base::BindOnce([](DesktopRouteReply result) {
        EXPECT_EQ(true, result.body.FindBool("ok"));
      })));
  auto request = queue->Take();
  ASSERT_TRUE(request);
  ASSERT_TRUE(request->body.FindBool("excluded_app_handoff").value_or(false));
  const auto* body = request->body.FindDict("body");
  ASSERT_TRUE(body);
  EXPECT_TRUE(body->empty());
  const auto* presentation = request->body.FindString("assist_presentation");
  ASSERT_TRUE(presentation);
  EXPECT_FALSE(queue->IsAssistCurrent(*presentation));
  std::move(request->reply).Run({200, base::DictValue().Set("ok", true)});

  const auto probe = queue->CurrentAssistProbe(*presentation);
  ASSERT_TRUE(probe);
  EXPECT_TRUE(probe->empty());
  EXPECT_FALSE(published_document);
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

TEST(DesktopDutiesTest, LocalAssistKeepsAProbeAndStaysBehind) {
  content::BrowserTaskEnvironment tasks;
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>(
      base::Uuid::GenerateRandomV4().AsLowercaseString(),
      base::Uuid::GenerateRandomV4().AsLowercaseString());
  base::ListValue excluded;
  excluded.Append("Terminal");
  PublishDesktopDutyQueue(nullptr);
  EXPECT_FALSE(QueueLocalAssist(/*enabled=*/true, excluded));

  PublishDesktopDutyQueue(queue);
  host::SetHostGatewayServing(false);
  base::ScopedClosureRunner cleanup(base::BindOnce([] {
    host::SetHostGatewayServing(false);
    PublishDesktopDutyQueue(nullptr);
  }));
  const std::string presentation = queue->BeginAssistPresentation();
  ASSERT_TRUE(queue->InstallAssistProbe(presentation, base::DictValue()));
  EXPECT_TRUE(queue->IsAssistCurrent(presentation));
  EXPECT_FALSE(QueueLocalAssist(/*enabled=*/true, excluded));
  EXPECT_TRUE(queue->IsAssistCurrent(presentation));
  host::SetHostGatewayServing(true);
  ASSERT_TRUE(queue->Push(
      {"desktop.draw", base::DictValue(),
       base::TimeTicks::Now() + base::Seconds(3),
       base::BindOnce([](DesktopRouteReply) {})}));

  EXPECT_TRUE(QueueLocalAssist(/*enabled=*/false, excluded));
  EXPECT_TRUE(queue->IsAssistCurrent(presentation));

  auto first = queue->Take();
  ASSERT_TRUE(first);
  EXPECT_EQ(first->method, "desktop.draw");
  auto open = queue->Take();
  ASSERT_TRUE(open);
  EXPECT_EQ(open->method, "desktop.assist_open");
  EXPECT_FALSE(open->reply.is_null());
  const base::DictValue* body = open->body.FindDict("body");
  ASSERT_TRUE(body);
  EXPECT_TRUE(body->empty());
  EXPECT_FALSE(body->contains("state"));
  EXPECT_FALSE(body->contains("browserAssistProbe"));
  EXPECT_FALSE(open->body.contains("browserAssistProbe"));
  EXPECT_FALSE(open->body.FindString("assist_presentation"));
  ASSERT_TRUE(open->body.FindBool("enabled").has_value());
  EXPECT_FALSE(open->body.FindBool("enabled").value());
  const std::string* display = open->body.FindString("display");
  ASSERT_TRUE(display);
  EXPECT_EQ(*display, "menu");
  const base::ListValue* apps = open->body.FindList("excluded_apps");
  ASSERT_TRUE(apps);
  ASSERT_EQ(apps->size(), 1u);
  EXPECT_EQ((*apps)[0].GetString(), "Terminal");

  EXPECT_TRUE(queue->IsAssistCurrent(presentation));

  queue->Disconnect();
  EXPECT_FALSE(QueueLocalAssist(/*enabled=*/true, excluded));
  EXPECT_FALSE(queue->IsAssistCurrent(presentation));
}

TEST(DesktopDutiesTest, WatchStopsWhenTheListenerIsDown) {
  content::BrowserTaskEnvironment tasks;
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>(
      base::Uuid::GenerateRandomV4().AsLowercaseString(),
      base::Uuid::GenerateRandomV4().AsLowercaseString());
  PublishDesktopDutyQueue(queue);
  host::SetHostGatewayServing(false);
  base::ScopedClosureRunner cleanup(base::BindOnce([] {
    host::SetHostGatewayServing(false);
    PublishDesktopDutyQueue(nullptr);
  }));
  PostAssistWatch(/*running=*/true, /*paused=*/false);
  tasks.RunUntilIdle();
  auto watch = queue->Take();
  ASSERT_TRUE(watch);
  EXPECT_EQ(watch->method, kAssistWatchEvent);
  EXPECT_FALSE(watch->body.FindBool("running").value_or(true));
}

TEST(DesktopDutiesTest, OrdinaryNotchLeaseRoutesOnlyThroughTheShell) {
  content::BrowserTaskEnvironment tasks;
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>(
      base::Uuid::GenerateRandomV4().AsLowercaseString(),
      base::Uuid::GenerateRandomV4().AsLowercaseString());
  PublishNotchDutyQueue(queue);
  base::ScopedClosureRunner cleanup(base::BindOnce([] {
    PublishNotchDutyQueue(nullptr);
    RegisterDesktopShell({}, {});
  }));
  std::optional<std::string> opened;
  RegisterDesktopShell(base::BindLambdaForTesting([&](std::string_view path) {
                         opened = std::string(path);
                         return true;
                       }),
                       {});
  auto request =
      base::DictValue()
          .Set("label", "notify-overlay")
          .Set("verb", "open")
          .Set("lease", queue->ShellLease(/*notify=*/true))
          .Set("id", base::Uuid::GenerateRandomV4().AsLowercaseString())
          .Set("path", "/attention?attention_item=known");
  DispatchDesktopShellRequest(request);
  tasks.RunUntilIdle();
  EXPECT_EQ(opened, "/attention?attention_item=known");
  ASSERT_NO_FATAL_FAILURE(ExpectShellCompletion(*queue, request, true));
  EXPECT_FALSE(DesktopScreenActionsAvailable());
  EXPECT_FALSE(QueueLocalAssist(/*enabled=*/true, {}));
}

TEST(DesktopDutiesTest, LocalCaptureAvailabilityDoesNotDisableRecording) {
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>("", "");
  queue->EnableScreenActions("hud", "picker");
  EXPECT_FALSE(queue->SupportsScreenAction(ScreenAction::kAsk));
  EXPECT_FALSE(queue->SupportsScreenAction(ScreenAction::kRegion));
  EXPECT_TRUE(queue->SupportsScreenAction(ScreenAction::kClip));
  EXPECT_TRUE(queue->SupportsScreenAction(ScreenAction::kWatch));

  queue->SetLocalScreenCaptureReady(true);
  EXPECT_TRUE(queue->SupportsScreenAction(ScreenAction::kAsk));
  EXPECT_TRUE(queue->SupportsScreenAction(ScreenAction::kRegion));
  queue->SetLocalScreenCaptureReady(false);
  EXPECT_FALSE(queue->SupportsScreenAction(ScreenAction::kAsk));
  EXPECT_TRUE(queue->SupportsScreenAction(ScreenAction::kWatch));
  queue->Disconnect();
  EXPECT_FALSE(queue->SupportsScreenAction(ScreenAction::kWatch));
}

TEST(DesktopDutiesTest, OlderUploadCannotReplaceNewerPresentation) {
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>("", "");
  const auto staging = base::MakeRefCounted<base::TestSimpleTaskRunner>();
  const std::string hud(queue->HudLease());
  const auto stage =
      base::BindRepeating([](base::DictValue metadata, std::string bytes,
                             const std::optional<ScreenCaptureScope> &scope,
                             base::RepeatingCallback<bool()> authorize)
                              -> std::optional<base::DictValue> {
        EXPECT_FALSE(scope);
        EXPECT_FALSE(authorize);
        return std::move(metadata).Set("session_id", std::move(bytes));
      });
  CaptureUpload upload(queue, stage, hud, staging);
  const auto submit = [&](const std::string& id) {
    upload.ArmScreenCapture(id);
    upload.OnChunk(base::DictValue()
                       .Set("lease", hud)
                       .Set("capture_id", id)
                       .Set("offset", 0)
                       .Set("done", true)
                       .Set("base64", "cG5n")
                       .Set("metadata", base::DictValue().Set("capture_id", id)),
                   /*present=*/true);
  };
  const auto older = base::Uuid::GenerateRandomV4().AsLowercaseString();
  const auto newer = base::Uuid::GenerateRandomV4().AsLowercaseString();
  submit(older);
  submit(newer);

  auto uploads = staging->TakePendingTasks();
  ASSERT_EQ(2u, uploads.size());
  std::move(uploads.back().task).Run();
  auto completion = queue->Take();
  ASSERT_TRUE(completion);
  EXPECT_EQ("desktop.screen_capture_present", completion->method);
  ASSERT_TRUE(completion->body.FindDict("capture"));
  const auto* request_id = completion->body.FindString("request_id");
  ASSERT_TRUE(request_id);
  EXPECT_EQ(newer, *request_id);
  EXPECT_TRUE(upload.TakeScreenCaptureResult(*request_id));

  std::move(uploads.front().task).Run();
  completion = queue->Take();
  ASSERT_TRUE(completion);
  request_id = completion->body.FindString("request_id");
  ASSERT_TRUE(request_id);
  EXPECT_EQ(older, *request_id);
  EXPECT_FALSE(upload.TakeScreenCaptureResult(*request_id));
}

TEST(DesktopDutiesTest, ScopedRegionRequiresSelectionAndLiveCustodyAtStaging) {
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>("", "");
  const auto staging = base::MakeRefCounted<base::TestSimpleTaskRunner>();
  const std::string hud(queue->HudLease());
  const std::string id = base::Uuid::GenerateRandomV4().AsLowercaseString();
  bool current = true;
  bool staged = false;
  CaptureUpload upload(
      queue,
      base::BindLambdaForTesting([&](base::DictValue, std::string,
                                     const std::optional<ScreenCaptureScope> &,
                                     base::RepeatingCallback<bool()>)
                                     -> std::optional<base::DictValue> {
        staged = true;
        return base::DictValue();
      }),
      hud, staging);
  upload.ArmScreenCapture(id, {},
                          base::BindLambdaForTesting([&] { return current; }),
                          ScreenCaptureScope{"owner", "workspace"});
  const auto chunk = base::DictValue()
                         .Set("lease", hud)
                         .Set("capture_id", id)
                         .Set("offset", 0)
                         .Set("done", true)
                         .Set("base64", "cG5n")
                         .Set("metadata", base::DictValue());
  upload.OnChunk(chunk, /*present=*/true);
  EXPECT_FALSE(staging->HasPendingTask());

  upload.OnRegionSelected(
      base::DictValue().Set("lease", hud).Set("capture_id", id));
  const auto decision = upload.NextRegionDecision();
  ASSERT_TRUE(decision);
  EXPECT_TRUE(decision->allow);
  EXPECT_EQ(id, decision->id);
  upload.OnChunk(chunk, /*present=*/true);
  ASSERT_TRUE(staging->HasPendingTask());
  current = false;
  staging->RunPendingTasks();
  EXPECT_FALSE(staged);
  EXPECT_FALSE(queue->Take());
}

TEST(DesktopDutiesTest, FullDisplayPreviewDoesNotRequirePickerOrStagePixels) {
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>("", "");
  const auto staging = base::MakeRefCounted<base::TestSimpleTaskRunner>();
  const std::string lease(queue->HudLease());
  CaptureUpload upload(queue, {}, lease, staging);
  const auto submit_preview = [&](bool& current, int& status) {
    const std::string id = base::Uuid::GenerateRandomV4().AsLowercaseString();
    upload.ArmScreenCapture(
        id,
        base::BindOnce(
            [](int* status, DesktopRouteReply reply) { *status = reply.status; },
            &status),
        base::BindLambdaForTesting([&current] { return current; }),
        /*scope=*/std::nullopt, /*needs_region_selection=*/false);
    EXPECT_FALSE(upload.NextRegionDecision());
    // One red pixel. The local preview must decode it even without a stager
    // or region-selection event.
    upload.OnChunk(
        base::DictValue()
            .Set("lease", lease)
            .Set("capture_id", id)
            .Set("offset", 0)
            .Set("done", true)
            .Set("metadata", base::DictValue())
            .Set("base64",
                 "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElE"
                 "QVR4nGP4z8AAAAMBAQDJ/pLvAAAAAElFTkSuQmCC"),
        /*present=*/true);
    EXPECT_TRUE(staging->HasPendingTask());
  };

  bool current = true;
  int accepted_status = 0;
  submit_preview(current, accepted_status);
  staging->RunPendingTasks();
  EXPECT_EQ(200, accepted_status);
  EXPECT_FALSE(queue->Take());

  int retired_status = 0;
  submit_preview(current, retired_status);
  current = false;
  staging->RunPendingTasks();
  EXPECT_EQ(503, retired_status);
  EXPECT_FALSE(queue->Take());
}

base::ListValue Inbox(std::string_view correlation) {
  return base::ListValue().Append(
      base::DictValue().Set("id", "item").Set("correlationId", correlation));
}

base::DictValue NotchGesture(std::string_view correlation) {
  return base::DictValue()
      .Set("id", "item")
      .Set("kind", "open")
      .Set("correlationId", correlation)
      .Set("attempt", base::Uuid::GenerateRandomV4().AsLowercaseString());
}

TEST(NotchAnswerQueueTest, SystemNotificationOpensThePinnedPendingId) {
  NotchAnswerQueue queue;
  queue.Publish(base::ListValue()
                    .Append(base::DictValue().Set("id", "notice").Set(
                        "correlationId", "notice-event"))
                    .Append(base::DictValue()
                                .Set("id", "item")
                                .Set("correlationId", "first-event")
                                .Set("systemPending", true)));
  const auto target = queue.SelectNotificationTarget(std::nullopt);
  ASSERT_TRUE(target);
  EXPECT_EQ(target->id, "item");
  EXPECT_EQ(target->correlation, "first-event");

  const auto gesture = NotchGesture("first-event");
  ASSERT_TRUE(queue.EnqueueNotificationOpen(gesture));
  ASSERT_EQ(queue.Drain().size(), 1u);
  const auto& attempt = *gesture.FindString("attempt");
  EXPECT_FALSE(queue.CommitOpen("item", attempt,
                                /*system_notifications_enabled=*/false));
  EXPECT_EQ(queue.CommitOpen("item", attempt), "item");
}

TEST(NotchAnswerQueueTest, SystemNotificationCannotOpenReplacementOrNotice) {
  NotchAnswerQueue queue;
  const auto pending = [](std::string_view correlation) {
    return base::ListValue().Append(base::DictValue()
                                        .Set("id", "item")
                                        .Set("correlationId", correlation)
                                        .Set("systemPending", true));
  };
  queue.Publish(pending("before"));
  const auto target = queue.SelectNotificationTarget(std::nullopt);
  ASSERT_TRUE(target);
  queue.Publish(pending("after"));
  const auto replacement = queue.SelectNotificationTarget(target);
  ASSERT_TRUE(replacement);
  EXPECT_EQ(replacement->correlation, "after");
  EXPECT_FALSE(queue.EnqueueNotificationOpen(NotchGesture("before")));

  const auto gesture = NotchGesture("after");
  ASSERT_TRUE(queue.EnqueueNotificationOpen(gesture));
  ASSERT_EQ(queue.Drain().size(), 1u);
  queue.Publish(Inbox("after"));
  EXPECT_FALSE(queue.SelectNotificationTarget(replacement));
  EXPECT_FALSE(queue.CommitOpen("item", *gesture.FindString("attempt")));
  EXPECT_FALSE(queue.EnqueueNotificationOpen(gesture));
  EXPECT_TRUE(queue.Enqueue(gesture));
}

TEST(NotchAnswerQueueTest, PendingSystemAlertCanRetryAnUndeliveredOpen) {
  NotchAnswerQueue queue;
  queue.Publish(base::ListValue().Append(base::DictValue()
                                            .Set("id", "item")
                                            .Set("correlationId", "event")
                                            .Set("systemPending", true)));
  const auto target = queue.SelectNotificationTarget(std::nullopt);
  ASSERT_TRUE(target);
  const auto busy = NotchGesture("event");
  ASSERT_TRUE(queue.Enqueue(busy));
  EXPECT_FALSE(queue.EnqueueNotificationOpen(NotchGesture("event")));
  EXPECT_EQ(queue.SelectNotificationTarget(target), target);
  EXPECT_EQ(queue.Expire("item", *busy.FindString("attempt")),
            NotchAnswerQueue::Expiry::kUndelivered);

  const auto first = NotchGesture("event");
  ASSERT_TRUE(queue.EnqueueNotificationOpen(first));
  queue.Publish(base::ListValue()
                    .Append(base::DictValue()
                                .Set("id", "newer")
                                .Set("correlationId", "other-event")
                                .Set("systemPending", true))
                    .Append(base::DictValue()
                                .Set("id", "item")
                                .Set("correlationId", "event")
                                .Set("systemPending", true)));
  const auto preferred = queue.SelectNotificationTarget(std::nullopt);
  ASSERT_TRUE(preferred);
  EXPECT_EQ(preferred->id, "newer");
  EXPECT_EQ(queue.Expire("item", *first.FindString("attempt")),
            NotchAnswerQueue::Expiry::kUndelivered);
  EXPECT_EQ(queue.SelectNotificationTarget(target), target);

  const auto retry = NotchGesture("event");
  ASSERT_TRUE(queue.EnqueueNotificationOpen(retry));
  ASSERT_EQ(queue.Drain().size(), 1u);
  EXPECT_FALSE(queue.CommitOpen("item", *first.FindString("attempt")));
  EXPECT_EQ(queue.CommitOpen("item", *retry.FindString("attempt")), "item");
}

TEST(NotchAnswerQueueTest, RejectsClickOnAnOlderPublicationOfTheSameRow) {
  NotchAnswerQueue queue;
  queue.Publish(Inbox("first"));
  const auto stale = NotchGesture("first");
  queue.Publish(Inbox("replacement"));
  EXPECT_FALSE(queue.Enqueue(stale));
  ASSERT_TRUE(queue.Enqueue(NotchGesture("replacement")));
  auto batch = queue.Drain();
  ASSERT_EQ(batch.size(), 1u);
  EXPECT_EQ(*batch[0].GetDict().FindString("correlationId"), "replacement");
  EXPECT_TRUE(queue.Drain().empty());
}

TEST(NotchAnswerQueueTest, DroppedReportDoesNotReplayOrSettleAFreshAttempt) {
  NotchAnswerQueue queue;
  queue.Publish(Inbox("first"));
  const auto first = NotchGesture("first");
  const auto& attempt = *first.FindString("attempt");
  ASSERT_TRUE(queue.Enqueue(first));
  EXPECT_FALSE(queue.Enqueue(first));
  EXPECT_FALSE(queue.Settle("item", attempt, true));
  ASSERT_EQ(queue.Drain().size(), 1u);
  EXPECT_EQ(queue.CommitOpen("item", attempt), "first");
  EXPECT_FALSE(queue.CommitOpen("item", attempt));

  EXPECT_EQ(queue.Expire("item", attempt),
            NotchAnswerQueue::Expiry::kOpenUnconfirmed);
  EXPECT_TRUE(queue.Drain().empty());
  const auto retry = NotchGesture("first");
  const auto& retry_attempt = *retry.FindString("attempt");
  ASSERT_TRUE(queue.Enqueue(retry));
  ASSERT_EQ(queue.Drain().size(), 1u);
  EXPECT_FALSE(queue.CommitOpen("item", attempt));
  EXPECT_FALSE(queue.Settle("item", attempt, true));
  EXPECT_EQ(queue.Expire("item", attempt), NotchAnswerQueue::Expiry::kNone);
  EXPECT_EQ(queue.CommitOpen("item", retry_attempt), "first");
}

TEST(NotchAnswerQueueTest,
     NavigationDropsOldDrainAndReplacementCannotRetarget) {
  NotchAnswerQueue queue;
  queue.Publish(Inbox("first"));
  const auto first = NotchGesture("first");
  const auto& attempt = *first.FindString("attempt");
  ASSERT_TRUE(queue.Enqueue(first));
  ASSERT_EQ(queue.Drain().size(), 1u);
  queue.Publish(Inbox("replacement"));
  EXPECT_FALSE(queue.CommitOpen("item", attempt));
  EXPECT_FALSE(queue.Settle("item", attempt, false));

  const auto replacement = NotchGesture("replacement");
  ASSERT_TRUE(queue.Enqueue(replacement));
  ASSERT_EQ(queue.Drain().size(), 1u);
  queue.Clear();
  EXPECT_FALSE(queue.CommitOpen("item", *replacement.FindString("attempt")));
  EXPECT_FALSE(queue.Enqueue(replacement));
}

TEST(NotchAnswerQueueTest, ExpiryBeforeOpenCommitIsUndelivered) {
  NotchAnswerQueue queue;
  queue.Publish(Inbox("first"));
  const auto gesture = NotchGesture("first");
  const auto& attempt = *gesture.FindString("attempt");
  ASSERT_TRUE(queue.Enqueue(gesture));
  ASSERT_EQ(queue.Drain().size(), 1u);
  EXPECT_EQ(queue.Expire("item", attempt),
            NotchAnswerQueue::Expiry::kUndelivered);
  EXPECT_FALSE(queue.CommitOpen("item", attempt));
}

TEST(NotchAnswerQueueTest, OpenCommittedBeforeNavigationCannotBeReplayed) {
  NotchAnswerQueue queue;
  queue.Publish(Inbox("first"));
  const auto gesture = NotchGesture("first");
  const auto& attempt = *gesture.FindString("attempt");
  ASSERT_TRUE(queue.Enqueue(gesture));
  ASSERT_EQ(queue.Drain().size(), 1u);
  EXPECT_EQ(queue.CommitOpen("item", attempt), "first");
  const auto retired = queue.RetireDocument();
  ASSERT_EQ(retired.size(), 1u);
  EXPECT_EQ(retired[0].item, "item");
  EXPECT_EQ(retired[0].attempt, attempt);
  queue.Publish(Inbox("first"));
  EXPECT_FALSE(queue.Enqueue(gesture));
  EXPECT_FALSE(queue.CommitOpen("item", attempt));
  EXPECT_FALSE(queue.Settle("item", attempt, true));
  EXPECT_TRUE(queue.Enqueue(NotchGesture("first")));
}

TEST(DesktopDutiesTest, AuthorityChangeFencesAlreadyPostedShellWork) {
  content::BrowserTaskEnvironment tasks;
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>(
      "", base::Uuid::GenerateRandomV4().AsLowercaseString());
  PublishNotchDutyQueue(queue);
  base::ScopedClosureRunner cleanup(base::BindOnce([] {
    // Drop the tripwire before the queue. Clearing the notch posts a zero
    // badge, and that disconnect clear is not the queued count.
    RegisterDesktopShell({}, {});
    PublishNotchDutyQueue(nullptr);
  }));
  RegisterDesktopShell(base::BindLambdaForTesting([](std::string_view) {
                         ADD_FAILURE() << "A queued open crossed authorities";
                         return false;
                       }),
                       base::BindLambdaForTesting([](int) {
                         ADD_FAILURE() << "A queued badge crossed authorities";
                         return false;
                       }));
  int generation = 1;
  queue->SetNotchAuthority(
      base::BindLambdaForTesting([] { return true; }),
      base::BindLambdaForTesting([] { return true; }),
      base::BindLambdaForTesting([&generation] {
        const int admitted = generation;
        return base::BindLambdaForTesting(
            [&generation, admitted] { return admitted == generation; });
      }));
  const auto notified = base::DictValue()
                            .Set("label", "notify-overlay")
                            .Set("lease", queue->ShellLease(true));
  const auto open =
      notified.Clone()
          .Set("verb", "open")
          .Set("id", base::Uuid::GenerateRandomV4().AsLowercaseString())
          .Set("path", "/attention?attention_item=known");
  const auto count =
      notified.Clone()
          .Set("verb", "count")
          .Set("id", base::Uuid::GenerateRandomV4().AsLowercaseString())
          .Set("count", 7);

  DispatchDesktopShellRequest(open);
  DispatchDesktopShellRequest(count);
  ++generation;
  ASSERT_TRUE(queue->NotchScopeReady());
  tasks.RunUntilIdle();
  ASSERT_NO_FATAL_FAILURE(ExpectShellCompletion(*queue, open, false));
  ASSERT_NO_FATAL_FAILURE(ExpectShellCompletion(*queue, count, false));
}

TEST(DesktopDutiesTest, ScopeCheckFencesAQueuedOpenAndFinalFeedDelivery) {
  content::BrowserTaskEnvironment tasks;
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>(
      "", base::Uuid::GenerateRandomV4().AsLowercaseString());
  PublishNotchDutyQueue(queue);
  base::ScopedClosureRunner cleanup(base::BindOnce([] {
    PublishNotchDutyQueue(nullptr);
    RegisterDesktopShell({}, {});
  }));
  RegisterDesktopShell(base::BindLambdaForTesting([](std::string_view) {
                         ADD_FAILURE() << "The retired publisher cannot open";
                         return false;
                       }),
                       {});
  bool scope_current = true;
  queue->SetNotchAuthority(
      base::BindLambdaForTesting([&] { return scope_current; }), {});
  const auto request =
      base::DictValue()
          .Set("label", "notify-overlay")
          .Set("verb", "open")
          .Set("lease", queue->ShellLease(true))
          .Set("id", base::Uuid::GenerateRandomV4().AsLowercaseString())
          .Set("path", "/attention?attention_item=known");

  EXPECT_TRUE(queue->AuthorizeNotchDelivery());
  DispatchDesktopShellRequest(request);
  queue->SetNotchScopeSettled(false);
  EXPECT_FALSE(queue->AuthorizeNotchDelivery());
  tasks.RunUntilIdle();
  ASSERT_NO_FATAL_FAILURE(ExpectShellCompletion(*queue, request, false));

  queue->SetNotchScopeSettled(true);
  scope_current = false;
  EXPECT_FALSE(queue->AuthorizeNotchDelivery());
  EXPECT_TRUE(queue->NotchRevoked());
  scope_current = true;
  EXPECT_FALSE(queue->AuthorizeNotchDelivery());
}

TEST(DesktopDutiesTest, NotchCompletionBadgeRequiresCurrentScopeAndClearsOnTeardown) {
  content::BrowserTaskEnvironment tasks(base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  tasks.AdvanceClock(base::Seconds(1));
  const auto queue = base::MakeRefCounted<DesktopDutyQueue>(
      base::Uuid::GenerateRandomV4().AsLowercaseString(), "");
  std::vector<std::pair<bool, bool>> values;
  RegisterDesktopShell({}, {});
  RegisterNotchCompletionBadge(base::BindLambdaForTesting(
      [&](bool visible, bool needs_you) {
    values.emplace_back(visible, needs_you);
    return true;
  }));
  PublishDesktopDutyQueue(queue);
  base::ScopedClosureRunner cleanup(base::BindOnce([&] {
    PublishDesktopDutyQueue(nullptr);
    tasks.RunUntilIdle();
    RegisterNotchCompletionBadge({});
    RegisterDesktopShell({}, {});
  }));

  int generation = 1;
  queue->SetNotchAuthority(
      base::BindLambdaForTesting([] { return true; }),
      base::BindLambdaForTesting([] { return true; }),
      base::BindLambdaForTesting([&] {
        const int admitted = generation;
        return base::BindLambdaForTesting([&, admitted] { return admitted == generation; });
      }));
  const auto request = base::DictValue()
      .Set("lease", queue->ShellLease(/*notify=*/false))
      .Set("visible", true)
      .Set("startedTicksUs", static_cast<double>(
          base::TimeTicks::Now().since_origin().InMicroseconds()));
  DispatchNotchCompletionBadge(request);
  ++generation;
  tasks.RunUntilIdle();
  EXPECT_TRUE(values.empty());

  DispatchNotchCompletionBadge(request);
  RetireNotchCompletionBadge();
  tasks.RunUntilIdle();
  EXPECT_TRUE(values.empty());
  // A badge emitted by the helper only after the click is still the old
  // presentation and must not relight the menu-bar item.
  DispatchNotchCompletionBadge(request);
  tasks.RunUntilIdle();
  EXPECT_TRUE(values.empty());
  tasks.AdvanceClock(base::Milliseconds(1));
  const auto next = request.Clone().Set("startedTicksUs", static_cast<double>(
      base::TimeTicks::Now().since_origin().InMicroseconds()));

  // A same-scope periodic check may be in flight when the signal arrives.
  // The pinned authority survives that check without crossing a scope change.
  queue->SetNotchScopeSettled(false);
  DispatchNotchCompletionBadge(next);
  queue->SetNotchScopeSettled(true);
  tasks.RunUntilIdle();
  ASSERT_EQ(values.size(), 1u);
  EXPECT_TRUE(values[0].first);
  EXPECT_FALSE(values[0].second);
  DispatchNotchCompletionBadge(base::DictValue()
      .Set("lease", base::Uuid::GenerateRandomV4().AsLowercaseString())
      .Set("visible", false));
  tasks.RunUntilIdle();
  EXPECT_EQ(values.size(), 1u);

  const auto needs_you = next.Clone().Set("needsYou", true);
  // A completion clear from the previous Runs state must not invalidate an
  // amber arrival queued while the scope is settling.
  queue->SetNotchScopeSettled(false);
  DispatchNotchCompletionBadge(needs_you);
  DispatchNotchCompletionBadge(base::DictValue()
      .Set("lease", queue->ShellLease(/*notify=*/false))
      .Set("visible", false));
  queue->SetNotchScopeSettled(true);
  tasks.RunUntilIdle();
  ASSERT_GE(values.size(), 2u);
  EXPECT_TRUE(values.back().first);
  EXPECT_TRUE(values.back().second);

  const size_t needs_you_visible_count = values.size();
  // A completion clear must not clear an amber menu-bar marker.
  DispatchNotchCompletionBadge(base::DictValue()
      .Set("lease", queue->ShellLease(/*notify=*/false))
      .Set("visible", false));
  tasks.RunUntilIdle();
  EXPECT_EQ(values.size(), needs_you_visible_count);

  DispatchNotchCompletionBadge(base::DictValue()
      .Set("lease", queue->ShellLease(/*notify=*/false))
      .Set("visible", false)
      .Set("needsYou", true));
  tasks.RunUntilIdle();
  ASSERT_EQ(values.size(), needs_you_visible_count + 1);
  EXPECT_FALSE(values.back().first);
  EXPECT_TRUE(values.back().second);

  PublishDesktopDutyQueue(nullptr);
  tasks.RunUntilIdle();
  EXPECT_EQ(values.size(), needs_you_visible_count + 1);
}

}  // namespace
}  // namespace magican::helpers
