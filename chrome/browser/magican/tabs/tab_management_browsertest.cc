// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/tabs/tab_management.h"

#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "base/check.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/weak_ptr.h"
#include "base/run_loop.h"
#include "base/test/run_until.h"
#include "base/test/scoped_command_line.h"
#include "base/test/test_future.h"
#include "base/values.h"
#include "chrome/browser/magican/automation/automation_session.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/magican/automation/method_policy.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/tabs/tab_management_close.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/tab_list/tab_list_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/toasts/api/toast_id.h"
#include "chrome/browser/ui/toasts/toast_controller.h"
#include "chrome/browser/ui/toasts/toast_view.h"
#include "chrome/common/chrome_switches.h"
#include "chrome/common/webui_url_constants.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "chrome/test/base/ui_test_utils.h"
#include "components/history/core/common/pref_names.h"
#include "components/javascript_dialogs/app_modal_dialog_controller.h"
#include "components/javascript_dialogs/app_modal_dialog_view.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "ui/base/base_window.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/controls/button/md_text_button.h"
#include "ui/views/test/button_test_api.h"
#include "url/gurl.h"

namespace magican::tabs_ui {

using automation::AutomationSession;
using automation::BrowserAutomationHost;
using automation::BrowserLevelAction;

class TabManagementBrowserTest : public InProcessBrowserTest {
 protected:
  using Reply = base::expected<base::DictValue, std::string>;
  using ReplyFuture = base::test::TestFuture<Reply>;

  void SetUpOnMainThread() override {
    ASSERT_TRUE(embedded_test_server()->Start());
    command_line_ = std::make_unique<base::test::ScopedCommandLine>();
    command_line_->GetProcessCommandLine()->AppendSwitchASCII(
        switches::kMagicanUiOrigin,
        embedded_test_server()->GetURL("localhost", "/").spec());
    SetTabManagementEligibilityResolver(
        base::BindRepeating([](const content::WebContents& contents) {
          return contents.GetLastCommittedURL().query() != "protected";
        }));
    host_ = std::make_unique<BrowserAutomationHost>();
    session_ = std::make_unique<AutomationSession>(
        host_.get(),
        automation::PeerIdentity::Verified("com.magicbeans.magician"),
        base::BindRepeating([](std::string) { return true; }),
        base::DoNothing());
    manager_ = std::make_unique<TabManagement>();
  }

  void TearDownOnMainThread() override {
    manager_.reset();
    session_.reset();
    host_.reset();
    SetTabManagementEligibilityResolver({});
    command_line_.reset();
  }

  BrowserWindowInterface* PrimaryWindow() {
    return GetTabListInterface()->GetActiveTab()->GetBrowserWindowInterface();
  }

  content::WebContents* Open(BrowserWindowInterface* window, const GURL& url) {
    auto* tab_list = TabListInterface::From(window);
    auto* tab = tab_list->OpenTab(url, tab_list->GetTabCount(),
                                  /*foreground=*/true);
    CHECK(tab);
    auto* contents = tab->GetContents();
    EXPECT_TRUE(content::WaitForLoadStop(contents));
    return contents;
  }

  void Request(BrowserLevelAction action,
               base::DictValue params,
               ReplyFuture& result,
               std::string_view request_id = "owner-turn") {
    params.Set("requestId", std::string(request_id));
    manager_->HandleRequest(session_.get(), PrimaryWindow()->GetProfile(),
                            action, params, result.GetCallback());
  }

  base::DictValue Inventory() {
    ReplyFuture future;
    Request(BrowserLevelAction::kListTabs, {}, future);
    auto result = future.Take();
    EXPECT_TRUE(result.has_value());
    return result.has_value() ? std::move(result).value() : base::DictValue();
  }

  static std::string IdForUrl(const base::DictValue& inventory,
                              const GURL& url) {
    const auto* windows = inventory.FindList("windows");
    if (!windows) {
      return {};
    }
    for (const auto& window : *windows) {
      for (const auto& tab : *window.GetDict().FindList("tabs")) {
        const auto& item = tab.GetDict();
        if (*item.FindString("url") == url.spec()) {
          return *item.FindString("tabId");
        }
      }
    }
    return {};
  }

  static base::DictValue Intent(const base::DictValue& snapshot,
                                std::string_view id) {
    base::DictValue params;
    params.Set("intentId", id);
    const auto* snapshot_id = snapshot.FindString("snapshotId");
    CHECK(snapshot_id);
    params.Set("snapshotId", *snapshot_id);
    return params;
  }

