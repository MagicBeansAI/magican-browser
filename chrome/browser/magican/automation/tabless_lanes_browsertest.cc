// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/run_loop.h"
#include "base/strings/string_number_conversions.h"
#include "base/synchronization/lock.h"
#include "base/task/single_thread_task_runner.h"
#include "base/test/run_until.h"
#include "build/build_config.h"
#include "base/test/scoped_command_line.h"
#include "base/test/scoped_feature_list.h"
#include "chrome/browser/magican/automation/automation_session.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/magican/automation/client_identity.h"
#include "chrome/browser/magican/automation/surface_title.h"
#include "chrome/browser/magican/automation/tabless_lanes.h"
#include "chrome/browser/magican/automation/tabless_policy.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/sessions/session_service_utils.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/chrome_switches.h"
#include "chrome/common/magican_features.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "components/infobars/content/content_infobar_manager.h"
#include "components/infobars/core/infobar.h"
#include "components/infobars/core/infobar_delegate.h"
#include "components/sessions/content/content_live_tab.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/browser_context.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/download_manager.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/storage_partition.h"
#include "content/public/browser/storage_partition_config.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/common/referrer.h"
#include "content/public/test/browser_test_utils.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "net/test/embedded_test_server/http_request.h"
#include "ui/base/base_window.h"
#include "ui/base/page_transition_types.h"
#include "url/gurl.h"

// Contract v1.3 (P5-headless (a)): offscreen lane targets in the running
// browser. Written for the first build; not run yet (Phase 5 no-build rule).
namespace magican::automation {

// A scoped browser.sock client driving the real session over the real
// DevTools attachment, as agent-browser would.
class ScopedTestClient {
 public:
  ScopedTestClient(AutomationHost* host,
                   const std::string& lane,
                   const std::string& token) {
    session_ = std::make_unique<AutomationSession>(
        host, PeerIdentity::Unverified(),
        base::BindRepeating(&ScopedTestClient::OnSend, base::Unretained(this)),
        base::DoNothing());
    base::DictValue params;
    params.Set("protocol", 0);
    params.Set("client", "agent-browser");
    params.Set("lane", lane);
    params.Set("token", token);
    hello_ok_ = Call("Magican.hello", std::move(params)).FindDict("result");
  }

  bool hello_ok() const { return hello_ok_; }

  // Sends one command and waits for its reply.
  base::DictValue Call(const std::string& method,
                       base::DictValue params,
                       const std::string& session_id = std::string()) {
    const int id = next_id_++;
    base::DictValue message;
    message.Set("id", id);
    message.Set("method", method);
    message.Set("params", std::move(params));
    if (!session_id.empty()) {
      message.Set("sessionId", session_id);
    }
    session_->OnClientMessage(*base::WriteJson(message));
    base::DictValue reply;
    EXPECT_TRUE(base::test::RunUntil([&] {
      for (base::DictValue& received : received_) {
        if (received.FindInt("id") == id) {
          reply = std::move(received);
          return true;
        }
      }
      return false;
    }));
    return reply;
  }

  std::string Attach(const std::string& target_id) {
    base::DictValue params;
    params.Set("targetId", target_id);
    params.Set("flatten", true);
    base::DictValue reply = Call("Target.attachToTarget", std::move(params));
    const std::string* session_id =
        reply.FindStringByDottedPath("result.sessionId");
    return session_id ? *session_id : std::string();
  }

 private:
  bool OnSend(std::string message) {
    if (std::optional<base::DictValue> parsed =
            base::JSONReader::ReadDict(message, base::JSON_PARSE_RFC)) {
      received_.push_back(std::move(*parsed));
    }
    return true;
  }

  std::unique_ptr<AutomationSession> session_;
  std::vector<base::DictValue> received_;
  int next_id_ = 0;
  bool hello_ok_ = false;
};

class TablessLanesBrowserTest : public InProcessBrowserTest {
 public:
  TablessLanesBrowserTest() {
    features_.InitWithFeatures(
        {chrome::features::kMagicanPhase3, tabless::kMagicanTablessLanes}, {});
  }

 protected:
  static constexpr char kLane[] = "tabless-lane";

