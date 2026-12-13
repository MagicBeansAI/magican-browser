// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/raw_ref.h"
#include "base/memory/ref_counted.h"
#include "base/memory/ref_counted_memory.h"
#include "base/test/run_until.h"
#include "base/test/scoped_feature_list.h"
#include "chrome/browser/magican/composer/composer_document.h"
#include "chrome/browser/magican/theme/magican_frame_palette.h"
#include "chrome/browser/magican/theme/magican_theme_preview.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/location_bar/location_bar_view.h"
#include "chrome/browser/ui/views/toolbar/reload_button.h"
#include "chrome/browser/ui/views/toolbar/toolbar_view.h"
#include "chrome/common/chrome_features.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_process_host.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/url_data_source.h"
#include "content/public/browser/web_contents.h"
#include "content/public/common/result_codes.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "content/public/test/no_renderer_crashes_assertion.h"
#include "content/public/test/test_navigation_observer.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/color/color_provider.h"
#include "ui/color/color_provider_key.h"
#include "ui/color/color_provider_source_observer.h"
#include "ui/compositor/layer.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/animation/animation_test_api.h"
#include "ui/gfx/scoped_animation_duration_scale_mode.h"
#include "ui/native_theme/native_theme.h"
#include "ui/views/cascading_property.h"
#include "ui/views/controls/focus_ring.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_delegate.h"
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

const ui::Layer* FindFrameSnapshot(const views::Widget& widget) {
  const auto* layer = widget.GetLayer();
  if (!layer) {
    return nullptr;
  }
  auto found =
      std::ranges::find_if(layer->children(), [](const ui::Layer* child) {
        return child->name() == "MagicanThemeFrameSnapshot";
      });
  return found == layer->children().end() ? nullptr : found->get();
}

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
  ThemePickerBrowserTest() : ThemePickerBrowserTest(/*composer=*/false) {}

 protected:
  explicit ThemePickerBrowserTest(bool composer) {
    if (composer) {
      features_.InitWithFeatures({chrome::features::kMagicanPhase3,
                                  chrome::features::kMagicanThemePicker,
                                  chrome::features::kMagicanComposerBar},
                                 {::features::kWebUIToolbar});
    } else {
      features_.InitWithFeatures({chrome::features::kMagicanPhase3,
                                  chrome::features::kMagicanThemePicker},
                                 {::features::kWebUIToolbar});
    }
  }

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
    EXPECT_EQ("", content::EvalJs(contents, "window.name"));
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

IN_PROC_BROWSER_TEST_F(ThemePickerBrowserTest, FirstPaintUsesCommittedPaper) {
  browser()->GetProfile()->GetPrefs()->SetString(kThemeIdPref, "sorbet-dark");
  browser_view()->ToggleMagicanThemePicker();
  ASSERT_TRUE(session());
  auto* contents = session()->picker_for_testing();
  ASSERT_TRUE(contents);
  const auto* palette = FindFramePalette("sorbet-dark");
  ASSERT_TRUE(palette);
  auto* render_view = contents->GetRenderWidgetHostView();
  ASSERT_TRUE(render_view);
  EXPECT_EQ(palette->frame, render_view->GetBackgroundColor());
}

#if defined(MAGICAN_HAS_PACKAGED_UI_TEST_ASSETS)
class BundledThemePickerBrowserTest : public ThemePickerBrowserTest {
 protected:
  // Keep the production data source for this test.
  void SetUpOnMainThread() override {}
};

IN_PROC_BROWSER_TEST_F(BundledThemePickerBrowserTest,
                       UnnamedPickerAloneReceivesNativeBootMarkup) {
  browser_view()->ToggleMagicanThemePicker();
  ASSERT_TRUE(session());
  auto* picker = session()->picker_for_testing();
  ASSERT_TRUE(content::WaitForLoadStop(picker));
  ASSERT_TRUE(IsThemePickerUrl(picker->GetLastCommittedURL()));
  EXPECT_EQ("", content::EvalJs(picker, "window.name"));

  // Read the delivered HTML even if hydration already cleared the marker in
  // the live DOM. A different WebContents serving the same URL must omit it.
  constexpr char kReadBootMarkup[] = R"JS(
    (async () => {
      const html = await (await fetch(location.href)).text();
      return new DOMParser().parseFromString(html, 'text/html')
        .documentElement.hasAttribute('data-theme-picker-boot');
    })()
  )JS";
  EXPECT_EQ(true, content::EvalJs(picker, kReadBootMarkup));
  const GURL picker_url = picker->GetLastCommittedURL();
  auto* tab = browser_view()->GetActiveWebContents();
  ASSERT_TRUE(content::NavigateToURL(tab, picker_url));
  EXPECT_EQ(false, content::EvalJs(tab, kReadBootMarkup));
}
#endif

