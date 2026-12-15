// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/side_panel/magican/magican_side_panel_coordinator.h"

#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/ref_counted_memory.h"
#include "base/test/run_until.h"
#include "base/test/scoped_feature_list.h"
#include "base/test/test_future.h"
#include "chrome/browser/magican/common/automation_link.h"
#include "chrome/browser/magican/menus/thread_ask_handler.h"
#include "chrome/browser/magican/thread_binding/binding_capture.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/side_panel/side_panel_entry_id.h"
#include "chrome/browser/ui/side_panel/side_panel_entry_key.h"
#include "chrome/browser/ui/side_panel/side_panel_enums.h"
#include "chrome/browser/ui/side_panel/side_panel_registry.h"
#include "chrome/browser/ui/side_panel/side_panel_ui.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/toasts/api/toast_id.h"
#include "chrome/browser/ui/toasts/toast_controller.h"
#include "chrome/common/magican_features.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "chrome/test/base/ui_test_utils.h"
#include "content/public/browser/page_navigator.h"
#include "content/public/common/referrer.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/site_instance.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui_data_source.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "content/public/test/test_navigation_observer.h"
#include "net/base/net_errors.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "net/test/embedded_test_server/http_request.h"
#include "net/test/embedded_test_server/http_response.h"
#include "services/network/public/mojom/content_security_policy.mojom.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace {

constexpr char kEarDocument[] =
    "chrome-untrusted://magican-app/everyday-magic/ear";
constexpr char kMadeFrame[] =
    "chrome-untrusted://magican-app/everyday-magic/made-frame";
constexpr char kSetChildUrl[] = "document.getElementById('child').src = $1";

class MagicanEarPanelBrowserTest : public InProcessBrowserTest {
 public:
  MagicanEarPanelBrowserTest() {
    features_.InitWithFeatures(
        {chrome::features::kMagicanNativeAutomation,
         chrome::features::kMagicanEverydayMagic,
         chrome::features::kMagicanEverydayMagicFrames},
        {chrome::features::kMagicanComposerBar});
  }

 protected:
  void SetUpOnMainThread() override {
    // A minimal packaged page that permits these child navigations at the
    // renderer layer. The production throttle decides where they can commit.
    auto* source = content::WebUIDataSource::CreateAndAdd(
        browser()->GetProfile(), "chrome-untrusted://magican-app/");
    using CSP = network::mojom::CSPDirectiveName;
    source->OverrideContentSecurityPolicy(CSP::ChildSrc,
                                          "child-src 'self' about:;");
    source->OverrideContentSecurityPolicy(CSP::FrameSrc,
                                          "frame-src 'self' about:;");
    source->DisableTrustedTypesCSP();
    source->DisableDenyXFrameOptions();
    source->SetRequestFilter(
        base::BindRepeating([](const std::string&) { return true; }),
        base::BindRepeating(
            [](const std::string&,
               content::WebUIDataSource::GotDataCallback reply) {
              std::move(reply).Run(base::MakeRefCounted<base::RefCountedString>(
                  "<!doctype html><iframe id=child></iframe>"));
            }));
  }

  void OpenPanel() {
    auto* coordinator = MagicanSidePanelCoordinator::From(browser());
    ASSERT_TRUE(coordinator);
    SidePanelUI::From(browser())->Show(
        SidePanelEntryKey(SidePanelEntryId::kMagican));
    ASSERT_TRUE(base::test::RunUntil(
        [&] { return coordinator->web_contents() != nullptr; }));
    ASSERT_TRUE(content::WaitForLoadStop(coordinator->web_contents()));
  }

  content::WebContents* panel() {
    return MagicanSidePanelCoordinator::From(browser())->web_contents();
  }

