// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_sync_endpoint.h"

#include <utility>

#include "base/no_destructor.h"
#include "base/strings/string_util.h"
#include "url/url_constants.h"

namespace magican::sync {

namespace {

constexpr size_t kTokenLength = 64;

struct EndpointState {
  std::optional<LocalSyncEndpoint> endpoint;
  uint64_t generation = 0;
  base::RepeatingClosureList observers;
};

EndpointState& State() {
  static base::NoDestructor<EndpointState> state;
  return *state;
}

bool IsToken(std::string_view token) {
  if (token.size() != kTokenLength) {
    return false;
  }
  for (const char c : token) {
    if (!base::IsAsciiDigit(c) && !(c >= 'a' && c <= 'f')) {
      return false;
    }
  }
  return true;
}

}  // namespace

bool ParseLocalSyncEndpoint(std::string_view origin,
                            std::string_view token,
                            std::optional<LocalSyncEndpoint>* out) {
  if (origin.empty() && token.empty()) {
    *out = std::nullopt;
    return true;
  }
  const GURL url(origin);
  if (!url.is_valid() || !url.SchemeIs(url::kHttpScheme) ||
      !(url.host() == "127.0.0.1" || url.host() == "[::1]") ||
      !url.has_port() || url.has_username() || url.has_password() ||
      url.has_query() || url.has_ref() ||
      (url.has_path() && url.path() != "/") || !IsToken(token)) {
    return false;
  }
  *out = LocalSyncEndpoint{url.GetWithEmptyPath(), std::string(token)};
  return true;
}

void SetLocalSyncEndpoint(std::optional<LocalSyncEndpoint> endpoint) {
  const auto& previous = State().endpoint;
  if (previous.has_value() != endpoint.has_value() ||
      (previous && endpoint &&
       (previous->origin != endpoint->origin || previous->token != endpoint->token))) {
    ++State().generation;
  }
  State().endpoint = std::move(endpoint);
  State().observers.Notify();
}

std::optional<LocalSyncEndpoint> GetLocalSyncEndpoint() {
  return State().endpoint;
}

uint64_t GetLocalSyncEndpointGeneration() {
  return State().generation;
}

base::CallbackListSubscription AddLocalSyncEndpointObserver(
    base::RepeatingClosure changed) {
  return State().observers.Add(std::move(changed));
}

}  // namespace magican::sync
