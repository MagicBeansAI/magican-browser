// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_THEME_MAGICAN_THEME_DOCUMENT_H_
#define CHROME_BROWSER_MAGICAN_THEME_MAGICAN_THEME_DOCUMENT_H_

#include <string>
#include <string_view>

#include "chrome/common/magican_theme.mojom.h"
#include "mojo/public/cpp/bindings/pending_receiver.h"

class Profile;

namespace content {
class RenderFrameHost;
}

namespace magican::theme {

struct Appearance {
  std::string theme;
  std::string auto_family;
  bool committed = false;
};

Appearance ReadAppearance(Profile& profile, bool include_frame = false);
bool SaveAppearance(Profile& profile,
                    std::string_view theme_id,
                    std::string_view auto_family);

// Binds only for an admitted document. The receiver is dropped otherwise.
void BindTheme(content::RenderFrameHost* frame,
               mojo::PendingReceiver<chrome::mojom::MagicanTheme> receiver);

}  // namespace magican::theme

#endif  // CHROME_BROWSER_MAGICAN_THEME_MAGICAN_THEME_DOCUMENT_H_
