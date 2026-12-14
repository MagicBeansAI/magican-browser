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
#include "chrome/browser/ui/side_panel/side_panel_ui.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/magican_features.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "chrome/test/base/ui_test_utils.h"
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
    features_.InitWithFeatures({chrome::features::kMagicanNativeAutomation,
                               chrome::features::kMagicanEverydayMagic,
                               chrome::features::kMagicanEverydayMagicFrames},
                              {});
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
                       BareToolbarOpenOnlyPublishesTheCapture) {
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
  auto& frame = *panel->GetPrimaryMainFrame();
  ASSERT_TRUE(base::test::RunUntil([&] {
    auto binding = coordinator->ReadThreadBinding(frame, /*notify=*/false);
    return binding && binding->snapshot;
  }));
  EXPECT_FALSE(coordinator->TakeThreadAction(frame));
  EXPECT_FALSE(coordinator->TakeThreadAction(frame, /*claim_ask=*/true));
  EXPECT_FALSE(browser()->GetTabStripModel()->GetTabGroupForTab(0));
}

IN_PROC_BROWSER_TEST_F(MagicanThreadPanelBrowserTest,
                       CapturedAskKeepsItsSelectionAfterTabSwitch) {
  const GURL source_url = embedded_test_server()->GetURL("localhost", "/source");
  ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), source_url));
  ASSERT_TRUE(ui_test_utils::NavigateToURLWithDisposition(
      browser(), embedded_test_server()->GetURL("localhost", "/other"),
      WindowOpenDisposition::NEW_BACKGROUND_TAB,
      ui_test_utils::BROWSER_TEST_WAIT_FOR_LOAD_STOP));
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
  // Switch before running the selection script's reply on the UI sequence.
  tabs->ActivateTabAt(1);
  ASSERT_NE(source, tabs->GetActiveWebContents());

  auto* coordinator = MagicanSidePanelCoordinator::From(browser());
  ASSERT_TRUE(coordinator);
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return coordinator->web_contents() != nullptr; }));
  auto* panel = coordinator->web_contents();
  ASSERT_TRUE(content::WaitForLoadStop(panel));
  auto& frame = *panel->GetPrimaryMainFrame();
  auto update = coordinator->ReadThreadBinding(frame, /*notify=*/false);
  ASSERT_TRUE(update && update->snapshot);
  EXPECT_EQ(source_url.spec(), update->snapshot->url);
  auto ask = coordinator->TakeThreadAction(frame, /*claim_ask=*/true);
  ASSERT_TRUE(ask && ask->binding);
  EXPECT_EQ(source_url.spec(), ask->binding->url);
  ASSERT_TRUE(ask->binding->context_text);
  EXPECT_EQ("original selection", *ask->binding->context_text);
  EXPECT_FALSE(coordinator->TakeThreadAction(frame, /*claim_ask=*/true));
}

IN_PROC_BROWSER_TEST_F(MagicanThreadPanelBrowserTest,
                       PageAskDoesNotTakeAnExistingSelection) {
  const GURL source_url =
      embedded_test_server()->GetURL("localhost", "/source");
  ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), source_url));
  auto* source = browser()->GetTabStripModel()->GetActiveWebContents();
  ASSERT_TRUE(content::ExecJs(source, R"js(
    document.body.textContent = 'an unrelated selection';
    const range = document.createRange();
    range.selectNodeContents(document.body);
    getSelection().removeAllRanges();
    getSelection().addRange(range);
  )js"));

  ASSERT_TRUE(magican::menus::ThreadAskHandler::TryOpen(
      source, /*selection_frame=*/nullptr, /*require_selection=*/false));
  auto* coordinator = MagicanSidePanelCoordinator::From(browser());
  ASSERT_TRUE(coordinator);
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return coordinator->web_contents() != nullptr; }));
  auto* panel = coordinator->web_contents();
  ASSERT_TRUE(content::WaitForLoadStop(panel));
  auto& frame = *panel->GetPrimaryMainFrame();
  auto ask = coordinator->TakeThreadAction(frame, /*claim_ask=*/true);
  ASSERT_TRUE(ask && ask->binding);
  EXPECT_EQ(source_url.spec(), ask->binding->url);
  EXPECT_FALSE(ask->binding->context_text.has_value());
  EXPECT_FALSE(coordinator->TakeThreadAction(frame, /*claim_ask=*/true));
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

IN_PROC_BROWSER_TEST_F(MagicanThreadPanelBrowserTest,
                       PurposeRequiresTheClaimingDocumentAndGeneration) {
  ASSERT_TRUE(ui_test_utils::NavigateToURL(
      browser(), embedded_test_server()->GetURL("localhost", "/source")));
  auto* tabs = browser()->GetTabStripModel();
  auto* source = tabs->GetActiveWebContents();
  auto* coordinator = MagicanSidePanelCoordinator::From(browser());
  ASSERT_TRUE(coordinator);
  coordinator->BeginOmniboxThreadAction(source,
                                        chrome::mojom::ThreadActionKind::kDo);
  ASSERT_TRUE(coordinator->SubmitOmniboxThreadAction("Summarize the page"));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return coordinator->web_contents() != nullptr; }));
  auto* panel = coordinator->web_contents();
  ASSERT_TRUE(content::WaitForLoadStop(panel));
  auto& frame = *panel->GetPrimaryMainFrame();
  EXPECT_FALSE(coordinator->TakeThreadAction(*source->GetPrimaryMainFrame()));
  auto action = coordinator->TakeThreadAction(frame);
  ASSERT_TRUE(action);
  ASSERT_TRUE(action->binding);
  EXPECT_EQ(action->prompt, "Summarize the page");
  EXPECT_FALSE(coordinator->TakeThreadAction(frame));

  coordinator->ReportThreadPurpose(*source->GetPrimaryMainFrame(),
                                   action->generation, "execution", "owner",
                                   "desk", /*live=*/false);
  coordinator->ReportThreadPurpose(frame, action->generation + "0", "execution",
                                   "owner", "desk",
                                   /*live=*/false);
  EXPECT_FALSE(tabs->GetTabGroupForTab(0));

  coordinator->ReportThreadPurpose(frame, action->generation, "execution",
                                   "owner", "desk", /*live=*/false);
  EXPECT_TRUE(tabs->GetTabGroupForTab(0));
}

IN_PROC_BROWSER_TEST_F(MagicanThreadPanelBrowserTest,
                       SourceNavigationKeepsTheSubmittedPromptUnbound) {
  ASSERT_TRUE(ui_test_utils::NavigateToURL(
      browser(), embedded_test_server()->GetURL("localhost", "/source")));
  auto* source = browser()->GetTabStripModel()->GetActiveWebContents();
  auto* coordinator = MagicanSidePanelCoordinator::From(browser());
  ASSERT_TRUE(coordinator);
  coordinator->BeginOmniboxThreadAction(
      source, chrome::mojom::ThreadActionKind::kTeach);
  ASSERT_TRUE(ui_test_utils::NavigateToURL(
      browser(), embedded_test_server()->GetURL("localhost", "/next")));
  ASSERT_TRUE(coordinator->SubmitOmniboxThreadAction("Teach this workflow"));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return coordinator->web_contents() != nullptr; }));
  auto* panel = coordinator->web_contents();
  ASSERT_TRUE(content::WaitForLoadStop(panel));
  auto action = coordinator->TakeThreadAction(*panel->GetPrimaryMainFrame());
  ASSERT_TRUE(action);
  EXPECT_EQ(action->prompt, "Teach this workflow");
  EXPECT_FALSE(action->binding);
}

}  // namespace
