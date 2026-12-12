// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/magican_attention_window.h"

#include <memory>
#include <utility>

#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/scoped_refptr.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "chrome/browser/content_settings/host_content_settings_map_factory.h"
#include "chrome/browser/content_settings/page_specific_content_settings_delegate.h"
#include "chrome/browser/file_select_helper.h"
#include "chrome/browser/magican/shell/magican_app_path.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/subresource_filter/chrome_content_subresource_filter_web_contents_helper_factory.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/grit/generated_resources.h"
#include "components/blocked_content/popup_blocker.h"
#include "components/blocked_content/safe_browsing_triggered_popup_blocker.h"
#include "components/content_settings/browser/page_specific_content_settings.h"
#include "components/content_settings/core/browser/host_content_settings_map.h"
#include "components/content_settings/core/common/content_settings.h"
#include "components/content_settings/core/common/content_settings_types.h"
#include "components/embedder_support/switches.h"
#include "content/public/browser/file_select_listener.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/page.h"
#include "content/public/browser/page_navigator.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_user_data.h"
#include "third_party/blink/public/mojom/frame/triggering_event_info.mojom-shared.h"
#include "third_party/blink/public/mojom/mediastream/media_stream.mojom.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "ui/display/display.h"
#include "ui/display/screen.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/widget/widget_delegate.h"

namespace magican::shell {

namespace {

// Applies the page's request, as DecideAttentionHandOff() admitted it.
void ApplyHandOff(const AttentionHandOff& hand_off, NavigateParams& params) {
  params.disposition = hand_off.disposition;
  params.window_action = hand_off.show_window
                             ? NavigateParams::WindowAction::kShowWindow
                             : NavigateParams::WindowAction::kNoAction;
  params.user_gesture = true;
}

// Whether Chrome's popup blocker blocks a request from `source` that
// DecideAttentionHandOff() admitted. Chrome's own gate,
// blocked_content::MaybeBlockPopup(), lets this window's requests through:
// it needs a PopupBlockerTabHelper, which lives on a tabs::TabInterface
// (components/blocked_content/popup_blocker_tab_helper.cc), and this
// standalone contents is no tab. So the window asks the same questions with
// the inputs Chrome's gate gets (X1 re-check, Important): no
// `open_url_params` for window.open(), as ChromeContentBrowserClient::
// CanCreateWindow() calls it, and the link's for OpenURLFromTab(), as
// BrowserWebContentsDelegate::OpenURLFromTab() does.
bool ChromeBlocksPopup(content::WebContents& source,
                       WindowOpenDisposition disposition,
                       bool user_gesture,
                       const content::OpenURLParams* open_url_params) {
  if (!blocked_content::ConsiderForPopupBlocking(disposition)) {
    return false;
  }
  // The page that asked: Chrome takes the opener's top-level URL, which here
  // is always the window's committed page.
  const GURL& opener_url = source.GetLastCommittedURL();
  HostContentSettingsMap* settings_map =
      HostContentSettingsMapFactory::GetForProfile(source.GetBrowserContext());
  ContentSetting popups = CONTENT_SETTING_DEFAULT;
  if (settings_map) {
    popups = opener_url.is_valid()
                 ? settings_map->GetContentSetting(opener_url, opener_url,
                                                   ContentSettingsType::POPUPS)
                 : settings_map->GetDefaultContentSetting(
                       ContentSettingsType::POPUPS);
  }
  const bool trusted_event =
      open_url_params &&
      open_url_params->triggering_event_info !=
          blink::mojom::TriggeringEventInfo::kFromUntrustedEvent;
  switch (DecideAttentionPopupCheck(
      base::CommandLine::ForCurrentProcess()->HasSwitch(
          embedder_support::kDisablePopupBlocking),
      popups == CONTENT_SETTING_ALLOW, user_gesture, trusted_event)) {
    case AttentionPopupCheck::kAllow:
      return false;
    case AttentionPopupCheck::kBlock:
      return true;
    case AttentionPopupCheck::kAskAbusiveBlocker:
      break;
  }
  // Attached in EnsureWebContents() whenever Chrome would attach it to a tab.
  auto* abusive_blocker =
      blocked_content::SafeBrowsingTriggeredPopupBlocker::FromWebContents(
          &source);
  if (!abusive_blocker) {
    return false;
  }
  // The frame that asked, else the primary page (popup_blocker.cc's
  // GetSourcePageForPopup()).
  content::RenderFrameHost* source_frame =
      open_url_params ? content::RenderFrameHost::FromID(
                            open_url_params->source_render_process_id,
                            open_url_params->source_render_frame_id)
                      : nullptr;
  return abusive_blocker->ShouldApplyAbusivePopupBlocker(
      source_frame ? source_frame->GetPage() : source.GetPrimaryPage());
}

// Desktop's ATTENTION_WINDOW_TITLE (tray.rs:1023).

// How long an Open() request's load may still raise a tab without the user
// at the window. Blink's transient user activation lasts as long
// (kActivationLifespan, third_party/blink/public/common/frame/
// user_activation_state.h): long enough for a slow network round trip (the
// server's redirect to /login), short enough that a page left alone does not
// act for the user.
constexpr base::TimeDelta kFreshOpenLifespan = base::Seconds(5);

// The page, kept between Desktop's minimum and maximum sizes while the user
// resizes the window. The client view takes its size limits from here.
class AttentionWebView : public views::WebView {
  METADATA_HEADER(AttentionWebView, views::WebView)