  net::Error NavigateChild(content::RenderFrameHost* parent,
                           const GURL& url,
                           std::string_view script) {
    content::TestNavigationObserver observer(
        panel(), content::MessageLoopRunner::QuitMode::IMMEDIATE,
        /*ignore_uncommitted_navigations=*/false);
    observer.set_expected_initial_url(url);
    content::ExecuteScriptAsyncWithoutUserGesture(parent, script);
    observer.WaitForNavigationFinished();
    return observer.last_net_error_code();
  }

 private:
  base::test::ScopedFeatureList features_;
};

IN_PROC_BROWSER_TEST_F(MagicanEarPanelBrowserTest,
                       NonFloorEarOpensOffersWithoutShowingPanel) {
  auto* coordinator = MagicanSidePanelCoordinator::From(browser());
  ASSERT_TRUE(coordinator);
  ui_test_utils::TabAddedWaiter waiter(browser());
  ASSERT_TRUE(coordinator->ShowEverydayMagicEar());
  auto* opened = waiter.Wait();
  ASSERT_TRUE(opened);
  ASSERT_TRUE(content::WaitForLoadStop(opened));
  EXPECT_EQ(GURL("chrome-untrusted://magican-app/everyday-magic"),
            opened->GetLastCommittedURL());
  EXPECT_FALSE(SidePanelUI::From(browser())->IsSidePanelEntryShowing(
      SidePanelEntryKey(SidePanelEntryId::kMagican)));
}

// A profile may own several windows. A refused packaged Chat navigation must
// use the initiating window rather than whichever profile window is active.
IN_PROC_BROWSER_TEST_F(MagicanEarPanelBrowserTest,
                       PackagedChatHandoffStaysInInitiatingWindow) {
  OpenPanel();
  auto* coordinator = MagicanSidePanelCoordinator::From(browser());
  ASSERT_TRUE(coordinator);
  auto* other = CreateBrowser(browser()->GetProfile());
  ASSERT_TRUE(other);
  const int other_count = other->tab_strip_model()->count();
  ui_test_utils::TabAddedWaiter waiter(browser());
  const GURL destination(
      "chrome-untrusted://magican-app/t/example/chat?session=one#focus");
  content::OpenURLParams params(destination, content::Referrer(),
                                WindowOpenDisposition::kNewForegroundTab,
                                ui::PAGE_TRANSITION_LINK,
                                /*is_renderer_initiated=*/true);
  params.user_gesture = true;
  coordinator->HandleOpenURLFromTab(panel(), params);
  auto* opened = waiter.Wait();
  ASSERT_TRUE(opened);
  ASSERT_TRUE(content::WaitForLoadStop(opened));
  EXPECT_EQ(destination, opened->GetLastCommittedURL());
  EXPECT_EQ(other_count, other->tab_strip_model()->count());
}

IN_PROC_BROWSER_TEST_F(MagicanEarPanelBrowserTest,
                       EarThrottlesChildNavigationsWithUrlLoader) {
  ASSERT_NO_FATAL_FAILURE(OpenPanel());
  ASSERT_TRUE(content::NavigateToURL(panel(), GURL(kEarDocument)));

  auto* ear = panel()->GetPrimaryMainFrame();
  const GURL other("chrome-untrusted://magican-app/unrelated-frame");
  EXPECT_EQ(net::ERR_ABORTED,
            NavigateChild(ear, other, content::JsReplace(kSetChildUrl, other)));
  const GURL made(kMadeFrame);
  EXPECT_EQ(net::OK,
            NavigateChild(ear, made, content::JsReplace(kSetChildUrl, made)));
  auto* child = content::ChildFrameAt(ear, 0);
  ASSERT_TRUE(child);
  EXPECT_EQ(made, child->GetLastCommittedURL());
}

