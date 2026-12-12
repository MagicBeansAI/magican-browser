// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_ATTENTION_WINDOW_H_
#define CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_ATTENTION_WINDOW_H_

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/timer/timer.h"
#include "content/public/browser/web_contents_delegate.h"
#include "content/public/browser/web_contents_observer.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"
#include "url/gurl.h"
#include "url/origin.h"

class Profile;

namespace content {
class FileSelectListener;
class NavigationHandle;
class WebContents;
}  // namespace content

namespace views {
class WebView;
class WidgetDelegate;
}  // namespace views

namespace magican::shell {

// Magican: the attention window ("Magican — Needs You"), the browser's port
// of Desktop's magician-attention window (desktop/src-tauri/src/tray.rs:
// 1161-1224). A standard, resizable, normally stacked window that hosts the
// web UI's /attention page through the magican:// alias, in the profile's
// default storage partition, so the page uses the same sign-in as a tab. No
// bindings are exposed to the page. Design:
// plans/work/out/design-C2-p2-06.md.
//
// One window: a new request points it at the new item and brings it forward.
// Closing it (the red button, Command+W) destroys the platform window but
// keeps the page; the window is rebuilt where it was on the next request.
// Its Live Work instance hosts the dedicated /notch-runs panel
// independently. Any other web page opens in a regular browser tab.
//
// The page can ask to be closed by opening kDismissUrl; it detects the window
// through the main frame name kFrameName.
class MagicanAttentionWindow : public content::WebContentsDelegate,
                               public content::WebContentsObserver,
                               public views::WidgetObserver {
 public:
  // window.name of the window's main frame.
  static constexpr char kFrameName[] = "magican-attention";
  // The URL the page opens to close the window.
  static constexpr char kDismissUrl[] = "about:blank#magican-attention-dismiss";

  enum class Page { kAttention, kLiveWork };
  explicit MagicanAttentionWindow(Profile* profile,
                                  Page page = Page::kAttention);
  MagicanAttentionWindow(const MagicanAttentionWindow&) = delete;
  MagicanAttentionWindow& operator=(const MagicanAttentionWindow&) = delete;
  ~MagicanAttentionWindow() override;

  // The window hosting `web_contents`, or null.
  static MagicanAttentionWindow* FromWebContents(
      content::WebContents* web_contents);

  // Loads the configured page URL and brings the window forward,
  // creating it if needed.
  void Open(const GURL& url, std::optional<gfx::Point> ear_anchor = std::nullopt);
  // Closes the platform window. The notch panel also retires its page.
  void Close();

  // Called by the window's navigation throttle for every main-frame document
  // navigation, at start (`is_start`) and at each redirect. Returns false to
  // cancel; an http(s) URL off the attention routes then opens in a tab.
  bool AllowNavigation(content::NavigationHandle& handle, bool is_start);

  // content::WebContentsDelegate:
  content::WebContents* OpenURLFromTab(
      content::WebContents* source,
      const content::OpenURLParams& params,
      base::OnceCallback<void(content::NavigationHandle&)>
          navigation_handle_callback) override;
  content::WebContents* AddNewContents(
      content::WebContents* source,
      std::unique_ptr<content::WebContents> new_contents,
      const GURL& target_url,
      WindowOpenDisposition disposition,
      const blink::mojom::WindowFeatures& window_features,
      bool user_gesture,
      bool* was_blocked) override;
  bool IsWebContentsCreationOverridden(
      content::RenderFrameHost* opener,
      content::SiteInstance* source_site_instance,
      content::mojom::WindowContainerType window_container_type,
      const GURL& opener_url,
      const std::string& frame_name,
      const GURL& target_url) override;
  content::WebContents* CreateCustomWebContents(
      content::RenderFrameHost* opener,
      content::SiteInstance* source_site_instance,
      bool is_new_browsing_instance,
      const GURL& opener_url,
      const std::string& frame_name,
      const GURL& target_url,
      WindowOpenDisposition disposition,
      const blink::mojom::WindowFeatures& window_features,
      const content::StoragePartitionConfig& partition_config,
      content::SessionStorageNamespaceHandle* session_storage_namespace)
      override;
  void CloseContents(content::WebContents* source) override;
  void RunFileChooser(content::RenderFrameHost* render_frame_host,
                      scoped_refptr<content::FileSelectListener> listener,
                      const blink::mojom::FileChooserParams& params) override;
  void RequestMediaAccessPermission(
      content::WebContents* web_contents,
      const content::MediaStreamRequest& request,
      content::MediaResponseCallback callback) override;
  bool CheckMediaAccessPermission(content::RenderFrameHost* render_frame_host,
                                  const url::Origin& security_origin,
                                  blink::mojom::MediaStreamType type) override;

  // content::WebContentsObserver:
  void DidFinishNavigation(
      content::NavigationHandle* navigation_handle) override;
  void PrimaryMainFrameRenderProcessGone(
      base::TerminationStatus status) override;

  // views::WidgetObserver:
  void OnWidgetDestroying(views::Widget* widget) override;
  void OnWidgetActivationChanged(views::Widget* widget, bool active) override;

 private:
  void EnsureWebContents();
  void EnsureWidget();
  // Starts loading `url`; returns the navigation's id, if it started.
  std::optional<int64_t> Load(const GURL& url);
  // Opens `url` in a regular tab of the window's profile.
  void OpenInBrowser(const GURL& url);
  // The page left the attention routes through navigation `navigation_id`:
  // `url` continues in a tab if MayRaiseTabOnLeave() allows it, and the
  // window closes, quiet, until the next request loads it again.
  void LeaveAttention(const GURL& url, int64_t navigation_id);
  // Whether the user is with the window: it is shown and active. A closed,
  // minimised, hidden or background window never raises a tab (self r1
  // Important; r2 I1, I2). IsVisible() stays true on another Space or behind
  // other apps; activation is what says the user is here.
  bool MayHandOff() const;
  // Drops the foreground exception of the last Open().
  void ClearFreshOpen();
  void ResetWebContents();
  // A window serves only its own route on the UI origin. The origin is pinned
  // by the window's browser-initiated load.
  bool IsWindowPath(const GURL& url) const;
  bool IsWindowUrl(const GURL& url) const;
  bool CanHandOffUrl(const GURL& url) const;
  // Where a rebuilt window goes: where the user left it, else centred on the
  // display under the cursor.
  gfx::Rect ComputeBounds() const;
  gfx::Rect ComputeInitialBounds(const gfx::Rect& work_area,
                                 const gfx::Size& frame) const;

  const raw_ptr<Profile> profile_;
  const Page page_;

  // Declared before `widget_` so the widget goes first.
  std::unique_ptr<content::WebContents> web_contents_;
  std::unique_ptr<views::WidgetDelegate> widget_delegate_;
  std::unique_ptr<views::Widget> widget_;
  raw_ptr<views::WebView> web_view_ = nullptr;
  // The load the last Open() started. While set, that navigation leaving the
  // attention routes (a server redirect to /login, say) may raise a tab even
  // though macOS refused the request's activation. Cleared when that load
  // commits, when the window loses activation, closes or loses its contents,
  // when a new Open() replaces it, and after kFreshOpenLifespan (X1 swap r1,
  // I3).
  std::optional<int64_t> fresh_open_navigation_id_;
  base::OneShotTimer fresh_open_timer_;
  base::ScopedObservation<views::Widget, views::WidgetObserver>
      widget_observation_{this};

  // The UI origin, learned from the window's own load of the alias.
  std::optional<url::Origin> ui_origin_;
  // The window's bounds when it last closed.
  std::optional<gfx::Rect> last_bounds_;

  base::WeakPtrFactory<MagicanAttentionWindow> weak_factory_{this};
};

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_ATTENTION_WINDOW_H_