  void SetUpOnMainThread() override {
    embedded_test_server()->RegisterRequestMonitor(base::BindRepeating(
        &TablessLanesBrowserTest::OnRequest, base::Unretained(this)));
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
  std::optional<int> SlotOf(const std::string& lane) {
    return host_->tabless_->pool_.SlotOf(lane);
  }
  std::string TokenOf(const std::string& lane) {
    return host_->registry().GrantLane(lane);
  }
  // As a control closeLane does, without the session.
  void CloseRun(const std::string& lane, bool keep_tabs) {
    const LaneRegistry::CloseResult closed =
        host_->registry().CloseLane(lane, keep_tabs);
    for (TabKey key : closed.to_close) {
      ASSERT_TRUE(host_->CloseTab(key));
      host_->registry().DropTab(key);
    }
    host_->ReleaseLaneSurface(lane, closed.owned);
    host_->registry().EndRun(lane, keep_tabs);
  }
  // Contract v1.3.1: an isolated visible lane, granted as the session
  // grants it (slot, token, own_window presentation).
  void GrantIsolated(const std::string& lane) {
    ASSERT_EQ(AutomationHost::TablessGrant::kOk,
              host_->GrantIsolatedLane(lane));
    host_->registry().GrantLane(lane);
    LanePresentation presentation;
    presentation.surface = SurfaceKind::kOwnWindow;
    host_->SetLanePresentation(lane, presentation);
  }
  // A tab of the isolated lane on `path`, owned as createTarget owns it.
  std::optional<TabTarget> CreateIsolatedTab(const std::string& lane,
                                             const std::string& path) {
    std::optional<TabTarget> created = host_->CreateTab(
        lane, embedded_test_server()->GetURL(path).spec(),
        /*background=*/true);
    if (!created) {
      return std::nullopt;
    }
    EXPECT_TRUE(host_->registry().Own(lane, created->tab));
    EXPECT_TRUE(content::WaitForLoadStop(ContentsFor(created->tab)));
    return created;
  }
  BrowserWindowInterface* WindowOf(TabKey key) {
    content::WebContents* contents = ContentsFor(key);
    tabs::TabInterface* tab =
        contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
    return tab ? tab->GetBrowserWindowInterface() : nullptr;
  }
  // As a control closeLane does, with the observer the session's EndRun
  // reaches.
  void EndIsolatedRun(const std::string& lane) { CloseRun(lane, false); }

  // As the tab's WillDiscardContents callback does, for a replacement.
  void ReplaceLaneTabContents(TabKey tab, content::WebContents* replacement) {
    host_->OnLaneTabContentsReplacing(tab, replacement);
  }
  bool Requested(const std::string& path) {
    base::AutoLock lock(requests_lock_);
    return requested_.contains(path);
  }

  void OnRequest(const net::test_server::HttpRequest& request) {
    base::AutoLock lock(requests_lock_);
    requested_.insert(request.relative_url);
  }

  base::Lock requests_lock_;
  std::set<std::string> requested_;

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
  ASSERT_TRUE(content::SetCookie(GetProfile(), url, "user=1"));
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
  EXPECT_EQ("user=1", content::GetCookies(GetProfile(), url));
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

// Review C1 / X1 C-1: over the real session and DevTools attachment, the
// user's jar is unreachable from a tab-less target. The Storage cookie
// methods (which content resolves to the default jar) are refused; the
// Network ones act on the lane's jar. The same site holds a cookie in each.
IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, UserJarIsUnreachable) {
  const GURL url = embedded_test_server()->GetURL("/title1.html");
  ASSERT_TRUE(content::SetCookie(GetProfile(), url, "jar=user"));
  const TabTarget target = CreateTarget("/title1.html");
  content::WebContents* contents = ContentsOf(target);
  ASSERT_TRUE(content::ExecJs(contents, "document.cookie = 'jar=lane'"));

  ScopedTestClient client(host_.get(), kLane, TokenOf(kLane));
  ASSERT_TRUE(client.hello_ok());
  const std::string session_id = client.Attach(target.target_id);
  ASSERT_FALSE(session_id.empty());

  for (const char* method : {"Storage.getCookies", "Storage.setCookies"}) {
    base::DictValue reply = client.Call(
        method, base::DictValue().Set("cookies", base::ListValue()),
        session_id);
    EXPECT_EQ(-32601, reply.FindIntByDottedPath("error.code"))
        << method << " " << reply;
  }

  base::DictValue reply =
      client.Call("Network.getAllCookies", base::DictValue(), session_id);
  const base::ListValue* cookies = reply.FindListByDottedPath("result.cookies");
  ASSERT_TRUE(cookies) << reply;
  ASSERT_EQ(1u, cookies->size());
  EXPECT_EQ("lane", *(*cookies)[0].GetDict().FindString("value"));

  base::ListValue write;
  write.Append(base::DictValue()
                   .Set("name", "written")
                   .Set("value", "1")
                   .Set("url", url.spec()));
  reply = client.Call("Network.setCookies",
                      base::DictValue().Set("cookies", std::move(write)),
                      session_id);
  ASSERT_TRUE(reply.FindDict("result")) << reply;
  EXPECT_EQ("jar=user", content::GetCookies(GetProfile(), url));
  EXPECT_NE(std::string::npos, content::EvalJs(contents, "document.cookie")
                                   .ExtractString()
                                   .find("written=1"));
}

// X1 C-2: a promoted lane tab's opener-suppressed window lands in the
// default jar; it never loads and the lane never takes it.
IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, EscapedPopupNeverLoads) {
  const TabTarget target = CreateTarget("/title1.html");
  content::WebContents* contents = ContentsOf(target);
  ASSERT_TRUE(host_->PromoteTarget(kLane, target.target_id, /*focus=*/false)
                  .has_value());
  const int tabs_before = browser()->GetTabStripModel()->count();
  ASSERT_TRUE(content::ExecJs(
      contents, content::JsReplace("window.open($1, '_blank', 'noopener')",
                                   embedded_test_server()->GetURL(
                                       "/title2.html?escaped"))));
  // The window opens, then closes without loading.
  base::RunLoop wait;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE, wait.QuitClosure(), base::Seconds(3));
  wait.Run();
  EXPECT_EQ(tabs_before, browser()->GetTabStripModel()->count());
  EXPECT_FALSE(Requested("/title2.html?escaped"));
  EXPECT_EQ(1u, host_->registry().OwnedTabs(kLane).size());
}

