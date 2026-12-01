// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <memory>

#include "base/functional/bind.h"
#include "base/test/scoped_command_line.h"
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
    const net::test_server::HttpRequest&) {
  auto reply = std::make_unique<net::test_server::BasicHttpResponse>();
  reply->set_code(net::HTTP_OK);
  reply->set_content_type("text/html");
  reply->set_content(
      "<!doctype html><title>Settings admission fixture</title>");
  return reply;
}

class MagicanSettingsBrowserTest : public InProcessBrowserTest {
 protected:
  void SetUpOnMainThread() override {
    embedded_test_server()->RegisterRequestHandler(
        base::BindRepeating(&ServePage));
    ASSERT_TRUE(embedded_test_server()->Start());
    command_line_.GetProcessCommandLine()->AppendSwitchASCII(
        "magican-ui-origin", embedded_test_server()->base_url().spec());
  }

  content::WebContents* Tab() {
    return browser()->tab_strip_model()->GetActiveWebContents();
  }

 private:
  base::test::ScopedCommandLine command_line_;
};

IN_PROC_BROWSER_TEST_F(MagicanSettingsBrowserTest,
                       SettingsAdmissionTracksThePrimaryDocument) {
  ASSERT_TRUE(ui_test_utils::NavigateToURL(
      browser(), embedded_test_server()->GetURL("/settings")));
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

}  // namespace
