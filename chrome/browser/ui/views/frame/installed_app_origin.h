// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_FRAME_INSTALLED_APP_ORIGIN_H_
#define CHROME_BROWSER_UI_VIEWS_FRAME_INSTALLED_APP_ORIGIN_H_

#include <string>

#include "chrome/common/magican/composer.mojom-forward.h"
#include "content/public/browser/weak_document_ptr.h"
#include "mojo/public/cpp/bindings/pending_receiver.h"

class BrowserWindowInterface;

namespace content {
class NavigationThrottleRegistry;
class RenderFrameHost;
class WebContents;
}  // namespace content

namespace magican {

// Display label for the Link capsule, only for a current native app tab.
std::u16string InstalledAppAddressForDisplay(content::WebContents& contents);

void OpenIsolatedInstalledApp(BrowserWindowInterface& owner,
                              content::WeakDocumentPtr source,
                              std::string installation_id,
                              std::string app_route,
                              bool scripted);

void MaybeAddInstalledAppNavigationThrottle(
    content::NavigationThrottleRegistry& registry);

void BindInstalledAppScriptedHost(
    content::RenderFrameHost* frame,
    mojo::PendingReceiver<mojom::InstalledAppScriptedHost> receiver);

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_FRAME_INSTALLED_APP_ORIGIN_H_
