// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <atomic>
#include <memory>
#include <optional>
#include <string>

#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/scoped_environment_variable_override.h"
#include "base/strings/string_number_conversions.h"
#include "base/test/scoped_command_line.h"
#include "base/test/scoped_feature_list.h"
#include "base/threading/thread_restrictions.h"
#include "chrome/browser/ui/chrome_pages.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/webui_url_constants.h"
#include "chrome/test/base/chrome_test_utils.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "chrome/test/base/ui_test_utils.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/page_navigator.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "content/public/test/test_navigation_observer.h"
#include "net/http/http_status_code.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "net/test/embedded_test_server/http_request.h"
#include "net/test/embedded_test_server/http_response.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "url/gurl.h"

namespace {

std::unique_ptr<net::test_server::HttpResponse> ServePage(
    std::shared_ptr<std::atomic_bool> healthy,
    const net::test_server::HttpRequest& request) {
  auto reply = std::make_unique<net::test_server::BasicHttpResponse>();
  reply->set_code(request.relative_url == "/health" && !healthy->load()
                      ? net::HTTP_SERVICE_UNAVAILABLE
                      : net::HTTP_OK);
  reply->set_content_type("text/html");
  reply->set_content(
      "<!doctype html><title>Settings admission fixture</title>");
  return reply;
}

class MagicanSettingsBrowserTest : public InProcessBrowserTest {
 protected:
  void SetUpInProcessBrowserTestFixture() override {
    ASSERT_TRUE(home_.CreateUniqueTempDir());
    home_override_.emplace("HOME", home_.GetPath().value());
  }

  void SetUpOnMainThread() override {
    embedded_test_server()->RegisterRequestHandler(
        base::BindRepeating(&ServePage, healthy_));
    ASSERT_TRUE(embedded_test_server()->Start());
  }

  void UseUiOverride() {
    command_line_.GetProcessCommandLine()->AppendSwitchASCII(
        "magican-ui-origin", embedded_test_server()->base_url().spec());
  }

  void SelectPort(int port) {
    base::ScopedAllowBlockingForTesting allow_blocking;
    const base::FilePath config = home_.GetPath()
                                      .AppendASCII("Library")
                                      .AppendASCII("Application Support")
                                      .AppendASCII("dev.magician.desktop")
                                      .AppendASCII("config");
    ASSERT_TRUE(base::CreateDirectory(config));
    ASSERT_TRUE(base::WriteFile(
        config.AppendASCII("magician.toml"),
        "[network]\nmagician_port = " + base::NumberToString(port) + "\n"));
  }

  void SetHealthy(bool healthy) { healthy_->store(healthy); }

  content::WebContents* Tab() {
    return chrome_test_utils::GetActiveWebContents(this);
  }

