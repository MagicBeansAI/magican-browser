// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_THEME_MAGICAN_THEME_DOCUMENT_H_
#define CHROME_BROWSER_MAGICAN_THEME_MAGICAN_THEME_DOCUMENT_H_

#include "chrome/common/magican_theme.mojom.h"
#include "mojo/public/cpp/bindings/pending_receiver.h"

namespace content {
class RenderFrameHost;
}

namespace magican::theme {

// Binds only for an admitted document. The receiver is dropped otherwise.
void BindTheme(content::RenderFrameHost* frame,
               mojo::PendingReceiver<chrome::mojom::MagicanTheme> receiver);

}  // namespace magican::theme

#endif  // CHROME_BROWSER_MAGICAN_THEME_MAGICAN_THEME_DOCUMENT_H_
