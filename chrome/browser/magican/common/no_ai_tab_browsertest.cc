// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/common/no_ai_tab.h"

#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/run_loop.h"
#include "base/test/test_future.h"
#include "chrome/browser/magican/menus/contextual_assist_control.h"
#include "chrome/browser/magican/menus/visible_tab_capture.h"
#include "chrome/browser/magican/purposes/tab_purposes.h"
#include "chrome/browser/magican/thread_binding/binding_capture.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/alert/tab_alert_controller.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "chrome/test/base/ui_test_utils.h"
#include "components/tabs/public/tab_alert.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/devtools_agent_host_client.h"
#include "content/public/browser/web_contents.h"
#include "content/public/common/buildflags.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "net/dns/mock_host_resolver.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

#if BUILDFLAG(ENABLE_DEVTOOLS_FRONTEND)
#include "chrome/browser/devtools/devtools_window.h"
#include "chrome/browser/devtools/devtools_window_testing.h"
#endif

namespace magican {
namespace {

class TestDevToolsClient final : public content::DevToolsAgentHostClient {
 public:
  explicit TestDevToolsClient(AttachmentSource source) : source_(source) {}
  ~TestDevToolsClient() override = default;
  std::string GetTypeForMetrics() override { return "NoAiTabTest"; }
  AttachmentSource GetAttachmentSource() override { return source_; }
  void DispatchProtocolMessage(content::DevToolsAgentHost* host,
                               base::span<const uint8_t> message) override {}
  void AgentHostClosed(content::DevToolsAgentHost* host) override {
    was_closed_ = true;
  }
  bool was_closed() const { return was_closed_; }

 private:
  AttachmentSource source_;
  bool was_closed_ = false;
};

scoped_refptr<content::DevToolsAgentHost> FindWorkerTarget(
    std::string_view type,
    const GURL& url) {
  for (auto& host : content::DevToolsAgentHost::GetOrCreateAll()) {
    if (host->GetType() == type && host->GetURL() == url) {
      return host;
    }
  }
  return nullptr;
}

void ExpectWorkerAttachment(content::DevToolsAgentHost& host,
                            TestDevToolsClient::AttachmentSource source,
                            bool expected) {
  TestDevToolsClient client(source);
  const bool attached = host.AttachClient(&client);
  EXPECT_EQ(attached, expected);
  if (attached) {
    EXPECT_TRUE(host.DetachClient(&client));
  }
}

class NoAiTabBrowserTest : public InProcessBrowserTest,
                           public testing::WithParamInterface<bool> {
 protected:
  void SetUpOnMainThread() override {
    host_resolver()->AddRule("*", "127.0.0.1");
    embedded_test_server()->ServeFilesFromSourceDirectory("content/test/data");
    ASSERT_TRUE(embedded_test_server()->Start());
  }

  BrowserWindowInterface* Window() {
    return GetParam() ? CreateIncognitoBrowser(browser()->GetProfile())
                      : browser();
  }
};

IN_PROC_BROWSER_TEST_P(NoAiTabBrowserTest,
                       KeepsStateAcrossNavigationAndDiscard) {
  auto* window = Window();
  auto* strip = window->GetTabStripModel();
  auto* contents = strip->GetActiveWebContents();
  SetNoAiTab(contents, true);
  ASSERT_TRUE(ui_test_utils::NavigateToURL(
      window, embedded_test_server()->GetURL("/title1.html")));
  EXPECT_TRUE(NoAiTab(contents));
  EXPECT_TRUE(tabs::TabAlertController::From(strip->GetActiveTab())
                  ->IsAlertActive(tabs::TabAlert::kMagicanNoAi));

  auto replacement = content::WebContents::Create(
      content::WebContents::CreateParams(window->GetProfile()));
  auto* replaced = replacement.get();
  auto discarded = strip->DiscardWebContents(contents, std::move(replacement));
  ASSERT_EQ(contents, discarded.get());
  EXPECT_TRUE(NoAiTab(replaced));
  EXPECT_TRUE(tabs::TabAlertController::From(strip->GetActiveTab())
                  ->IsAlertActive(tabs::TabAlert::kMagicanNoAi));
}

IN_PROC_BROWSER_TEST_P(NoAiTabBrowserTest, NewTabsAndNoOpenerPopupsInherit) {
  auto* window = Window();
  ASSERT_TRUE(ui_test_utils::NavigateToURL(
      window, embedded_test_server()->GetURL("/title1.html")));
  auto* opener = window->GetTabStripModel()->GetActiveWebContents();
  SetNoAiTab(opener, true);
  // The observer records one contents and stays registered until it dies.
  // chrome::NewTab below creates another, so the observer has to be gone first.
  content::WebContents* popup = nullptr;
  {
    content::WebContentsAddedObserver opened;
    ASSERT_TRUE(content::ExecJs(
        opener, "window.open('/title2.html', '_blank', 'noopener')"));
    popup = opened.GetWebContents();
  }
  ASSERT_NE(opener, popup);
  EXPECT_TRUE(NoAiTab(popup));

  chrome::NewTab(window, NewTabTypes::kNewTabCommand);
  auto* new_tab = window->GetTabStripModel()->GetActiveWebContents();
  ASSERT_NE(opener, new_tab);
  ASSERT_NE(popup, new_tab);
  EXPECT_TRUE(NoAiTab(new_tab));
}

IN_PROC_BROWSER_TEST_P(NoAiTabBrowserTest, SiteRuleAndExplicitOff) {
  const GURL origin =
      embedded_test_server()->GetURL("sub.example.test", "/title1.html");
  ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), origin));
  auto* original = browser()->GetTabStripModel()->GetActiveWebContents();
  ASSERT_TRUE(CanChangeNoAiSiteRule(original));
  ToggleNoAiSiteRule(original);
  EXPECT_TRUE(HasNoAiSiteRule(original));
  EXPECT_TRUE(NoAiTab(original));
  EXPECT_FALSE(
      SetNoAiSiteRule(*browser()->GetProfile(), GURL("https://co.uk"), true));
  EXPECT_FALSE(SetNoAiSiteRule(*browser()->GetProfile(),
                               GURL("http://localhost:3002"), true));

  Profile* profile = browser()->GetProfile();
  auto* window =
      GetParam() ? CreateIncognitoBrowser(profile) : CreateBrowser(profile);
  auto* contents = window->GetTabStripModel()->GetActiveWebContents();
  ASSERT_TRUE(ui_test_utils::NavigateToURL(
      window,
      embedded_test_server()->GetURL("other.example.test", "/title2.html")));
  EXPECT_TRUE(NoAiTab(contents));
  EXPECT_EQ(CanChangeNoAiSiteRule(contents), !GetParam());

  SetNoAiTab(contents, false);
  auto replacement = content::WebContents::Create(
      content::WebContents::CreateParams(window->GetProfile()));
  auto* replaced = replacement.get();
  auto discarded = window->GetTabStripModel()->DiscardWebContents(
      contents, std::move(replacement));
  ASSERT_EQ(contents, discarded.get());
  ASSERT_TRUE(ui_test_utils::NavigateToURL(window, origin));
  EXPECT_FALSE(NoAiTab(replaced));
  EXPECT_EQ("off", NoAiTabSessionValue(replaced));
}