 public:
  AttentionWebView(Profile* profile, gfx::Size minimum)
      : views::WebView(profile), minimum_(minimum) {}
  AttentionWebView(const AttentionWebView&) = delete;
  AttentionWebView& operator=(const AttentionWebView&) = delete;
  ~AttentionWebView() override = default;

  // views::View:
  gfx::Size GetMinimumSize() const override { return minimum_; }
  gfx::Size GetMaximumSize() const override { return kAttentionPageMaxSize; }

 private:
  const gfx::Size minimum_;
};

BEGIN_METADATA(AttentionWebView)
END_METADATA

// Marks the window's WebContents so its navigation throttle can find it.
class AttentionWindowTag
    : public content::WebContentsUserData<AttentionWindowTag> {
 public:
  AttentionWindowTag(const AttentionWindowTag&) = delete;
  AttentionWindowTag& operator=(const AttentionWindowTag&) = delete;
  ~AttentionWindowTag() override = default;

  MagicanAttentionWindow* window() const { return window_.get(); }

 private:
  friend class content::WebContentsUserData<AttentionWindowTag>;

  AttentionWindowTag(content::WebContents* contents,
                     base::WeakPtr<MagicanAttentionWindow> window)
      : content::WebContentsUserData<AttentionWindowTag>(*contents),
        window_(std::move(window)) {}

  base::WeakPtr<MagicanAttentionWindow> window_;

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(AttentionWindowTag);

}  // namespace

MagicanAttentionWindow::MagicanAttentionWindow(Profile* profile, Page page)
    : profile_(profile), page_(page) {}

MagicanAttentionWindow::~MagicanAttentionWindow() {
  widget_observation_.Reset();
  if (web_view_) {
    web_view_->SetWebContents(nullptr);
    web_view_ = nullptr;
  }
  widget_.reset();
  widget_delegate_.reset();
  Observe(nullptr);
  web_contents_.reset();
}

// static
MagicanAttentionWindow* MagicanAttentionWindow::FromWebContents(
    content::WebContents* web_contents) {
  AttentionWindowTag* tag =
      web_contents ? AttentionWindowTag::FromWebContents(web_contents)
                   : nullptr;
  return tag ? tag->window() : nullptr;
}

void MagicanAttentionWindow::Open(const GURL& url,
                                  std::optional<gfx::Point> ear_anchor) {
  EnsureWebContents();
  // Every request loads its item, as Desktop navigates its reused window.
  const std::optional<int64_t> navigation_id = Load(url);
  EnsureWidget();
  if (widget_->IsMinimized()) {
    widget_->Restore();
  }
  if (display::Screen* screen = display::Screen::Get();
      page_ == Page::kLiveWork && screen && ear_anchor) {
    const gfx::Point ear_pixel(ear_anchor->x() - 1, ear_anchor->y());
    const auto display = screen->GetDisplayNearestPoint(ear_pixel);
    if (display.bounds().Contains(ear_pixel)) {
      widget_->SetBounds(AnchorNotchRunsWindow(
          widget_->GetWindowBoundsInScreen(), display.work_area(), *ear_anchor));
    }
  }
  widget_->Show();
  widget_->Activate();
  web_contents_->Focus();
  // The user asked for this window, so its load may hand off to a tab even
  // if macOS refused the activation; this request replaces any earlier one.
  ClearFreshOpen();
  if (navigation_id) {
    fresh_open_navigation_id_ = navigation_id;
    fresh_open_timer_.Start(FROM_HERE, kFreshOpenLifespan, this,
                            &MagicanAttentionWindow::ClearFreshOpen);
  }
}

void MagicanAttentionWindow::Close() {
  ClearFreshOpen();
  if (widget_ && !widget_->IsClosed()) {
    widget_->Close();
  }
}

bool MagicanAttentionWindow::AllowNavigation(content::NavigationHandle& handle,
                                             bool is_start) {
  const GURL& url = handle.GetURL();
  if (!handle.IsRendererInitiated()) {
    // The window's own loads: about:blank to go quiet, and
    // magican://attention, whose URL here is already the alias's resolution
    // and so fixes the UI origin.
    if (url.IsAboutBlank()) {
      return true;
    }
    if (is_start && IsWindowPath(url)) {
      ui_origin_ = url::Origin::Create(url);
      return true;
    }
  }
  if (IsWindowUrl(url)) {
    return true;
  }
  // Anything else never commits in the window. An http(s) page continues in
  // a tab; posted, since this runs inside the navigation. If it was the
  // window's own load (the server redirected it, say to /login), the window
  // has nothing to show and closes.
  // Renderer- and browser-initiated alike go through LeaveAttention, which
  // raises a tab only while the user is with the window (self r2 I1).
  if (handle.IsInPrimaryMainFrame() && CanHandOffUrl(url)) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&MagicanAttentionWindow::LeaveAttention,
                                  weak_factory_.GetWeakPtr(), url,
                                  handle.GetNavigationId()));
  }
  return false;
}