IN_PROC_BROWSER_TEST_F(ThemePickerBrowserTest, CommitClearsPreview) {
  auto* widget = browser_view()->GetWidget();
  const auto committed = widget->GetColorProviderKeyForTesting();
  const auto committed_color =
      widget->GetColorProvider()->GetColor(ui::kColorFrameActive);
  auto* prefs = browser()->GetProfile()->GetPrefs();
  prefs->SetString(kThemeMotionPref, "still");
  ASSERT_NO_FATAL_FAILURE(OpenAndPreview());
  EXPECT_FALSE(FindFrameSnapshot(*widget));
  EXPECT_EQ(committed, widget->GetColorProviderKeyForTesting());
  EXPECT_NE(committed_color,
            widget->GetColorProvider()->GetColor(ui::kColorFrameActive));
  const auto* dark = FindFramePalette("sorbet-dark");
  ASSERT_TRUE(dark);
  const auto* preview_colors = widget->GetColorProvider();
  EXPECT_EQ(dark->frame, preview_colors->GetColor(ui::kColorFrameActive));
  EXPECT_EQ(dark->surface, preview_colors->GetColor(kColorToolbar));
  EXPECT_EQ(dark->control,
            preview_colors->GetColor(kColorLocationBarBackground));
  EXPECT_EQ(dark->accent_ink,
            preview_colors->GetColor(kColorTabFocusRingActive));
  EXPECT_EQ(dark->accent_ink,
            preview_colors->GetColor(kColorMagicanToolbarFocus));
  EXPECT_EQ(SkColorSetA(dark->accent, 0x1f),
            preview_colors->GetColor(kColorToolbarInkDropHover));
  EXPECT_EQ(SkColorSetA(dark->accent, 0x33),
            preview_colors->GetColor(kColorToolbarInkDropRipple));
  EXPECT_EQ(preview_colors->GetColor(kColorToolbarInkDropHover),
            preview_colors->GetColor(kColorMagicanToolbarButtonHover));
  EXPECT_EQ(preview_colors->GetColor(kColorToolbarInkDropRipple),
            preview_colors->GetColor(kColorMagicanToolbarButtonPressed));

  auto* location_bar = browser_view()->GetLocationBarView();
  auto* reload = browser_view()->toolbar()->reload_button();
  ASSERT_TRUE(location_bar);
  ASSERT_TRUE(reload);
  for (auto* ring :
       {views::FocusRing::Get(location_bar), views::FocusRing::Get(reload)}) {
    ASSERT_TRUE(ring);
    EXPECT_FALSE(ring->GetColorId().has_value());
    EXPECT_EQ(dark->accent_ink, views::GetCascadingAccentColor(ring));
  }

  EXPECT_EQ(dark->tab,
            preview_colors->GetColor(kColorTabBackgroundActiveFrameActive));
  EXPECT_EQ(dark->raised, preview_colors->GetColor(
                              kColorTabBackgroundInactiveHoverFrameActive));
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
  EXPECT_FALSE(FindFrameSnapshot(*widget));
  EXPECT_EQ("sorbet-dark", prefs->GetString(kThemeIdPref));
}

class ThemePickerComposerBrowserTest : public ThemePickerBrowserTest {
 public:
  ThemePickerComposerBrowserTest()
      : ThemePickerBrowserTest(/*composer=*/true) {}
};

