// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_MENUS_PAGE_TEXT_ROUTE_H_
#define CHROME_BROWSER_MAGICAN_MENUS_PAGE_TEXT_ROUTE_H_

#include <stdint.h>

#include <optional>
#include <string_view>

#include "chrome/browser/magican/credential/credential_policy.h"
#include "url/gurl.h"

namespace magican::menus {

// The destination fence for the opted-in page text. Raw page text may leave
// the browser only to an engine on this device: the engine Settings selected
// is the literal loopback address (127.0.0.1 or ::1, never a name) and the
// composer page asking for the text was itself served from that same origin,
// so its ordinary request goes there and nowhere else. Pure: the caller reads
// the selected engine URL and its route revision off the UI thread.
//
// Remembers the one route a read was admitted under, so the composer page can
// confirm it right before it sends (ConfirmPageTextRoute in composer.mojom)
// and drop the text if the selected engine changed or is no longer local.
class PageTextRouteFence {
 public:
  PageTextRouteFence();
  ~PageTextRouteFence();

  // Whether `selected` is an on-device engine and `page_engine_origin` (the
  // composer page's own origin) is that same origin. When true, records the
  // route and its revision; when false, forgets any earlier admission.
  bool Admit(const GURL& selected,
             uint64_t revision,
             std::string_view page_engine_origin);

  // True only for the route Admit() recorded, unchanged: the same on-device
  // origin and the same route revision. Never records anything.
  bool Confirm(const GURL& selected,
               uint64_t revision,
               std::string_view page_engine_origin) const;

  void Clear();

 private:
  struct Admitted {
    credential::ApiOrigin origin;
    uint64_t revision;
  };

  // The origin both sides agree on, or nullopt when either is not an
  // on-device engine origin or they differ.
  static std::optional<credential::ApiOrigin> OnDeviceOrigin(
      const GURL& selected,
      std::string_view page_engine_origin);

  std::optional<Admitted> admitted_;
};

}  // namespace magican::menus

#endif  // CHROME_BROWSER_MAGICAN_MENUS_PAGE_TEXT_ROUTE_H_
