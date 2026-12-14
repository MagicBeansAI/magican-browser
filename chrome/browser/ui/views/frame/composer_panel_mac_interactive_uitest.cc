// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <memory>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/ref_counted.h"
#include "base/memory/ref_counted_memory.h"
#include "base/test/bind.h"
#include "base/test/run_until.h"
#include "base/test/scoped_feature_list.h"
#include "chrome/browser/magican/composer/composer_document.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/magican/composer.mojom.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "chrome/test/base/interactive_test_utils.h"
#include "content/public/browser/url_data_source.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "url/gurl.h"

namespace magican::composer {
namespace {

class PanelTestDocument : public content::URLDataSource {
 public:
  std::string GetSource() override {
    return std::string(chrome::kPackagedMagicanUiOrigin) + "/";
  }

  void StartDataRequest(const GURL&,
                        const content::WebContents::Getter&,
                        GotDataCallback reply) override {
    std::move(reply).Run(base::MakeRefCounted<base::RefCountedString>(
        "<!doctype html><title>Composer panel test</title>"));
  }

  std::string GetMimeType(const GURL&) override { return "text/html"; }
  bool ShouldServeMimeTypeAsContentTypeHeader() override { return true; }
};

class ComposerPanelMacInteractiveTest : public InProcessBrowserTest {
 public:
  ComposerPanelMacInteractiveTest() {
    features_.InitWithFeatures({chrome::features::kMagicanComposerPanel,
                                chrome::features::kMagicanComposerBar},
                               {});
  }

 private:
  base::test::ScopedFeatureList features_;
};

IN_PROC_BROWSER_TEST_F(ComposerPanelMacInteractiveTest,
                       BackFollowsTheFrontBrowserWhileThePanelIsOpen) {
  ASSERT_TRUE(embedded_test_server()->Start());
  const GURL first_previous = embedded_test_server()->GetURL("/title1.html");
  const GURL first_current = embedded_test_server()->GetURL("/title2.html");
  const GURL second_previous = embedded_test_server()->GetURL("/title3.html");
  const GURL second_current =
      embedded_test_server()->GetURL("/title3.html?current");

  auto* profile = browser()->GetProfile();
  auto* second = CreateBrowser(profile);
  auto* first_tab = browser()->GetTabStripModel()->GetActiveWebContents();
  auto* second_tab = second->GetTabStripModel()->GetActiveWebContents();
  ASSERT_TRUE(content::NavigateToURL(first_tab, first_previous));
  ASSERT_TRUE(content::NavigateToURL(first_tab, first_current));
  ASSERT_TRUE(content::NavigateToURL(second_tab, second_previous));
  ASSERT_TRUE(content::NavigateToURL(second_tab, second_current));
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));

