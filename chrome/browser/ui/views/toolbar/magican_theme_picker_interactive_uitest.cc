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
#include "chrome/browser/ui/views/toolbar/magican_theme_picker_button.h"
#include "chrome/browser/ui/views/toolbar/toolbar_view.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "chrome/test/base/interactive_test_utils.h"
#include "content/public/browser/url_data_source.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "ui/base/test/ui_controls.h"
#include "ui/color/color_id.h"
#include "ui/color/color_provider.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/views/widget/widget.h"

namespace magican::theme {
namespace {

// The packaged route still uses the real WebUI admission and theme bridge.
// The page fixture only removes the dependency on separately built UI assets.
class PickerTestDocument : public content::URLDataSource {
 public:
  std::string GetSource() override {
    return std::string(chrome::kPackagedMagicanUiOrigin) + "/";
  }

  void StartDataRequest(const GURL&,
                        const content::WebContents::Getter&,
                        GotDataCallback reply) override {
    std::move(reply).Run(base::MakeRefCounted<base::RefCountedString>(
        "<!doctype html><meta charset=utf-8><title>Theme test</title>"));
  }

  std::string GetMimeType(const GURL&) override { return "text/html"; }

  bool ShouldServeMimeTypeAsContentTypeHeader() override { return true; }
};

class ThemePickerInteractiveUiTest : public InProcessBrowserTest {
 public:
  ThemePickerInteractiveUiTest() {
    features_.InitWithFeatures({chrome::features::kMagicanPhase3,
                                chrome::features::kMagicanThemePicker},
                               {});
  }

 protected:
  void SetUpOnMainThread() override {
    content::URLDataSource::Add(browser()->GetProfile(),
                                std::make_unique<PickerTestDocument>());
  }

  ThemePickerSession* session() {
    return ThemePickerSession::Get(browser()->GetUnownedUserDataHost());
  }

 private:
  base::test::ScopedFeatureList features_;
};

IN_PROC_BROWSER_TEST_F(ThemePickerInteractiveUiTest,
                       NativeEscapeClosesMouseOpenedPickerAndClearsPreview) {
  auto* view = BrowserView::GetBrowserViewForBrowser(browser());
  auto* button = view->toolbar()->theme_picker_button_for_testing();
  ASSERT_TRUE(button);
  auto* anchor = view->GetWidget();
  const auto committed =
      anchor->GetColorProvider()->GetColor(ui::kColorFrameActive);
  ASSERT_TRUE(ui_test_utils::ShowAndFocusNativeWindow(anchor->GetNativeWindow()));
  ui_test_utils::ClickOnView(button);
  ASSERT_TRUE(base::test::RunUntil([&] { return session() != nullptr; }));
  auto* contents = session()->picker_for_testing();
  ASSERT_TRUE(content::WaitForLoadStop(contents));
  ASSERT_EQ(true, content::EvalJs(contents, R"JS(
    new Promise(resolve => {
      if (window.magican?.theme?.isPicker) resolve(true);
      else window.addEventListener('magicanthemeready',
        () => resolve(window.magican?.theme?.isPicker === true), {once:true});
    })
  )JS"));
  ASSERT_TRUE(content::ExecJs(
      contents, "window.magican.theme.previewTheme('retro-16bit');"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return session() && session()->palette() &&
           session()->palette()->id == "retro-16bit";
  }));

  auto* picker = views::Widget::GetWidgetForNativeWindow(
      contents->GetTopLevelNativeWindow());
  ASSERT_TRUE(picker);
  auto picker_widget = picker->GetWeakPtr();
  auto key_window = picker->IsActive() ? picker->GetNativeWindow()
                                       : anchor->GetNativeWindow();
  ASSERT_TRUE(ui_test_utils::SendKeyPressToWindowSync(
      key_window, ui::VKEY_ESCAPE, false, false, false, false,
      ui_controls::kKeyPress));
  ASSERT_TRUE(base::test::RunUntil([&] {
    return !session() && (!picker_widget || picker_widget->IsClosed());
  }));
  EXPECT_EQ(committed,
            anchor->GetColorProvider()->GetColor(ui::kColorFrameActive));
}

}  // namespace
}  // namespace magican::theme
