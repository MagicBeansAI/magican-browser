// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EDGE_EDGE_ENROLLMENT_H_
#define CHROME_BROWSER_MAGICAN_EDGE_EDGE_ENROLLMENT_H_

#include <optional>
#include <string>
#include <string_view>

#include "url/gurl.h"

namespace magican::edge {

struct EnrollmentTicket {
  GURL origin;
  std::string id;
  std::string secret;
  EnrollmentTicket();
  EnrollmentTicket(EnrollmentTicket&&);
  EnrollmentTicket& operator=(EnrollmentTicket&&);
  ~EnrollmentTicket();
};

// These links are consumed in the browser process. Only the origin may be
// presented to trusted Setup. The raw URI stays out of navigation and status.
std::optional<EnrollmentTicket> ParseEnrollmentLink(const GURL& link);
std::optional<std::string> EncodeEnrollmentExchange(
    const EnrollmentTicket& ticket,
    std::string_view device_id,
    std::string_view label);
std::optional<std::string> DecodeEnrolledProfile(const GURL& origin,
                                                 std::string_view device_id,
                                                 std::string_view response);

bool IsRemoteEdgeOrigin(const GURL& origin);

}  // namespace magican::edge

#endif  // CHROME_BROWSER_MAGICAN_EDGE_EDGE_ENROLLMENT_H_