// Review I3: an agent's Cmd/Ctrl-click or middle-click in a promoted lane
// tab opens the link through OpenURLFromTab and Navigate(), in a new
// default-partition tab. The throttle is added when that navigation
// starts, so the server never sees the request and the blank tab closes.
IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, AgentModifiedClickNeverLoads) {
  const TabTarget target = CreateTarget("/title1.html");
  content::WebContents* contents = ContentsOf(target);
  ASSERT_TRUE(content::ExecJs(
      contents,
      content::JsReplace(
          "const a = document.createElement('a');"
          "a.href = $1; a.textContent = 'x';"
          "a.style = 'position:fixed;left:0;top:0;width:200px;"
          "height:200px;display:block';"
          "document.body.appendChild(a);",
          embedded_test_server()->GetURL("/title2.html?modified"))));
  ASSERT_TRUE(host_->PromoteTarget(kLane, target.target_id, /*focus=*/false)
                  .has_value());
  ScopedTestClient client(host_.get(), kLane, TokenOf(kLane));
  ASSERT_TRUE(client.hello_ok());
  const std::string session_id = client.Attach(target.target_id);
  ASSERT_FALSE(session_id.empty());
  const int tabs_before = browser()->GetTabStripModel()->count();

#if BUILDFLAG(IS_MAC)
  constexpr int kNewTabModifier = 4;  // Meta.
#else
  constexpr int kNewTabModifier = 2;  // Ctrl.
#endif
  struct Click {
    const char* button;
    int modifiers;
  };
  for (const Click& click :
       {Click{"left", kNewTabModifier}, Click{"middle", 0}}) {
    for (const char* type : {"mousePressed", "mouseReleased"}) {
      base::DictValue reply = client.Call(
          "Input.dispatchMouseEvent",
          base::DictValue()
              .Set("type", type)
              .Set("x", 20)
              .Set("y", 20)
              .Set("button", click.button)
              .Set("clickCount", 1)
              .Set("modifiers", click.modifiers),
          session_id);
      ASSERT_TRUE(reply.FindDict("result")) << reply;
    }
  }
  base::RunLoop wait;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE, wait.QuitClosure(), base::Seconds(3));
  wait.Run();
  EXPECT_FALSE(Requested("/title2.html?modified"));
  EXPECT_EQ(tabs_before, browser()->GetTabStripModel()->count());
  EXPECT_EQ(1u, host_->registry().OwnedTabs(kLane).size());
}