IN_PROC_BROWSER_TEST_F(ThemePickerComposerBrowserTest,
                       ComposerHostsObservePreviewCommitAndSystemAppearance) {
  using Scheme = ui::NativeTheme::PreferredColorScheme;
  const base::ScopedClosureRunner restore_scheme(
      base::BindOnce(&ui::NativeTheme::SetPreferredColorSchemeOverride,
                     ui::NativeTheme::GetPreferredColorSchemeOverride()));
  ui::NativeTheme::SetPreferredColorSchemeOverride(Scheme::kLight);

  auto* profile = browser()->GetProfile();
  profile->GetPrefs()->SetString(kThemeIdPref, "sky");
  auto* bar = browser_view()->composer_bar_for_testing();
  ASSERT_TRUE(bar);
  auto* dock = bar->web_contents();
  ASSERT_TRUE(dock);
  auto panel =
      content::WebContents::Create(content::WebContents::CreateParams(profile));
  composer::RegisterPanelComposerContents(
      *panel, base::DoNothing(), base::DoNothing(), {}, {}, {}, {}, {}, {},
      /*mode=*/{}, base::BindRepeating([] { return true; }), base::DoNothing(),
      {});

  for (auto* contents : {dock, panel.get()}) {
    ASSERT_TRUE(content::NavigateToURL(contents, GURL(composer::kComposerUrl)));
    ASSERT_NO_FATAL_FAILURE(WaitForThemeBridge(contents));
    ASSERT_TRUE(content::ExecJs(contents, R"JS(
      const read = async () => {
        const {theme} = await window.magican.theme.getPreference();
        document.documentElement.dataset.committed = theme;
      };
      window.addEventListener('magicanthemechange', read);
      window.addEventListener('magicanthemepreviewchange', event => {
        document.documentElement.dataset.preview = event.detail;
      });
      read();
    )JS"));
  }

  auto expect_themes = [&](std::string_view committed,
                           std::string_view preview) {
    for (auto* contents : {dock, panel.get()}) {
      EXPECT_EQ(true, content::EvalJs(contents,
                                      content::JsReplace(R"JS(
        (async () => {
          const root = document.documentElement;
          const matches = () =>
            root.dataset.committed === $1 && (root.dataset.preview || '') === $2;
          const deadline = performance.now() + 5000;
          while (!matches() && performance.now() < deadline) {
            await new Promise(resolve => setTimeout(resolve, 20));
          }
          return matches();
        })()
      )JS",
                                                         committed, preview)));
    }
  };

  expect_themes("sky", "");
  // A Composer can present appearance but cannot commit it through the
  // legacy writer. A read on the same pipe follows the attempted write.
  EXPECT_EQ("sky", content::EvalJs(dock, R"JS(
    (async () => {
      await window.magican.theme.setPreference('sorbet', '');
      return (await window.magican.theme.getPreference()).theme;
    })()
  )JS"));
  ASSERT_NO_FATAL_FAILURE(OpenPicker());
  auto* picker = session()->picker_for_testing();
  ASSERT_TRUE(content::ExecJs(
      picker, "window.magican.theme.previewTheme('arcane-terminal');"));
  expect_themes("sky", "arcane-terminal");
  ASSERT_TRUE(content::ExecJs(picker, "window.magican.theme.clearPreview();"));
  expect_themes("sky", "");
  ASSERT_TRUE(content::ExecJs(
      picker, "window.magican.theme.previewTheme('longhand-dark');"));
  expect_themes("sky", "longhand-dark");
  ASSERT_EQ(true, content::EvalJs(picker,
                                  "window.magican.theme.applyPickerTheme("
                                  "'longhand-dark', '');"));
  expect_themes("longhand-dark", "");

  ASSERT_EQ(true, content::EvalJs(picker,
                                  "window.magican.theme.applyPickerTheme("
                                  "'sky', 'sky');"));
  expect_themes("sky", "");
  ui::NativeTheme::SetPreferredColorSchemeOverride(Scheme::kDark);
  expect_themes("sky-dark", "");
  ui::NativeTheme::SetPreferredColorSchemeOverride(Scheme::kLight);
  expect_themes("sky", "");
}

IN_PROC_BROWSER_TEST_F(ThemePickerBrowserTest, SnapshotFadesPublishOnce) {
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
  auto tab_frame_color = [tab] {
    return tab->GetColorProvider().GetColor(ui::kColorFrameActive);
  };
  auto fade_finished = [widget] { return !FindFrameSnapshot(*widget); };
  const auto original_key = widget->GetColorProviderKeyForTesting();
  const SkColor original = tab_frame_color();
  const SkColor dark = FindFramePalette("sorbet-dark")->frame;
  const SkColor sky = FindFramePalette("sky")->frame;
  ASSERT_NE(original, dark);
  ASSERT_NE(sky, dark);
  PublishedFrameColors published(*widget, *tab);

  ASSERT_TRUE(content::ExecJs(
      picker, "window.magican.theme.previewTheme('sorbet-dark');"));
  ASSERT_TRUE(
      base::test::RunUntil([&] { return !published.samples().empty(); }));
  const auto* snapshot = FindFrameSnapshot(*widget);
  ASSERT_TRUE(snapshot);
  // A circular reveal clips the old snapshot rather than fading its layer.
  EXPECT_FLOAT_EQ(1.0f, snapshot->GetTargetOpacity());
  const auto* contents = browser_view()->contents_container();
  ASSERT_TRUE(contents);
  EXPECT_LE(snapshot->bounds().bottom(),
            contents->ConvertRectToWidget(contents->GetLocalBounds()).y());
  EXPECT_EQ((std::vector<SkColor>{dark}), published.samples());
  EXPECT_EQ(dark, tab_frame_color());
  EXPECT_EQ(original_key, widget->GetColorProviderKeyForTesting());

  published.Reset();
  browser_view()->UserChangedTheme(BrowserThemeChangeType::kNativeTheme);
  EXPECT_FALSE(FindFrameSnapshot(*widget));
  EXPECT_EQ((std::vector<SkColor>{dark}), published.samples());
  EXPECT_EQ(dark, tab_frame_color());

  published.Reset();
  browser()->GetProfile()->GetPrefs()->SetString(kThemeMotionPref, "calm");
  ASSERT_TRUE(content::ExecJs(picker, "window.magican.theme.clearPreview();"));
  ASSERT_TRUE(
      base::test::RunUntil([&] { return !published.samples().empty(); }));
  EXPECT_TRUE(FindFrameSnapshot(*widget));
  EXPECT_EQ(original, tab_frame_color());
  ASSERT_TRUE(base::test::RunUntil(fade_finished));
  EXPECT_EQ((std::vector<SkColor>{original}), published.samples());

  published.Reset();
  ASSERT_TRUE(
      content::ExecJs(picker, "window.magican.theme.previewTheme('sky');"));
  ASSERT_TRUE(base::test::RunUntil([&] { return tab_frame_color() == sky; }));
  EXPECT_EQ((std::vector<SkColor>{sky}), published.samples());
  published.Reset();
  ASSERT_EQ(
      true,
      content::EvalJs(
          picker, "window.magican.theme.applyPickerTheme('sorbet-dark', '');"));
  ASSERT_TRUE(FindFrameSnapshot(*widget));
  EXPECT_EQ(dark, tab_frame_color());
  ASSERT_TRUE(base::test::RunUntil(fade_finished));
  EXPECT_EQ((std::vector<SkColor>{dark}), published.samples());

  published.Reset();
  ASSERT_TRUE(
      content::ExecJs(picker, "window.magican.theme.previewTheme('sky');"));
  ASSERT_TRUE(base::test::RunUntil([&] { return tab_frame_color() == sky; }));
  EXPECT_EQ((std::vector<SkColor>{sky}), published.samples());
  published.Reset();
  session()->ClosePicker();
  ASSERT_TRUE(base::test::RunUntil([&] { return !session(); }));
  EXPECT_EQ(dark, tab_frame_color());
  ASSERT_TRUE(base::test::RunUntil(fade_finished));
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
  auto* initial_focus = widget->widget_delegate()->GetInitiallyFocusedView();
  ASSERT_TRUE(initial_focus);
  EXPECT_EQ(initial_focus, widget->GetFocusManager()->GetFocusedView());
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

IN_PROC_BROWSER_TEST_F(ThemePickerBrowserTest, CommitKeepsActivePickerReveal) {
  auto render_mode = gfx::AnimationTestApi::SetRichAnimationRenderMode(
      gfx::Animation::RichAnimationRenderMode::FORCE_ENABLED);
  auto reduced_motion =
      gfx::AnimationTestApi::SetPrefersReducedMotionForTesting(false);
  gfx::ScopedAnimationDurationScaleMode duration(
      gfx::ScopedAnimationDurationScaleMode::SLOW_DURATION);
  ASSERT_NO_FATAL_FAILURE(OpenPicker());
  auto* picker = session()->picker_for_testing();
  auto* widget = browser_view()->GetWidget();
  ASSERT_TRUE(content::ExecJs(
      picker, "window.magican.theme.previewTheme('sorbet-dark');"));
  ASSERT_TRUE(base::test::RunUntil([&] { return FindFrameSnapshot(*widget); }));
  ASSERT_EQ(true, content::EvalJs(
                      picker, "window.magican.theme.applyPickerTheme('sorbet-dark', '');"));
  // Applying the exact preview must not discard the still-running reveal.
  EXPECT_TRUE(FindFrameSnapshot(*widget));
}

IN_PROC_BROWSER_TEST_F(ThemePickerBrowserTest, NavigationClearsPreview) {
  ASSERT_NO_FATAL_FAILURE(OpenAndPreview());
  session()->picker_for_testing()->GetController().LoadURLWithParams(
      content::NavigationController::LoadURLParams(GURL("about:blank")));
  EXPECT_TRUE(base::test::RunUntil([&] { return !session(); }));
}

}  // namespace
}  // namespace magican::theme