content::WebContents* MagicanAttentionWindow::OpenURLFromTab(
    content::WebContents* source,
    const content::OpenURLParams& params,
    base::OnceCallback<void(content::NavigationHandle&)>
        navigation_handle_callback) {
  // A same-tab navigation stays in the window; its throttle and
  // DidFinishNavigation move it to a tab if it leaves the attention routes.
  if (params.disposition == WindowOpenDisposition::kCurrentTab) {
    source->GetController().LoadURLWithParams(
        content::NavigationController::LoadURLParams(params));
    return source;
  }
  // Links the page opens elsewhere (target=_blank, modifier clicks, the
  // context menu) land in a regular browser tab or window, as asked, but
  // only from a user gesture at a window the user is with; anything else is
  // dropped (X1 swap r1, I2).
  const std::optional<AttentionHandOff> hand_off = DecideAttentionHandOff(
      params.disposition, params.user_gesture, MayHandOff());
  if (!hand_off || !params.url.SchemeIsHTTPOrHTTPS()) {
    return nullptr;
  }
  // Then Chrome's popup policy, as a tab's link meets it. A blocked request
  // is dropped; there is no omnibox here to offer it back.
  if (ChromeBlocksPopup(*source, params.disposition, params.user_gesture,
                        &params)) {
    return nullptr;
  }
  NavigateParams nav_params(profile_.get(), params.url,
                            ui::PAGE_TRANSITION_LINK);
  ApplyHandOff(*hand_off, nav_params);
  ::Navigate(&nav_params);
  return nullptr;
}

