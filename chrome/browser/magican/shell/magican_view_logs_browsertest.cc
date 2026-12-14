// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <memory>
#include <optional>
#include <string>

#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/scoped_environment_variable_override.h"
#include "base/strings/string_number_conversions.h"
#include "base/test/scoped_feature_list.h"
#include "base/test/test_timeouts.h"
#include "base/threading/thread_restrictions.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/global_features.h"
#include "chrome/browser/magican/shell/magican_shell_controller.h"
#include "chrome/browser/magican/shell/magican_shell_features.h"
#include "chrome/browser/status_icons/status_icon.h"
#include "chrome/browser/status_icons/status_icon_menu_model.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/chrome_switches.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "content/public/browser/web_contents.h"
#include "content/public/common/content_features.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "content/public/test/test_navigation_observer.h"
#include "net/base/address_family.h"
#include "net/base/ip_address.h"
#include "net/base/ip_endpoint.h"
#include "net/base/net_errors.h"
#include "net/log/net_log_source.h"
#include "net/socket/tcp_socket.h"
#include "ui/base/models/menu_model.h"
#include "url/gurl.h"

namespace magican::shell {

namespace {

// This Mac, written out here rather than taken from ViewLogsUrl(), so the test
// fails if the tray's destination drifts.
constexpr char kThisMacUrl[] = "chrome://magican-settings/";
constexpr char16_t kThisMacLabel[] = u"This Mac…";

// A free loopback port: bound once to learn it, then released, so nothing
// listens there and a connection to it is refused.
int ClosedLoopbackPort() {
  std::unique_ptr<net::TCPSocket> socket =
      net::TCPSocket::Create(nullptr, nullptr, net::NetLogSource());
  if (socket->Open(net::ADDRESS_FAMILY_IPV4) != net::OK ||
      socket->Bind(net::IPEndPoint(net::IPAddress::IPv4Localhost(), 0)) !=
          net::OK) {
    return 0;
  }
  net::IPEndPoint bound;
  return socket->GetLocalAddress(&bound) == net::OK ? bound.port() : 0;
}

}  // namespace

// The tray's This Mac… with the engine down: the item the shell registered,
// activated as a click on it is, opens This Mac in a new foreground tab
// (X1 r2 on the P2-06 successor).
class MagicanViewLogsBrowserTest : public InProcessBrowserTest {
 public:
  MagicanViewLogsBrowserTest() {
    // Skip the startup toolbar paint wait. This fixture exercises the native
    // tray and the separate This Mac WebUI tab.
    feature_list_.InitWithFeatures({kMagicanMenuBarItem},
                                   {::features::kInitialWebUI});
  }

 protected:
  void SetUpCommandLine(base::CommandLine* command_line) override {
    InProcessBrowserTest::SetUpCommandLine(command_line);
    engine_port_ = ClosedLoopbackPort();
    ASSERT_GT(engine_port_, 0);
    // No engine is started. The UI origin and, below, the selected engine
    // both name the closed port, never the default 127.0.0.1:3002, where a
    // developer's real engine may be running.
    command_line->AppendSwitchASCII(switches::kMagicanUiOrigin, EngineOrigin());
  }

  void SetUpInProcessBrowserTestFixture() override {
    InProcessBrowserTest::SetUpInProcessBrowserTestFixture();
    base::ScopedAllowBlockingForTesting allow_blocking;
    ASSERT_TRUE(home_.CreateUniqueTempDir());
    home_override_.emplace("HOME", home_.GetPath().value());
    const base::FilePath config = home_.GetPath()
                                      .AppendASCII("Library")
                                      .AppendASCII("Application Support")
                                      .AppendASCII("dev.magician.desktop")
                                      .AppendASCII("config");
    ASSERT_TRUE(base::CreateDirectory(config));
    ASSERT_TRUE(base::WriteFile(config.AppendASCII("magician.toml"),
                                "[network]\nmagician_port = " +
                                    base::NumberToString(engine_port_) + "\n"));
  }

  // The engine's origin, serialized as url::Origin does.
  std::string EngineOrigin() const {
    return "http://127.0.0.1:" + base::NumberToString(engine_port_);
  }