// X1 C-2 R2: a promoted lane tab swapped to a default-partition contents
// (a discard) loses the lane at the swap, before the posted replacement
// check, and the replacement never loads.
IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, DiscardReplacementLeavesLane) {
  const TabTarget target = CreateTarget("/title1.html");
  auto promoted =
      host_->PromoteTarget(kLane, target.target_id, /*focus=*/false);
  ASSERT_TRUE(promoted.has_value());
  ASSERT_TRUE(host_->registry().IsOwned(kLane, promoted->tab));
  // As a discard does: a default-partition contents with the lane tab's
  // history copied in.
  std::unique_ptr<content::WebContents> replacement =
      content::WebContents::Create(
          content::WebContents::CreateParams(GetProfile()));
  replacement->GetController().CopyStateFrom(
      &ContentsFor(promoted->tab)->GetController(), /*needs_reload=*/true);
  ASSERT_GT(replacement->GetController().GetEntryCount(), 0);
  EXPECT_FALSE(IsMagicanLanePartitionContents(replacement.get()));
  ReplaceLaneTabContents(promoted->tab, replacement.get());
  // X1 I-5: the copied lane history is never recorded, for session restore
  // (navigations and the incremental delegate) or tab restore.
  EXPECT_TRUE(IsMagicanLanePartitionContents(replacement.get()));
  EXPECT_TRUE(sessions::IsExcludedFromSessionPersistence(replacement.get()));
  EXPECT_TRUE(sessions::ContentLiveTab::GetOrCreateForWebContents(
                  replacement.get())
                  ->IsInitialBlankNavigation());
  // Synchronous: no task ran in between.
  EXPECT_FALSE(host_->registry().IsOwned(kLane, promoted->tab));
  EXPECT_FALSE(host_->InLanePartition(promoted->tab) &&
               host_->registry().LaneOf(promoted->tab));
  // Every load in the replacement is cancelled.
  replacement->GetController().LoadURL(
      embedded_test_server()->GetURL("/title2.html?replaced"),
      content::Referrer(), ui::PAGE_TRANSITION_RELOAD, std::string());
  base::RunLoop wait;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE, wait.QuitClosure(), base::Seconds(2));
  wait.Run();
  EXPECT_FALSE(Requested("/title2.html?replaced"));
}

// X1 I-1 / review C2 (C1 ruling): a slot that had a target promoted is
// retired, never handed to another run, even after every tab in it closed:
// a duplicate or an opener popup of the promoted tab may share its jar.
IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, PromotedSlotIsRetired) {
  const TabTarget target = CreateTarget("/title1.html");
  auto promoted =
      host_->PromoteTarget(kLane, target.target_id, /*focus=*/false);
  ASSERT_TRUE(promoted.has_value());
  content::WebContents* opener = ContentsFor(promoted->tab);
  // The promoted tab's own window shares the slot's jar.
  ASSERT_TRUE(content::ExecJs(
      opener, content::JsReplace("window.open($1)",
                                 embedded_test_server()->GetURL(
                                     "/title2.html"))));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return host_->registry().OwnedTabs(kLane).size() == 2u; }));
  for (TabKey key : host_->registry().OwnedTabs(kLane)) {
    EXPECT_TRUE(IsMagicanLanePartitionContents(ContentsFor(key)));
  }
  // The run ends and closes both tabs.
  CloseRun(kLane, /*keep_tabs=*/false);
  EXPECT_TRUE(base::test::RunUntil(
      [&] { return host_->registry().OwnedTabs(kLane).empty(); }));
  base::RunLoop wait;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE, wait.QuitClosure(), base::Seconds(5));
  wait.Run();
  EXPECT_EQ(tabless::kMaxLanes - 1, FreeSlots());
  EXPECT_EQ(std::nullopt, SlotOf(kLane));
}

