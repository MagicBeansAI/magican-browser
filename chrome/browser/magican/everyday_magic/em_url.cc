// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/em_url.h"

#include <stdint.h>

#include <string>
#include <string_view>

#include "base/strings/string_util.h"
#include "net/base/ip_address.h"
#include "url/gurl.h"

namespace magican::em {
namespace {

// Shared with the engine. A parameter whose name is on this list is not
// part of the page. The comparison is the decoded name, lower-cased.
constexpr std::string_view kTrackingParams[] = {
    "_ga",        "_gl",         "dclid",      "fbclid",     "gbraid",
    "gclid",      "gclsrc",      "igshid",     "mc_cid",     "mc_eid",
    "mkt_tok",    "msclkid",     "ncid",       "oly_anon_id", "oly_enc_id",
    "rb_clickid", "ref_src",     "s_cid",      "ttclid",     "twclid",
    "utm_campaign", "utm_content", "utm_id",   "utm_medium", "utm_source",
    "utm_term",   "vero_conv",   "wbraid",     "wickedid",   "yclid",
    "_hsenc",     "_hsmi",
};

bool IsHex(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
         (c >= 'A' && c <= 'F');
}

int HexValue(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  return c - 'A' + 10;
}

// Decodes %XX in a query name. '+' is a space, as in application/x-www-form.
std::string DecodeQueryName(std::string_view name) {
  std::string out;
  out.reserve(name.size());
  for (size_t i = 0; i < name.size(); ++i) {
    if (name[i] == '+' ) {
      out.push_back(' ');
      continue;
    }
    if (name[i] == '%' && i + 2 < name.size() && IsHex(name[i + 1]) &&
        IsHex(name[i + 2])) {
      out.push_back(static_cast<char>((HexValue(name[i + 1]) << 4) |
                                      HexValue(name[i + 2])));
      i += 2;
      continue;
    }
    out.push_back(name[i]);
  }
  return out;
}

bool IsTrackingName(std::string_view raw) {
  const std::string decoded = base::ToLowerASCII(DecodeQueryName(raw));
  for (const std::string_view name : kTrackingParams) {
    if (decoded == name) {
      return true;
    }
  }
  return false;
}

std::string FilterQuery(std::string_view query) {
  std::string out;
  while (!query.empty()) {
    const size_t amp = query.find('&');
    const std::string_view part = query.substr(0, amp);
    query = amp == std::string_view::npos ? std::string_view()
                                          : query.substr(amp + 1);
    if (part.empty()) {
      continue;
    }
    const size_t eq = part.find('=');
    const std::string_view name = eq == std::string_view::npos ? part
                                                               : part.substr(0, eq);
    if (IsTrackingName(name)) {
      continue;
    }
    if (!out.empty()) {
      out.push_back('&');
    }
    out.append(part);
  }
  return out;
}

bool EndsWithLabel(std::string_view host, std::string_view suffix) {
  return host == suffix ||
         (host.size() > suffix.size() &&
          host.substr(host.size() - suffix.size()) == suffix &&
          host[host.size() - suffix.size() - 1] == '.');
}

net::IPAddress HostAddress(const GURL& url) {
  net::IPAddress ip;
  if (!ip.AssignFromIPLiteral(url.HostNoBracketsPiece())) {
    return net::IPAddress();
  }
  if (ip.IsIPv4MappedIPv6()) {
    return net::ConvertIPv4MappedIPv6ToIPv4(ip);
  }
  return ip;
}

}  // namespace

std::optional<GURL> SanitizePageUrl(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || url.has_username() ||
      url.has_password() || url.host().empty()) {
    return std::nullopt;
  }
  GURL::Replacements strip_fragment;
  strip_fragment.ClearRef();
  GURL cleaned = url.ReplaceComponents(strip_fragment);
  const std::string query = FilterQuery(cleaned.query());
  GURL::Replacements replace_query;
  if (query.empty()) {
    replace_query.ClearQuery();
  } else {
    replace_query.SetQueryStr(std::string_view(query));
  }
  cleaned = cleaned.ReplaceComponents(replace_query);
  if (!cleaned.is_valid() || !cleaned.SchemeIsHTTPOrHTTPS() ||
      cleaned.has_ref() || cleaned.has_username() ||
      cleaned.spec().size() > kMaxUrlChars) {
    return std::nullopt;
  }
  return cleaned;
}

bool IsPrivateOrInternalHost(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || url.host().empty()) {
    return true;
  }
  const std::string host = base::ToLowerASCII(url.host());
  std::string_view bare = host;
  if (bare.ends_with('.')) {
    bare.remove_suffix(1);
  }
  if (bare.empty() || bare == "localhost" || EndsWithLabel(bare, "localhost") ||
      EndsWithLabel(bare, "local") || EndsWithLabel(bare, "internal")) {
    return true;
  }
  const net::IPAddress ip = HostAddress(url);
  if (ip.IsValid()) {
    return !IsPublicRoutableAddress(ip);
  }
  // A DNS name with no dot is a single-label intranet name. Its resolved
  // address is not visible here; the committed socket is checked separately.
  return bare.find('.') == std::string_view::npos;
}

bool IsPublicRoutableAddress(const net::IPAddress& address) {
  net::IPAddress ip = address;
  if (ip.IsIPv4MappedIPv6()) {
    ip = net::ConvertIPv4MappedIPv6ToIPv4(ip);
  }
  if (!ip.IsValid()) {
    return false;
  }
  return !ip.IsZero() && !ip.IsLoopback() && !ip.IsLinkLocal() &&
         !ip.IsUniqueLocalIPv6() && !ip.IsMulticast() && ip.IsPubliclyRoutable();
}

bool IsLoopbackEngine(const GURL& origin) {
  if (!origin.is_valid() || !origin.SchemeIsHTTPOrHTTPS() ||
      origin.has_username() || origin.has_password() || origin.has_query() ||
      origin.has_ref() || origin.host().empty()) {
    return false;
  }
  const net::IPAddress ip = HostAddress(origin);
  if (!ip.IsValid() || !ip.IsLoopback()) {
    return false;
  }
  // A publicly routable mapping must not sneak through. Literal loopback
  // only: 127.0.0.0/8 or ::1. IsLoopback covers both after unmapping.
  const int port = origin.EffectiveIntPort();
  return port > 0 && port <= 65535;
}

}  // namespace magican::em