content::WebContents* MagicanAttentionWindow::AddNewContents(
    content::WebContents* source,
    std::unique_ptr<content::WebContents> new_contents,
    const GURL& target_url,
    WindowOpenDisposition disposition,
    const blink::mojom::WindowFeatures& window_features,
    bool user_gesture,
    bool* was_blocked) {
  // window.open() from the page (the dismiss request never gets here; see
  // IsWebContentsCreationOverridden()). Chrome's popup blocker cannot attach
  // to this contents: PopupBlockerTabHelper lives on a tabs::TabInterface
  // (components/blocked_content/popup_blocker_tab_helper.cc), which a
  // standalone WebContents has none of, and a blocked popup is offered back
  // through the omnibox, which this window lacks. So MaybeBlockPopup() lets
  // everything through and the window applies two rules here. First its own,
  // stricter than Chrome's (X1 swap r1, I2): only a user gesture at a window
  // the user is with opens anything, even with the site's popup setting on.
  // Then Chrome's popup policy on what that admits (ChromeBlocksPopup(); X1
  // re-check, Important): a gestured window.open() from a page Safe Browsing
  // flags as abusive is blocked unless the site's popup setting is Allow.
  // What opens keeps the requested disposition. A dropped request's contents
  // are destroyed here, and window.open() sees a closed window.
  const std::optional<AttentionHandOff> hand_off =
      DecideAttentionHandOff(disposition, user_gesture, MayHandOff());
  // As in Chrome, a request without a source skips the popup blocker.
  if (!hand_off ||
      (source && ChromeBlocksPopup(*source, disposition, user_gesture,
                                   /*open_url_params=*/nullptr))) {
    if (was_blocked) {
      *was_blocked = true;
    }
    return nullptr;
  }
  NavigateParams params(profile_.get(), target_url, ui::PAGE_TRANSITION_LINK);
  params.contents_to_insert = std::move(new_contents);
  // A popup keeps the size and position it asked for (self r1 M3).
  params.window_features = window_features;
  ApplyHandOff(*hand_off, params);
  ::Navigate(&params);
  return nullptr;
}

bool MagicanAttentionWindow::IsWebContentsCreationOverridden(
    content::RenderFrameHost* opener,
    content::SiteInstance* source_site_instance,
    content::mojom::WindowContainerType window_container_type,
    const GURL& opener_url,
    const std::string& frame_name,
    const GURL& target_url) {
  // Only the dismiss request is intercepted; it never creates a window.
  return target_url == GURL(kDismissUrl);
}

content::WebContents* MagicanAttentionWindow::CreateCustomWebContents(
    content::RenderFrameHost* opener,
    content::SiteInstance* source_site_instance,
    bool is_new_browsing_instance,
    const GURL& opener_url,
    const std::string& frame_name,
    const GURL& target_url,
    WindowOpenDisposition disposition,
    const blink::mojom::WindowFeatures& window_features,
    const content::StoragePartitionConfig& partition_config,
    content::SessionStorageNamespaceHandle* session_storage_namespace) {
  // The page asked to be closed. Close outside the window-creation IPC;
  // returning null makes window.open() return null.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&MagicanAttentionWindow::Close,
                                weak_factory_.GetWeakPtr()));
  return nullptr;
}

void MagicanAttentionWindow::CloseContents(content::WebContents* source) {
  // window.close() leaves the renderer's page closing for good, so the next
  // request starts over with fresh contents. The contents cannot be destroyed
  // inside their own delegate call.
  Close();
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&MagicanAttentionWindow::ResetWebContents,
                                weak_factory_.GetWeakPtr()));
}