// X1 I-2: a fresh tab-less grant right after the control close, before any
// posted cleanup ran, gets another slot; the ended run's target closes.
IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, RegrantNeverInheritsTheJar) {
  const TabTarget target = CreateTarget("/title1.html");
  const std::optional<int> first = SlotOf(kLane);
  ASSERT_TRUE(first);
  // The run ends with its target still open (no task has run yet), and the
  // lane id is granted again at once.
  host_->registry().CloseLane(kLane, /*keep_tabs=*/true);
  host_->registry().EndRun(kLane, /*keep_tabs=*/true);
  ASSERT_EQ(AutomationHost::TablessGrant::kOk, host_->GrantTablessLane(kLane));
  host_->registry().GrantLane(kLane);
  const std::optional<int> second = SlotOf(kLane);
  ASSERT_TRUE(second);
  EXPECT_NE(*first, *second);
  // The ended run's target closes; the new run's slot is untouched.
  EXPECT_TRUE(
      base::test::RunUntil([&] { return !ContentsFor(target.tab); }));
  EXPECT_EQ(second, SlotOf(kLane));
}

// Contract v1.3.1 (T5 H2): isolated visible lanes. Written for the first
// build; not run yet.

// Its tabs open in a window of the lane's own, on a slot partition: the
// user's cookies are not there and the lane's never reach the user.
IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, IsolatedLaneOwnWindowOwnJar) {
  const GURL url = embedded_test_server()->GetURL("/title1.html");
  ASSERT_TRUE(content::SetCookie(GetProfile(), url, "user=1"));
  GrantIsolated(kLane);
  EXPECT_TRUE(host_->IsIsolatedLane(kLane));
  EXPECT_FALSE(host_->IsTablessLane(kLane));
  std::optional<TabTarget> first = CreateIsolatedTab(kLane, "/title1.html");
  ASSERT_TRUE(first);
  EXPECT_FALSE(tabless::IsTablessKey(first->tab));
  BrowserWindowInterface* window = WindowOf(first->tab);
  ASSERT_TRUE(window);
  EXPECT_NE(browser(), window);
  content::WebContents* contents = ContentsFor(first->tab);
  const content::StoragePartitionConfig& config =
      contents->GetPrimaryMainFrame()->GetStoragePartition()->GetConfig();
  EXPECT_EQ(tabless::kPartitionDomain, config.partition_domain());
  EXPECT_EQ("isolated0", config.partition_name());
  EXPECT_TRUE(config.in_memory());
  EXPECT_TRUE(host_->InLanePartition(first->tab));
  // Session and tab restore never record it.
  EXPECT_TRUE(IsMagicanLanePartitionContents(contents));
  EXPECT_TRUE(sessions::IsExcludedFromSessionPersistence(contents));
  EXPECT_EQ("", content::EvalJs(contents, "document.cookie"));
  ASSERT_TRUE(content::ExecJs(contents, "document.cookie = 'lane=1'"));
  EXPECT_EQ("user=1", content::GetCookies(GetProfile(), url));
  // A second target joins the same window and jar.
  std::optional<TabTarget> second = CreateIsolatedTab(kLane, "/title2.html");
  ASSERT_TRUE(second);
  EXPECT_EQ(window, WindowOf(second->tab));
  EXPECT_EQ("lane=1",
            content::EvalJs(ContentsFor(second->tab), "document.cookie"));
  // Not offscreen: promotion does not apply, and Magician's offscreen list
  // leaves the lane out.
  EXPECT_FALSE(host_->PromoteTarget(kLane, first->target_id, false)
                   .has_value());
  EXPECT_TRUE(host_->ListTablessTargets().empty());
}

// Tab-less and isolated lanes share the pool of four slots.
IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, IsolatedLanesShareThePool) {
  for (int i = 0; i < 3; ++i) {
    EXPECT_EQ(AutomationHost::TablessGrant::kOk,
              host_->GrantTablessLane("lane-" + base::NumberToString(i)));
  }
  EXPECT_EQ(AutomationHost::TablessGrant::kOk,
            host_->GrantIsolatedLane("isolated"));
  EXPECT_EQ(AutomationHost::TablessGrant::kNoCapacity,
            host_->GrantIsolatedLane("isolated-2"));
  EXPECT_EQ(AutomationHost::TablessGrant::kNoCapacity,
            host_->GrantTablessLane("lane-4"));
  // A lane never changes kind while it holds a slot.
  EXPECT_EQ(AutomationHost::TablessGrant::kUnavailable,
            host_->GrantIsolatedLane("lane-0"));
  EXPECT_EQ(AutomationHost::TablessGrant::kUnavailable,
            host_->GrantTablessLane("isolated"));
}