IN_PROC_BROWSER_TEST_P(NoAiTabBrowserTest, RestoresPrivacyBeforeNavigation) {
  auto* window = Window();
  auto restored = content::WebContents::Create(
      content::WebContents::CreateParams(window->GetProfile()));
  RestoreNoAiTabSessionValue(restored.get(), "on");
  EXPECT_TRUE(NoAiTab(restored.get()));
  RestoreNoAiTabSessionValue(restored.get(), "off");
  EXPECT_FALSE(NoAiTab(restored.get()));
  EXPECT_EQ("off", NoAiTabSessionValue(restored.get()));
}

IN_PROC_BROWSER_TEST_P(NoAiTabBrowserTest, DetachesOnlyRestrictedClients) {
  auto* window = Window();
  ASSERT_TRUE(ui_test_utils::NavigateToURL(
      window, embedded_test_server()->GetURL("/title1.html")));
  auto* contents = window->GetTabStripModel()->GetActiveWebContents();
  auto host = content::DevToolsAgentHost::GetOrCreateFor(contents);
  ASSERT_TRUE(content::ExecJs(
      contents, "document.cookie = 'no_ai_test=present; path=/';"));

  using Source = content::DevToolsAgentHostClient::AttachmentSource;
  TestDevToolsClient automation(Source::kEmbedderAutomation);
  TestDevToolsClient remote(Source::kRemoteDebugger);
  TestDevToolsClient unspecified(Source::kUnspecified);
  TestDevToolsClient extension(Source::kExtensionDebugger);
  TestDevToolsClient devtools(Source::kDevToolsWindow);
  EXPECT_TRUE(host->AttachClient(&automation));
  EXPECT_TRUE(host->AttachClient(&remote));
  EXPECT_TRUE(host->AttachClient(&unspecified));
  EXPECT_TRUE(host->AttachClient(&extension));

  const auto pending = GetNoAiCancellation(contents);
  SetNoAiTab(contents, true);
  EXPECT_TRUE(pending->data.IsSet());
  EXPECT_TRUE(automation.was_closed());
  EXPECT_TRUE(remote.was_closed());
  EXPECT_TRUE(unspecified.was_closed());
  EXPECT_FALSE(extension.was_closed());
  EXPECT_FALSE(host->AttachClient(&automation));
  EXPECT_FALSE(host->AttachClient(&remote));
  EXPECT_FALSE(host->AttachClient(&unspecified));
  EXPECT_TRUE(host->AttachClient(&devtools));
  EXPECT_EQ("no_ai_test=present", content::EvalJs(contents, "document.cookie"));
  EXPECT_EQ(contents, window->GetTabStripModel()->GetActiveWebContents());
  SetNoAiTab(contents, false);
  EXPECT_TRUE(pending->data.IsSet());
  EXPECT_FALSE(GetNoAiCancellation(contents)->data.IsSet());

  EXPECT_TRUE(host->DetachClient(&extension));
  EXPECT_TRUE(host->DetachClient(&devtools));
  EXPECT_FALSE(host->IsAttached());
}