void MagicanAttentionWindow::RunFileChooser(
    content::RenderFrameHost* render_frame_host,
    scoped_refptr<content::FileSelectListener> listener,
    const blink::mojom::FileChooserParams& params) {
  FileSelectHelper::RunFileChooser(render_frame_host, std::move(listener),
                                   params);
}

void MagicanAttentionWindow::RequestMediaAccessPermission(
    content::WebContents* web_contents,
    const content::MediaStreamRequest& request,
    content::MediaResponseCallback callback) {
  // The page uses no camera or microphone with native_attention=1.
  std::move(callback).Run(
      blink::mojom::StreamDevicesSet(),
      blink::mojom::MediaStreamRequestResult::PERMISSION_DENIED,
      /*ui=*/nullptr);
}

bool MagicanAttentionWindow::CheckMediaAccessPermission(
    content::RenderFrameHost* render_frame_host,
    const url::Origin& security_origin,
    blink::mojom::MediaStreamType type) {
  return false;
}

void MagicanAttentionWindow::DidFinishNavigation(
    content::NavigationHandle* navigation_handle) {
  if (!navigation_handle->IsInPrimaryMainFrame() ||
      !navigation_handle->HasCommitted()) {
    return;
  }
  const GURL& url = navigation_handle->GetURL();
  // The window's own (browser-initiated) load of magican://attention,
  // resolved by the alias, fixes the UI origin; renderer-initiated loads
  // never do.
  if (!ui_origin_ && !navigation_handle->IsRendererInitiated() &&
      IsWindowPath(url)) {
    ui_origin_ = url::Origin::Create(url);
  }
  // Error pages commit with the URL that failed; the next request retries.
  if (IsWindowUrl(url) || !CanHandOffUrl(url)) {
    // The request's own load has landed: from here on only the user's
    // presence lets the page raise a tab (X1 swap r1, I3).
    if (fresh_open_navigation_id_ == navigation_handle->GetNavigationId()) {
      ClearFreshOpen();
    }
    return;
  }
  // A same-document route change (SvelteKit's goto) to /chat, a thread, or
  // /login: the page left the attention routes, so it continues in a tab.
  // Not from inside the observer call.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&MagicanAttentionWindow::LeaveAttention,
                                weak_factory_.GetWeakPtr(), url,
                                navigation_handle->GetNavigationId()));
}

void MagicanAttentionWindow::PrimaryMainFrameRenderProcessGone(
    base::TerminationStatus status) {
  // Nothing useful is left to show; the next request loads the page again.
  Close();
}

bool MagicanAttentionWindow::MayHandOff() const {
  return widget_ && !widget_->IsClosed() && widget_->IsActive();
}

void MagicanAttentionWindow::ClearFreshOpen() {
  fresh_open_navigation_id_.reset();
  fresh_open_timer_.Stop();
}

void MagicanAttentionWindow::OnWidgetActivationChanged(views::Widget* widget,
                                                       bool active) {
  // The user moved away from a window they had: the request is done with.
  if (!active) {
    ClearFreshOpen();
    if (page_ == Page::kLiveWork) {
      // A click outside dismisses only the notch panel. The platform window
      // can reactivate or go away before this activation callback unwinds.
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE, base::BindOnce(
                         [](base::WeakPtr<views::Widget> panel) {
                           if (panel && !panel->IsClosed() &&
                               !panel->IsActive()) {
                             panel->Close();
                           }
                         },
                         widget->GetWeakPtr()));
    }
  }
}

void MagicanAttentionWindow::OnWidgetDestroying(views::Widget* widget) {
  // Remember the frame. Live Work retires its live subscriptions with the
  // platform window; the standalone Attention document keeps its lifecycle.
  last_bounds_ = widget->GetRestoredBounds();
  ClearFreshOpen();
  widget_observation_.Reset();
  if (page_ == Page::kLiveWork) {
    ResetWebContents();
  }
  web_view_ = nullptr;
}

