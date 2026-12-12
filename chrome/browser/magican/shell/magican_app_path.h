// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_APP_PATH_H_
#define CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_APP_PATH_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "ui/base/window_open_disposition.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "url/gurl.h"

// Magican: the pure parts of opening a web UI path from the shell (Desktop's
// app_open_destination, desktop/src-tauri/src/tray.rs:1261-1330). Design:
// plans/work/out/design-C2-p2-06.md.
namespace magican::shell {

// The attention window's page size, and the range the user may resize it
// to (Desktop's ATTENTION_WINDOW_*_SIZE, tray.rs:1024-1027).
inline constexpr gfx::Size kAttentionPageSize(820, 760);
inline constexpr gfx::Size kAttentionPageMinSize(620, 560);
inline constexpr gfx::Size kAttentionPageMaxSize(1100, 900);
inline constexpr gfx::Size kNotchRunsPageSize(400, 530);
inline constexpr gfx::Size kNotchRunsPageMinSize(320, 300);

// The longest path OpenAppPath accepts.
inline constexpr size_t kMaxAppPathLength = 4096;

struct AppDestination {
  enum class Kind {
    // /attention or /approvals: the attention window.
    kAttentionWindow,
    // Any other UI path: a regular browser tab.
    kTab,
  };

  Kind kind;
  // A magican:// URL, loaded browser-initiated so the alias resolves it to
  // the UI origin. For the attention window, AttentionWindowUrl(); for a tab,
  // magican:/// followed by the path, query and fragment.
  GURL url;
};

// Where a UI path goes, or nullopt when `path` is not a relative path on the
// UI origin: it has a scheme, starts with "//", contains a backslash or a
// control character, resolves off the origin, or is too long. A missing
// leading slash is added and surrounding spaces are ignored, as Desktop does.
std::optional<AppDestination> ResolveAppPath(std::string_view path);

// magican://attention?native_attention=1, plus &attention_item=<item> with
// every byte but ALPHA / DIGIT / "-" / "." / "_" / "~" percent-encoded when
// `item_id` is not empty (Desktop's attention_deep_link_path).
GURL AttentionWindowUrl(std::string_view item_id);

// The existing notch drawer route with a selected run or work item.
GURL LiveWorkWindowUrl(std::string_view item_id);

// True for the drawer on the selected UI origin, with both native flags.
bool IsLiveWorkWindowUrl(const GURL& url, const GURL& ui_origin);

// The tray's This Mac destination. The browser serves the page even when the
// engine is down. Desktop's former /logs path opened its bundled Settings.
GURL ViewLogsUrl();

// True for an http(s) URL whose path, less trailing slashes, is /attention or
// /approvals (unified-ui's parseAttentionRouteIntent). Says nothing about the
// origin.
bool IsAttentionPath(const GURL& url);

// The UI path a magican:// deep link names: the host joined to the path,
// /home for an empty path, then the query and fragment (Desktop's
// deep_link_path, desktop/src-tauri/src/main.rs:169-195). Nullopt for any
// other URL.
std::optional<std::string> AppPathFromDeepLink(const GURL& url);

// What to do with a magican:// link to /attention or /approvals that Launch
// Services delivers while the shell runs (kMagicanMenuBarItem on).
enum class AttentionDeepLinkAction {
  // The shell has its profile: open the attention window now.
  kOpen,
  // The browser is still starting and the shell has no eligible profile yet:
  // hold the link and open it when the shell starts on a profile.
  kHold,
  // Startup is over and the shell has no eligible profile (the profile
  // picker, a guest-only or Incognito-forced start): open a tab, as the
  // browser does with any other link.
  kOpenInTab,
};

// `shell_has_profile`: the shell has started on an eligible profile.
// `browser_startup_complete`: AppController has finished launching and
// drained its startup links (-applicationDidFinishLaunching:).
AttentionDeepLinkAction DecideAttentionDeepLink(bool shell_has_profile,
                                                bool browser_startup_complete);

// Whether the attention page leaving its routes through navigation
// `leaving_navigation_id` may raise a tab. Only while the user is with the
// window (`user_with_window`: it is shown and active), or when that
// navigation is the load an Open() request started and that request's
// exception still stands (`fresh_open_navigation_id`; macOS may have refused
// the request's activation). Any later navigation needs the user.
bool MayRaiseTabOnLeave(bool user_with_window,
                        std::optional<int64_t> fresh_open_navigation_id,
                        int64_t leaving_navigation_id);

// How a tab or window the attention page asks for opens in the browser.
struct AttentionHandOff {
  // As requested: a background tab stays in the background.
  WindowOpenDisposition disposition;
  // Whether to bring the browser window forward; only for a foreground
  // request.
  bool show_window;
};

// The hand-off for a request from the attention page to open something with
// `requested` (window.open(), a target=_blank or modifier click, a context
// menu item), or nullopt to drop it. Needs the request's `user_gesture` and
// the user at the window (`user_with_window`); keeps the requested
// disposition; and takes only a new tab, window or popup. Anything else
// (the current tab, Incognito, a download, picture-in-picture, a split view)
// is dropped.
std::optional<AttentionHandOff> DecideAttentionHandOff(
    WindowOpenDisposition requested,
    bool user_gesture,
    bool user_with_window);

// What Chrome's popup blocker still says about a request
// DecideAttentionHandOff() admitted. Chrome's own check lets the attention
// window's requests through, since it needs a tab, so the window asks the
// same questions in the order components/blocked_content/popup_blocker.cc
// (ShouldBlockPopup) asks them.
enum class AttentionPopupCheck {
  // Chrome lets it open.
  kAllow,
  // Chrome blocks it: no gesture, and the site's popup setting is not Allow.
  kBlock,
  // Chrome lets it open unless its abusive-popup blocker
  // (SafeBrowsingTriggeredPopupBlocker) applies to the page that asked.
  kAskAbusiveBlocker,
};

// `popup_blocking_disabled`: --disable-popup-blocking. `site_allows_popups`:
// the POPUPS content setting for the page's URL is Allow. `trusted_event`: a
// link open (OpenURLFromTab) not triggered by an untrusted script event;
// never true for window.open().
AttentionPopupCheck DecideAttentionPopupCheck(bool popup_blocking_disabled,
                                              bool site_allows_popups,
                                              bool user_gesture,
                                              bool trusted_event);

// The window bounds for the attention window's first show: the page at its
// default size, shrunk to fit `work_area` but never below the minimum, plus
// `frame` (what the window frame adds to the page), centred in `work_area`.
gfx::Rect ComputeAttentionWindowBounds(const gfx::Rect& work_area,
                                       const gfx::Size& frame,
                                       gfx::Size initial = kAttentionPageSize,
                                       gfx::Size minimum = kAttentionPageMinSize);

// Places the Runs panel next to the 40 DIP ear without moving the ear.
gfx::Rect AnchorNotchRunsWindow(gfx::Rect bounds,
                               const gfx::Rect& work_area,
                               gfx::Point ear_top_right);

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_APP_PATH_H_