IN_PROC_BROWSER_TEST_F(MagicanEarPanelBrowserTest,
                       EarThrottlesChildCommitsWithoutUrlLoader) {
  ASSERT_NO_FATAL_FAILURE(OpenPanel());
  const GURL srcdoc("about:srcdoc");
  constexpr char kSetSrcdoc[] =
      "document.getElementById('child').srcdoc = '<p>Fixture</p>'";
  // The ordinary panel allows its srcdoc navigation.
  ASSERT_EQ(net::OK,
            NavigateChild(panel()->GetPrimaryMainFrame(), srcdoc, kSetSrcdoc));

  ASSERT_TRUE(content::NavigateToURL(panel(), GURL(kEarDocument)));
  auto* ear = panel()->GetPrimaryMainFrame();
  EXPECT_EQ(net::ERR_ABORTED, NavigateChild(ear, srcdoc, kSetSrcdoc));

  const GURL made(kMadeFrame);
  ASSERT_EQ(net::OK,
            NavigateChild(ear, made, content::JsReplace(kSetChildUrl, made)));
  ASSERT_TRUE(content::WaitForLoadStop(panel()));
  auto* wrapper = content::ChildFrameAt(ear, 0);
  ASSERT_TRUE(wrapper);
  ASSERT_EQ(net::OK, NavigateChild(wrapper, srcdoc, kSetSrcdoc));
  constexpr char kClearSrcdoc[] =
      "document.getElementById('child').removeAttribute('srcdoc')";
  EXPECT_EQ(net::ERR_ABORTED,
            NavigateChild(wrapper, GURL("about:blank"), kClearSrcdoc));
  auto* inner = content::ChildFrameAt(wrapper, 0);
  ASSERT_TRUE(inner);
  EXPECT_EQ(srcdoc, inner->GetLastCommittedURL());
}

// Capture accepts this regular browser profile. This link is the older
// automation fixture; it is not what admits the page. An off-the-record
// profile stays refused.
class ThreadPanelAutomationLink : public magican::AutomationLink {
 public:
  explicit ThreadPanelAutomationLink(Profile* profile) : profile_(profile) {
    magican::SetAutomationLink(this);
  }

  ~ThreadPanelAutomationLink() override {
    if (magican::GetAutomationLink() == this) {
      magican::SetAutomationLink(nullptr);
    }
  }

  bool SendControlEvent(std::string_view,
                        const base::DictValue&) override {
    return false;
  }

  Profile* GetAutomationProfile() override { return profile_; }

 private:
  const raw_ptr<Profile> profile_;
};

class MagicanThreadPanelBrowserTest : public InProcessBrowserTest {
 public:
  MagicanThreadPanelBrowserTest() {
    // The fixture drives the development origin (the embedded test server),
    // which AU2.composer.77 made a floor host while the Composer bar is
    // enabled. Keep the bar off so the origin stays a legacy Thread host;
    // the floor-host policy is covered by the unit fixtures.
    feature_list_.InitWithFeatures(
        {chrome::features::kMagicanPhase3,
         chrome::features::kMagicanNativeAutomation},
        {chrome::features::kMagicanComposerBar});
  }

  void SetUpOnMainThread() override {
    embedded_test_server()->RegisterRequestHandler(base::BindRepeating(
        [](const net::test_server::HttpRequest& request)
            -> std::unique_ptr<net::test_server::HttpResponse> {
          auto response =
              std::make_unique<net::test_server::BasicHttpResponse>();
          response->set_content_type("text/html");
          response->set_content("<!doctype html><title>Thread fixture</title>");
          return response;
        }));
    ASSERT_TRUE(embedded_test_server()->Start());
    base::CommandLine::ForCurrentProcess()->AppendSwitchASCII(
        "magican-ui-origin",
        url::Origin::Create(embedded_test_server()->base_url()).Serialize());
    Profile* profile = browser()->GetProfile();
    ASSERT_TRUE(profile);
    automation_link_ = std::make_unique<ThreadPanelAutomationLink>(profile);
  }

  void TearDownOnMainThread() override {
    automation_link_.reset();
    InProcessBrowserTest::TearDownOnMainThread();
  }

 private:
  base::test::ScopedFeatureList feature_list_;
  std::unique_ptr<ThreadPanelAutomationLink> automation_link_;
};