void MagicanAttentionWindow::EnsureWebContents() {
  if (web_contents_) {
    return;
  }
  content::WebContents::CreateParams params(profile_.get());
  // The page detects the window by window.name (nativeWindow.ts).
  params.main_frame_name = kFrameName;
  web_contents_ = content::WebContents::Create(params);
  web_contents_->SetDelegate(this);
  AttentionWindowTag::CreateForWebContents(web_contents_.get(),
                                           weak_factory_.GetWeakPtr());
  // What ChromeBlocksPopup() asks, attached as on a tab (tab_features.cc,
  // PopupBlockerTabHelper) and on other standalone contents (prerender, the
  // presentation receiver window): the subresource filter's Safe Browsing
  // check marks an abusive page for the abusive-popup blocker, and its
  // notification records on the page's content settings. Nothing here shows
  // UI: the window has no location bar for them to update.
  CreateSubresourceFilterWebContentsHelper(web_contents_.get());
  content_settings::PageSpecificContentSettings::CreateForWebContents(
      web_contents_.get(),
      std::make_unique<PageSpecificContentSettingsDelegate>(
          web_contents_.get()));
  blocked_content::SafeBrowsingTriggeredPopupBlocker::MaybeCreate(
      web_contents_.get());
  Observe(web_contents_.get());
  if (web_view_) {
    web_view_->SetWebContents(web_contents_.get());
  }
}

void MagicanAttentionWindow::EnsureWidget() {
  if (widget_ && !widget_->IsClosed()) {
    return;
  }
  widget_observation_.Reset();
  web_view_ = nullptr;
  widget_.reset();
  widget_delegate_.reset();

  auto delegate = std::make_unique<views::WidgetDelegate>();
  delegate->SetCanActivate(true);
  delegate->SetTitle(
      page_ == Page::kLiveWork
          ? u"Magican — Live work"
          : l10n_util::GetStringUTF16(IDS_MAGICAN_ATTENTION_WINDOW_TITLE));
  delegate->SetCanResize(true);
  delegate->SetCanMinimize(true);
  // The page has a maximum size, so no full screen.
  delegate->SetCanMaximize(false);
  delegate->SetCanFullscreen(false);
  auto web_view = std::make_unique<AttentionWebView>(
      profile_.get(), page_ == Page::kLiveWork ? kNotchRunsPageMinSize
                                              : kAttentionPageMinSize);
  web_view->SetWebContents(web_contents_.get());
  web_view_ = delegate->SetContentsView(std::move(web_view));
  widget_delegate_ = std::move(delegate);

  const bool first_show = !last_bounds_;
  views::Widget::InitParams params(
      views::Widget::InitParams::CLIENT_OWNS_WIDGET,
      views::Widget::InitParams::TYPE_WINDOW);
  params.name = "MagicanAttentionWindow";
  params.delegate = widget_delegate_.get();
  params.bounds = ComputeBounds();

  widget_ = std::make_unique<views::Widget>();
  widget_->Init(std::move(params));
#if BUILDFLAG(IS_MAC)
  // Showing it does not bring Magican's browser windows forward.
  widget_->SetActivationIndependence(true);
#endif
  if (first_show) {
    // Desktop sizes the page, not the window: add the title bar now that the
    // frame exists, and centre again.
    const gfx::Rect window = widget_->GetWindowBoundsInScreen();
    const gfx::Rect client = widget_->GetClientAreaBoundsInScreen();
    const gfx::Size frame(window.width() - client.width(),
                          window.height() - client.height());
    if (frame.width() > 0 || frame.height() > 0) {
      display::Screen* screen = display::Screen::Get();
      widget_->SetBounds(ComputeInitialBounds(
          screen ? screen->GetDisplayMatching(window).work_area() : window,
          frame));
    }
  }
  widget_observation_.Observe(widget_.get());
}

