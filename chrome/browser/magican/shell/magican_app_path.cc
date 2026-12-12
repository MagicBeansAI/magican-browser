// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/magican_app_path.h"

#include <algorithm>

#include "base/feature_list.h"
#include "base/strings/escape.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "chrome/browser/magican_url.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/url_constants.h"
#include "net/base/url_util.h"
#include "url/origin.h"

namespace magican::shell {

namespace {

// Relative paths are checked against this stand-in for the UI origin; only
// the path, query and fragment of the result are kept.
constexpr char kPlaceholderOrigin[] = "http://magican-ui.invalid/";

std::string_view LiveWorkWindowPath() {
  return base::FeatureList::IsEnabled(chrome::features::kMagicanNotchRunsPanel)
             ? "/notch-runs"
             : "/coding-runs";
}

// This Mac. The same URL as settings_ui's kSettingsUrl, which registers the
// page; spelled out here because settings_ui depends on the shell, so the
// shell may not depend on it.
constexpr char kViewLogsUrl[] = "chrome://magican-settings/";

// The query keys that name an attention item, in the order unified-ui reads
// them (lib/attention/routeLauncher.ts:3-7).
constexpr std::string_view kAttentionItemKeys[] = {
    "attention_item",
    "approval_id",
    "correlation_id",
};

// Desktop's percent_encode_path_segment (tray.rs:1332-1343).
std::string PercentEncodeComponent(std::string_view input) {
  constexpr std::string_view kHexDigits = "0123456789ABCDEF";
  std::string output;
  output.reserve(input.size());
  for (char c : input) {
    if (base::IsAsciiAlphaNumeric(c) || c == '-' || c == '_' || c == '.' ||
        c == '~') {
      output.push_back(c);
      continue;
    }
    const unsigned char byte = static_cast<unsigned char>(c);
    output.push_back('%');
    output.push_back(kHexDigits[byte >> 4]);
    output.push_back(kHexDigits[byte & 0xF]);
  }
  return output;
}

std::string UnescapeQueryComponent(std::string_view component) {
  return base::UnescapeBinaryURLComponent(
      component, base::UnescapeRule::REPLACE_PLUS_WITH_SPACE);
}

// The first non-empty item id, as URLSearchParams.get() reads each key in
// turn: only the first occurrence of a key counts.
std::string AttentionItemFromQuery(const GURL& url) {
  for (std::string_view key : kAttentionItemKeys) {
    for (net::QueryIterator query(url); !query.IsAtEnd(); query.Advance()) {
      if (UnescapeQueryComponent(query.GetKey()) != key) {
        continue;
      }
      const std::string value = UnescapeQueryComponent(query.GetValue());
      const std::string_view item =
          base::TrimWhitespaceASCII(value, base::TRIM_ALL);
      if (!item.empty()) {
        return std::string(item);
      }
      break;
    }
  }
  return std::string();
}

}  // namespace

std::optional<AppDestination> ResolveAppPath(std::string_view path) {
  path = base::TrimString(path, " ", base::TRIM_ALL);
  if (path.size() > kMaxAppPathLength) {
    return std::nullopt;
  }
  // A backslash would read as a slash in an http URL ("/\host" is "//host").
  if (std::ranges::any_of(
          path, [](char c) { return base::IsAsciiControl(c) || c == '\\'; })) {
    return std::nullopt;
  }

  std::string relative;
  if (path.starts_with('/')) {
    relative = std::string(path);
  } else {
    // "https:", "javascript:" and the like: a scheme before any path, query
    // or fragment.
    const size_t end = path.find_first_of(":/?#");
    if (end != std::string_view::npos && path[end] == ':') {
      return std::nullopt;
    }
    relative = base::StrCat({"/", path});
  }
  // A network-path reference would name another host.
  if (relative.starts_with("//")) {
    return std::nullopt;
  }

  const GURL placeholder(kPlaceholderOrigin);
  const GURL url = placeholder.Resolve(relative);
  if (!url.is_valid() || !url::IsSameOriginWith(placeholder, url) ||
      url.has_username() || url.has_password() ||
      url.path().starts_with("//")) {
    return std::nullopt;
  }

  if (IsAttentionPath(url)) {
    return AppDestination{
        .kind = AppDestination::Kind::kAttentionWindow,
        .url = AttentionWindowUrl(AttentionItemFromQuery(url)),
    };
  }

  // Start with the path-only spelling to preserve case and escaping before
  // choosing the public spelling.
  GURL tab_url(
      base::StrCat({chrome::kMagicanScheme, "://", url.PathForRequestPiece(),
                    url.has_ref() ? "#" : "", url.ref()}));
  if (!tab_url.is_valid()) {
    return std::nullopt;
  }
  return AppDestination{
      .kind = AppDestination::Kind::kTab,
      .url = chrome::PublicMagicanAppUrl(tab_url),
  };
}

GURL AttentionWindowUrl(std::string_view item_id) {
  std::string spec =
      base::StrCat({chrome::kMagicanScheme, "://attention?native_attention=1"});
  const std::string_view item =
      base::TrimWhitespaceASCII(item_id, base::TRIM_ALL);
  if (!item.empty()) {
    base::StrAppend(&spec, {"&attention_item=", PercentEncodeComponent(item)});
  }
  return GURL(spec);
}

GURL LiveWorkWindowUrl(std::string_view item_id) {
  std::string spec = base::StrCat({"magican://", LiveWorkWindowPath().substr(1),
                                   "?native_attention=1&notch_attention=1"});
  // Desktop used bare IDs for coding runs before work items had prefixes.
  const bool coding_run =
      !item_id.starts_with("crew:") && !item_id.starts_with("task:");
  if (item_id.starts_with("run:")) {
    item_id.remove_prefix(4);
  }
  if (!item_id.empty()) {
    base::StrAppend(&spec, {coding_run ? "&run=" : "&item=",
                            PercentEncodeComponent(item_id)});
  }
  return GURL(spec);
}

bool IsLiveWorkWindowUrl(const GURL& url, const GURL& ui_origin) {
  std::string native;
  std::string notch;
  return url.is_valid() && !url.has_username() && !url.has_password() &&
         url::IsSameOriginWith(ui_origin, url) &&
         url.path() == LiveWorkWindowPath() &&
         net::GetValueForKeyInQuery(url, "native_attention", &native) &&
         native == "1" &&
         net::GetValueForKeyInQuery(url, "notch_attention", &notch) &&
         notch == "1";
}

GURL ViewLogsUrl() {
  return GURL(kViewLogsUrl);
}

bool IsAttentionPath(const GURL& url) {
  if (!url.SchemeIsHTTPOrHTTPS()) {
    return false;
  }
  const std::string_view route =
      base::TrimString(url.path(), "/", base::TRIM_TRAILING);
  return route == "/attention" || route == "/approvals";
}

std::optional<std::string> AppPathFromDeepLink(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIs(chrome::kMagicanScheme)) {
    return std::nullopt;
  }
  // magican://t/thread is /t/thread; magican:///tasks is /tasks.
  std::string path = url.has_host()
                         ? base::StrCat({"/", url.host(), url.path()})
                         : std::string(url.path());
  const std::string_view trimmed =
      base::TrimWhitespaceASCII(path, base::TRIM_ALL);
  if (trimmed.empty() || trimmed == "/") {
    path = "/home";
  }
  if (url.has_query()) {
    base::StrAppend(&path, {"?", url.query()});
  }
  if (url.has_ref()) {
    base::StrAppend(&path, {"#", url.ref()});
  }
  return path;
}

