// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_MENUS_PAGE_TEXT_ROUTE_H_
#define CHROME_BROWSER_MAGICAN_MENUS_PAGE_TEXT_ROUTE_H_

#include <stddef.h>
#include <stdint.h>

#include <map>
#include <optional>
#include <string>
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
// Every read is admitted under its own PERMIT: an opaque id plus the on-device
// origin and route revision that read saw. The composer page carries the permit
// with the text and presents exactly that permit right before it sends (see
// ConfirmPageTextRoute in composer.mojom), so a read is never judged against a
// later read's route. A route switch retires every permit issued under the old
// route; a stale or unknown permit confirms nothing.
class PageTextRouteFence {
 public:
  // Permits kept at once; the oldest is retired first.
  static constexpr size_t kMaxPermits = 8;

  PageTextRouteFence();
  ~PageTextRouteFence();

  // Whether `selected` is an on-device engine and `page_engine_origin` (the
  // composer page's own origin) is that same origin. When true, returns a new
  // permit that records the route and its revision, and retires the permits
  // issued under any other route or revision. When false, returns the empty
  // string and forgets every earlier permit.
  std::string Admit(const GURL& selected,
                    uint64_t revision,
                    std::string_view page_engine_origin);

  // True only for a permit Admit() issued and still holds, with the route
  // unchanged: the same on-device origin and the same route revision as that
  // permit saw. Never records anything.
  bool Confirm(std::string_view permit,
               const GURL& selected,
               uint64_t revision,
               std::string_view page_engine_origin) const;

  // Whether `permit` is still held (not retired, evicted or cleared).
  bool Knows(std::string_view permit) const;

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

  uint64_t next_id_ = 1;
  std::map<uint64_t, Admitted> admitted_;
};

}  // namespace magican::menus

#endif  // CHROME_BROWSER_MAGICAN_MENUS_PAGE_TEXT_ROUTE_H_