 private:
  base::test::ScopedFeatureList feature_list_;
  int engine_port_ = 0;
  base::ScopedTempDir home_;
  std::optional<base::ScopedEnvironmentVariableOverride> home_override_;
};

IN_PROC_BROWSER_TEST_F(MagicanViewLogsBrowserTest,
                       ViewLogsOpensThisMacWithTheEngineDown) {
  MagicanShellController* controller =
      g_browser_process->GetFeatures()->magican_shell_controller();
  ASSERT_TRUE(controller);
  StatusIcon* status_icon = controller->status_icon_for_testing();
  ASSERT_TRUE(status_icon) << "the shell did not start on the test profile";
  StatusIconMenuModel* menu = status_icon->GetContextMenuForTesting();
  ASSERT_TRUE(menu);

  // The menu as the native menu shows it: open it, find the item by its
  // label, then close it and activate the item, in the order a click on a
  // Cocoa menu runs (SimpleMenuModel::MenuWillClose).
  menu->MenuWillShow();
  std::optional<size_t> this_mac_item;
  for (size_t i = 0; i < menu->GetItemCount(); ++i) {
    if (menu->GetTypeAt(i) == ui::MenuModel::TYPE_COMMAND &&
        menu->GetLabelAt(i) == kThisMacLabel) {
      ASSERT_FALSE(this_mac_item.has_value()) << "two This Mac… items";
      this_mac_item = i;
    }
  }
  ASSERT_TRUE(this_mac_item.has_value()) << "the tray has no This Mac… item";
  ASSERT_TRUE(menu->IsEnabledAt(*this_mac_item));
  ASSERT_TRUE(menu->IsVisibleAt(*this_mac_item));

  TabStripModel* tabs = browser()->GetTabStripModel();
  const int tab_count = tabs->count();
  content::WebContents* const first_tab = tabs->GetActiveWebContents();
  const GURL this_mac(kThisMacUrl);
  content::TestNavigationObserver navigation(this_mac);
  navigation.StartWatchingNewWebContents();

  menu->MenuWillClose();
  menu->ActivatedAt(*this_mac_item, /*event_flags=*/0);
  navigation.Wait();

  EXPECT_TRUE(navigation.last_navigation_succeeded());
  EXPECT_EQ(this_mac, navigation.last_navigation_url());
  ASSERT_EQ(tab_count + 1, tabs->count());
  content::WebContents* const active = tabs->GetActiveWebContents();
  EXPECT_NE(first_tab, active);
  EXPECT_EQ(this_mac, active->GetLastCommittedURL());

  // The engine was down throughout: This Mac sees the selected engine on the
  // closed port and reports it offline. The test imports This Mac's bridge
  // module itself rather than wait for window.magicanHost: the fallback page
  // imports it statically, the bundled page only after load, and nothing
  // announces it. The import and the reply both race a timer, so a missing
  // module or a dropped reply fails the test instead of hanging it.
  const std::string engine_state = content::JsReplace(
      R"(
    (async () => {
      let timer;
      const deadline = new Promise((_, reject) => {
        timer = setTimeout(() => reject(new Error('This Mac did not answer')),
                           $1);
      });
      try {
        const {magicanHost} =
            await Promise.race([import('/host_bridge.js'), deadline]);
        const state = await Promise.race(
            [magicanHost.getSelectedEngineState(), deadline]);
        return state.origin +
            (state.connected === false ? ' offline' : ' not offline');
      } finally {
        clearTimeout(timer);
      }
    })()
  )",
      static_cast<int>(TestTimeouts::action_timeout().InMilliseconds()));
  EXPECT_EQ(EngineOrigin() + " offline", content::EvalJs(active, engine_state));
}

#if BUILDFLAG(IS_MAC)
IN_PROC_BROWSER_TEST_F(MagicanViewLogsBrowserTest,
                       MenuBarShellSurvivesLastBrowserWindow) {
  MagicanShellController* controller =
      g_browser_process->GetFeatures()->magican_shell_controller();
  ASSERT_TRUE(controller);
  ASSERT_TRUE(controller->status_icon_for_testing());

  // The shell owns the profile independently of BrowserWindow. Closing its
  // last browser window must leave the one-app menu item and its Composer
  // summon route alive.
  CloseBrowserSynchronously(browser());
  ASSERT_TRUE(controller->status_icon_for_testing());
  controller->OnStatusIconClicked();
  EXPECT_TRUE(controller->status_icon_for_testing());
}
#endif  // BUILDFLAG(IS_MAC)

}  // namespace magican::shell