std::optional<int64_t> MagicanAttentionWindow::Load(const GURL& url) {
  // Browser-initiated, so the magican:// alias resolves to the UI origin.
  content::NavigationController::LoadURLParams load_params{url};
  load_params.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  base::WeakPtr<content::NavigationHandle> handle =
      web_contents_->GetController().LoadURLWithParams(load_params);
  if (!handle) {
    return std::nullopt;
  }
  return handle->GetNavigationId();
}

void MagicanAttentionWindow::OpenInBrowser(const GURL& url) {
  if (!url.is_valid()) {
    return;
  }
  NavigateParams params(profile_.get(), url, ui::PAGE_TRANSITION_LINK);
  params.disposition = WindowOpenDisposition::kNewForegroundTab;
  params.window_action = NavigateParams::WindowAction::kShowWindow;
  ::Navigate(&params);
}

void MagicanAttentionWindow::LeaveAttention(const GURL& url,
                                            int64_t navigation_id) {
  // Only a window the user is looking at, or the load a request just started,
  // hands its route to a tab. A closed or background window's page keeps
  // polling, and a 401 there sends it to /login; that must not raise a login
  // tab out of nowhere (self r1, Important; X1 swap r1, I3). The page just
  // goes blank, and the next request loads the attention route again.
  if (MayRaiseTabOnLeave(MayHandOff(), fresh_open_navigation_id_,
                         navigation_id)) {
    OpenInBrowser(url);
  }
  // Close rather than reload: a page that keeps leaving (signed out, say)
  // would otherwise open tab after tab. The next request loads it again.
  Close();
  if (web_contents_) {
    content::NavigationController::LoadURLParams blank{GURL("about:blank")};
    web_contents_->GetController().LoadURLWithParams(blank);
  }
}

void MagicanAttentionWindow::ResetWebContents() {
  ClearFreshOpen();
  if (web_view_) {
    web_view_->SetWebContents(nullptr);
  }
  Observe(nullptr);
  web_contents_.reset();
}

bool MagicanAttentionWindow::IsWindowPath(const GURL& url) const {
  return page_ == Page::kLiveWork
             ? IsLiveWorkWindowUrl(url, chrome::GetMagicanUiOrigin())
             : IsAttentionPath(url);
}

bool MagicanAttentionWindow::CanHandOffUrl(const GURL& url) const {
  return url.SchemeIsHTTPOrHTTPS() ||
         (page_ == Page::kLiveWork && chrome::IsPackagedMagicanUiUrl(url));
}

bool MagicanAttentionWindow::IsWindowUrl(const GURL& url) const {
  return IsWindowPath(url) && ui_origin_ && ui_origin_->IsSameOriginWith(url);
}

gfx::Rect MagicanAttentionWindow::ComputeBounds() const {
  display::Screen* screen = display::Screen::Get();
  if (last_bounds_) {
    // Where the user left it, kept on a display that is still attached.
    gfx::Rect bounds = *last_bounds_;
    if (screen) {
      bounds.AdjustToFit(screen->GetDisplayMatching(bounds).work_area());
    }
    return bounds;
  }
  // First show: centred on the display the user is working on.
  const gfx::Rect work_area =
      screen ? screen->GetDisplayNearestPoint(screen->GetCursorScreenPoint())
                   .work_area()
             : gfx::Rect(kAttentionPageSize);
  return ComputeInitialBounds(work_area, gfx::Size());
}

gfx::Rect MagicanAttentionWindow::ComputeInitialBounds(
    const gfx::Rect& work_area,
    const gfx::Size& frame) const {
  return page_ == Page::kLiveWork
             ? ComputeAttentionWindowBounds(work_area, frame, kNotchRunsPageSize,
                                            kNotchRunsPageMinSize)
             : ComputeAttentionWindowBounds(work_area, frame);
}

}  // namespace magican::shell