IN_PROC_BROWSER_TEST_P(NoAiTabBrowserTest, ServiceWorkerRespectsClientPrivacy) {
  using Host = content::DevToolsAgentHost;
  using Source = TestDevToolsClient::AttachmentSource;
  auto* window = Window();
  ASSERT_TRUE(ui_test_utils::NavigateToURL(
      window, embedded_test_server()->GetURL("/service_worker/empty.html")));
  auto* controlled = window->GetTabStripModel()->GetActiveWebContents();
  constexpr char kWorkerPath[] =
      "/service_worker/skip_waiting_and_clients_claim_worker.js";
  ASSERT_TRUE(content::ExecJs(controlled, content::JsReplace(R"(
        (async () => {
          await navigator.serviceWorker.register($1);
          await navigator.serviceWorker.ready;
          if (!navigator.serviceWorker.controller) {
            await new Promise(resolve => navigator.serviceWorker.addEventListener(
                'controllerchange', resolve, {once: true}));
          }
        })()
      )",
                                                             kWorkerPath)));
  auto worker = FindWorkerTarget(Host::kTypeServiceWorker,
                                 embedded_test_server()->GetURL(kWorkerPath));
  ASSERT_TRUE(worker);

  TestDevToolsClient remote(Source::kRemoteDebugger);
  ASSERT_TRUE(worker->AttachClient(&remote));
  SetNoAiTab(controlled, true);
  EXPECT_TRUE(remote.was_closed());
  worker->DetachClient(&remote);
  ExpectWorkerAttachment(*worker, Source::kRemoteDebugger, false);
  ExpectWorkerAttachment(*worker, Source::kUnspecified, false);
  ExpectWorkerAttachment(*worker, Source::kEmbedderAutomation, false);
  ExpectWorkerAttachment(*worker, Source::kDevToolsWindow, true);
  ExpectWorkerAttachment(*worker, Source::kExtensionDebugger, true);
  SetNoAiTab(controlled, false);

  // A tab outside the registration's scope is still a window client at the
  // same storage key. Test entering that key with No AI already enabled,
  // since no privacy toggle runs when those clients change.
  chrome::NewTab(window, NewTabTypes::kNewTabCommand);
  auto* other = window->GetTabStripModel()->GetActiveWebContents();
  SetNoAiTab(other, true);
  TestDevToolsClient before_navigation(Source::kRemoteDebugger);
  ASSERT_TRUE(worker->AttachClient(&before_navigation));
  EXPECT_TRUE(ui_test_utils::NavigateToURL(
      window, embedded_test_server()->GetURL("/title1.html")));
  EXPECT_EQ(true, content::EvalJs(
                      other, "navigator.serviceWorker.controller === null"));
  constexpr std::string_view kEnableRuntime =
      R"({"id":1,"method":"Runtime.enable"})";
  worker->DispatchProtocolMessage(&before_navigation,
                                  base::as_byte_span(kEnableRuntime));
  base::RunLoop().RunUntilIdle();
  EXPECT_TRUE(before_navigation.was_closed());
  worker->DetachClient(&before_navigation);
  ExpectWorkerAttachment(*worker, Source::kRemoteDebugger, false);

  SetNoAiTab(other, false);
  ExpectWorkerAttachment(*worker, Source::kRemoteDebugger, true);
}

