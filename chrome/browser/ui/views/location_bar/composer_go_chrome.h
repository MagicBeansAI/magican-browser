// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_LOCATION_BAR_COMPOSER_GO_CHROME_H_
#define CHROME_BROWSER_UI_VIEWS_LOCATION_BAR_COMPOSER_GO_CHROME_H_

#include <memory>
#include <optional>

#include "base/functional/callback.h"
#include "ui/actions/action_id.h"

class BrowserWindowInterface;
class LocationBar;

namespace ui {
class TrackedElement;
}
namespace views {
class WebView;
}
namespace magican::composer {
class GoChrome;

std::unique_ptr<GoChrome> CreateGoChrome(
    views::WebView& host,
    bool panel = false,
    base::RepeatingClosure menu_closed = {});
// Native bubbles use the currently presented box's anchor. A missing anchor
// leaves the browser's existing fallback in charge.
ui::TrackedElement* GetGoActionAnchor(BrowserWindowInterface& browser,
                                      std::optional<actions::ActionId> action);
LocationBar* GetGoLocationBar(BrowserWindowInterface& browser);
}  // namespace magican::composer

#endif  // CHROME_BROWSER_UI_VIEWS_LOCATION_BAR_COMPOSER_GO_CHROME_H_
