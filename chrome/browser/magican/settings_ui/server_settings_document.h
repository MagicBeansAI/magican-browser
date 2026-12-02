// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETTINGS_UI_SERVER_SETTINGS_DOCUMENT_H_
#define CHROME_BROWSER_MAGICAN_SETTINGS_UI_SERVER_SETTINGS_DOCUMENT_H_

#include "chrome/common/magican_settings.mojom-forward.h"
#include "mojo/public/cpp/bindings/pending_receiver.h"

namespace content {
class RenderFrameHost;
class WebContents;
}  // namespace content

namespace magican::settings_ui {

void ObserveSettingsNavigation(content::WebContents* contents);
void BindServerSettings(
    content::RenderFrameHost* frame,
    mojo::PendingReceiver<chrome::mojom::MagicanSettings> receiver);

}  // namespace magican::settings_ui

#endif  // CHROME_BROWSER_MAGICAN_SETTINGS_UI_SERVER_SETTINGS_DOCUMENT_H_
