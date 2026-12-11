// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/browser_ui/everyday_magic_frames.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>

#include "base/rand_util.h"
#include "base/strings/escape.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "chrome/browser/magican/browser_ui/browser_ui.h"
#include "chrome/browser/magican/everyday_magic/everyday_magic_enabled.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/grit/browser_resources.h"
#include "ui/base/resource/resource_bundle.h"
#include "url/gurl.h"

namespace magican::browser_ui {
namespace {

constexpr std::string_view kMadeFramePath = "/everyday-magic/made-frame";
constexpr std::string_view kVideoFramePath = "/everyday-magic/video-frame";

constexpr char kMadeFrameCsp[] =
    "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
    "img-src data: blob:; font-src data:; media-src data: blob:; frame-src "
    "about:; child-src about:; frame-ancestors 'self'; base-uri 'none'; "
    "form-action 'none'";

constexpr char kVideoEmbedPrefix[] = "https://www.youtube-nocookie.com/embed/";

bool IsMadeFrameUrl(const GURL& url) {
  return url.path() == kMadeFramePath && chrome::IsPackagedMagicanUiUrl(url) &&
         !url.has_query() && !url.has_ref();
}

std::string_view VideoId(const GURL& url) {
  if (url.path() != kVideoFramePath || !chrome::IsPackagedMagicanUiUrl(url) ||
      url.has_ref()) {
    return {};
  }
  std::string_view query = url.query();
  while (!query.empty()) {
    const auto [pair, rest] = base::SplitStringOnce(query, '&').value_or(
        std::pair(query, std::string_view()));
    query = rest;
    if (pair.starts_with("v=")) {
      const std::string_view id = pair.substr(2);
      if (id.size() >= 6 && id.size() <= 20 &&
          std::ranges::all_of(id, [](char c) {
            return base::IsAsciiAlphaNumeric(c) || c == '-' || c == '_';
          })) {
        return id;
      }
      return {};
    }
  }
  return {};
}

}  // namespace

bool IsEverydayMagicFrameRoute(std::string_view path) {
  if (path.starts_with('/')) {
    path.remove_prefix(1);
  }
  if (path == "everyday-magic/" || path == "everyday-magic/ear" ||
      path == "everyday-magic/ear/") {
    return false;
  }

  // Decode only for refusal. Serving checks the canonical, escaped GURL.
  std::string decoded;
  if (path.contains('%')) {
    decoded = base::UnescapeBinaryURLComponent(path);
    path = decoded;
  }
  const size_t start = path.find_first_not_of('/');
  return start != std::string_view::npos &&
         base::StartsWith(path.substr(start), "everyday-magic/",
                          base::CompareCase::INSENSITIVE_ASCII);
}

std::optional<content::URLDataSource::HtmlDocument>
ReadEverydayMagicFrameDocument(const GURL& url,
                               content::BrowserContext* context) {
  if ((url.path() != kMadeFramePath && url.path() != kVideoFramePath) ||
      !magican::everyday_magic::AreFramesEnabled(context)) {
    return std::nullopt;
  }
  const bool made_frame = IsMadeFrameUrl(url);
  const std::string_view video_id = VideoId(url);
  if (!made_frame && video_id.empty()) {
    return std::nullopt;
  }

  const std::string_view bytes =
      ui::ResourceBundle::GetSharedInstance().GetRawDataResource(
          made_frame ? IDR_MAGICAN_EM_MADE_FRAME : IDR_MAGICAN_EM_VIDEO_FRAME);
  if (bytes.empty()) {
    return std::nullopt;
  }
  if (made_frame) {
    return content::URLDataSource::HtmlDocument{std::string(bytes),
                                                kMadeFrameCsp};
  }

  const auto nonce_bytes = base::RandBytesAsVector(16);
  const std::string nonce = base::HexEncodeLower(nonce_bytes);
  std::string body(bytes);
  base::ReplaceSubstringsAfterOffset(&body, 0, "{{VIDEO_ID}}", video_id);
  base::ReplaceSubstringsAfterOffset(&body, 0, "{{NONCE}}", nonce);
  return content::URLDataSource::HtmlDocument{
      std::move(body),
      base::StrCat(
          {"default-src 'none'; frame-src https://www.youtube-nocookie.com; "
           "script-src 'nonce-",
           nonce, "'; style-src 'nonce-", nonce,
           "'; frame-ancestors 'self'; base-uri 'none'; form-action 'none'"})};
}

bool IsEverydayMagicEarChildNavigation(const GURL& parent,
                                       const GURL& child,
                                       content::BrowserContext* context) {
  if (!magican::everyday_magic::AreFramesEnabled(context)) {
    return false;
  }
  if (chrome::IsPackagedMagicanUiUrl(parent) &&
      parent.path() == kEverydayMagicEarPath && !parent.has_query() &&
      (!parent.has_ref() || IsEverydayMagicLoudnessRef(parent.ref()))) {
    return IsMadeFrameUrl(child) || !VideoId(child).empty();
  }
  if (IsMadeFrameUrl(parent)) {
    return child == GURL("about:srcdoc");
  }
  const std::string_view video_id = VideoId(parent);
  if (video_id.empty()) {
    return false;
  }
  const std::string player = base::StrCat({kVideoEmbedPrefix, video_id, "?"});
  const std::string origin = base::EscapeQueryParamValue(
      chrome::kPackagedMagicanUiOrigin, /*use_plus=*/false);
  return child == GURL(base::StrCat({player, "enablejsapi=1&origin=", origin})) ||
         child ==
             GURL(base::StrCat({player, "origin=", origin, "&enablejsapi=1"}));
}

}  // namespace magican::browser_ui