  void RequestClose(content::WebContents& contents, ReplyFuture& result) {
    auto inventory = Inventory();
    const std::string tab_id =
        IdForUrl(inventory, contents.GetLastCommittedURL());
    ASSERT_FALSE(tab_id.empty());
    auto params = Intent(inventory, "close");
    params.Set("tabIds", base::ListValue().Append(tab_id));
    Request(BrowserLevelAction::kCloseTabs, std::move(params), result);
    ASSERT_TRUE(Bubble());
  }

  TabManagementClose* PendingClose() { return manager_->pending_close_.get(); }

  std::u16string ConfirmationSubtitle() {
    return PendingClose()->delegate_->GetSubtitle();
  }

  views::Widget* Bubble() {
    auto* close = PendingClose();
    return close ? close->bubble_.get() : nullptr;
  }

  void Accept() {
    ASSERT_TRUE(Bubble());
    PendingClose()->delegate_->AcceptDialog();
  }

  void Cancel() {
    ASSERT_TRUE(Bubble());
    PendingClose()->delegate_->CancelDialog();
  }

  void Disconnect() { manager_->ForgetSession(session_.get()); }

  static std::string Status(const Reply& result) {
    if (!result.has_value()) {
      return {};
    }
    const auto* tabs = result->FindList("tabs");
    if (!tabs || tabs->empty()) {
      return {};
    }
    const auto* status = (*tabs)[0].GetDict().FindString("status");
    return status ? *status : std::string();
  }