  // Exercise the real packaged document and renderer binding. The native
  // owner's interactivity callback keeps the panel admitted while the test
  // switches browser windows, without requiring a separate helper process.
  content::URLDataSource::Add(profile, std::make_unique<PanelTestDocument>());
  auto resting_face = mojom::ComposerPanelFace::kChat;
  auto panel =
      content::WebContents::Create(content::WebContents::CreateParams(profile));
  RegisterPanelComposerContents(
      *panel, base::DoNothing(), base::DoNothing(), {}, {}, {}, {},
      base::BindLambdaForTesting(
          [&](bool, bool, bool, mojom::ComposerPanelFace face) {
            resting_face = face;
          }),
      /*regions=*/{}, /*mode=*/{}, base::BindRepeating([] { return true; }),
      base::DoNothing(), {});
  ASSERT_TRUE(content::NavigateToURL(panel.get(), GURL(kComposerUrl)));
  ASSERT_EQ(true, content::EvalJs(panel.get(), R"JS(
    (async () => {
      const deadline = performance.now() + 5000;
      while (!window.magican?.composer?.panel && performance.now() < deadline)
        await new Promise(resolve => setTimeout(resolve, 20));
      if (!window.magican?.composer?.panel) return false;
      const commands = [
        'navigate', 'newTab', 'back', 'forward', 'reload', 'stop', 'focusPage',
        'focusDock', 'showPageInfo', 'activateSuggestion', 'setMode',
        'setDockAtTop', 'reportGoAnchors', 'activateGoControl',
      ];
      if (!commands.every(name =>
          typeof window.magican.composer[name] === 'function')) return false;
      window.magican.composer.connect((event, state) => {
        if (event === 'tabState') window.panelTab = state;
      });
      window.waitForPanelTab = async (url, forward) => {
        const matches = () => window.panelTab?.url === url &&
                              window.panelTab.canGoForward === forward;
        const deadline = performance.now() + 5000;
        while (!matches() && performance.now() < deadline)
          await new Promise(resolve => setTimeout(resolve, 20));
        return matches();
      };
      return true;
    })()
  )JS"));
  auto wait_for_tab = [&](const GURL& url, bool can_go_forward) {
    return content::EvalJs(panel.get(),
                           content::JsReplace("window.waitForPanelTab($1, $2)",
                                              url.spec(), can_go_forward));
  };
  SetPanelComposerVisible(*panel, true);
  ASSERT_EQ(true, wait_for_tab(first_current, false));
  ASSERT_TRUE(content::ExecJs(panel.get(),
                              "window.magican.composer.reportPanelVoice(false, "
                              "false, false, 'teach')"));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return resting_face == mojom::ComposerPanelFace::kTutor; }));

  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(second));
  ASSERT_EQ(true, wait_for_tab(second_current, false));
  EXPECT_EQ(true, content::EvalJs(panel.get(), "window.panelTab.canGoBack"));
  EXPECT_EQ(true, content::EvalJs(panel.get(), "window.panelTab.canReload"));
  ASSERT_TRUE(content::ExecJs(panel.get(), "window.magican.composer.back()"));
  ASSERT_TRUE(base::test::RunUntil(
      [&] { return second_tab->GetLastCommittedURL() == second_previous; }));
  EXPECT_EQ(first_current, first_tab->GetLastCommittedURL());
  ASSERT_EQ(true, wait_for_tab(second_previous, true));
}

IN_PROC_BROWSER_TEST_F(ComposerPanelMacInteractiveTest,
                       LivePttDoesNotResumeAfterBrowserDeactivation) {
  auto* profile = browser()->GetProfile();
  auto* second = CreateBrowser(profile);
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  content::URLDataSource::Add(profile, std::make_unique<PanelTestDocument>());

  auto floor =
      content::WebContents::Create(content::WebContents::CreateParams(profile));
  RegisterComposerContents(*floor, *browser(), base::DoNothing(),
                           base::DoNothing(), {}, {}, {}, {},
                           base::DoNothing());
  ASSERT_TRUE(content::NavigateToURL(floor.get(), GURL(kComposerUrl)));
  ASSERT_EQ(true, content::EvalJs(floor.get(), R"JS(
    (async () => {
      const deadline = performance.now() + 5000;
      while (!window.magican?.composer?.connect && performance.now() < deadline)
        await new Promise(resolve => setTimeout(resolve, 20));
      if (!window.magican?.composer?.connect) return false;
      window.pttEvents = [];
      window.magican.composer.connect((event, value) => {
        if (event === 'focusRequest' && value.startsWith('live-ptt-'))
          window.pttEvents.push(value.slice('live-ptt-'.length));
      });
      window.waitForPtt = async (count) => {
        const deadline = performance.now() + 5000;
        while (window.pttEvents.length < count && performance.now() < deadline)
          await new Promise(resolve => setTimeout(resolve, 20));
        return window.pttEvents.join(',');
      };
      return true;
    })()
  )JS"));
  base::OnceCallback<void(bool)> original_release;
  ASSERT_TRUE(base::test::RunUntil([&] {
    original_release = BeginComposerLivePtt(*profile, nullptr);
    return !!original_release;
  }));
  EXPECT_EQ("press", content::EvalJs(floor.get(), "window.waitForPtt(1)"));

  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(second));
  EXPECT_EQ("press,cancel",
            content::EvalJs(floor.get(), "window.waitForPtt(2)"));
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  auto fresh_release = BeginComposerLivePtt(*profile, nullptr);
  ASSERT_TRUE(fresh_release);
  std::move(original_release).Run(true);
  std::move(fresh_release).Run(true);
  EXPECT_EQ("press,cancel,press,release",
            content::EvalJs(floor.get(), "window.waitForPtt(4)"));
}

}  // namespace
}  // namespace magican::composer
