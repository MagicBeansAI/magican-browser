// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_BROWSER_UI_BROWSER_UI_H_
#define CHROME_BROWSER_MAGICAN_BROWSER_UI_BROWSER_UI_H_

#include <string>
#include <string_view>

#include "content/public/browser/webui_config.h"
#include "ui/webui/untrusted_web_ui_controller.h"

namespace content {
class NavigationThrottleRegistry;
class WebContents;
}

namespace magican::browser_ui {

inline constexpr char kEverydayMagicEarPath[] = "/everyday-magic/ear";
inline constexpr char kEverydayMagicSelectionPath[] = "/everyday-magic/selection";

// Marks WebContents owned by the existing Magican side panel. Used only for
// presentation admission, independent of native Thread binding authority.
void SetEverydayMagicPanel(content::WebContents& contents, bool is_panel);
bool IsEverydayMagicEarDocument(const content::WebContents& contents);
bool IsEverydayMagicLoudnessRef(std::string_view ref);
void MarkEverydayMagicSelection(content::WebContents& contents);
bool IsEverydayMagicSelectionDocument(const content::WebContents& contents);
void MaybeAddEverydayMagicSelectionThrottle(
    content::NavigationThrottleRegistry& registry);
void MaybeAddVibeDevPreviewFrameThrottle(
    content::NavigationThrottleRegistry& registry);

// Resolve packaged assets and SPA routes. API and generated asset misses
// fail. Standalone Everyday Magic frame routes bypass the asset index.
std::string_view ResolveAssetPath(std::string_view path, bool asset_exists);

// Contents of magican-version.txt in the packaged UI, or empty when this
// browser has no packaged copy. The UI build writes that file from the same
// package version it bakes into the app.
std::string ReadPackagedUiVersion();

// Untrusted: no WebUI bindings, so the packaged app keeps network access.
class BrowserUI : public ui::UntrustedWebUIController {
 public:
  explicit BrowserUI(content::WebUI* web_ui);
};

class BrowserUIConfig : public content::DefaultWebUIConfig<BrowserUI> {
 public:
  BrowserUIConfig();
  bool IsWebUIEnabled(content::BrowserContext* browser_context) override;
};

}  // namespace magican::browser_ui

#endif  // CHROME_BROWSER_MAGICAN_BROWSER_UI_BROWSER_UI_H_
