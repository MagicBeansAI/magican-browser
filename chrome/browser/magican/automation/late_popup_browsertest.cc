// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <memory>
#include <string>

#include "base/check.h"
#include "base/memory/weak_ptr.h"
#include "base/run_loop.h"
#include "base/test/run_until.h"
#include "base/test/scoped_command_line.h"
#include "base/test/scoped_feature_list.h"
#include "base/time/time.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/tab_list/tab_list_interface.h"
#include "chrome/common/chrome_switches.h"
#include "chrome/common/magican_features.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "url/gurl.h"

namespace magican::automation {

class LatePopupBrowserTest : public InProcessBrowserTest {
 public:
  LatePopupBrowserTest() {
    feature_.InitAndEnableFeature(chrome::features::kMagicanPhase3);
  }

 protected:
  void SetUpOnMainThread() override {
    // Start only this fixture's host. Browser startup used its ordinary flags.
    command_line_ = std::make_unique<base::test::ScopedCommandLine>();
    command_line_->GetProcessCommandLine()->AppendSwitch(
        switches::kMagicanNativeAutomation);
    host_ = std::make_unique<BrowserAutomationHost>();
  }

  void TearDownOnMainThread() override {
    host_.reset();
    command_line_.reset();
  }

  tabs::TabInterface* OpenTab() {
    auto* tabs = GetTabListInterface();
    return tabs->OpenTab(GURL("about:blank"), tabs->GetTabCount(),
                         /*foreground=*/false);
  }

  void OwnOpener(tabs::TabInterface& tab) {
    host_->registry().GrantLane(kLane);
    const auto key = tab.GetHandle().raw_value();
    ASSERT_TRUE(host_->registry().Own(kLane, key));
    host_->Watch(key, tab.GetContents());
  }

  void EndRun(bool keep_tabs, base::TimeTicks ended_at) {
    auto disposition = host_->registry().CloseLane(kLane, keep_tabs);
    // Hold the opener alive to model a close that is still unloading.
    host_->PrepareLatePopupCleanup(kLane, ended_at, disposition.to_close);
    for (TabKey key : disposition.to_close) {
      host_->registry().DropTab(key);
    }
  }

  base::WeakPtr<content::WebContents> OpenFrom(tabs::TabInterface& opener) {
    auto* popup = OpenTab();
    CHECK(popup);
    auto contents = popup->GetContents()->GetWeakPtr();
    host_->OnPopupOpened(opener.GetHandle().raw_value(),
                         opener.GetContents()->GetPrimaryMainFrame(),
                         contents.get());
    return contents;
  }

  void Veto(content::WebContents* popup) { host_->VetoPopupCleanup(popup); }

  static constexpr char kLane[] = "late-popup-run";
  std::unique_ptr<BrowserAutomationHost> host_;

 private:
  base::test::ScopedFeatureList feature_;
  std::unique_ptr<base::test::ScopedCommandLine> command_line_;
};

IN_PROC_BROWSER_TEST_F(LatePopupBrowserTest, ClosesOnlyTheAttributedPopup) {
  auto* opener = OpenTab();
  auto* unrelated = OpenTab();
  ASSERT_TRUE(opener && unrelated);
  ASSERT_NO_FATAL_FAILURE(OwnOpener(*opener));
  EndRun(/*keep_tabs=*/false, base::TimeTicks::Now());

  const auto unrelated_popup = OpenFrom(*unrelated);
  const auto late = OpenFrom(*opener);
  ASSERT_TRUE(base::test::RunUntil([&] { return !late; }));
  EXPECT_TRUE(unrelated_popup);
}

IN_PROC_BROWSER_TEST_F(LatePopupBrowserTest,
                       UserVetoAndRegrantCancelPostedClose) {
  auto* opener = OpenTab();
  auto* other_opener = OpenTab();
  ASSERT_TRUE(opener && other_opener);
  ASSERT_NO_FATAL_FAILURE(OwnOpener(*opener));
  ASSERT_NO_FATAL_FAILURE(OwnOpener(*other_opener));
  EndRun(/*keep_tabs=*/false, base::TimeTicks::Now());

  const auto touched = OpenFrom(*opener);
  ASSERT_TRUE(touched);
  Veto(touched.get());
  base::RunLoop().RunUntilIdle();
  EXPECT_TRUE(touched);

  const auto stale = OpenFrom(*other_opener);
  ASSERT_TRUE(stale);
  host_->registry().GrantLane(kLane);
  base::RunLoop().RunUntilIdle();
  EXPECT_TRUE(stale);
}

IN_PROC_BROWSER_TEST_F(LatePopupBrowserTest, HandoffAndExpiredWindowLeaveTabs) {
  auto* opener = OpenTab();
  ASSERT_TRUE(opener);
  ASSERT_NO_FATAL_FAILURE(OwnOpener(*opener));
  EndRun(/*keep_tabs=*/true, base::TimeTicks::Now());
  const auto handed_off = OpenFrom(*opener);

  ASSERT_NO_FATAL_FAILURE(OwnOpener(*opener));
  EndRun(/*keep_tabs=*/false, base::TimeTicks::Now() - base::Seconds(61));
  const auto expired = OpenFrom(*opener);
  base::RunLoop().RunUntilIdle();
  EXPECT_TRUE(handed_off);
  EXPECT_TRUE(expired);
}

}  // namespace magican::automation