IN_PROC_BROWSER_TEST_F(MagicanThreadPanelBrowserTest, PopupHasNoPanelOpener) {
  auto* coordinator = MagicanSidePanelCoordinator::From(browser());
  ASSERT_TRUE(coordinator);
  SidePanelUI::From(browser())->Show(
      SidePanelEntryKey(SidePanelEntryId::kMagican));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return coordinator->web_contents() != nullptr; }));
  auto* panel = coordinator->web_contents();
  ASSERT_TRUE(content::WaitForLoadStop(panel));
  ASSERT_EQ("/side-panel/thread", panel->GetLastCommittedURL().path());

  ui_test_utils::TabAddedWaiter popup_waiter(browser());
  const GURL popup_url = embedded_test_server()->GetURL("/popup");
  EXPECT_EQ(true, content::EvalJs(panel,
                                  content::JsReplace(
                                      "window.open($1, 'panel-popup') === null",
                                      popup_url)));
  auto* popup = popup_waiter.Wait();
  ASSERT_TRUE(content::WaitForLoadStop(popup));
  EXPECT_EQ(popup_url, popup->GetLastCommittedURL());
  EXPECT_FALSE(popup->HasOpener());
  auto* popup_site = popup->GetPrimaryMainFrame()->GetSiteInstance();
  EXPECT_FALSE(popup_site->IsRelatedSiteInstance(
      panel->GetPrimaryMainFrame()->GetSiteInstance()));
  EXPECT_EQ(true, content::EvalJs(popup, "window.opener === null"));
}

IN_PROC_BROWSER_TEST_F(MagicanThreadPanelBrowserTest,
                       BindingOmitsSelectionAcrossPrivateRegion) {
  // A different origin from the Magician UI with the same fixture response.
  const GURL source_url = embedded_test_server()->GetURL("localhost", "/page");
  ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), source_url));
  auto* source = browser()->GetTabStripModel()->GetActiveWebContents();
  ASSERT_TRUE(content::ExecJs(source, R"js(
    document.body.innerHTML = '<span>before</span>' +
        '<span data-private>private</span><span>after</span>';
    const [before, , after] = document.querySelectorAll('span');
    const range = document.createRange();
    range.setStart(before.firstChild, 1);
    range.setEnd(after.firstChild, 3);
    getSelection().addRange(range);
  )js"));
  base::test::TestFuture<std::unique_ptr<magican::ThreadBindingCapture>> result;
  magican::CaptureBindingForAction(*source, result.GetCallback());
  auto capture = result.Take();
  ASSERT_TRUE(capture);
  ASSERT_TRUE(capture->snapshot());
  EXPECT_FALSE(capture->snapshot()->context_text.has_value());

  ASSERT_TRUE(content::ExecJs(source,
                              "document.querySelector('[data-private]')."
                              "removeAttribute('data-private')"));
  magican::CaptureBindingForAction(*source, result.GetCallback());
  capture = result.Take();
  ASSERT_TRUE(capture);
  ASSERT_TRUE(capture->snapshot());
  ASSERT_TRUE(capture->snapshot()->context_text);
  EXPECT_EQ(*capture->snapshot()->context_text, "eforeprivateaft");
}

IN_PROC_BROWSER_TEST_F(MagicanThreadPanelBrowserTest,
                       ToolbarOpenLoadsToolDocumentWithoutThreadBinding) {
  ASSERT_TRUE(ui_test_utils::NavigateToURL(
      browser(), embedded_test_server()->GetURL("localhost", "/source")));
  auto* coordinator = MagicanSidePanelCoordinator::From(browser());
  ASSERT_TRUE(coordinator);
  SidePanelUI::From(browser())->Show(
      SidePanelEntryKey(SidePanelEntryId::kMagican),
      SidePanelOpenTrigger::kToolbarButton);
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return coordinator->web_contents() != nullptr; }));
  auto* panel = coordinator->web_contents();
  ASSERT_TRUE(content::WaitForLoadStop(panel));
  EXPECT_EQ("/side-panel", panel->GetLastCommittedURL().path());
  auto binding = coordinator->ReadThreadBinding(
      *panel->GetPrimaryMainFrame(), /*notify=*/false);
  EXPECT_FALSE(binding);
  EXPECT_FALSE(browser()->GetTabStripModel()->GetTabGroupForTab(0));
}