  void WaitForBridge() {
    EXPECT_EQ(true, content::EvalJs(Tab(), R"(
      new Promise(resolve => {
        if (window.magicanHost) {
          resolve(true);
        } else {
          addEventListener('magicanhostready', () => resolve(!!window.magicanHost),
                           {once: true});
        }
      })
    )"));
  }

 private:
  base::ScopedTempDir home_;
  std::optional<base::ScopedEnvironmentVariableOverride> home_override_;
  base::test::ScopedCommandLine command_line_;
  std::shared_ptr<std::atomic_bool> healthy_ =
      std::make_shared<std::atomic_bool>(true);
};

IN_PROC_BROWSER_TEST_F(MagicanSettingsBrowserTest,
                       SettingsAdmissionTracksThePrimaryDocument) {
  UseUiOverride();
  ASSERT_TRUE(ui_test_utils::NavigateToURL(
      browser(), embedded_test_server()->GetURL("/settings")));
  ASSERT_NO_FATAL_FAILURE(WaitForBridge());
  EXPECT_EQ(false, content::EvalJs(Tab(), R"(
    history.replaceState({}, '', '/unrelated');
    window.magicanHost.credentialStatus().then(reply => reply.ok)
  )"));

  ASSERT_TRUE(ui_test_utils::NavigateToURL(
      browser(), embedded_test_server()->GetURL("/different-document")));
  EXPECT_EQ("undefined", content::EvalJs(Tab(), R"(
    history.replaceState({}, '', '/settings');
    typeof window.magicanHost
  )"));
  EXPECT_EQ("undefined", content::EvalJs(Tab(), R"(
    new Promise(resolve => {
      const frame = document.createElement('iframe');
      frame.onload = () => resolve(typeof frame.contentWindow.magicanHost);
      frame.src = '/settings';
      document.body.appendChild(frame);
    })
  )"));
}

IN_PROC_BROWSER_TEST_F(MagicanSettingsBrowserTest,
                       SelectedSettingsRequireCurrentConnection) {
  const int port = embedded_test_server()->base_url().EffectiveIntPort();
  ASSERT_NO_FATAL_FAILURE(SelectPort(port));
  ASSERT_TRUE(ui_test_utils::NavigateToURL(
      browser(), embedded_test_server()->GetURL("/settings")));
  ASSERT_NO_FATAL_FAILURE(WaitForBridge());
  constexpr char kReadSettings[] = "magicanHost.settingsGet().then(r => r.ok)";
  EXPECT_EQ(true, content::EvalJs(Tab(), kReadSettings));

  SetHealthy(false);
  EXPECT_EQ(false, content::EvalJs(Tab(), kReadSettings));
  SetHealthy(true);
  EXPECT_EQ(true, content::EvalJs(Tab(), kReadSettings));

  ASSERT_NO_FATAL_FAILURE(SelectPort(port == 3002 ? 3003 : 3002));
  EXPECT_EQ(false, content::EvalJs(Tab(), kReadSettings));
}

IN_PROC_BROWSER_TEST_F(MagicanSettingsBrowserTest,
                       LocalStateScopesAndCompareAndSet) {
  ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(),
                                           GURL("chrome://magican-settings/")));
  // The bundled page assigns magicanHost after load stop.
  ASSERT_NO_FATAL_FAILURE(WaitForBridge());
  EXPECT_EQ(true, content::EvalJs(Tab(), R"(
    (async () => {
      const {sendWithPromise} = await import('chrome://resources/js/cr.js');
      const origin = 'http://127.0.0.1:3002';
      const key = {origin, scope: 'owner/home'};
      const first = await magicanHost.onboardingProgressGet(key);
      const changed = await magicanHost.onboardingProgressPatch(key, {
        setupStarted: true,
      });
      const stale = await sendWithPromise('magicanInvoke',
          'onboardingProgressPatch', {
            key, patch: {completed: true}, expectedRevision: first.revision,
          });
      const current = await magicanHost.onboardingProgressGet(key);
      const other = await magicanHost.onboardingProgressGet({
        origin, scope: 'owner/other',
      });
      const foreign = await magicanHost.onboardingProgressGet({
        origin: 'http://localhost:3002', scope: key.scope,
      });

      const desktop = {origin, principal: 'owner', workspace: 'home',
                       threadId: 'notes'};
      const choice = await magicanHost.desktopConversationSelect(
          desktop, 's1', {reason: 'select'});
      const lateResume = await magicanHost.desktopConversationSelect(
          desktop, 's2', {reason: 'resume', expectedSessionId: null});
      const repeated = await magicanHost.desktopConversationSelect(
          desktop, 's1', {reason: 'select'});
      const saved = await magicanHost.desktopConversationGet(desktop);
      return first.ok && !first.progress.setupStarted && changed.ok &&
          !stale.ok && current.progress.setupStarted &&
          !current.progress.completed && !other.progress.setupStarted &&
          !foreign.ok && choice.changed && !lateResume.ok &&
          repeated.ok && !repeated.changed && saved.sessionId === 's1';
    })()
  )"));
}

IN_PROC_BROWSER_TEST_F(MagicanSettingsBrowserTest,
                       EdgeBrowserControlAcceptsOnlyOneBoolean) {
  ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(),
                                           GURL("chrome://magican-settings/")));
  ASSERT_NO_FATAL_FAILURE(WaitForBridge());
  EXPECT_EQ(true, content::EvalJs(Tab(), R"(
    (async () => {
      const {sendWithPromise} = await import('chrome://resources/js/cr.js');
      const invoke = args =>
          sendWithPromise('magicanInvoke', 'setEdgeBrowserControl', args);
      const off = await magicanHost.setEdgeBrowserControl(false);
      const on = await invoke({allowed: true});
      const missing = await invoke({});
      const string = await invoke({allowed: 'false'});
      const extra = await invoke({allowed: false, device: 'other'});
      const badArguments = 'Invalid Magican Settings arguments';
      const ownerGate =
          'Select an Edge action in Settings while the browser owns Edge';
      return off.error === ownerGate && on.error === ownerGate &&
          missing.error === badArguments && string.error === badArguments &&
          extra.error === badArguments;
    })()
  )"));
}

IN_PROC_BROWSER_TEST_F(MagicanSettingsBrowserTest,
                       SetupOnlyGetsItsLocalStateCommands) {
  ASSERT_TRUE(
      ui_test_utils::NavigateToURL(browser(), GURL("chrome://magican-setup/")));
  ASSERT_NO_FATAL_FAILURE(WaitForBridge());
  EXPECT_EQ(true, content::EvalJs(Tab(), R"(
    (async () => {
      const origin = 'http://127.0.0.1:3002';
      const progress = await magicanHost.onboardingProgressGet({
        origin, scope: 'owner/home',
      });
      const choice = await magicanHost.desktopConversationGet({
        origin, principal: 'owner', workspace: 'home', threadId: 'notes',
      });
      const settings = await magicanHost.settingsGet();
      return progress.ok && !choice.ok && !settings.ok;
    })()
  )"));
}

IN_PROC_BROWSER_TEST_F(MagicanSettingsBrowserTest,
                       ThisMacGetsItsRuntimeCommands) {
  ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(),
                                           GURL("chrome://magican-settings/")));
  ASSERT_NO_FATAL_FAILURE(WaitForBridge());
  // No click anywhere in this script, so nothing changes this Mac's runtime.
  EXPECT_EQ(true, content::EvalJs(Tab(), R"(
    (async () => {
      const {sendWithPromise} = await import('chrome://resources/js/cr.js');
      const runtime = (command, args = {}) =>
          sendWithPromise('magicanRuntimeInvoke', command, args);
      const refusal = promise =>
          promise.then(() => 'answered', error => error);
      const status = await runtime('get_status');
      const review = await refusal(runtime('get_uninstall_data_paths'));
      const start = await refusal(runtime('start_container'));
      const free = await refusal(runtime('free_ports', {ports: [3002]}));
      const stop = await refusal(runtime('stop_container'));
      const settings = await refusal(runtime('settingsGet'));
      // The settings dispatcher's channel answers these with an {ok, error}
      // object, never a lifecycle command.
      const onSettingsChannel =
          await sendWithPromise('magicanInvoke', 'get_status');
      return typeof status.container_running === 'boolean' &&
          review === 'No install manifest found for this backend' &&
          start === 'This command is not available here.' &&
          free === 'This command is not available here.' &&
          stop === 'Click the action again to continue.' &&
          settings === 'This command is not available here.' &&
          onSettingsChannel.error === 'Invalid Magican Settings arguments';
    })()
  )"));
}

#if defined(MAGICAN_HAS_PACKAGED_UI_TEST_ASSETS)
class MagicanWorkspaceMenuBrowserTest : public MagicanSettingsBrowserTest {
 public:
  MagicanWorkspaceMenuBrowserTest() {
    features_.InitWithFeatures({chrome::features::kMagicanWorkspaces,
                                chrome::features::kMagicanWorkspaceMenu}, {});
  }

 private:
  base::test::ScopedFeatureList features_;
};

IN_PROC_BROWSER_TEST_F(MagicanWorkspaceMenuBrowserTest,
                       OrdinaryTabCannotBindTheAvatarMenu) {
  ASSERT_TRUE(ui_test_utils::NavigateToURL(
      browser(), GURL("chrome-untrusted://magican-app/workspace-menu")));
  ASSERT_EQ(GURL("chrome-untrusted://magican-app/workspace-menu"),
            Tab()->GetLastCommittedURL());
  ASSERT_FALSE(Tab()->GetPrimaryMainFrame()->IsErrorDocument());
  EXPECT_EQ("undefined",
            content::EvalJs(Tab(),
                            "typeof window.magicanHost?.workspaceMenuAction"));
}
#endif

IN_PROC_BROWSER_TEST_F(MagicanSettingsBrowserTest,
                       WorkspaceSectionsReuseTheInvokingWindowsSettings) {
  UseUiOverride();
  ASSERT_TRUE(ui_test_utils::NavigateToURL(
      browser(), embedded_test_server()->GetURL("/settings?old=1#other")));
  auto* tabs = browser()->tab_strip_model();
  auto* settings = Tab();
  const int count = tabs->count();

  content::TestNavigationObserver devices_nav(settings);
  devices_nav.set_wait_event(
      content::TestNavigationObserver::WaitEvent::kNavigationFinished);
  chrome::ShowMagicanWorkspaceSettings(
      browser(), chrome::MagicanWorkspaceSettingsSection::kDevices);
  devices_nav.Wait();
  ASSERT_TRUE(devices_nav.last_navigation_succeeded());
  EXPECT_EQ(count, tabs->count());
  EXPECT_EQ(settings, Tab());
  EXPECT_EQ("#devices-sync", content::EvalJs(settings, "location.hash"));
  EXPECT_EQ("", content::EvalJs(settings, "location.search"));

  content::TestNavigationObserver you_nav(settings);
  you_nav.set_wait_event(
      content::TestNavigationObserver::WaitEvent::kNavigationFinished);
  chrome::ShowMagicanWorkspaceSettings(
      browser(), chrome::MagicanWorkspaceSettingsSection::kYou);
  you_nav.Wait();
  ASSERT_TRUE(you_nav.last_navigation_succeeded());
  EXPECT_EQ(count, tabs->count());
  EXPECT_EQ(settings, Tab());
  EXPECT_EQ("#you", content::EvalJs(settings, "location.hash"));

  // Avatar menu -> Circle is the only Circle entry; the title bar has none.
  content::TestNavigationObserver circle_nav(settings);
  circle_nav.set_wait_event(
      content::TestNavigationObserver::WaitEvent::kNavigationFinished);
  chrome::ShowMagicanWorkspaceSettings(
      browser(), chrome::MagicanWorkspaceSettingsSection::kCircle);
  circle_nav.Wait();
  ASSERT_TRUE(circle_nav.last_navigation_succeeded());
  EXPECT_EQ(count, tabs->count());
  EXPECT_EQ(settings, Tab());
  EXPECT_EQ("#peers", content::EvalJs(settings, "location.hash"));
}

// Settings must open beside Feed. A later call must reuse the settings tab
// even when that tab carries a query.
// GetLastCommittedURL() is the virtual URL (magican://feed). The loaded
// document is the embedded /feed URL. A pending Feed navigation wins over the
// committed Settings entry, with or without a query.
IN_PROC_BROWSER_TEST_F(MagicanSettingsBrowserTest, SettingsLeavesFeedAlone) {
  UseUiOverride();
  const GURL feed_alias("magican://feed");
  const GURL settings_url(chrome::kChromeUIMagicanSettingsURL);
  const GURL feed_url = embedded_test_server()->GetURL("/feed");
  GURL::Replacements with_query;
  with_query.SetQueryStr("pane=1");
  const GURL settings_query = settings_url.ReplaceComponents(with_query);
  TabStripModel* tabs = browser()->tab_strip_model();
  content::WebContents* feed_tab = tabs->GetActiveWebContents();

  content::TestNavigationObserver feed_nav(feed_tab);
  browser()->OpenGURL(feed_alias, WindowOpenDisposition::kCurrentTab);
  feed_nav.Wait();
  ASSERT_TRUE(feed_nav.last_navigation_succeeded());
  ASSERT_EQ(feed_alias, feed_tab->GetLastCommittedURL());
  ASSERT_EQ(feed_url,
            feed_tab->GetController().GetLastCommittedEntry()->GetURL());

  const int before = tabs->count();
  ui_test_utils::TabAddedWaiter added(browser());
  chrome::ShowMagicanSettings(browser());
  content::WebContents* settings_tab = added.Wait();
  ASSERT_EQ(before + 1, tabs->count());
  if (settings_tab->GetLastCommittedURL() != settings_url) {
    content::TestNavigationObserver settings_nav(settings_tab);
    settings_nav.Wait();
    ASSERT_TRUE(settings_nav.last_navigation_succeeded());
  }
  EXPECT_EQ(settings_url, settings_tab->GetLastCommittedURL());
  EXPECT_EQ(settings_url,
            settings_tab->GetController().GetLastCommittedEntry()->GetURL());
  EXPECT_EQ(feed_alias, feed_tab->GetLastCommittedURL());
  EXPECT_EQ(feed_url,
            feed_tab->GetController().GetLastCommittedEntry()->GetURL());
  EXPECT_EQ(settings_tab, tabs->GetActiveWebContents());

  chrome::ShowMagicanSettings(browser());
  EXPECT_EQ(before + 1, tabs->count());
  EXPECT_EQ(settings_tab, tabs->GetActiveWebContents());
  EXPECT_EQ(feed_alias, feed_tab->GetLastCommittedURL());

  content::TestNavigationObserver query_nav(settings_tab);
  browser()->OpenGURL(settings_query, WindowOpenDisposition::kCurrentTab);
  query_nav.Wait();
  ASSERT_TRUE(query_nav.last_navigation_succeeded());
  ASSERT_EQ(settings_query, settings_tab->GetLastCommittedURL());

  content::TestNavigationObserver bare_nav(settings_tab);
  chrome::ShowMagicanSettings(browser());
  bare_nav.Wait();
  ASSERT_TRUE(bare_nav.last_navigation_succeeded());
  EXPECT_EQ(before + 1, tabs->count());
  EXPECT_EQ(settings_url, settings_tab->GetLastCommittedURL());
  EXPECT_EQ(settings_url,
            settings_tab->GetController().GetLastCommittedEntry()->GetURL());
  EXPECT_EQ(feed_alias, feed_tab->GetLastCommittedURL());
  EXPECT_EQ(settings_tab, tabs->GetActiveWebContents());

  // Committed /settings?pane=1 while Feed is the pending primary navigation.
  content::TestNavigationObserver query_again(settings_tab);
  browser()->OpenGURL(settings_query, WindowOpenDisposition::kCurrentTab);
  query_again.Wait();
  ASSERT_TRUE(query_again.last_navigation_succeeded());

  content::TestNavigationManager pending_query(settings_tab, feed_url);
  browser()->OpenGURL(feed_url, WindowOpenDisposition::kCurrentTab);
  ASSERT_TRUE(pending_query.WaitForRequestStart());
  const int during_query = tabs->count();
  ui_test_utils::TabAddedWaiter added_during_query(browser());
  chrome::ShowMagicanSettings(browser());
  content::WebContents* opened_during_query = added_during_query.Wait();
  EXPECT_EQ(during_query + 1, tabs->count());
  EXPECT_NE(opened_during_query, settings_tab);
  EXPECT_EQ(settings_query, settings_tab->GetLastCommittedURL());
  content::NavigationEntry* query_pending =
      settings_tab->GetController().GetPendingEntry();
  EXPECT_TRUE(query_pending);
  if (query_pending) {
    EXPECT_EQ(feed_url, query_pending->GetVirtualURL());
  }
  ASSERT_TRUE(pending_query.WaitForNavigationFinished());
  EXPECT_TRUE(pending_query.was_committed());
  EXPECT_EQ(feed_url,
            settings_tab->GetController().GetLastCommittedEntry()->GetURL());

  // Committed bare Settings, then the same pending Feed transition.
  if (opened_during_query->GetLastCommittedURL() != settings_url) {
    content::TestNavigationObserver opened_nav(opened_during_query);
    opened_nav.Wait();
    ASSERT_TRUE(opened_nav.last_navigation_succeeded());
  }
  ASSERT_EQ(settings_url, opened_during_query->GetLastCommittedURL());
  ASSERT_EQ(opened_during_query, tabs->GetActiveWebContents());
  content::TestNavigationManager pending_bare(opened_during_query, feed_url);
  browser()->OpenGURL(feed_url, WindowOpenDisposition::kCurrentTab);
  ASSERT_TRUE(pending_bare.WaitForRequestStart());
  const int during_bare = tabs->count();
  ui_test_utils::TabAddedWaiter added_during_bare(browser());
  chrome::ShowMagicanSettings(browser());
  content::WebContents* opened_during_bare = added_during_bare.Wait();
  EXPECT_EQ(during_bare + 1, tabs->count());
  EXPECT_NE(opened_during_bare, opened_during_query);
  EXPECT_EQ(settings_url, opened_during_query->GetLastCommittedURL());
  content::NavigationEntry* bare_pending =
      opened_during_query->GetController().GetPendingEntry();
  EXPECT_TRUE(bare_pending);
  if (bare_pending) {
    EXPECT_EQ(feed_url, bare_pending->GetVirtualURL());
  }
  ASSERT_TRUE(pending_bare.WaitForNavigationFinished());
  EXPECT_TRUE(pending_bare.was_committed());
  EXPECT_EQ(feed_alias, feed_tab->GetLastCommittedURL());
}

IN_PROC_BROWSER_TEST_F(MagicanSettingsBrowserTest, SettingsLeavesSyncPageAlone) {
  const GURL sync_url("chrome://magican-settings/sync");
  ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), sync_url));
  content::WebContents* sync_tab = Tab();

