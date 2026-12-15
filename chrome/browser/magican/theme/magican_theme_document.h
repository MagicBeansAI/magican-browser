// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_THEME_MAGICAN_THEME_DOCUMENT_H_
#define CHROME_BROWSER_MAGICAN_THEME_MAGICAN_THEME_DOCUMENT_H_

#include <memory>
#include <string>
#include <string_view>

#include "base/functional/callback_forward.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/common/magican_theme.mojom.h"
#include "content/public/browser/visibility.h"
#include "mojo/public/cpp/bindings/pending_receiver.h"

class BrowserWindowInterface;
class Profile;

namespace content {
class RenderFrameHost;
}

namespace magican::theme {

struct Appearance {
  std::string theme;
  std::string auto_family;
  bool committed = false;

  bool operator==(const Appearance&) const = default;
};

Appearance ReadAppearance(Profile& profile, bool include_frame = false);
base::DictValue ProfileAppearanceValue(Profile& profile);

class ProfileAppearanceObservation {
 public:
  ProfileAppearanceObservation(Profile& profile, base::RepeatingClosure notify);
  ~ProfileAppearanceObservation();

 private:
  class Subscription;
  std::unique_ptr<Subscription> subscription_;
};
bool SaveAppearance(Profile& profile,
                    std::string_view theme_id,
                    std::string_view auto_family);

#if BUILDFLAG(IS_MAC)
void RefreshPrincipalTheme(Profile& profile);
#elif BUILDFLAG(IS_LINUX)
void RefreshLinuxPrincipalLook(BrowserWindowInterface& window);
#endif

// Binds only for an admitted document. The receiver is dropped otherwise.
void BindTheme(content::RenderFrameHost* frame,
               mojo::PendingReceiver<chrome::mojom::MagicanTheme> receiver);

// The ambient state sent to an admitted document. Only the active tab of an
// attached tab owns the window's one ambient slot; every other admitted
// document (a background or detached tab, or contents outside a tab such as
// Composer) is inactive. The owner runs only while its contents are
// VISIBLE: a hidden or minimised window reports HIDDEN and a covered one
// OCCLUDED, and both pause. Battery Saver pauses without changing the level.
chrome::mojom::MagicanAmbientState AmbientStateFor(
    bool owns_window_slot,
    content::Visibility visibility,
    bool battery_saver_active);

}  // namespace magican::theme

#endif  // CHROME_BROWSER_MAGICAN_THEME_MAGICAN_THEME_DOCUMENT_H_
