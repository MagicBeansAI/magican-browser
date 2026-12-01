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
#include "base/threading/thread_restrictions.h"
#include "chrome/browser/ui/browser.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "chrome/test/base/ui_test_utils.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "net/http/http_status_code.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "net/test/embedded_test_server/http_request.h"
#include "net/test/embedded_test_server/http_response.h"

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
    return browser()->tab_strip_model()->GetActiveWebContents();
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

}  // namespace
