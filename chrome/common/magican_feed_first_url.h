// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_COMMON_MAGICAN_FEED_FIRST_URL_H_
#define CHROME_COMMON_MAGICAN_FEED_FIRST_URL_H_

#include <cstddef>
#include <string>
#include <string_view>

#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "build/build_config.h"
#include "chrome/common/magican_ui_origin.h"
#include "url/gurl.h"

namespace chrome {

// Shared by the browser session and the renderer host install. The packaged
// page decides whether to skip its login redirect by looking for the host
// object, so both sides have to agree before any script runs.

inline bool IsDevLoopbackMagicanUrl(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || !url.has_port() ||
      url.has_username() || url.has_password()) {
    return false;
  }
  if (url.host() != "127.0.0.1" && url.host() != "localhost") {
    return false;
  }
  const int port = url.IntPort();
  return port > 0 && port <= 65535;
}

// Packaged origin, or a dev loopback when `allow_dev` is set. Any path.
// Not a suffix match, so chrome-untrusted://magican-app.evil fails.
inline bool IsMagicanStartupUrl(const GURL& url, bool allow_dev) {
  return IsPackagedMagicanUiUrl(url) ||
         (allow_dev && IsDevLoopbackMagicanUrl(url));
}

inline bool IsMagicanFeedPath(const GURL& url) {
  std::string_view path = url.path();
  if (path.size() > 1 && path.back() == '/') {
    path.remove_suffix(1);
  }
  return path == "/home" || path == "/feed";
}

inline bool IsPackagedWelcomeResumeUrl(const GURL& url) {
  return IsPackagedMagicanUiUrl(url) &&
         (url.path() == "/setup" || url.path() == "/setup/") &&
         (!url.has_query() || url.query() == "mode=managed" ||
          url.query() == "mode=mine");
}

inline bool IsMagicanDropBridgeUrl(const GURL& url) {
#if BUILDFLAG(IS_LINUX)
  if (IsPackagedMagicanUiUrl(url)) {
    return true;
  }
#endif
  return (url.SchemeIsHTTPOrHTTPS() || IsPackagedMagicanUiUrl(url)) &&
         IsMagicanFeedPath(url);
}

inline int MagicanQueryHexNibble(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  if (c >= 'A' && c <= 'F') {
    return c - 'A' + 10;
  }
  return -1;
}

// URLSearchParams decodes %XX and turns '+' into a space. Block the decoded
// key, not a value that happens to contain the word.
inline std::string DecodeMagicanQueryComponent(std::string_view raw) {
  std::string out;
  out.reserve(raw.size());
  for (size_t i = 0; i < raw.size(); ++i) {
    if (raw[i] == '+') {
      out.push_back(' ');
      continue;
    }
    if (raw[i] == '%' && i + 2 < raw.size()) {
      const int hi = MagicanQueryHexNibble(raw[i + 1]);
      const int lo = MagicanQueryHexNibble(raw[i + 2]);
      if (hi >= 0 && lo >= 0) {
        out.push_back(static_cast<char>((hi << 4) | lo));
        i += 2;
        continue;
      }
    }
    out.push_back(raw[i]);
  }
  return out;
}

inline bool MagicanQueryBlocksFeedFirst(std::string_view query) {
  if (!query.empty() && query.front() == '?') {
    query.remove_prefix(1);
  }
  while (!query.empty()) {
    const size_t amp = query.find('&');
    const std::string_view part = query.substr(0, amp);
    const size_t eq = part.find('=');
    const std::string key = DecodeMagicanQueryComponent(
        eq == std::string_view::npos ? part : part.substr(0, eq));
    if (key == "embed" || key == "native_attention" || key == "feed_item" ||
        key == "selected_item" || key == "full_feed") {
      return true;
    }
    if (amp == std::string_view::npos) {
      break;
    }
    query.remove_prefix(amp + 1);
  }
  return false;
}

