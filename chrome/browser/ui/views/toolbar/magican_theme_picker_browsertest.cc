// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <memory>
#include <string>
#include <utility>

#include "base/memory/ref_counted.h"
#include "base/memory/ref_counted_memory.h"
#include "base/test/run_until.h"
#include "base/test/scoped_feature_list.h"
#include "chrome/browser/magican/theme/magican_frame_palette.h"
#include "chrome/browser/magican/theme/magican_theme_preview.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_process_host.h"
#include "content/public/browser/url_data_source.h"
#include "content/public/browser/web_contents.h"
#include "content/public/common/result_codes.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "content/public/test/no_renderer_crashes_assertion.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/color/color_provider_key.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/widget/widget.h"
#include "url/gurl.h"

namespace magican::theme {
namespace {

// Retain the packaged WebUI admission and the production renderer bridge
// without depending on staged gallery assets or engine availability.
class PickerTestDocument : public content::URLDataSource {
 public:
  std::string GetSource() override {
    return std::string(chrome::kPackagedMagicanUiOrigin) + "/";
  }

  void StartDataRequest(const GURL& url,
                        const content::WebContents::Getter& getter,
                        GotDataCallback reply) override {
    if (!IsThemePickerUrl(url)) {
      std::move(reply).Run(nullptr);
      return;
    }
    std::move(reply).Run(base::MakeRefCounted<base::RefCountedString>(
        "<!doctype html><meta charset=utf-8><title>Theme test</title>"));
  }

  std::string GetMimeType(const GURL& url) override { return "text/html"; }

  bool ShouldServeMimeTypeAsContentTypeHeader() override { return true; }
};

class ThemePickerBrowserTest : public InProcessBrowserTest {
 public:
  ThemePickerBrowserTest() {
    features_.InitWithFeatures({chrome::features::kMagicanPhase3,
                                chrome::features::kMagicanThemePicker},
                               {});
  }

 protected:
  void SetUpOnMainThread() override {
    content::URLDataSource::Add(browser()->GetProfile(),
                                std::make_unique<PickerTestDocument>());
  }

  BrowserView* browser_view() {
    return BrowserView::GetBrowserViewForBrowser(browser());
  }

  ThemePickerSession* session() {
    return ThemePickerSession::Get(browser()->GetUnownedUserDataHost());
  }

  void OpenAndPreview() {
    ASSERT_FALSE(session());
    browser_view()->ToggleMagicanThemePicker();
    ASSERT_TRUE(session());
    auto* contents = session()->picker_for_testing();
    ASSERT_TRUE(contents);
    ASSERT_TRUE(content::WaitForLoadStop(contents));
    ASSERT_TRUE(IsThemePickerUrl(contents->GetLastCommittedURL()));
    ASSERT_EQ(true, content::EvalJs(contents, R"(
      new Promise(resolve => {
        if (window.magican?.theme?.previewTheme) resolve(true);
        else window.addEventListener('magicanthemeready', () => resolve(true),
                                     {once: true});
      });
    )"));
    ASSERT_TRUE(content::ExecJs(
        contents, "window.magican.theme.previewTheme('sorbet-dark');"));
    ASSERT_TRUE(base::test::RunUntil([&] {
      return session() && session()->palette() &&
             session()->palette()->id == "sorbet-dark";
    }));
  }

 private:
  base::test::ScopedFeatureList features_;
};

IN_PROC_BROWSER_TEST_F(ThemePickerBrowserTest, CommitClearsPreview) {
  auto* widget = browser_view()->GetWidget();
  const auto committed = widget->GetColorProviderKeyForTesting();
  ASSERT_NO_FATAL_FAILURE(OpenAndPreview());
  const auto preview = widget->GetColorProviderKeyForTesting();
  EXPECT_NE(committed.custom_theme, preview.custom_theme);
  EXPECT_EQ(committed.color_mode, preview.color_mode);
  auto* prefs = browser()->GetProfile()->GetPrefs();
  EXPECT_EQ(kDefaultThemeId, prefs->GetString(kThemeIdPref));
  ASSERT_TRUE(content::ExecJs(
      session()->picker_for_testing(),
      "window.magican.theme.setPreference('sorbet-dark', '');"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return session() && !session()->palette() &&
           prefs->GetString(kThemeIdPref) == "sorbet-dark";
  }));
}

IN_PROC_BROWSER_TEST_F(ThemePickerBrowserTest,
                       EscapeDeactivationAndCrashClear) {
  ASSERT_NO_FATAL_FAILURE(OpenAndPreview());
  auto* widget = views::Widget::GetWidgetForNativeView(
      session()->picker_for_testing()->GetNativeView());
  ASSERT_TRUE(widget);
  ASSERT_NE(browser_view()->GetWidget(), widget);
  EXPECT_TRUE(widget->GetFocusManager()->ProcessAccelerator(
      ui::Accelerator(ui::VKEY_ESCAPE, ui::EF_NONE)));
  ASSERT_TRUE(base::test::RunUntil([&] { return !session(); }));

  ASSERT_NO_FATAL_FAILURE(OpenAndPreview());
  browser_view()->GetWidget()->Activate();
  ASSERT_TRUE(base::test::RunUntil([&] { return !session(); }));

  ASSERT_NO_FATAL_FAILURE(OpenAndPreview());
  auto* process =
      session()->picker_for_testing()->GetPrimaryMainFrame()->GetProcess();
  content::ScopedAllowRendererCrashes allow_crash(process);
  content::RenderProcessHostWatcher crashed(
      process, content::RenderProcessHostWatcher::WATCH_FOR_PROCESS_EXIT);
  ASSERT_TRUE(process->Shutdown(content::RESULT_CODE_KILLED));
  crashed.Wait();
  ASSERT_TRUE(base::test::RunUntil([&] { return !session(); }));
  EXPECT_EQ(kDefaultThemeId,
            browser()->GetProfile()->GetPrefs()->GetString(kThemeIdPref));
}

IN_PROC_BROWSER_TEST_F(ThemePickerBrowserTest, NavigationClearsPreview) {
  ASSERT_NO_FATAL_FAILURE(OpenAndPreview());
  session()->picker_for_testing()->GetController().LoadURLWithParams(
      content::NavigationController::LoadURLParams(GURL("about:blank")));
  EXPECT_TRUE(base::test::RunUntil([&] { return !session(); }));
}

}  // namespace
}  // namespace magican::theme
