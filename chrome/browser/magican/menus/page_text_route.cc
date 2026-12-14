// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/page_text_route.h"

#include <string>
#include <utility>

#include "base/strings/string_number_conversions.h"

namespace magican::menus {

namespace {

bool IsLiteralLoopback(const credential::ApiOrigin& origin) {
  // ParseApiOrigin keeps the host unbracketed. A name such as "localhost" is
  // not admitted, and an https origin must still be a loopback literal.
  return origin.host == "127.0.0.1" || origin.host == "::1";
}

// A permit is the decimal id Admit() issued, written exactly that way.
bool ParsePermit(std::string_view permit, uint64_t* id) {
  return base::StringToUint64(permit, id) && base::NumberToString(*id) == permit;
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

std::string PageTextRouteFence::Admit(const GURL& selected,
                                      uint64_t revision,
                                      std::string_view page_engine_origin) {
  auto origin = OnDeviceOrigin(selected, page_engine_origin);
  if (!origin) {
    admitted_.clear();
    return std::string();
  }
  // A route switch retires every permit issued under the old route.
  std::erase_if(admitted_, [&](const auto& entry) {
    return entry.second.revision != revision || !(entry.second.origin == *origin);
  });
  const uint64_t id = next_id_++;
  admitted_.emplace(id, Admitted{std::move(*origin), revision});
  while (admitted_.size() > kMaxPermits) {
    admitted_.erase(admitted_.begin());
  }
  return base::NumberToString(id);
}

bool PageTextRouteFence::Confirm(std::string_view permit,
                                 const GURL& selected,
                                 uint64_t revision,
                                 std::string_view page_engine_origin) const {
  uint64_t id = 0;
  if (!ParsePermit(permit, &id)) {
    return false;
  }
  auto it = admitted_.find(id);
  auto origin = OnDeviceOrigin(selected, page_engine_origin);
  return it != admitted_.end() && origin && it->second.origin == *origin &&
         it->second.revision == revision;
}

bool PageTextRouteFence::Knows(std::string_view permit) const {
  uint64_t id = 0;
  return ParsePermit(permit, &id) && admitted_.contains(id);
}

void PageTextRouteFence::Clear() {
  admitted_.clear();
}

}  // namespace magican::menus