  ui_test_utils::TabAddedWaiter added(browser());
  chrome::ShowMagicanSettings(browser());
  content::WebContents* settings_tab = added.Wait();
  ASSERT_NE(sync_tab, settings_tab);
  EXPECT_TRUE(content::WaitForLoadStop(settings_tab));
  EXPECT_EQ(GURL(chrome::kChromeUIMagicanSettingsURL),
            settings_tab->GetLastCommittedURL());
  EXPECT_EQ(sync_url, sync_tab->GetLastCommittedURL());
}

IN_PROC_BROWSER_TEST_F(MagicanSettingsBrowserTest,
                       BrowserSettingsLinksOpenMagicanSettings) {
  const GURL browser_settings(chrome::kChromeUISettingsURL);
  const GURL magican_settings(chrome::kChromeUIMagicanSettingsURL);
  for (const char* id : {"leftMenu", "main"}) {
    SCOPED_TRACE(id);
    ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), browser_settings));
    content::WebContents* tab = Tab();
    content::TestNavigationObserver opened(tab);
    ASSERT_TRUE(content::ExecJs(tab, content::JsReplace(R"(
      (async () => {
        await customElements.whenDefined('settings-ui');
        const settings = document.querySelector('settings-ui');
        await settings.updateComplete;
        const section = settings.shadowRoot.getElementById($1);
        await section.updateComplete;
        section.shadowRoot.querySelector('a[href="chrome://magican-settings/"]')
            .click();
      })()
    )", id)));
    opened.Wait();
    ASSERT_TRUE(opened.last_navigation_succeeded());
    EXPECT_EQ(magican_settings, tab->GetLastCommittedURL());
  }
}

// `/sync` shares This Mac's host and origin. The runtime handler answers only
// the This Mac document: an invoke from any other is left without an answer.
// A handler without the path check refuses this at once, with no I/O, so
// the timer only has to outlast that.
IN_PROC_BROWSER_TEST_F(MagicanSettingsBrowserTest,
                       SyncPageGetsNoRuntimeCommands) {
  ASSERT_TRUE(ui_test_utils::NavigateToURL(
      browser(), GURL("chrome://magican-settings/sync")));
  EXPECT_EQ("unanswered", content::EvalJs(Tab(), R"(
    (async () => {
      const {sendWithPromise} = await import('chrome://resources/js/cr.js');
      const answered = sendWithPromise('magicanRuntimeInvoke', 'stop_container', {})
          .then(() => 'answered', () => 'answered');
      const timer = new Promise(
          resolve => setTimeout(() => resolve('unanswered'), 1000));
      return Promise.race([answered, timer]);
    })()
  )"));
}

}  // namespace
