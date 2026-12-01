// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HOST_HOST_GATEWAY_REQUEST_H_
#define CHROME_BROWSER_MAGICAN_HOST_HOST_GATEWAY_REQUEST_H_

#include <stddef.h>

#include <string_view>

#include "base/types/expected.h"

namespace magican::host {

struct GatewayRequestHead {
  std::string_view method;
  std::string_view path;
  std::string_view host_token;
  std::string_view messages_token;
  size_t frame_size = 0;
};

enum class RequestFrameError { kIncompleteHead, kInvalid };

// Views refer into |bytes|. Check admission before appending more body bytes.
base::expected<GatewayRequestHead, RequestFrameError> ParseGatewayRequestHead(
    std::string_view bytes);

enum class RequestAdmission { kAllowed, kHostToken, kMessagesToken };

RequestAdmission AdmitGatewayRequest(const GatewayRequestHead& head,
                                     std::string_view host_token,
                                     std::string_view messages_token);

}  // namespace magican::host

#endif  // CHROME_BROWSER_MAGICAN_HOST_HOST_GATEWAY_REQUEST_H_
