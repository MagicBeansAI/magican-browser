// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican_url.h"

#include <algorithm>
#include <string>
#include <string_view>

#include "base/strings/escape.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/common/url_constants.h"
#include "net/base/url_util.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace chrome {
namespace {

std::string CanonicalAppPath(std::string_view path) {
  if (path.empty() || path == "/" || path == "/home" || path == "/home/" ||
      path == "/feed" || path == "/feed/" || path == "/drops" ||
      path == "/drops/") {
    return "/feed";
  }
  return std::string(path);
}

}  // namespace

bool IsMagicanDesktopLink(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIs(kMagicanScheme)) {
    return false;
  }

  const std::string_view host = url.host();
  const std::string_view path = url.path();
  if ((host == "android-observation" &&
       (path.empty() || path == "/play-integrity")) ||
      (host.empty() && (path == "/android-observation" ||
                        path == "/android-observation/play-integrity"))) {
    return true;
  }

  const bool connect_route =
      (host == "connect" && (path.empty() || path == "/")) ||
      (host.empty() && (path == "/connect" || path == "/connect/" ||
                        path == "connect" || path == "connect/"));
  if (!connect_route) {
    return false;
  }
  for (net::QueryIterator query(url); !query.IsAtEnd(); query.Advance()) {
    if (base::UnescapeURLComponent(query.GetKey(),
                                   base::UnescapeRule::NORMAL) == "kind" &&
        query.GetUnescapedValue() == "desktop") {
      return true;
    }
  }
  return false;
}

std::string MagicanAppPathForAlias(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIs(kMagicanScheme) || url.has_username() ||
      url.has_password() || url.has_port() || IsMagicanDesktopLink(url)) {
    return {};
  }
  return CanonicalAppPath(url.has_host()
                              ? base::StrCat({"/", url.host(), url.path()})
                              : url.GetPath());
}

GURL PublicMagicanAppUrl(const GURL& url) {
  std::string path = MagicanAppPathForAlias(url);
  if (path.empty()) {
    const bool dev_ui =
        url.SchemeIsHTTPOrHTTPS() && !url.has_username() &&
        !url.has_password() &&
        url::Origin::Create(GetMagicanUiOrigin()).IsSameOriginWith(url);
    if (!IsPackagedMagicanUiUrl(url) && !dev_ui) {
      return url;
    }
    path = CanonicalAppPath(url.path());
  }
  if (!path.starts_with('/')) {
    return url;
  }

  const std::string suffix =
      base::StrCat({url.has_query() ? "?" : "", url.query(),
                    url.has_ref() ? "#" : "", url.ref()});
  // A host-shaped first segment gets the shorter spelling if parsing it
  // round-trips without lowercasing, escaping or otherwise changing the path.
  const std::string_view segments = std::string_view(path).substr(1);
  const std::string_view first = segments.substr(0, segments.find('/'));
  if (!first.empty() && std::ranges::all_of(first, [](char c) {
        return base::IsAsciiLower(c) || base::IsAsciiDigit(c) || c == '-';
      })) {
    const GURL short_alias(base::StrCat({"magican://", segments, suffix}));
    if (MagicanAppPathForAlias(short_alias) == path) {
      return short_alias;
    }
  }
  const GURL path_alias(base::StrCat({"magican://", path, suffix}));
  return path_alias.is_valid() ? path_alias : url;
}

bool IsMagicanFeedTabUrl(const GURL& url) {
  return MagicanAppPathForAlias(PublicMagicanAppUrl(url)) == "/feed";
}

bool IsPlainMagicanFeedTabUrl(const GURL& url) {
  return !url.has_query() && !url.has_ref() && IsMagicanFeedTabUrl(url);
}

}  // namespace chrome
