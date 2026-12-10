// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/memory/raw_ref.h"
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
#include "content/public/test/test_navigation_observer.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/color/color_provider.h"
#include "ui/color/color_provider_key.h"
#include "ui/color/color_provider_source_observer.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/animation/animation_test_api.h"
#include "ui/gfx/scoped_animation_duration_scale_mode.h"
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
    std::move(reply).Run(base::MakeRefCounted<base::RefCountedString>(
        "<!doctype html><meta charset=utf-8><title>Theme test</title>"));
  }

  std::string GetMimeType(const GURL& url) override { return "text/html"; }

  bool ShouldServeMimeTypeAsContentTypeHeader() override { return true; }
};

class PublishedFrameColors final : public ui::ColorProviderSourceObserver {
 public:
  PublishedFrameColors(views::Widget& widget, content::WebContents& contents)
      : ui::ColorProviderSourceObserver(&widget), contents_(contents) {}
  ~PublishedFrameColors() override = default;

  const std::vector<SkColor>& samples() const { return samples_; }
  void Reset() { samples_.clear(); }

 private:
  void OnColorProviderChanged() override {
    samples_.push_back(
        contents_->GetColorProvider().GetColor(ui::kColorFrameActive));
  }

  const raw_ref<content::WebContents> contents_;
  std::vector<SkColor> samples_;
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

  void OpenPicker() {
    ASSERT_FALSE(session());
    browser_view()->ToggleMagicanThemePicker();
    ASSERT_TRUE(session());
    auto* contents = session()->picker_for_testing();
    ASSERT_TRUE(contents);
    ASSERT_TRUE(content::WaitForLoadStop(contents));
    ASSERT_TRUE(IsThemePickerUrl(contents->GetLastCommittedURL()));
    ASSERT_NO_FATAL_FAILURE(WaitForThemeBridge(contents));
    ASSERT_EQ(true, content::EvalJs(contents, "window.magican.theme.isPicker"));
  }

  void OpenAndPreview() {
    ASSERT_NO_FATAL_FAILURE(OpenPicker());
    auto* contents = session()->picker_for_testing();
    ASSERT_TRUE(content::ExecJs(
        contents, "window.magican.theme.previewTheme('sorbet-dark');"));
    ASSERT_TRUE(base::test::RunUntil([&] {
      return session() && session()->palette() &&
             session()->palette()->id == "sorbet-dark";
    }));
  }