// closeLane closes the window, then the slot is wiped and returned: no
// slot is retired, and the next lane's jar is empty.
IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, IsolatedCloseLaneWipesSlot) {
  GrantIsolated(kLane);
  std::optional<TabTarget> target = CreateIsolatedTab(kLane, "/title1.html");
  ASSERT_TRUE(target);
  ASSERT_TRUE(
      content::ExecJs(ContentsFor(target->tab), "document.cookie = 'lane=1'"));
  EndIsolatedRun(kLane);
  EXPECT_TRUE(base::test::RunUntil([&] { return !ContentsFor(target->tab); }));
  EXPECT_FALSE(host_->IsIsolatedLane(kLane));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return FreeSlots() == tabless::kMaxLanes; }));
  GrantIsolated("next-lane");
  std::optional<TabTarget> next =
      CreateIsolatedTab("next-lane", "/title1.html");
  ASSERT_TRUE(next);
  EXPECT_EQ("", content::EvalJs(ContentsFor(next->tab), "document.cookie"));
}

// keepTabs cannot keep an isolated lane's tab: the slot must drain. C1
// 05:50: the kept tab first shows the closing notice, then closes after the
// fixed delay; the run has ended at once and the delay holds the slot.
IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, IsolatedKeepTabsStillCloses) {
  GrantIsolated(kLane);
  std::optional<TabTarget> target = CreateIsolatedTab(kLane, "/title1.html");
  ASSERT_TRUE(target);
  const base::TimeTicks closed_at = base::TimeTicks::Now();
  CloseRun(kLane, /*keep_tabs=*/true);
  EXPECT_FALSE(host_->registry().RunIsOpen(kLane));
  content::WebContents* contents = ContentsFor(target->tab);
  ASSERT_TRUE(contents);
  ASSERT_TRUE(base::test::RunUntil([&] {
    infobars::ContentInfoBarManager* manager =
        infobars::ContentInfoBarManager::FromWebContents(contents);
    return manager && !manager->infobars().empty();
  }));
  EXPECT_EQ(infobars::InfoBarDelegate::MAGICAN_LANE_CLOSING_INFOBAR_DELEGATE,
            infobars::ContentInfoBarManager::FromWebContents(contents)
                ->infobars()
                .front()
                ->delegate()
                ->GetIdentifier());
  EXPECT_EQ(tabless::kMaxLanes - 1, FreeSlots());
  EXPECT_TRUE(base::test::RunUntil([&] { return !ContentsFor(target->tab); }));
  EXPECT_GE(base::TimeTicks::Now() - closed_at, tabless::kCloseNoticeDelay);
  EXPECT_TRUE(base::test::RunUntil(
      [&] { return FreeSlots() == tabless::kMaxLanes; }));
}

// The user closes the window during the notice: nothing is closed twice and
// the slot still returns.
IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, IsolatedNoticeWindowClosed) {
  GrantIsolated(kLane);
  std::optional<TabTarget> target = CreateIsolatedTab(kLane, "/title1.html");
  ASSERT_TRUE(target);
  BrowserWindowInterface* window = WindowOf(target->tab);
  ASSERT_TRUE(window);
  CloseRun(kLane, /*keep_tabs=*/true);
  ASSERT_TRUE(base::test::RunUntil([&] {
    infobars::ContentInfoBarManager* manager =
        infobars::ContentInfoBarManager::FromWebContents(
            ContentsFor(target->tab));
    return manager && !manager->infobars().empty();
  }));
  window->GetWindow()->Close();
  EXPECT_TRUE(base::test::RunUntil([&] { return !ContentsFor(target->tab); }));
  EXPECT_TRUE(base::test::RunUntil(
      [&] { return FreeSlots() == tabless::kMaxLanes; }));
  // The notice's timer fires on a gone tab and does nothing.
  base::RunLoop wait;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE, wait.QuitClosure(), tabless::kCloseNoticeDelay);
  wait.Run();
  EXPECT_EQ(tabless::kMaxLanes, FreeSlots());
}

