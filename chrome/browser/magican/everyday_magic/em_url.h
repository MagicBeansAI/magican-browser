// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_URL_H_
#define CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_URL_H_

#include <optional>

#include "net/base/ip_address.h"
#include "url/gurl.h"

class GURL;

namespace magican::em {

// The engine refuses a browser moment whose URL is over this (Unicode
// scalars; the sanitized form is ASCII).
inline constexpr size_t kMaxUrlChars = 2048;

// http(s) only, no userinfo, no fragment, host lower-cased, known tracking
// parameters removed. nullopt when the URL must not be sent at all: a
// non-http(s) scheme, userinfo, an empty host, or a result over the cap.
// A fragment on the committed URL is stripped, not a reason to drop the page.
std::optional<GURL> SanitizePageUrl(const GURL& url);

// Loopback, link-local, private, unique-local, carrier-grade and other
// non-public hosts, plus localhost, single-label intranet names, and the
// reserved name suffixes `.local`, `.localhost` and `.internal`. An IP
// literal is judged after unmapping an IPv4-mapped IPv6 address (those
// report as publicly routable until unmapped).
bool IsPrivateOrInternalHost(const GURL& url);

// True only for a publicly routable address. Empty, mapped-private, and
// non-public addresses are false. IPv4-mapped IPv6 is unmapped first.
bool IsPublicRoutableAddress(const net::IPAddress& address);

// The engine the broker may call: an http(s) origin whose host is the
// literal loopback address 127.0.0.1 or ::1, with no userinfo, query or
// fragment. A hostname of "localhost" is not admitted.
bool IsLoopbackEngine(const GURL& origin);

}  // namespace magican::em

#endif  // CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_URL_H_