  void WaitForThemeBridge(content::WebContents* contents) {
    ASSERT_EQ(true, content::EvalJs(contents, R"(
      new Promise(resolve => {
        if (window.magican?.theme) resolve(true);
        else window.addEventListener('magicanthemeready', () => resolve(true),
                                     {once: true});
      });
    )"));
  }

 private:
  base::test::ScopedFeatureList features_;
};

IN_PROC_BROWSER_TEST_F(ThemePickerBrowserTest, CommitClearsPreview) {
  auto* widget = browser_view()->GetWidget();
  const auto committed = widget->GetColorProviderKeyForTesting();
  const auto committed_color =
      widget->GetColorProvider()->GetColor(ui::kColorFrameActive);
  auto* prefs = browser()->GetProfile()->GetPrefs();
  prefs->SetString(kThemeMotionPref, "still");
  ASSERT_NO_FATAL_FAILURE(OpenAndPreview());
  EXPECT_EQ(committed, widget->GetColorProviderKeyForTesting());
  EXPECT_NE(committed_color,
            widget->GetColorProvider()->GetColor(ui::kColorFrameActive));
  EXPECT_EQ(FindFramePalette("sorbet-dark")->frame,
            widget->GetColorProvider()->GetColor(ui::kColorFrameActive));
  EXPECT_EQ(kDefaultThemeId, prefs->GetString(kThemeIdPref));
  EXPECT_EQ(kDefaultThemeId,
            content::EvalJs(session()->picker_for_testing(), R"(
              window.magican.theme.getPreference().then(value => value.theme);
            )"));
  ASSERT_EQ(true,
            content::EvalJs(
                session()->picker_for_testing(),
                "window.magican.theme.applyPickerTheme('sorbet-dark', '');"));
  ASSERT_TRUE(session());
  EXPECT_FALSE(session()->palette());
  EXPECT_EQ("sorbet-dark", prefs->GetString(kThemeIdPref));
}

IN_PROC_BROWSER_TEST_F(ThemePickerBrowserTest,
                       PublishesOnlySettledFrameColors) {
  auto render_mode = gfx::AnimationTestApi::SetRichAnimationRenderMode(
      gfx::Animation::RichAnimationRenderMode::FORCE_ENABLED);
  auto reduced_motion =
      gfx::AnimationTestApi::SetPrefersReducedMotionForTesting(false);
  gfx::ScopedAnimationDurationScaleMode duration(
      gfx::ScopedAnimationDurationScaleMode::SLOW_DURATION);
  ASSERT_NO_FATAL_FAILURE(OpenPicker());
  auto* picker = session()->picker_for_testing();
  auto* tab = browser_view()->GetActiveWebContents();
  ASSERT_TRUE(tab);
  auto* widget = browser_view()->GetWidget();
  auto native_frame_color = [widget] {
    return widget->GetColorProviderForViews()->GetColor(ui::kColorFrameActive);
  };
  auto tab_frame_color = [tab] {
    return tab->GetColorProvider().GetColor(ui::kColorFrameActive);
  };
  auto native_fade_finished = [widget] {
    return widget->GetColorProviderForViews() == widget->GetColorProvider();
  };
  const auto original_key = widget->GetColorProviderKeyForTesting();
  const SkColor original = native_frame_color();
  const SkColor dark = FindFramePalette("sorbet-dark")->frame;
  const SkColor sky = FindFramePalette("sky")->frame;
  ASSERT_NE(original, dark);
  ASSERT_NE(sky, dark);
  ASSERT_EQ(original, tab_frame_color());
  PublishedFrameColors published(*widget, *tab);

  ASSERT_TRUE(content::ExecJs(
      picker, "window.magican.theme.previewTheme('sorbet-dark');"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    const SkColor color = native_frame_color();
    return color != original && color != dark;
  }));
  EXPECT_TRUE(published.samples().empty());
  EXPECT_EQ(original, tab_frame_color());
  ASSERT_TRUE(
      base::test::RunUntil([&] { return !published.samples().empty(); }));
  EXPECT_EQ((std::vector<SkColor>{dark}), published.samples());
  EXPECT_EQ(dark, tab_frame_color());
  EXPECT_EQ(original_key, widget->GetColorProviderKeyForTesting());

  published.Reset();
  browser()->GetProfile()->GetPrefs()->SetString(kThemeMotionPref, "calm");
  ASSERT_TRUE(content::ExecJs(picker, "window.magican.theme.clearPreview();"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    const SkColor color = native_frame_color();
    return color != original && color != dark;
  }));
  EXPECT_EQ((std::vector<SkColor>{original}), published.samples());
  EXPECT_EQ(original, tab_frame_color());
  ASSERT_TRUE(base::test::RunUntil(native_fade_finished));
  EXPECT_EQ((std::vector<SkColor>{original}), published.samples());

  published.Reset();
  // Cancel an unpublished preview and round-trip over the same Mojo pipe.
  ASSERT_EQ(true, content::EvalJs(picker, R"(
    (async () => {
      const theme = window.magican.theme;
      theme.previewTheme('sky');
      theme.clearPreview();
      await theme.getPreference();
      return true;
    })();
  )"));
  ASSERT_TRUE(base::test::RunUntil(native_fade_finished));
  EXPECT_EQ(original, tab_frame_color());
  EXPECT_TRUE(published.samples().empty());

  ASSERT_TRUE(
      content::ExecJs(picker, "window.magican.theme.previewTheme('sky');"));
  ASSERT_TRUE(base::test::RunUntil([&] { return tab_frame_color() == sky; }));
  EXPECT_EQ((std::vector<SkColor>{sky}), published.samples());
  published.Reset();
  ASSERT_EQ(
      true,
      content::EvalJs(
          picker, "window.magican.theme.applyPickerTheme('sorbet-dark', '');"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    const SkColor color = native_frame_color();
    return color != sky && color != dark;
  }));
  EXPECT_EQ((std::vector<SkColor>{dark}), published.samples());
  EXPECT_EQ(dark, tab_frame_color());
  ASSERT_TRUE(base::test::RunUntil(native_fade_finished));
  EXPECT_EQ((std::vector<SkColor>{dark}), published.samples());

  published.Reset();
  ASSERT_TRUE(
      content::ExecJs(picker, "window.magican.theme.previewTheme('sky');"));
  ASSERT_TRUE(base::test::RunUntil([&] { return tab_frame_color() == sky; }));
  EXPECT_EQ((std::vector<SkColor>{sky}), published.samples());
  published.Reset();
  // Closing destroys the source document. Invoke close through the session so
  // the test does not wait for a JS result from a WebContents being torn down.
  session()->ClosePicker();
  ASSERT_TRUE(base::test::RunUntil([&] { return !session(); }));
  EXPECT_EQ(dark, tab_frame_color());
  ASSERT_TRUE(base::test::RunUntil(native_fade_finished));
  EXPECT_EQ((std::vector<SkColor>{dark}), published.samples());
}