IN_PROC_BROWSER_TEST_P(NoAiTabBrowserTest, SharedWorkerRespectsClientPrivacy) {
  using Host = content::DevToolsAgentHost;
  using Source = TestDevToolsClient::AttachmentSource;
  auto* window = Window();
  ASSERT_TRUE(ui_test_utils::NavigateToURL(
      window, embedded_test_server()->GetURL("/title1.html")));
  auto* contents = window->GetTabStripModel()->GetActiveWebContents();
  constexpr char kWorkerPath[] = "/devtools/shared_worker.js";
  ASSERT_EQ("reply ready",
            content::EvalJs(contents, content::JsReplace(R"(
        (async () => {
          window.testWorker = new SharedWorker($1);
          const port = window.testWorker.port;
          const reply = new Promise(resolve => {
            port.onmessage = event => resolve(event.data);
          });
          port.postMessage('ready');
          return reply;
        })()
      )",
                                                         kWorkerPath)));
  auto worker = FindWorkerTarget(Host::kTypeSharedWorker,
                                 embedded_test_server()->GetURL(kWorkerPath));
  ASSERT_TRUE(worker);
  TestDevToolsClient remote(Source::kRemoteDebugger);
  ASSERT_TRUE(worker->AttachClient(&remote));
  SetNoAiTab(contents, true);
  EXPECT_TRUE(remote.was_closed());
  worker->DetachClient(&remote);
  ExpectWorkerAttachment(*worker, Source::kRemoteDebugger, false);
  ExpectWorkerAttachment(*worker, Source::kDevToolsWindow, true);

  SetNoAiTab(contents, false);
  ExpectWorkerAttachment(*worker, Source::kRemoteDebugger, true);
}

IN_PROC_BROWSER_TEST_P(NoAiTabBrowserTest, RefusesNativePageCapture) {
  auto* window = Window();
  ASSERT_TRUE(ui_test_utils::NavigateToURL(
      window, embedded_test_server()->GetURL("/title1.html")));
  auto* contents = window->GetTabStripModel()->GetActiveWebContents();
  SetNoAiTab(contents, true);

  EXPECT_FALSE(CanCaptureThreadBinding(*contents));
  base::test::TestFuture<std::unique_ptr<ThreadBindingCapture>> binding;
  CaptureBindingForAction(*contents, binding.GetCallback());
  EXPECT_FALSE(binding.Get());
  EXPECT_FALSE(
      static_cast<bool>(purposes::ProtectTabWhilePurposeActive(*contents)));
  EXPECT_FALSE(purposes::HasLivePurposeWork(*contents));

  base::test::TestFuture<menus::ControlResult> probe;
  menus::ProbeContextualAssist(window->GetProfile(), probe.GetCallback());
  ASSERT_TRUE(probe.Get().has_value());
  EXPECT_EQ(probe.Get()->FindBool("eligible"), false);

  base::test::TestFuture<base::expected<std::string, std::string>> png;
  menus::CaptureVisibleTabPng(
      contents, base::BindRepeating([] { return true; }),
      base::MakeRefCounted<menus::VisibleTabCaptureCancellation>(),
      png.GetCallback());
  ASSERT_FALSE(png.Get().has_value());
  EXPECT_EQ(png.Get().error(), "Capture target is no longer current");
}

#if BUILDFLAG(ENABLE_DEVTOOLS_FRONTEND)
IN_PROC_BROWSER_TEST_P(NoAiTabBrowserTest, RemoteCannotAttachToLocalFrontend) {
  auto* window = Window();
  ASSERT_TRUE(ui_test_utils::NavigateToURL(
      window, embedded_test_server()->GetURL("/title1.html")));
  auto* contents = window->GetTabStripModel()->GetActiveWebContents();
  auto* devtools = DevToolsWindowTesting::OpenDevToolsWindowSync(
      contents, /*is_docked=*/true);
  ASSERT_TRUE(devtools);
  auto frontend = content::DevToolsAgentHost::GetOrCreateFor(
      devtools->GetDevToolsWebContents());
  ASSERT_TRUE(frontend);
  SetNoAiTab(contents, true);

  TestDevToolsClient remote(
      TestDevToolsClient::AttachmentSource::kRemoteDebugger);
  const bool attached = frontend->AttachClient(&remote);
  EXPECT_FALSE(attached);
  if (attached) {
    frontend->DetachClient(&remote);
  }
  EXPECT_EQ(contents, devtools->GetInspectedWebContents());
  DevToolsWindowTesting::CloseDevToolsWindowSync(devtools);
}
#endif

INSTANTIATE_TEST_SUITE_P(RegularAndIncognito,
                         NoAiTabBrowserTest,
                         testing::Bool());

}  // namespace
}  // namespace magican