AttentionDeepLinkAction DecideAttentionDeepLink(bool shell_has_profile,
                                                bool browser_startup_complete) {
  if (shell_has_profile) {
    return AttentionDeepLinkAction::kOpen;
  }
  // Before startup completes the startup profile may still be on its way
  // (or picked); after it, a shell without a profile has none to wait for.
  return browser_startup_complete ? AttentionDeepLinkAction::kOpenInTab
                                  : AttentionDeepLinkAction::kHold;
}

bool MayRaiseTabOnLeave(bool user_with_window,
                        std::optional<int64_t> fresh_open_navigation_id,
                        int64_t leaving_navigation_id) {
  return user_with_window || fresh_open_navigation_id == leaving_navigation_id;
}

std::optional<AttentionHandOff> DecideAttentionHandOff(
    WindowOpenDisposition requested,
    bool user_gesture,
    bool user_with_window) {
  if (!user_gesture || !user_with_window) {
    return std::nullopt;
  }
  switch (requested) {
    case WindowOpenDisposition::kNewForegroundTab:
    case WindowOpenDisposition::kNewPopup:
    case WindowOpenDisposition::kNewWindow:
      return AttentionHandOff{requested, /*show_window=*/true};
    case WindowOpenDisposition::kNewBackgroundTab:
      return AttentionHandOff{requested, /*show_window=*/false};
    case WindowOpenDisposition::kUnknown:
    case WindowOpenDisposition::kCurrentTab:
    case WindowOpenDisposition::kSingletonTab:
    case WindowOpenDisposition::kSaveToDisk:
    case WindowOpenDisposition::kOffTheRecord:
    case WindowOpenDisposition::kIgnoreAction:
    case WindowOpenDisposition::kSwitchToTab:
    case WindowOpenDisposition::kNewPictureInPicture:
    case WindowOpenDisposition::kNewSplitView:
      return std::nullopt;
  }
  return std::nullopt;
}

AttentionPopupCheck DecideAttentionPopupCheck(bool popup_blocking_disabled,
                                              bool site_allows_popups,
                                              bool user_gesture,
                                              bool trusted_event) {
  if (popup_blocking_disabled || site_allows_popups) {
    return AttentionPopupCheck::kAllow;
  }
  if (!user_gesture) {
    return AttentionPopupCheck::kBlock;
  }
  // A trusted user action, such as a shift-click.
  if (trusted_event) {
    return AttentionPopupCheck::kAllow;
  }
  return AttentionPopupCheck::kAskAbusiveBlocker;
}

gfx::Rect ComputeAttentionWindowBounds(const gfx::Rect& work_area,
                                       const gfx::Size& frame) {
  const int page_width = std::max(
      kAttentionPageMinSize.width(),
      std::min(kAttentionPageSize.width(), work_area.width() - frame.width()));
  const int page_height =
      std::max(kAttentionPageMinSize.height(),
               std::min(kAttentionPageSize.height(),
                        work_area.height() - frame.height()));
  const int width = page_width + frame.width();
  const int height = page_height + frame.height();
  // On a work area smaller than the minimum, keep the title bar on screen.
  return gfx::Rect(
      work_area.x() + std::max(0, (work_area.width() - width) / 2),
      work_area.y() + std::max(0, (work_area.height() - height) / 2), width,
      height);
}

gfx::Rect ComputeNotchRunsPanelBounds(const gfx::Rect& work_area,
                                      const gfx::Size& window_size,
                                      const gfx::Point& ear) {
  constexpr int kEarGap = 8;
  gfx::Rect bounds(ear.x() - kEarGap - window_size.width(), ear.y(),
                   window_size.width(), window_size.height());
  bounds.AdjustToFit(work_area);
  return bounds;
}

}  // namespace magican::shell