inline bool IsMagicanFeedFirstUrl(const GURL& url, bool allow_dev) {
  return IsMagicanStartupUrl(url, allow_dev) && IsMagicanFeedPath(url) &&
         !MagicanQueryBlocksFeedFirst(url.query());
}

// AU1.shell.F7 (focusBar): the packaged pages that may ask the browser to
// focus the window's floor Composer bar. The feed paths keep their claim
// admission; the chat family joins them because S1's floorChatEntry calls
// focusBar from /chat (and /t/<name>/chat), where the bar is the only
// composer while the floor owns chat. Origin and feature gates still apply
// at the window (PackagedMagicanFloorOwnsChat); this is the path check only.
inline bool IsMagicanFloorFocusPath(const GURL& url) {
  if (IsMagicanFeedPath(url)) {
    return true;
  }
  std::string_view path = url.path();
  if (path.size() > 1 && path.back() == '/') {
    path.remove_suffix(1);
  }
  if (path == "/" || path == "/chat") {
    return true;
  }
  // Named chat admits exactly one nonempty team segment between "/t/" and
  // "/chat": /t/<name>/chat, not /t/<name>/extra/chat or /t//chat.
  if (path.size() >= std::string_view("/t/a/chat").size() &&
      path.starts_with("/t/") && path.ends_with("/chat")) {
    const std::string_view team = path.substr(
        std::string_view("/t/").size(),
        path.size() - std::string_view("/t/").size() -
            std::string_view("/chat").size());
    return !team.empty() && team.find('/') == std::string_view::npos;
  }
  return false;
}

// AU1.shell.F7 (openFloorDraft): the most a packaged floor-focus page may
// hand to its window's floor Composer as a draft. Same bound as the Feed's
// feedOpenDraft.
inline constexpr size_t kMaxMagicanFloorDraftBytes = 8 * 1024;

// The person's words only: nonempty, within the bound, valid UTF-8, no NUL,
// and not only whitespace. No mode, destination, session or send flag rides
// along; the floor fills its draft and the person presses Send.
inline bool IsMagicanFloorDraftText(std::string_view text) {
  return !text.empty() && text.size() <= kMaxMagicanFloorDraftBytes &&
         text.find('\0') == std::string_view::npos &&
         base::IsStringUTF8(text) &&
         !base::TrimWhitespace(base::UTF8ToUTF16(text), base::TRIM_ALL)
              .empty();
}

// The platforms the floor draft decision is made for. Tests name each one,
// so a Mac-only test binary still checks the Linux answer.
enum class MagicanFloorPlatform { kMac, kLinux, kOther };

inline constexpr MagicanFloorPlatform kCurrentMagicanFloorPlatform =
#if BUILDFLAG(IS_MAC)
    MagicanFloorPlatform::kMac;
#elif BUILDFLAG(IS_LINUX)
    MagicanFloorPlatform::kLinux;
#else
    MagicanFloorPlatform::kOther;
#endif

// Whether the window's live Feed-draft lease (the composer's
// LiveFeedAuthority) can be granted to a page-sourced request, one with no
// browser-chrome capture behind it. Mac grants the window's own authority.
// Linux admits its verified profile grant only to native browser-chrome
// callers, so a page source is always refused there. Other platforms have no
// floor.
inline constexpr bool MagicanFloorLeaseAdmitsPageSource(
    MagicanFloorPlatform platform) {
  return platform == MagicanFloorPlatform::kMac;
}

// openFloorDraft is advertised (the renderer binding, the feed-first
// admission and the composer resolver) only where its lease can be granted.
// Elsewhere the method is absent and the page keeps the words.
inline constexpr bool MagicanFloorDraftAdvertised(
    MagicanFloorPlatform platform = kCurrentMagicanFloorPlatform) {
  return MagicanFloorLeaseAdmitsPageSource(platform);
}

}  // namespace chrome

#endif  // CHROME_COMMON_MAGICAN_FEED_FIRST_URL_H_