IN_PROC_BROWSER_TEST_F(MagicanThreadPanelBrowserTest,
                       AskWithoutFloorNeverOpensTheThreadPanel) {
  const GURL source_url = embedded_test_server()->GetURL("localhost", "/source");
  ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), source_url));
  auto* tabs = browser()->GetTabStripModel();
  auto* source = tabs->GetActiveWebContents();
  ASSERT_TRUE(content::ExecJs(source, R"js(
    document.body.textContent = 'original selection';
    const range = document.createRange();
    range.selectNodeContents(document.body);
    getSelection().removeAllRanges();
    getSelection().addRange(range);
  )js"));

  ASSERT_TRUE(magican::menus::ThreadAskHandler::TryOpen(
      source, source->GetPrimaryMainFrame(), /*require_selection=*/true));
  EXPECT_FALSE(magican::menus::ThreadAskHandler::TryOpen(
      source, /*selection_frame=*/nullptr, /*require_selection=*/false));
  auto* coordinator = MagicanSidePanelCoordinator::From(browser());
  ASSERT_TRUE(coordinator);
  EXPECT_FALSE(coordinator->web_contents());
}

// AU1.shell.F7 / SC5: an Ask whose capture refuses after it starts (here a
// selection Ask on a page with nothing selected) is still the floor's Ask.
// It shows the refusal toast and never opens the panel, instead of doing
// nothing.
IN_PROC_BROWSER_TEST_F(MagicanThreadPanelBrowserTest,
                       RefusedAskCaptureShowsTheAskUnavailableToast) {
  ASSERT_TRUE(ui_test_utils::NavigateToURL(
      browser(), embedded_test_server()->GetURL("localhost", "/source")));
  auto* source = browser()->GetTabStripModel()->GetActiveWebContents();
  ASSERT_TRUE(content::ExecJs(source, R"js(
    document.body.textContent = 'nothing selected';
    getSelection().removeAllRanges();
  )js"));
  auto* toasts = ToastController::From(browser());
  ASSERT_TRUE(toasts);
  ASSERT_FALSE(toasts->IsShowingToast());

  ASSERT_TRUE(magican::menus::ThreadAskHandler::TryOpen(
      source, source->GetPrimaryMainFrame(), /*require_selection=*/true));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return toasts->GetCurrentToastId() == ToastId::kMagicanAskUnavailable;
  }));
  auto* coordinator = MagicanSidePanelCoordinator::From(browser());
  ASSERT_TRUE(coordinator);
  EXPECT_FALSE(coordinator->web_contents());
}

IN_PROC_BROWSER_TEST_F(MagicanThreadPanelBrowserTest,
                       UncapturableMenuAskShowsTheAskUnavailableToast) {
  ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), GURL("about:blank")));
  auto* source = browser()->GetTabStripModel()->GetActiveWebContents();
  auto* toasts = ToastController::From(browser());
  ASSERT_TRUE(toasts);
  ASSERT_FALSE(toasts->IsShowingToast());

  EXPECT_FALSE(magican::menus::ThreadAskHandler::TryOpen(
      source, /*selection_frame=*/nullptr, /*require_selection=*/false,
      /*draft_prompt=*/std::string(), /*report_refusal=*/true));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return toasts->GetCurrentToastId() == ToastId::kMagicanAskUnavailable;
  }));
  auto* coordinator = MagicanSidePanelCoordinator::From(browser());
  ASSERT_TRUE(coordinator);
  EXPECT_FALSE(coordinator->web_contents());
}

