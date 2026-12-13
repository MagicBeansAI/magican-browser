// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/page_text_route.h"

#include <string>
#include <utility>

namespace magican::menus {

namespace {

bool IsLiteralLoopback(const credential::ApiOrigin& origin) {
  // ParseApiOrigin keeps the host unbracketed. A name such as "localhost" is
  // not admitted, and an https origin must still be a loopback literal.
  return origin.host == "127.0.0.1" || origin.host == "::1";
}

}  // namespace

PageTextRouteFence::PageTextRouteFence() = default;
PageTextRouteFence::~PageTextRouteFence() = default;

// static
std::optional<credential::ApiOrigin> PageTextRouteFence::OnDeviceOrigin(
    const GURL& selected,
    std::string_view page_engine_origin) {
  if (!selected.is_valid() || selected.has_username() ||
      selected.has_password()) {
    return std::nullopt;
  }
  auto route = credential::ParseApiOrigin(selected.spec());
  auto page = credential::ParseApiOrigin(page_engine_origin);
  if (!route || !page || !(*route == *page) || !IsLiteralLoopback(*route)) {
    return std::nullopt;
  }
  return route;
}

bool PageTextRouteFence::Admit(const GURL& selected,
                               uint64_t revision,
                               std::string_view page_engine_origin) {
  auto origin = OnDeviceOrigin(selected, page_engine_origin);
  if (!origin) {
    admitted_.reset();
    return false;
  }
  admitted_ = Admitted{std::move(*origin), revision};
  return true;
}

bool PageTextRouteFence::Confirm(const GURL& selected,
                                 uint64_t revision,
                                 std::string_view page_engine_origin) const {
  auto origin = OnDeviceOrigin(selected, page_engine_origin);
  return admitted_ && origin && admitted_->origin == *origin &&
         admitted_->revision == revision;
}

void PageTextRouteFence::Clear() {
  admitted_.reset();
}

}  // namespace magican::menus