// revokeLane closes the window and returns the slot at once; the lane stays
// isolated, so a late createTarget is refused, never opened in the user's
// jar.
IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, IsolatedRevokeClosesWindow) {
  GrantIsolated(kLane);
  std::optional<TabTarget> target = CreateIsolatedTab(kLane, "/title1.html");
  ASSERT_TRUE(target);
  host_->registry().RevokeLane(kLane);
  EXPECT_TRUE(base::test::RunUntil([&] { return !ContentsFor(target->tab); }));
  EXPECT_TRUE(base::test::RunUntil(
      [&] { return FreeSlots() == tabless::kMaxLanes; }));
  EXPECT_TRUE(host_->IsIsolatedLane(kLane));
  EXPECT_FALSE(host_->CreateTab(
      kLane, embedded_test_server()->GetURL("/title2.html").spec(), true));
  // A new grant of the lane takes a fresh slot.
  GrantIsolated(kLane);
  EXPECT_TRUE(CreateIsolatedTab(kLane, "/title2.html"));
}

// The user closes the window: the lane's targets end as closed tabs, the
// run keeps its slot and jar, and the next target opens a new window.
IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, IsolatedUserClosesWindow) {
  GrantIsolated(kLane);
  std::optional<TabTarget> target = CreateIsolatedTab(kLane, "/title1.html");
  ASSERT_TRUE(target);
  ASSERT_TRUE(
      content::ExecJs(ContentsFor(target->tab), "document.cookie = 'lane=1'"));
  const std::optional<int> slot = SlotOf(kLane);
  ASSERT_TRUE(slot);
  WindowOf(target->tab)->GetWindow()->Close();
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return host_->registry().OwnedTabs(kLane).empty(); }));
  EXPECT_EQ(slot, SlotOf(kLane));
  EXPECT_EQ(tabless::kMaxLanes - 1, FreeSlots());
  std::optional<TabTarget> again = CreateIsolatedTab(kLane, "/title2.html");
  ASSERT_TRUE(again);
  EXPECT_EQ("lane=1",
            content::EvalJs(ContentsFor(again->tab), "document.cookie"));
}

// D3 for isolated lanes: a navigation download and a page-initiated one
// are both refused, and nothing reaches the user's download list.
IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, IsolatedLaneRefusesDownloads) {
  GrantIsolated(kLane);
  std::optional<TabTarget> target = CreateIsolatedTab(kLane, "/title1.html");
  ASSERT_TRUE(target);
  content::WebContents* contents = ContentsFor(target->tab);
  content::DownloadManager* downloads = GetProfile()->GetDownloadManager();
  content::NavigationController::LoadURLParams load(
      embedded_test_server()->GetURL(
          "/set-header?Content-Disposition: attachment"));
  contents->GetController().LoadURLWithParams(load);
  // The refused download navigation never commits: the page stays.
  EXPECT_TRUE(content::WaitForLoadStop(contents));
  ASSERT_TRUE(content::ExecJs(
      contents,
      "const a = document.createElement('a');"
      "a.href = URL.createObjectURL(new Blob(['x']));"
      "a.download = 'x.txt'; document.body.appendChild(a); a.click();"));
  base::RunLoop wait;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE, wait.QuitClosure(), base::Seconds(2));
  wait.Run();
  content::DownloadManager::DownloadVector items;
  downloads->GetAllDownloads(&items);
  EXPECT_TRUE(items.empty());
}

// X1 T5 r1 I-3: a discard during the notice swaps the tab's contents; the
// delayed close is bound to the noticed contents, so the replacement stays,
// and the old contents' end lets the slot drain.
IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, IsolatedNoticeSkipsDiscard) {
  GrantIsolated(kLane);
  std::optional<TabTarget> target = CreateIsolatedTab(kLane, "/title1.html");
  ASSERT_TRUE(target);
  content::WebContents* noticed = ContentsFor(target->tab);
  CloseRun(kLane, /*keep_tabs=*/true);
  ASSERT_TRUE(base::test::RunUntil([&] {
    infobars::ContentInfoBarManager* manager =
        infobars::ContentInfoBarManager::FromWebContents(noticed);
    return manager && !manager->infobars().empty();
  }));
  // As a discard does: a default-partition contents takes the tab's place.
  tabs::TabInterface* tab = tabs::TabInterface::MaybeGetFromContents(noticed);
  ASSERT_TRUE(tab);
  const tabs::TabHandle handle = tab->GetHandle();
  TabStripModel* strip = tab->GetBrowserWindowInterface()->GetTabStripModel();
  std::unique_ptr<content::WebContents> old = strip->DiscardWebContents(
      noticed, content::WebContents::Create(
                   content::WebContents::CreateParams(GetProfile())));
  old.reset();
  base::RunLoop wait;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE, wait.QuitClosure(),
      tabless::kCloseNoticeDelay + base::Seconds(1));
  wait.Run();
  // The replacement is not the lane's: still open, and the slot is back.
  ASSERT_TRUE(handle.Get());
  EXPECT_FALSE(host_->InLanePartition(handle.raw_value()));
  EXPECT_TRUE(base::test::RunUntil(
      [&] { return FreeSlots() == tabless::kMaxLanes; }));
}

