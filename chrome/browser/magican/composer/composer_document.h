// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_COMPOSER_COMPOSER_DOCUMENT_H_
#define CHROME_BROWSER_MAGICAN_COMPOSER_COMPOSER_DOCUMENT_H_

#include <cstdint>

#include "base/functional/callback.h"
#include "chrome/common/magican/composer.mojom-forward.h"
#include "mojo/public/cpp/bindings/pending_receiver.h"

class BrowserWindowInterface;

namespace content {
class NavigationThrottleRegistry;
class RenderFrameHost;
class WebContents;
}  // namespace content

namespace magican::composer {

inline constexpr char kComposerUrl[] =
    "chrome-untrusted://magican-app/composer";

void RegisterComposerContents(content::WebContents& contents,
                              BrowserWindowInterface& browser,
                              base::RepeatingCallback<void(bool)> ready,
                              base::RepeatingCallback<void(uint32_t)> height,
                              base::RepeatingClosure show_page_info);
// The browser-owned quick box can run with no regular tab target. It still
// uses its regular profile for typed navigation and the existing engine UI.
void RegisterPanelComposerContents(
    content::WebContents& contents,
    base::RepeatingCallback<void(bool)> ready,
    base::RepeatingCallback<void(uint32_t)> height,
    base::RepeatingCallback<void(bool)> expanded,
    base::RepeatingCallback<bool()> interactive,
    base::RepeatingClosure dismiss,
    base::RepeatingCallback<void(content::WebContents&)> show_page_info);
void SetPanelComposerTarget(content::WebContents& contents,
                            BrowserWindowInterface* browser);
bool RequestComposerFocus(content::WebContents& contents,
                          mojom::ComposerFocusReason reason);
void MaybeAddComposerNavigationThrottle(
    content::NavigationThrottleRegistry& registry);
void BindComposer(content::RenderFrameHost* frame,
                  mojo::PendingReceiver<mojom::ComposerHost> receiver);

}  // namespace magican::composer

#endif  // CHROME_BROWSER_MAGICAN_COMPOSER_COMPOSER_DOCUMENT_H_
