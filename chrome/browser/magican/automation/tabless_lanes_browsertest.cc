// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <memory>
#include <string>

#include "base/strings/string_number_conversions.h"
#include "base/test/run_until.h"
#include "base/test/scoped_command_line.h"
#include "base/test/scoped_feature_list.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/magican/automation/tabless_lanes.h"
#include "chrome/browser/magican/automation/tabless_policy.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/sessions/session_service_utils.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/common/chrome_switches.h"
#include "chrome/common/magican_features.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/storage_partition.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "url/gurl.h"

// Contract v1.3 (P5-headless (a)): offscreen lane targets in the running
// browser. Written for the first build; not run yet (Phase 5 no-build rule).
namespace magican::automation {

class TablessLanesBrowserTest : public InProcessBrowserTest {
 public:
  TablessLanesBrowserTest() {
    features_.InitWithFeatures(
        {chrome::features::kMagicanPhase3, tabless::kMagicanTablessLanes}, {});
  }

 protected:
  static constexpr char kLane[] = "tabless-lane";

  void SetUpOnMainThread() override {
    ASSERT_TRUE(embedded_test_server()->Start());
    command_line_ = std::make_unique<base::test::ScopedCommandLine>();
    command_line_->GetProcessCommandLine()->AppendSwitch(
        switches::kMagicanNativeAutomation);
    host_ = std::make_unique<BrowserAutomationHost>();
    ASSERT_TRUE(host_->tabless_);
  }

  void TearDownOnMainThread() override {
    host_.reset();
    command_line_.reset();
  }

  // A granted tab-less lane and one offscreen target on `path`, owned as
  // the session's createTarget owns it.
  TabTarget CreateTarget(const std::string& path,
                         const std::string& lane = kLane) {
    if (!host_->registry().IsGranted(lane)) {
      EXPECT_EQ(AutomationHost::TablessGrant::kOk,
                host_->GrantTablessLane(lane));
      host_->registry().GrantLane(lane);
    }
    auto created = host_->CreateTablessTarget(
        lane, embedded_test_server()->GetURL(path).spec(),
        tabless::ClampSize(std::nullopt, std::nullopt));
    EXPECT_TRUE(created.has_value());
    if (!created.has_value()) {
      return TabTarget();
    }
    EXPECT_TRUE(host_->registry().Own(lane, created->tab));
    content::WebContents* contents = host_->ContentsFor(created->tab);
    EXPECT_TRUE(content::WaitForLoadStop(contents));
    return *created;
  }

  content::WebContents* ContentsOf(const TabTarget& target) {
    return host_->ContentsFor(target.tab);
  }
  content::WebContents* ContentsFor(TabKey key) {
    return host_->ContentsFor(key);
  }
  void SetAttached(TabKey key, bool attached) {
    host_->tabless_->SetAttached(key, attached);
  }
  size_t FreeSlots() { return host_->tabless_->pool_.FreeCount(); }

  base::test::ScopedFeatureList features_;
  std::unique_ptr<base::test::ScopedCommandLine> command_line_;
  std::unique_ptr<BrowserAutomationHost> host_;
};

IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, TargetIsOffscreenAndKeyed) {
  const TabTarget target = CreateTarget("/title1.html");
  EXPECT_TRUE(tabless::IsTablessKey(target.tab));
  content::WebContents* contents = ContentsOf(target);
  ASSERT_TRUE(contents);
  // No tab, no window.
  EXPECT_FALSE(tabs::TabInterface::MaybeGetFromContents(contents));
  // Listed for the restricted client although upstream types it "other".
  bool listed = false;
  for (const TabTarget& item : host_->ListTabs()) {
    listed |= item.target_id == target.target_id;
  }
  EXPECT_TRUE(listed);
  EXPECT_EQ(target.target_id, host_->TargetIdFor(target.tab));
}

// D1: visible only while a client is attached.
IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, VisibleOnlyWhileAttached) {
  const TabTarget target = CreateTarget("/title1.html");
  content::WebContents* contents = ContentsOf(target);
  EXPECT_EQ("hidden", content::EvalJs(contents, "document.visibilityState"));
  SetAttached(target.tab, true);
  EXPECT_TRUE(base::test::RunUntil([&] {
    return content::EvalJs(contents, "document.visibilityState")
               .ExtractString() == "visible";
  }));
  // A frame is produced: the first-build check for offscreen paint on Mac.
  EXPECT_EQ(true, content::EvalJs(contents,
                                  "new Promise(r => requestAnimationFrame("
                                  "() => r(true)))"));
  SetAttached(target.tab, false);
  EXPECT_TRUE(base::test::RunUntil([&] {
    return content::EvalJs(contents, "document.visibilityState")
               .ExtractString() == "hidden";
  }));
}