// X1 T5 r1 I-3: a kept page that cancels its close with beforeunload is
// closed anyway after the notice, and the slot drains.
IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest,
                       IsolatedNoticeClosesPastBeforeUnload) {
  GrantIsolated(kLane);
  std::optional<TabTarget> target = CreateIsolatedTab(kLane, "/title1.html");
  ASSERT_TRUE(target);
  // ExecJs runs with a user gesture, so the page may ask to stay.
  ASSERT_TRUE(content::ExecJs(ContentsFor(target->tab),
                              "window.onbeforeunload = e => {"
                              "  e.preventDefault(); e.returnValue = '';"
                              "};"));
  CloseRun(kLane, /*keep_tabs=*/true);
  EXPECT_TRUE(base::test::RunUntil([&] { return !ContentsFor(target->tab); }));
  EXPECT_TRUE(base::test::RunUntil(
      [&] { return FreeSlots() == tabless::kMaxLanes; }));
}

// The lane's own tab (a revoke during the run) closes at once past its
// beforeunload too: nothing pins the slot.
IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest,
                       IsolatedRevokeClosesPastBeforeUnload) {
  GrantIsolated(kLane);
  std::optional<TabTarget> target = CreateIsolatedTab(kLane, "/title1.html");
  ASSERT_TRUE(target);
  ASSERT_TRUE(content::ExecJs(ContentsFor(target->tab),
                              "window.onbeforeunload = e => {"
                              "  e.preventDefault(); e.returnValue = '';"
                              "};"));
  host_->registry().RevokeLane(kLane);
  EXPECT_TRUE(base::test::RunUntil([&] { return !ContentsFor(target->tab); }));
  EXPECT_TRUE(base::test::RunUntil(
      [&] { return FreeSlots() == tabless::kMaxLanes; }));
}

// X1 T5 r2 I-3: an earlier run's queued notice never touches a later run at
// the same reused slot, even when that slot is draining again by the time
// the old notice comes due.
IN_PROC_BROWSER_TEST_F(TablessLanesBrowserTest, IsolatedOldNoticeSparesReuse) {
  GrantIsolated(kLane);
  std::optional<TabTarget> first = CreateIsolatedTab(kLane, "/title1.html");
  ASSERT_TRUE(first);
  const std::optional<int> slot = SlotOf(kLane);
  ASSERT_TRUE(slot);
  BrowserWindowInterface* first_window = WindowOf(first->tab);
  CloseRun(kLane, /*keep_tabs=*/true);
  ASSERT_TRUE(base::test::RunUntil([&] {
    infobars::ContentInfoBarManager* manager =
        infobars::ContentInfoBarManager::FromWebContents(
            ContentsFor(first->tab));
    return manager && !manager->infobars().empty();
  }));
  // The user closes the window early: the slot wipes and is free again
  // while the first notice is still queued.
  first_window->GetWindow()->Close();
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return FreeSlots() == tabless::kMaxLanes; }));
  // A later run takes the same slot and ends with a kept tab of its own.
  GrantIsolated("later-lane");
  ASSERT_EQ(slot, SlotOf("later-lane"));
  std::optional<TabTarget> later =
      CreateIsolatedTab("later-lane", "/title2.html");
  ASSERT_TRUE(later);
  const base::TimeTicks later_closed_at = base::TimeTicks::Now();
  CloseRun("later-lane", /*keep_tabs=*/true);
  // The first notice comes due first; the later run's tab outlives it and
  // closes only after its own full delay.
  EXPECT_TRUE(
      base::test::RunUntil([&] { return !ContentsFor(later->tab); }));
  EXPECT_GE(base::TimeTicks::Now() - later_closed_at,
            tabless::kCloseNoticeDelay);
  EXPECT_TRUE(base::test::RunUntil(
      [&] { return FreeSlots() == tabless::kMaxLanes; }));
}

}  // namespace magican::automation