IN_PROC_BROWSER_TEST_F(ThemePickerBrowserTest, InvalidApplyReturnsFalse) {
  ASSERT_NO_FATAL_FAILURE(OpenAndPreview());
  auto* contents = session()->picker_for_testing();
  EXPECT_EQ(false, content::EvalJs(contents, R"(
    window.magican.theme.applyPickerTheme('unknown-theme', '');
  )"));
  EXPECT_EQ(kDefaultThemeId,
            browser()->GetProfile()->GetPrefs()->GetString(kThemeIdPref));
  ASSERT_TRUE(session());
  ASSERT_TRUE(session()->palette());
  EXPECT_EQ("sorbet-dark", session()->palette()->id);
  ASSERT_TRUE(
      content::ExecJs(contents, "window.magican.theme.clearPreview();"));
  EXPECT_TRUE(
      base::test::RunUntil([&] { return session() && !session()->palette(); }));
}

IN_PROC_BROWSER_TEST_F(ThemePickerBrowserTest,
                       GalleryTabsCannotApplyPickerThemes) {
  auto* contents = browser_view()->GetActiveWebContents();
  ASSERT_TRUE(contents);
  const GURL origin(chrome::kPackagedMagicanUiOrigin);
  for (const char* path :
       {"/theme-picker", "/theme-picker/", "/theme-picker?from=tab",
        "/theme-picker#gallery", "/%74heme-picker"}) {
    SCOPED_TRACE(path);
    ASSERT_TRUE(content::NavigateToURL(contents, origin.Resolve(path)));
    ASSERT_NO_FATAL_FAILURE(WaitForThemeBridge(contents));
    EXPECT_EQ(true, content::EvalJs(contents, R"(
      (() => {
        const theme = window.magican.theme;
        return theme.isPicker === false &&
          ['applyPickerTheme', 'previewTheme', 'clearPreview', 'closePicker',
           'reportPickerHeight'].every(method => !(method in theme));
      })();
    )"));
    // Existing Settings methods must not allow the read-only route to write.
    EXPECT_EQ("", content::EvalJs(contents, R"(
      (async () => {
        const theme = window.magican.theme;
        theme.setTheme('sorbet-dark');
        theme.setPreference('sorbet-dark', '');
        return (await theme.getPreference()).theme;
      })();
    )"));
    EXPECT_EQ(kDefaultThemeId,
              browser()->GetProfile()->GetPrefs()->GetString(kThemeIdPref));
  }

  ASSERT_TRUE(content::NavigateToURL(contents, origin.Resolve("/settings")));
  ASSERT_NO_FATAL_FAILURE(WaitForThemeBridge(contents));
  EXPECT_EQ("sorbet-dark", content::EvalJs(contents, R"(
    (async () => {
      const theme = window.magican.theme;
      theme.setPreference('sorbet-dark', '');
      return (await theme.getPreference()).theme;
    })();
  )"));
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

IN_PROC_BROWSER_TEST_F(ThemePickerBrowserTest, HydrationKeepsPickerOpen) {
  ASSERT_NO_FATAL_FAILURE(OpenPicker());
  auto* contents = session()->picker_for_testing();
  content::TestNavigationObserver navigation(contents);
  navigation.set_wait_event(
      content::TestNavigationObserver::WaitEvent::kNavigationFinished);
  ASSERT_TRUE(content::ExecJs(contents, "history.replaceState({}, '');"));
  navigation.Wait();
  ASSERT_TRUE(session());
  EXPECT_TRUE(navigation.last_navigation_succeeded());
  ASSERT_TRUE(content::ExecJs(
      contents, "window.magican.theme.previewTheme('sorbet-dark');"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return session() && session()->palette() &&
           session()->palette()->id == "sorbet-dark";
  }));
}

IN_PROC_BROWSER_TEST_F(ThemePickerBrowserTest, NavigationClearsPreview) {
  ASSERT_NO_FATAL_FAILURE(OpenAndPreview());
  session()->picker_for_testing()->GetController().LoadURLWithParams(
      content::NavigationController::LoadURLParams(GURL("about:blank")));
  EXPECT_TRUE(base::test::RunUntil([&] { return !session(); }));
}

}  // namespace
}  // namespace magican::theme
