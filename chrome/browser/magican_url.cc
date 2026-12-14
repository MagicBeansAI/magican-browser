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

GURL MagicanAppDestinationForAlias(const GURL& url, const GURL& origin) {
  std::string path = MagicanAppPathForAlias(url);
  if (path.empty()) {
    return GURL();
  }

  GURL::Replacements replacements;
  replacements.SetPathStr(path);
  if (url.has_query()) {
    replacements.SetQueryStr(url.query());
  }
  if (url.has_ref()) {
    replacements.SetRefStr(url.ref());
  }
  const GURL destination = origin.ReplaceComponents(replacements);
  const GURL retired_thread = RetiredThreadDestination(destination, origin);
  return retired_thread.is_valid() ? retired_thread : destination;
}

GURL RetiredThreadDestination(const GURL &url, const GURL &ui_origin) {
  const bool configured_local_ui =
      IsMagicanDevUiUrl(url) &&
      url::Origin::Create(ui_origin).IsSameOriginWith(url);
  if (!IsPackagedMagicanUiUrl(url) && !configured_local_ui) {
    return GURL();
  }
  // Decode route names as the packaged router does. Escaped separators
  // still belong to their original segment.
  const std::string decoded =
      base::UnescapeURLComponent(url.path(), base::UnescapeRule::NORMAL);
  std::string_view path = decoded;
  if (path.ends_with('/')) {
    path.remove_suffix(1);
  }
  if (path != "/thread" && path != kMagicanLegacyThreadDocumentPath) {
    return GURL();
  }
  GURL::Replacements replacements;
  replacements.SetPathStr("/chat");
  return url.ReplaceComponents(replacements);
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

std::string KeptDropIdFromConversationId(std::string_view conversation_id) {
  constexpr std::string_view kPrefix = "drop:";
  if (!conversation_id.starts_with(kPrefix) ||
      conversation_id.size() == kPrefix.size()) {
    return {};
  }
  return std::string(conversation_id.substr(kPrefix.size()));
}

GURL MagicanFeedDropUrl(std::string_view drop_id) {
  if (drop_id.empty()) {
    return GURL();
  }
  // /home is the Feed's /feed alias, so the public spelling is magican://feed.
  return GURL(base::StrCat(
      {kMagicanScheme, "://feed?view=drops&feed_item=",
       base::EscapeQueryParamValue(drop_id, /*use_plus=*/true)}));
}

}  // namespace chrome