IN_PROC_BROWSER_TEST_F(MagicanThreadPanelBrowserTest,
                       RetiredOmniboxThreadActionDoesNotOpenPanel) {
  ASSERT_TRUE(ui_test_utils::NavigateToURL(
      browser(), embedded_test_server()->GetURL("localhost", "/source")));
  auto* source = browser()->GetTabStripModel()->GetActiveWebContents();
  auto* coordinator = MagicanSidePanelCoordinator::From(browser());
  ASSERT_TRUE(coordinator);
  coordinator->BeginOmniboxThreadAction(source,
                                        chrome::mojom::ThreadActionKind::kDo);
  EXPECT_FALSE(coordinator->SubmitOmniboxThreadAction("Summarize the page"));
  EXPECT_FALSE(coordinator->web_contents());
}

IN_PROC_BROWSER_TEST_F(MagicanThreadPanelBrowserTest,
                       KeptPageLeavesSelectionForOneTurn) {
  const GURL source_url =
      embedded_test_server()->GetURL("localhost", "/source");
  ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), source_url));
  auto* source = browser()->GetTabStripModel()->GetActiveWebContents();
  ASSERT_EQ("one turn only", content::EvalJs(source, R"js(
    document.body.textContent = 'one turn only';
    getSelection().selectAllChildren(document.body);
    getSelection().toString();
  )js"));

  base::test::TestFuture<std::unique_ptr<magican::ThreadBindingCapture>> result;
  magican::CaptureBindingForKeptPage(*source, result.GetCallback());
  auto capture = result.Take();
  ASSERT_TRUE(capture && capture->snapshot());
  EXPECT_EQ(source_url.spec(), capture->snapshot()->url);
  EXPECT_FALSE(capture->snapshot()->context_text);
  EXPECT_FALSE(capture->snapshot()->frame_url);
  EXPECT_EQ(0u, capture->snapshot()->selected_text_length);

  magican::CaptureBindingForAction(*source, result.GetCallback());
  capture = result.Take();
  ASSERT_TRUE(capture && capture->snapshot() &&
              capture->snapshot()->context_text);
  EXPECT_EQ("one turn only", *capture->snapshot()->context_text);
}

class MagicanFloorPanelBrowserTest : public InProcessBrowserTest {
 public:
  MagicanFloorPanelBrowserTest() {
    feature_list_.InitAndEnableFeature(chrome::features::kMagicanComposerBar);
  }

  void SetUpCommandLine(base::CommandLine* command_line) override {
    // Set before the default browser constructs its coordinator so the test
    // exercises the development floor rather than the packaged origin.
    command_line->AppendSwitchASCII("magican-ui-origin", "http://127.0.0.1:9");
  }

 private:
  base::test::ScopedFeatureList feature_list_;
};

IN_PROC_BROWSER_TEST_F(MagicanFloorPanelBrowserTest,
                       FloorHostLeavesMagicanPanelEntryUnregistered) {
  ASSERT_TRUE(MagicanSidePanelCoordinator::UsesFloorChat());
  auto* registry = SidePanelRegistry::From(browser());
  ASSERT_TRUE(registry);
  EXPECT_EQ(nullptr, registry->GetEntryForKey(
                         SidePanelEntryKey(SidePanelEntryId::kMagican)));
  auto* coordinator = MagicanSidePanelCoordinator::From(browser());
  ASSERT_TRUE(coordinator);
  SidePanelUI* panel = SidePanelUI::From(browser());
  ASSERT_TRUE(panel);
  panel->Show(SidePanelEntryKey(SidePanelEntryId::kMagican));
  EXPECT_FALSE(panel->IsSidePanelShowing());
  EXPECT_FALSE(coordinator->web_contents());
  panel->Toggle(SidePanelEntryKey(SidePanelEntryId::kMagican),
                SidePanelOpenTrigger::kToolbarButton);
  EXPECT_FALSE(panel->IsSidePanelShowing());
  EXPECT_FALSE(coordinator->web_contents());
}

}  // namespace
