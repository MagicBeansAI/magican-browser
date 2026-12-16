// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/em_page.h"

#include <algorithm>
#include <string_view>

#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "chrome/browser/magican/everyday_magic/em_url.h"
#include "net/http/http_response_headers.h"

namespace magican::em {

namespace {

bool HasStaticPublicHtmlResponse(const net::HttpResponseHeaders& headers) {
  if (headers.response_code() != 200 || headers.HasHeader("set-cookie") ||
      headers.HasHeader("www-authenticate") || headers.HasHeader("refresh")) {
    return false;
  }
  std::string type;
  if (!headers.GetMimeType(&type) || type != "text/html") {
    return false;
  }
  const auto vary = headers.GetNormalizedHeader("vary");
  if (vary && !base::EqualsCaseInsensitiveASCII(*vary, "accept-encoding")) {
    return false;
  }

  const auto cache_control = headers.GetNormalizedHeader("cache-control");
  if (!cache_control) {
    return false;
  }
  bool is_public = false;
  int shared_age = 0;
  bool have_shared_age = false;
  for (std::string_view part : base::SplitStringPiece(
           *cache_control, ",", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    const size_t equals = part.find('=');
    const auto name = base::ToLowerASCII(
        base::TrimWhitespaceASCII(part.substr(0, equals), base::TRIM_ALL));
    if (name == "private" || name == "no-store" || name == "no-cache") {
      return false;
    }
    if (base::EqualsCaseInsensitiveASCII(part, "public")) {
      is_public = true;
    }
    if (name == "s-maxage") {
      if (have_shared_age || equals == std::string_view::npos ||
          !base::StringToInt(part.substr(equals + 1), &shared_age)) {
        return false;
      }
      have_shared_age = true;
    }
  }
  return is_public && shared_age > 0;
}

}  // namespace

Exclusion ExcludePage(const PageFacts& facts,
                      const Denylist& denylist,
                      bool allow_correspondence_selection) {
  if (facts.off_the_record) {
    return Exclusion::kIncognito;
  }
  if (facts.guest) {
    return Exclusion::kGuest;
  }
  if (facts.automation) {
    return Exclusion::kAutomation;
  }
  if (facts.no_ai) {
    return Exclusion::kNoAi;
  }
  if (facts.prerender) {
    return Exclusion::kPrerender;
  }
  if (!facts.primary) {
    return Exclusion::kSubframe;
  }
  if (facts.error_page) {
    return Exclusion::kError;
  }
  if (facts.devtools ||
      (facts.url.is_valid() && facts.url.SchemeIs("devtools"))) {
    return Exclusion::kDevTools;
  }
  if (facts.opaque_origin) {
    return Exclusion::kOpaque;
  }
  if (!facts.url.is_valid() || !facts.url.SchemeIsHTTPOrHTTPS() ||
      facts.url.has_username() || facts.url.has_password() ||
      facts.url.host().empty()) {
    return Exclusion::kScheme;
  }
  if (!facts.network_public || IsPrivateOrInternalHost(facts.url)) {
    return Exclusion::kPrivateHost;
  }
  if (denylist.Matches(facts.url) &&
      !(allow_correspondence_selection && denylist.CorrespondenceFor(facts.url))) {
    return Exclusion::kSensitive;
  }
  if (!SanitizePageUrl(facts.url)) {
    return Exclusion::kUnusableUrl;
  }
  return Exclusion::kNone;
}

bool IsPublicStaticArticleResponse(const GURL& url,
                                   const net::HttpResponseHeaders& headers) {
  if (!url.SchemeIs("https") || url.host() != "www.rfc-editor.org" ||
      url.EffectiveIntPort() != 443 || url.has_username() ||
      url.has_password() || url.has_query()) {
    return false;
  }
  std::string_view path = url.path();
  if (!path.starts_with("/rfc/rfc") || !path.ends_with(".html")) {
    return false;
  }
  path.remove_prefix(std::string_view("/rfc/rfc").size());
  path.remove_suffix(std::string_view(".html").size());
  if (path.empty() || path.size() > 6 ||
      !std::ranges::all_of(path, [](char c) { return base::IsAsciiDigit(c); })) {
    return false;
  }
  if (!HasStaticPublicHtmlResponse(headers)) {
    return false;
  }

  // V1 requires an enforced closed CSP. An exact policy prevents overrides
  // such as script-src-elem and excludes workers, frames and active fetches.
  const auto policy = headers.GetNormalizedHeader("content-security-policy");
  return policy == "default-src 'none'" ||
         policy == "default-src 'none'; style-src 'unsafe-inline'";
}

bool IsPublicCaptionDocumentResponse(
    const GURL& url,
    const net::HttpResponseHeaders& headers,
    bool anonymous_direct_commit) {
  if (!anonymous_direct_commit || !url.SchemeIs("https") ||
      url.has_username() || url.has_password() || url.has_query() ||
      !HasStaticPublicHtmlResponse(headers)) {
    return false;
  }
  // Permit declarative media and tracks on a public document. An enforced
  // closed policy excludes scripts, workers, frames and authenticated fetches.
  const auto policy = headers.GetNormalizedHeader("content-security-policy");
  return policy == "default-src 'none'; media-src 'self'" ||
         policy == "default-src 'none'; media-src 'self'; "
                   "style-src 'unsafe-inline'";
}

}  // namespace magican::em