 private:
  std::unique_ptr<base::test::ScopedCommandLine> command_line_;
  std::unique_ptr<BrowserAutomationHost> host_;
  std::unique_ptr<AutomationSession> session_;
  std::unique_ptr<TabManagement> manager_;
};

IN_PROC_BROWSER_TEST_F(TabManagementBrowserTest, InventoryRequiresEligibility) {
  const auto visible = embedded_test_server()->GetURL("/title1.html");
  const auto private_url = embedded_test_server()->GetURL("/title2.html");
  const auto protected_url =
      embedded_test_server()->GetURL("/title1.html?protected");
  const auto ui = embedded_test_server()->GetURL("localhost", "/title1.html");
  const auto data = GURL("data:text/html,inline-document");
  Open(PrimaryWindow(), visible);
  Open(PrimaryWindow(), protected_url);
  Open(PrimaryWindow(), data);
  Open(PrimaryWindow(), ui);
  auto* private_window = CreateIncognitoBrowser(PrimaryWindow()->GetProfile());
  Open(private_window, private_url);
  auto inventory = Inventory();
  EXPECT_FALSE(IdForUrl(inventory, visible).empty());
  EXPECT_TRUE(IdForUrl(inventory, private_url).empty());
  EXPECT_TRUE(IdForUrl(inventory, protected_url).empty());
  EXPECT_TRUE(IdForUrl(inventory, data).empty());

  EXPECT_TRUE(IdForUrl(inventory, ui).empty());

  SetTabManagementEligibilityResolver({});
  ReplyFuture future;
  Request(BrowserLevelAction::kListTabs, {}, future);
  EXPECT_FALSE(future.Take().has_value());
}

IN_PROC_BROWSER_TEST_F(TabManagementBrowserTest, NoAiOmittedFromInventory) {
  const GURL url = embedded_test_server()->GetURL("/title1.html");
  auto* tab = Open(PrimaryWindow(), url);
  const auto inventory = Inventory();
  auto id = IdForUrl(inventory, url);
  ASSERT_FALSE(id.empty());

  SetNoAiTab(tab, true);
  auto params = Intent(inventory, "no-ai-switch");
  params.Set("tabId", std::move(id));
  ReplyFuture reply;
  Request(BrowserLevelAction::kSwitchTab, std::move(params), reply);
  EXPECT_NE("ok", Status(reply.Take()));
  EXPECT_TRUE(IdForUrl(Inventory(), url).empty());
}

IN_PROC_BROWSER_TEST_F(TabManagementBrowserTest, IntentReplayAndStaleDocument) {
  auto* tab =
      Open(PrimaryWindow(), embedded_test_server()->GetURL("/title1.html"));
  auto inventory = Inventory();
  auto id = IdForUrl(inventory, tab->GetLastCommittedURL());
  ASSERT_FALSE(id.empty());
  auto params = Intent(inventory, "switch");
  params.Set("tabId", id);
  ReplyFuture first;
  Request(BrowserLevelAction::kSwitchTab, params.Clone(), first);
  EXPECT_EQ("ok", Status(first.Take()));
  ReplyFuture replay;
  Request(BrowserLevelAction::kSwitchTab, std::move(params), replay);
  EXPECT_FALSE(replay.Take().has_value());

  ASSERT_TRUE(content::NavigateToURL(
      tab, embedded_test_server()->GetURL("/title2.html")));
  auto stale = Intent(inventory, "fresh-intent");
  stale.Set("tabId", id);
  ReplyFuture changed;
  Request(BrowserLevelAction::kSwitchTab, std::move(stale), changed);
  EXPECT_FALSE(changed.Take().has_value());
}

IN_PROC_BROWSER_TEST_F(TabManagementBrowserTest,
                       ActivationAndTitleChangesKeepConfirmationValid) {
  auto* tab =
      Open(PrimaryWindow(), embedded_test_server()->GetURL("/title1.html"));
  auto contents = tab->GetWeakPtr();
  ReplyFuture close;
  ASSERT_NO_FATAL_FAILURE(RequestClose(*tab, close));

  auto* strip = PrimaryWindow()->GetTabStripModel();
  const int original_index = strip->GetIndexOfWebContents(tab);
  ASSERT_TRUE(GetTabListInterface()->OpenTab(
      embedded_test_server()->GetURL("/title2.html"), 0, /*foreground=*/false));
  EXPECT_GT(strip->GetIndexOfWebContents(tab), original_index);

  auto* elsewhere = CreateBrowser(PrimaryWindow()->GetProfile());
  elsewhere->GetWindow()->Activate();
  base::RunLoop().RunUntilIdle();
  ASSERT_TRUE(Bubble());
  ASSERT_TRUE(content::ExecJs(tab, "document.title = 'new title';"));
  ASSERT_NO_FATAL_FAILURE(Accept());
  EXPECT_EQ("closed", Status(close.Take()));
  EXPECT_FALSE(contents);
}

IN_PROC_BROWSER_TEST_F(TabManagementBrowserTest,
                       ConfirmationDeclineAndDisconnect) {
  auto* tab =
      Open(PrimaryWindow(), embedded_test_server()->GetURL("/title1.html"));
  auto contents = tab->GetWeakPtr();
  ReplyFuture decline;
  ASSERT_NO_FATAL_FAILURE(RequestClose(*tab, decline));
  ASSERT_NO_FATAL_FAILURE(Cancel());
  EXPECT_EQ("cancelled", Status(decline.Take()));
  ASSERT_TRUE(contents);

  auto current = Inventory();
  auto params = Intent(current, "close-on-disconnect");
  params.Set("tabIds", base::ListValue().Append(
                           IdForUrl(current, tab->GetLastCommittedURL())));
  ReplyFuture disconnect;
  Request(BrowserLevelAction::kCloseTabs, std::move(params), disconnect);
  ASSERT_TRUE(Bubble());
  Disconnect();
  EXPECT_EQ("cancelled", Status(disconnect.Take()));
  EXPECT_TRUE(contents);
}

IN_PROC_BROWSER_TEST_F(TabManagementBrowserTest,
                       ClosingAnchorCancelsConfirmation) {
  auto* anchor = CreateBrowser(PrimaryWindow()->GetProfile());
  auto* tab = Open(anchor, embedded_test_server()->GetURL("/title1.html"));
  ReplyFuture close;
  ASSERT_NO_FATAL_FAILURE(RequestClose(*tab, close));
  CloseBrowserSynchronously(anchor);
  EXPECT_EQ("cancelled", Status(close.Take()));
}

IN_PROC_BROWSER_TEST_F(TabManagementBrowserTest, RevalidateOnConfirmation) {
  auto* tab =
      Open(PrimaryWindow(), embedded_test_server()->GetURL("/title1.html"));
  auto contents = tab->GetWeakPtr();
  ReplyFuture close;
  ASSERT_NO_FATAL_FAILURE(RequestClose(*tab, close));
  ASSERT_TRUE(content::NavigateToURL(
      tab, embedded_test_server()->GetURL("/title2.html")));
  ASSERT_NO_FATAL_FAILURE(Accept());
  EXPECT_EQ("unavailable", Status(close.Take()));
  EXPECT_TRUE(contents);
}

IN_PROC_BROWSER_TEST_F(TabManagementBrowserTest,
                       CloseExcludesTabsWithoutRestoreEntries) {
  const GURL new_tab_url(chrome::kChromeUINewTabURL);
  const GURL web_url = embedded_test_server()->GetURL("/title1.html");
  auto* window = PrimaryWindow();
  ASSERT_TRUE(
      content::NavigateToURL(window->GetTabStripModel()->GetActiveWebContents(),
                             embedded_test_server()->GetURL("/title2.html")));
  auto* ntp = Open(window, new_tab_url);
  auto new_tab = ntp->GetWeakPtr();
  auto web_tab = Open(window, web_url)->GetWeakPtr();
  const auto inventory = Inventory();
  const auto ntp_id = IdForUrl(inventory, ntp->GetLastCommittedURL());
  const auto web_id = IdForUrl(inventory, web_url);
  ASSERT_FALSE(ntp_id.empty());
  ASSERT_FALSE(web_id.empty());

  auto only_ntp = Intent(inventory, "close-ntp");
  only_ntp.Set("tabIds", base::ListValue().Append(ntp_id));
  ReplyFuture declined;
  Request(BrowserLevelAction::kCloseTabs, std::move(only_ntp), declined);
  EXPECT_FALSE(Bubble());
  ASSERT_TRUE(declined.IsReady());
  const auto unavailable = declined.Take();
  EXPECT_EQ("unavailable", Status(unavailable));
  ASSERT_TRUE(new_tab);

  auto params = Intent(inventory, "close-mixed");
  params.Set("tabIds", base::ListValue().Append(ntp_id).Append(web_id));
  ReplyFuture close;
  Request(BrowserLevelAction::kCloseTabs, std::move(params), close);
  ASSERT_TRUE(Bubble());
  EXPECT_FALSE(ConfirmationSubtitle().empty());
  ASSERT_NO_FATAL_FAILURE(Accept());

  const auto reply = close.Take();
  ASSERT_TRUE(reply.has_value());
  EXPECT_EQ(true, reply->FindBool("undoAvailable"));
  const auto* outcomes = reply->FindList("tabs");
  ASSERT_TRUE(outcomes);
  ASSERT_EQ(2u, outcomes->size());
  const auto& excluded = (*outcomes)[0].GetDict();
  const auto& closed = (*outcomes)[1].GetDict();
  ASSERT_TRUE(excluded.FindString("tabId"));
  ASSERT_TRUE(excluded.FindString("reason"));
  EXPECT_EQ(ntp_id, *excluded.FindString("tabId"));
  EXPECT_EQ("unavailable", Status(reply));
  EXPECT_EQ("no_restore_entry", *excluded.FindString("reason"));
  ASSERT_TRUE(closed.FindString("tabId"));
  ASSERT_TRUE(closed.FindString("status"));
  EXPECT_EQ(web_id, *closed.FindString("tabId"));
  EXPECT_EQ("closed", *closed.FindString("status"));
  EXPECT_EQ(true, closed.FindBool("undoAvailable"));
  EXPECT_TRUE(new_tab);
  EXPECT_TRUE(base::test::RunUntil([&] { return !web_tab; }));
}

IN_PROC_BROWSER_TEST_F(TabManagementBrowserTest, BeforeUnloadStayKeepsTab) {
  auto* tab =
      Open(PrimaryWindow(), embedded_test_server()->GetURL("/title1.html"));
  ASSERT_TRUE(content::ExecJs(tab, "window.onbeforeunload = () => 'stay';"));
  content::PrepContentsForBeforeUnloadTest(tab);
  auto contents = tab->GetWeakPtr();
  ReplyFuture close;
  ASSERT_NO_FATAL_FAILURE(RequestClose(*tab, close));
  ASSERT_NO_FATAL_FAILURE(Accept());
  auto* dialog = ui_test_utils::WaitForAppModalDialog();
  ASSERT_TRUE(dialog);
  dialog->view()->CancelAppModalDialog();
  EXPECT_EQ("cancelled", Status(close.Take()));
  ASSERT_TRUE(contents);
  EXPECT_TRUE(content::ExecJs(contents.get(), "window.onbeforeunload = null;"));
}

IN_PROC_BROWSER_TEST_F(TabManagementBrowserTest,
                       BeforeUnloadProceedRechecksHistoryPolicy) {
  auto* window = PrimaryWindow();
  auto* tab = Open(window, embedded_test_server()->GetURL("/title1.html"));
  ASSERT_TRUE(content::ExecJs(tab, "window.onbeforeunload = () => 'leave';"));
  content::PrepContentsForBeforeUnloadTest(tab);
  auto contents = tab->GetWeakPtr();
  ReplyFuture close;
  ASSERT_NO_FATAL_FAILURE(RequestClose(*tab, close));
  ASSERT_NO_FATAL_FAILURE(Accept());

  auto* dialog = ui_test_utils::WaitForAppModalDialog();
  ASSERT_TRUE(dialog);
  window->GetProfile()->GetPrefs()->SetBoolean(
      prefs::kSavingBrowserHistoryDisabled, true);
  dialog->view()->AcceptAppModalDialog();

  const auto reply = close.Take();
  ASSERT_TRUE(reply.has_value());
  EXPECT_EQ("unavailable", Status(reply));
  EXPECT_EQ(false, reply->FindBool("undoAvailable"));
  ASSERT_TRUE(contents);
  EXPECT_FALSE(contents->GetClosedByUserGesture());

  // An ordinary close can still proceed without history.
  ASSERT_TRUE(content::ExecJs(contents.get(), "window.onbeforeunload = null;"));
  window->GetTabStripModel()->CloseWebContents(
      contents.get(), TabCloseTypes::CLOSE_CREATE_HISTORICAL_TAB);
  EXPECT_TRUE(base::test::RunUntil([&] { return !contents; }));
}

IN_PROC_BROWSER_TEST_F(TabManagementBrowserTest, UndoUsesAnchorAndExactEntry) {
  auto* anchor = CreateBrowser(PrimaryWindow()->GetProfile());
  const auto target_url = embedded_test_server()->GetURL("/title1.html");
  const auto other_url = embedded_test_server()->GetURL("/title2.html");
  auto* target = Open(anchor, target_url);
  auto* intervening = Open(anchor, other_url);
  auto intervening_contents = intervening->GetWeakPtr();
  ReplyFuture close;
  ASSERT_NO_FATAL_FAILURE(RequestClose(*target, close));
  ASSERT_NO_FATAL_FAILURE(Accept());
  auto reply = close.Take();
  EXPECT_EQ("closed", Status(reply));
  ASSERT_TRUE(reply.has_value());
  EXPECT_TRUE(reply->FindBool("undoAvailable").value_or(false));

  auto* strip = anchor->GetTabStripModel();
  strip->CloseWebContents(intervening,
                          TabCloseTypes::CLOSE_CREATE_HISTORICAL_TAB);
  ASSERT_TRUE(base::test::RunUntil([&] { return !intervening_contents; }));
  auto* controller = ToastController::From(anchor);
  ASSERT_TRUE(controller);
  ASSERT_EQ(ToastId::kMagicanTabsClosed, controller->GetCurrentToastId());
  auto* toast = controller->GetToastViewForTesting();
  ASSERT_TRUE(toast);
  ASSERT_TRUE(toast->action_button_for_testing());
  views::test::ButtonTestApi(toast->action_button_for_testing())
      .NotifyDefaultMouseClick();

  ASSERT_TRUE(base::test::RunUntil([&] {
    auto snapshot = Inventory();
    return !IdForUrl(snapshot, target_url).empty();
  }));
  EXPECT_TRUE(IdForUrl(Inventory(), other_url).empty());
}

IN_PROC_BROWSER_TEST_F(TabManagementBrowserTest,
                       ALaterTurnKeepsTheEarlierSnapshot) {
  auto* window = PrimaryWindow();
  const auto first_url = embedded_test_server()->GetURL("/title1.html");
  const auto second_url = embedded_test_server()->GetURL("/title2.html");
  auto* first = Open(window, first_url);
  Open(window, second_url);
  ReplyFuture listed;
  Request(BrowserLevelAction::kListTabs, {}, listed, "turn-a");
  auto inventory = listed.Take();
  ASSERT_TRUE(inventory.has_value());
  const std::string tab_id = IdForUrl(*inventory, first->GetLastCommittedURL());
  ASSERT_FALSE(tab_id.empty());

  ReplyFuture later;
  Request(BrowserLevelAction::kListTabs, {}, later, "turn-b");
  ASSERT_TRUE(later.Take().has_value());

  auto params = Intent(*inventory, "switch-turn-a");
  params.Set("tabId", tab_id);
  ReplyFuture switched;
  Request(BrowserLevelAction::kSwitchTab, std::move(params), switched, "turn-a");
  EXPECT_EQ("ok", Status(switched.Take()));

  ReplyFuture close;
  auto close_params = Intent(*inventory, "close-turn-a");
  close_params.Set("tabIds", base::ListValue().Append(tab_id));
  Request(BrowserLevelAction::kCloseTabs, std::move(close_params), close,
          "turn-a");
  ASSERT_TRUE(Bubble());
  ReplyFuture during_close;
  Request(BrowserLevelAction::kListTabs, {}, during_close, "turn-c");
  ASSERT_TRUE(during_close.Take().has_value());
  ASSERT_NO_FATAL_FAILURE(Accept());
  const auto reply = close.Take();
  ASSERT_TRUE(reply.has_value());
  EXPECT_EQ("closed", Status(reply));
}

}  // namespace magican::tabs_ui