// The lane's own in-memory partition: the user's cookies are not there,
// and its cookies do not reach the user's tabs.
IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, OwnPartitionOwnCookies) {
  const GURL url = embedded_test_server()->GetURL("/title1.html");
  ASSERT_TRUE(content::SetCookie(browser()->profile(), url, "user=1"));
  const TabTarget target = CreateTarget("/title1.html");
  content::WebContents* contents = ContentsOf(target);
  content::StoragePartition* partition =
      contents->GetPrimaryMainFrame()->GetStoragePartition();
  EXPECT_FALSE(partition->GetConfig().is_default());
  EXPECT_TRUE(partition->GetConfig().in_memory());
  EXPECT_EQ(tabless::kPartitionDomain,
            partition->GetConfig().partition_domain());
  EXPECT_EQ("", content::EvalJs(contents, "document.cookie"));
  ASSERT_TRUE(content::ExecJs(contents, "document.cookie = 'lane=1'"));
  EXPECT_EQ("user=1", content::GetCookies(browser()->profile(), url));
}

IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, FifthLaneIsRefused) {
  for (int i = 0; i < 4; ++i) {
    EXPECT_EQ(AutomationHost::TablessGrant::kOk,
              host_->GrantTablessLane("lane-" + base::NumberToString(i)));
  }
  EXPECT_EQ(AutomationHost::TablessGrant::kNoCapacity,
            host_->GrantTablessLane("lane-4"));
  // A repeat grant of a lane that holds a slot is not a new lane.
  EXPECT_EQ(AutomationHost::TablessGrant::kOk,
            host_->GrantTablessLane("lane-0"));
}

IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, PopupJoinsTheLaneOffscreen) {
  const TabTarget target = CreateTarget("/title1.html");
  content::WebContents* contents = ContentsOf(target);
  ASSERT_TRUE(content::ExecJs(
      contents, content::JsReplace("window.open($1)",
                                   embedded_test_server()->GetURL(
                                       "/title2.html"))));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return host_->registry().OwnedTabs(kLane).size() == 2u; }));
  for (TabKey key : host_->registry().OwnedTabs(kLane)) {
    EXPECT_TRUE(tabless::IsTablessKey(key));
    content::WebContents* owned = ContentsFor(key);
    ASSERT_TRUE(owned);
    EXPECT_EQ(contents->GetPrimaryMainFrame()->GetStoragePartition(),
              owned->GetPrimaryMainFrame()->GetStoragePartition());
  }
}

IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, PromotionKeepsTheTarget) {
  const TabTarget target = CreateTarget("/title1.html");
  content::WebContents* contents = ContentsOf(target);
  content::StoragePartition* partition =
      contents->GetPrimaryMainFrame()->GetStoragePartition();

  auto promoted =
      host_->PromoteTarget(kLane, target.target_id, /*focus=*/false);
  ASSERT_TRUE(promoted.has_value()) << promoted.error();
  // The same WebContents and DevTools target, now a tab.
  EXPECT_EQ(target.target_id, promoted->target_id);
  EXPECT_FALSE(tabless::IsTablessKey(promoted->tab));
  tabs::TabInterface* tab = tabs::TabInterface::MaybeGetFromContents(contents);
  ASSERT_TRUE(tab);
  EXPECT_EQ(promoted->tab, tab->GetHandle().raw_value());
  EXPECT_TRUE(host_->registry().IsOwned(kLane, promoted->tab));
  EXPECT_FALSE(host_->registry().IsOwned(kLane, target.tab));
  EXPECT_EQ(contents, ContentsFor(promoted->tab));
  EXPECT_FALSE(ContentsFor(target.tab));
  // The lane's jar stays; session restore never records it.
  EXPECT_EQ(partition, contents->GetPrimaryMainFrame()->GetStoragePartition());
  EXPECT_TRUE(IsMagicanLanePartitionContents(contents));
  // A second promotion of the same id is refused.
  EXPECT_FALSE(
      host_->PromoteTarget(kLane, target.target_id, /*focus=*/false)
          .has_value());
}

// D2: after the run ends and its targets are gone, the slot is wiped and
// handed out again with no cookies left.
IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, EndedRunWipesTheSlot) {
  const GURL url = embedded_test_server()->GetURL("/title1.html");
  const TabTarget target = CreateTarget("/title1.html");
  ASSERT_TRUE(
      content::ExecJs(ContentsOf(target), "document.cookie = 'lane=1'"));
  const LaneRegistry::CloseResult closed =
      host_->registry().CloseLane(kLane, /*keep_tabs=*/false);
  for (TabKey key : closed.to_close) {
    ASSERT_TRUE(host_->CloseTab(key));
    host_->registry().DropTab(key);
  }
  host_->registry().EndRun(kLane, /*keep_tabs=*/false);
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return FreeSlots() == tabless::kMaxLanes; }));
  // The next lane gets slot 0 again, empty.
  const TabTarget next = CreateTarget("/title1.html", "next-lane");
  EXPECT_EQ("", content::EvalJs(ContentsOf(next), "document.cookie"));
}

}  // namespace magican::automation
