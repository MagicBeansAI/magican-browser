// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_SIDE_PANEL_MAGICAN_MAGICAN_SIDE_PANEL_COORDINATOR_H_
#define CHROME_BROWSER_UI_VIEWS_SIDE_PANEL_MAGICAN_MAGICAN_SIDE_PANEL_COORDINATOR_H_

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/functional/callback_forward.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "chrome/browser/ui/tabs/tab_change_type.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "content/public/browser/web_contents_observer.h"
#include "ui/base/unowned_user_data/scoped_unowned_user_data.h"
#include "ui/base/window_open_disposition.h"
#include "url/gurl.h"

class BrowserWindowInterface;
class Profile;
class SidePanelEntryScope;
class TabStripModel;
struct TabStripSelectionChange;

namespace blink::mojom {
class WindowFeatures;
}  // namespace blink::mojom

namespace content {
class NavigationHandle;
class NavigationThrottleRegistry;
struct OpenURLParams;
class WebContents;
}  // namespace content

namespace views {
class View;
}  // namespace views

// Registers and manages the Magican SidePanelEntry when
// --magican-native-automation is enabled. Hosts the UI-origin /side-panel page
// inside an unprivileged views::WebView confined to the UI origin, and syncs
// the active eligible tab id into the URL fragment (#tab=<int> or #tab=).
class MagicanSidePanelCoordinator : public TabStripModelObserver,
                                    public content::WebContentsObserver {
 public:
  explicit MagicanSidePanelCoordinator(BrowserWindowInterface* browser);
  MagicanSidePanelCoordinator(const MagicanSidePanelCoordinator&) = delete;
  MagicanSidePanelCoordinator& operator=(const MagicanSidePanelCoordinator&) =
      delete;
  ~MagicanSidePanelCoordinator() override;

  DECLARE_USER_DATA(MagicanSidePanelCoordinator);
  static MagicanSidePanelCoordinator* From(BrowserWindowInterface* browser);

  static bool IsSupported(Profile* profile);

  // Attaches a main-frame navigation throttle when `registry` belongs to a
  // Magican side-panel WebContents.
  static void MaybeAddNavigationThrottle(
      content::NavigationThrottleRegistry& registry);

  // Resolves `--magican-ui-origin` if valid HTTP(S) loopback (127.0.0.1 or
  // localhost without userinfo/path/query/ref), otherwise defaults to
  // http://127.0.0.1:3002.
  static GURL ResolveUiOrigin(std::string_view raw_origin);

  // True iff `url` stays on `ui_origin` over HTTP(S) without userinfo.
  static bool IsAllowedNavigationUrl(const GURL& ui_origin, const GURL& url);

  // True iff `committed` is the panel page on the UI origin with the ref
  // "bind": the page asking for a bind ticket (contract v1 §4.6,
  // amendment 7). The coordinator mints one only if that navigation came
  // with a transient user activation, which it consumes.
  static bool IsBindTicketRequest(const GURL& ui_origin, const GURL& committed);

  // `tab_fragment` ("tab=<int>") with "&ticket=<ticket>" appended; unchanged
  // when it names no tab ("tab=") or `ticket` is empty.
  static std::string AppendBindTicket(std::string_view tab_fragment,
                                      std::string_view ticket);

  // The URL to load so the panel's committed `/side-panel` page carries
  // `#<fragment>`, or nullopt when nothing should be pushed: the committed
  // page is not the panel page on the UI origin, or the ref the page will
  // end up with already equals `fragment`. That ref is `pending_ref`, the
  // coordinator's own push still in flight (it lands after what is
  // committed now), or else the committed ref. So a hash the page lost (a
  // login round trip) is restored, a stale in-flight push is overtaken at
  // once, and an identical push is never restarted while one is loading
  // (contract v1 §4.6, amendment 6; swap-X3-p1panel-fixes I2).
  static std::optional<GURL> FragmentPushTarget(
      const GURL& ui_origin,
      const GURL& committed,
      std::optional<std::string_view> pending_ref,
      std::string_view fragment);

  // Computes the fragment ref without leading '#' ("tab=<int>" or "tab=").
  // Ineligible tabs (non-HTTP(S), incognito, UI origin, or other Magician
  // loopback URLs) produce "tab=".
  static std::string FormatTabFragment(const GURL& ui_origin,
                                       const GURL& committed_url,
                                       const GURL& visible_url,
                                       bool is_off_the_record,
                                       int tab_id);

  // Navigation confinement hooks invoked by MagicanSidePanelWebView and the
  // navigation throttle.
  bool AllowNavigation(content::NavigationHandle& handle, bool is_start);
  content::WebContents* HandleOpenURLFromTab(
      content::WebContents* source,
      const content::OpenURLParams& params);
  content::WebContents* HandleAddNewContents(
      std::unique_ptr<content::WebContents> new_contents,
      const GURL& target_url,
      bool user_gesture);
  void HandleCloseContents();

  // TabStripModelObserver:
  void OnTabStripModelChanged(TabStripModel* tab_strip_model,
                              const TabStripModelChange& change,
                              const TabStripSelectionChange& selection) override;
  void OnTabChangedAt(tabs::TabInterface* tab,
                      TabChangeType change_type) override;

  // content::WebContentsObserver:
  void DidFinishNavigation(
      content::NavigationHandle* navigation_handle) override;
  void WebContentsDestroyed() override;

 private:
  std::unique_ptr<views::View> CreateMagicanWebView(
      SidePanelEntryScope& scope);

  GURL GetUiOrigin() const;
  GURL BuildSidePanelUrl(std::string_view fragment) const;
  std::string CurrentTabFragment() const;
  void UpdateTabFragment();
  void ClearPendingPush();
  // The window's active tab's session id, or 0.
  int ActiveTabId() const;
  // Mints a bind ticket for the active tab if it is eligible, replacing any
  // earlier one.
  void MintBindTicket();
  // Takes the current bind ticket out of the fragment. It stays valid in
  // the store for a start request that already carries it.
  void DropBindTicket();
  void OpenInBrowserTab(const GURL& url, bool user_gesture);
  void DetachObservedWebContents();

  const raw_ptr<BrowserWindowInterface> browser_;
  // The coordinator's fragment push still in flight: its navigation id and
  // ref. Cleared when that navigation finishes (committed or not), when the
  // panel's WebContents is detached or goes away.
  std::optional<int64_t> pending_push_id_;
  std::string pending_push_ref_;
  // The bind ticket the fragment carries, for `bind_ticket_tab_` only.
  // Dropped from the fragment when the active tab changes or the panel goes.
  std::string bind_ticket_;
  int bind_ticket_tab_ = 0;
  ui::ScopedUnownedUserData<MagicanSidePanelCoordinator>
      scoped_unowned_user_data_;
  base::WeakPtrFactory<MagicanSidePanelCoordinator> weak_factory_{this};
};

#endif  // CHROME_BROWSER_UI_VIEWS_SIDE_PANEL_MAGICAN_MAGICAN_SIDE_PANEL_COORDINATOR_H_
