// Copyright 2025 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/tabs/tab_model.h"

#include "base/run_loop.h"
#include "base/test/mock_callback.h"
#include "base/test/run_until.h"
#include "chrome/browser/ui/browser_tabstrip.h"
#include "chrome/browser/ui/tabs/split_tab_metrics.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "ui/events/keycodes/dom/dom_code.h"
#include "ui/events/keycodes/dom/dom_key.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "url/gurl.h"
#include "url/url_constants.h"

class TabModelBrowserTest : public InProcessBrowserTest {
 public:
  TabModelBrowserTest() = default;

  TabStripModel* tab_strip_model() { return browser()->GetTabStripModel(); }

  void AddTabs(int num_tabs) {
    for (int i = 0; i < num_tabs; i++) {
      chrome::AddTabAt(browser(), GURL(url::kAboutBlankURL), 1, false);
    }
  }

  struct MockCallbackOwner {
    base::MockRepeatingCallback<void(tabs::TabInterface*)> callback;
  };

  base::CallbackListSubscription ExpectDidActivateCallbackCount(int index,
                                                                int count) {
    callbacks_.push_back(std::make_unique<MockCallbackOwner>());
    EXPECT_CALL(callbacks_.back()->callback, Run).Times(count);
    return tab_strip_model()->GetTabAtIndex(index)->RegisterDidActivate(
        callbacks_.back()->callback.Get());
  }

  base::CallbackListSubscription ExpectDidBecomeVisibleCallbackCount(
      int index,
      int count) {
    callbacks_.push_back(std::make_unique<MockCallbackOwner>());
    EXPECT_CALL(callbacks_.back()->callback, Run).Times(count);
    return tab_strip_model()->GetTabAtIndex(index)->RegisterDidBecomeVisible(
        callbacks_.back()->callback.Get());
  }

  void VerifyAndClearCallbacks() {
    for (const auto& callback_owner : callbacks_) {
      testing::Mock::VerifyAndClearExpectations(&callback_owner->callback);
    }
  }

 private:
  std::vector<std::unique_ptr<MockCallbackOwner>> callbacks_;
};

IN_PROC_BROWSER_TEST_F(TabModelBrowserTest, VisibilityCallbacks) {
  // Tab strip has 3 tabs with the first two in a split view.
  AddTabs(2);
  EXPECT_EQ(3, tab_strip_model()->count());
  tab_strip_model()->ActivateTabAt(0);
  tab_strip_model()->AddToNewSplit(
      {1}, split_tabs::SplitTabVisualData(),
      split_tabs::SplitTabCreatedSource::kToolbarButton);
  tab_strip_model()->ActivateTabAt(2);

  auto s0 = ExpectDidActivateCallbackCount(0, 0);
  auto s1 = ExpectDidBecomeVisibleCallbackCount(0, 1);
  auto s2 = ExpectDidActivateCallbackCount(1, 1);
  auto s3 = ExpectDidBecomeVisibleCallbackCount(1, 1);

  // Set the selection to be a tab in the split.
  tab_strip_model()->SelectTabAt(1);
  ASSERT_EQ(1, tab_strip_model()->active_index());
  ASSERT_TRUE(content::WaitForLoadStop(tab_strip_model()->GetWebContentsAt(1)));

  // Verify that the callbacks were called for each tab.
  VerifyAndClearCallbacks();
}

IN_PROC_BROWSER_TEST_F(TabModelBrowserTest, MagicanTabHandsOffOnlyForTyping) {
  auto* contents = tab_strip_model()->GetActiveWebContents();
  ASSERT_TRUE(content::NavigateToURL(contents, GURL("data:text/html,<input>")));
  content::SimulateEndOfPaintHoldingOnPrimaryMainFrame(contents);
  auto* tab = tab_strip_model()->GetActiveTab();
  tab_strip_model()->SetMagicanTabOwnership(*tab, true);

  // A Space on the page is navigation, not an edit.
  content::SimulateCharTyped(contents, u' ');
  base::RunLoop().RunUntilIdle();
  EXPECT_TRUE(tab->IsMagicanOwned());

  ASSERT_TRUE(
      content::ExecJs(contents, "document.querySelector('input').focus()"));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return contents->IsFocusedElementEditable(); }));
  content::SimulateKeyPressWithoutChar(
      contents, ui::DomKey::ARROW_LEFT, ui::DomCode::ARROW_LEFT, ui::VKEY_LEFT,
      false, false, false, false);
  content::SimulateKeyPressWithoutChar(
      contents, ui::DomKey::ESCAPE, ui::DomCode::ESCAPE, ui::VKEY_ESCAPE, false,
      false, false, false);
  base::RunLoop().RunUntilIdle();
  EXPECT_TRUE(tab->IsMagicanOwned());

  content::SimulateCharTyped(contents, u'a');
  EXPECT_TRUE(base::test::RunUntil([&] { return !tab->IsMagicanOwned(); }));
}
