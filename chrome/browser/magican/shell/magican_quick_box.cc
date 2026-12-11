// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/magican_quick_box.h"

#include <algorithm>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/location.h"
#include "base/logging.h"
#include "base/memory/scoped_refptr.h"
#include "base/task/sequenced_task_runner.h"
#include "build/build_config.h"
#include "chrome/browser/file_select_helper.h"
#include "chrome/browser/magican/composer/composer_document.h"
#include "chrome/browser/magican/shell/hud_session.h"
#include "chrome/browser/media/webrtc/media_capture_devices_dispatcher.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/bubble_anchor_util.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/page_info/page_info_dialog.h"
#include "chrome/browser/ui/views/location_bar/composer_go_chrome.h"
#include "chrome/common/chrome_isolated_world_ids.h"
#include "chrome/common/magican/composer.mojom.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "components/input/native_web_keyboard_event.h"
#include "components/permissions/permission_request_manager.h"
#include "content/public/browser/file_select_listener.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/page_navigator.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_user_data.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/base/base_window.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/ui_base_types.h"
#include "ui/base/window_open_disposition.h"
#include "ui/display/display.h"
#include "ui/display/screen.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/views/controls/webview/web_contents_set_background_color.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/widget/widget_delegate.h"

namespace magican::shell {

namespace {

// Desktop's HUD stage (desktop/src-tauri/src/overlay.rs:71-75): wide enough
// to clear unified-ui's phone breakpoint, tall enough for popups below the
// panel, and capped to 90% of a small screen.
constexpr int kStageWidth = 1000;
constexpr int kStageHeight = 760;
constexpr int kComposerWidth = 680;
constexpr int kComposerExpandedWidth = 720;
constexpr int kComposerGoWidth = 800;
constexpr int kComposerGoExpandedWidth = 840;
constexpr int kComposerGutter = 16;
constexpr base::TimeDelta kComposerReadyTimeout = base::Seconds(3);

gfx::Rect CursorWorkArea() {
  display::Screen* screen = display::Screen::Get();
  return screen ? screen->GetDisplayNearestPoint(screen->GetCursorScreenPoint())
                      .work_area()
                : gfx::Rect(kStageWidth, kStageHeight);
}

base::WeakPtr<BrowserWindowInterface> ComposerTarget(Profile* profile) {
  auto* browser = GetLastActiveBrowserWindowInterfaceWithAnyProfile();
  if (browser && browser->GetProfile() == profile &&
      browser->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
      browser->GetWindow() && browser->GetWindow()->IsActive()) {
    return browser->GetWeakPtr();
  }
  return {};
}
// Percent of the work area the stage may use.
constexpr int kMaxScreenPercent = 90;

// A click on the menu-bar item can take key status from the box just before
// the click itself arrives. Within this window that click means "close".
constexpr base::TimeDelta kReopenGuard = base::Milliseconds(300);

bool IsQuickBoxBrowserDestination(const GURL& url) {
  return chrome::IsPackagedMagicanUiUrl(url) || url.SchemeIsHTTPOrHTTPS();
}

// Tells the box when a file chooser opened from the page closes, so the
// chooser taking key status does not hide the box.
class QuickBoxFileSelectListener : public content::FileSelectListener {
 public:
  QuickBoxFileSelectListener(base::WeakPtr<MagicanQuickBox> box,
                             scoped_refptr<content::FileSelectListener> inner)
      : box_(std::move(box)), inner_(std::move(inner)) {
    if (box_) {
      generation_ = box_->OnFileChooserOpened();
    }
  }

  QuickBoxFileSelectListener(const QuickBoxFileSelectListener&) = delete;
  QuickBoxFileSelectListener& operator=(const QuickBoxFileSelectListener&) =
      delete;

  // content::FileSelectListener:
  void FileSelected(std::vector<blink::mojom::FileChooserFileInfoPtr> files,
                    const base::FilePath& base_dir,
                    blink::mojom::FileChooserParams::Mode mode) override {
    MarkClosed();
    inner_->FileSelected(std::move(files), base_dir, mode);
  }

  void FileSelectionCanceled() override {
    VLOG(1) << "Quick box file chooser canceled: dialog_canceled";
    MarkClosed();
    inner_->FileSelectionCanceled();
  }

 protected:
  ~QuickBoxFileSelectListener() override { MarkClosed(); }

 private:
  void MarkClosed() {
    if (closed_) {
      return;
    }
    closed_ = true;
    if (box_) {
      box_->OnFileChooserClosed(generation_);
    }
  }

  base::WeakPtr<MagicanQuickBox> box_;
  scoped_refptr<content::FileSelectListener> inner_;
  uint64_t generation_ = 0;
  bool closed_ = false;
};

// Marks the box's WebContents so its navigation throttle can find the box.
class QuickBoxTag : public content::WebContentsUserData<QuickBoxTag> {
 public:
  QuickBoxTag(const QuickBoxTag&) = delete;
  QuickBoxTag& operator=(const QuickBoxTag&) = delete;
  ~QuickBoxTag() override = default;

  MagicanQuickBox* box() const { return box_.get(); }

 private:
  friend class content::WebContentsUserData<QuickBoxTag>;

  QuickBoxTag(content::WebContents* contents,
              base::WeakPtr<MagicanQuickBox> box)
      : content::WebContentsUserData<QuickBoxTag>(*contents),
        box_(std::move(box)) {}

  base::WeakPtr<MagicanQuickBox> box_;

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(QuickBoxTag);

}  // namespace

MagicanQuickBox::MagicanQuickBox(Profile* profile)
    : profile_(profile),
      composer_enabled_(chrome::features::IsMagicanComposerPanelEnabled() &&
                        profile && profile->IsRegularProfile() &&
                        !profile->IsOffTheRecord()),
      composer_mode_(composer_enabled_) {}

// static
MagicanQuickBox* MagicanQuickBox::FromWebContents(
    content::WebContents* web_contents) {
  QuickBoxTag* tag =
      web_contents ? QuickBoxTag::FromWebContents(web_contents) : nullptr;
  return tag ? tag->box() : nullptr;
}

bool MagicanQuickBox::AllowNavigation(content::NavigationHandle& handle,
                                      bool is_start) {
  const GURL& url = handle.GetURL();
  if (composer_mode_) {
    return handle.IsInPrimaryMainFrame() && IsComposerPath(url);
  }
  if (!handle.IsRendererInitiated()) {
    // The box's own loads: about:blank to go quiet, and magican://hud, whose
    // URL here is already the alias's resolution and so fixes the UI origin.
    if (url.IsAboutBlank()) {
      return true;
    }
    if (is_start && IsHudPath(url)) {
      hud_origin_ = url::Origin::Create(url);
      return true;
    }
  }
  if (IsHudUrl(url)) {
    return true;
  }
  // Anything else never commits in the box. An http(s) page continues in a
  // tab; posted, since this runs inside the navigation. A cancelled route
  // change may have left the page's own state behind, so /hud starts fresh
  // on the next show.
  if (handle.IsInPrimaryMainFrame()) {
    reload_on_show_ = true;
    if (IsQuickBoxBrowserDestination(url)) {
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE, base::BindOnce(&MagicanQuickBox::OpenInBrowser,
                                    weak_factory_.GetWeakPtr(), url));
    }
  }
  return false;
}

MagicanQuickBox::~MagicanQuickBox() {
  weak_factory_.InvalidateWeakPtrs();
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

bool MagicanQuickBox::Toggle(base::OnceClosure on_load_failure) {
  if (IsShowing() || composer_pending_) {
    Hide();
    return true;
  }
  if (!last_auto_hide_.is_null() &&
      base::TimeTicks::Now() - last_auto_hide_ < kReopenGuard) {
    return true;
  }
  if (!web_contents_ || reload_on_show_ || web_contents_->IsLoading() ||
      (composer_enabled_ && (!composer_ready_ || !composer_height_))) {
    on_load_failure_ = std::move(on_load_failure);
  }
  if (Show()) {
    return true;
  }
  on_load_failure_.Reset();
  return false;
}

bool MagicanQuickBox::Show() {
  if (composer_enabled_ && !composer_mode_ && !IsShowing()) {
    ResetWebContents();
    composer_mode_ = true;
  }
  return ShowBox();
}

bool MagicanQuickBox::ShowBox() {
  if (composer_mode_ && composer_pending_) {
    return true;
  }
  ++show_generation_;
  // The signed overlay is lane H. The session still records the show, and
  // the stub declines that window. This panel is the browser presentation.
  if (hud_session_ &&
      hud_session_->Show(HudScope::Desktop()) != HudResult::kOk) {
    return false;
  }
  // Show() clears the picker bit. A chooser already open still holds.
  if (hud_session_ && file_chooser_open_) {
    hud_session_->SetFilePickerOpen(HudScope::Desktop(), true);
  }
  if (composer_mode_) {
    if (IsShowing()) {
      widget_->Activate();
      web_contents_->Focus();
      composer::RequestComposerFocus(*web_contents_,
                                     mojom::ComposerFocusReason::kSummon);
      return true;
    }
    composer_target_ = ComposerTarget(profile_.get());
    composer_work_area_ = CursorWorkArea();
    composer_pending_ = true;
    EnsureWebContents();
    if (reload_on_show_) {
      LoadBoxDocument();
    }
    EnsureWidget();
    ApplyBounds();
    composer_ready_timeout_.Start(FROM_HERE, kComposerReadyTimeout, this,
                                  &MagicanQuickBox::OnHudLoadFailure);
    PresentComposerIfReady();
    return true;
  }
  const bool reopening = !IsShowing() && web_contents_ && !reload_on_show_;
  EnsureWebContents();
  if (reload_on_show_) {
    LoadBoxDocument();
  }
  EnsureWidget();
  ApplyBounds();
  widget_->Show();
  widget_->Activate();
  web_contents_->Focus();
  // The initial HUD mount handles a cold show. Tell a retained HUD about a
  // real reopen, so transient activation (for example a file picker closing)
  // does not restart conversation selection.
  content::RenderFrameHost* frame = web_contents_->GetPrimaryMainFrame();
  if (reopening && IsHudFrame(frame) && frame->IsRenderFrameLive()) {
    frame->ExecuteJavaScriptInIsolatedWorld(
        u"window.dispatchEvent(new Event('magican-quickbox-shown'))", {},
        ISOLATED_WORLD_ID_CHROME_INTERNAL);
  }
  return true;
}

void MagicanQuickBox::Hide() {
  ++show_generation_;
  ClearComposerPresentation();
  on_load_failure_.Reset();
  if (hud_session_) {
    hud_session_->Hide();
  }
  if (widget_ && !widget_->IsClosed()) {
    widget_->Hide();
  }
}

void MagicanQuickBox::SetHudSession(HudSession* session) {
  hud_session_ = session;
}

bool MagicanQuickBox::IsShowing() const {
  return widget_ && !widget_->IsClosed() && widget_->IsVisible();
}

void MagicanQuickBox::OpenInBrowser(const GURL& url) {
  Hide();
  if (!url.is_valid()) {
    return;
  }
  NavigateParams params(profile_.get(), url, ui::PAGE_TRANSITION_LINK);
  params.disposition = WindowOpenDisposition::kNewForegroundTab;
  params.window_action = NavigateParams::WindowAction::kShowWindow;
  ::Navigate(&params);
}

uint64_t MagicanQuickBox::OnFileChooserOpened() {
  ++file_chooser_generation_;
  file_chooser_open_ = true;
  composer_resize_timer_.Stop();
  composer_animated_width_ = 0;
  // A refusal leaves the local flag, which already blocks auto-hide.
  if (hud_session_) {
    hud_session_->SetFilePickerOpen(HudScope::Desktop(), true);
  }
  if (composer_mode_ && IsShowing()) {
    // Reserve space before FileSelectHelper installs its resize canceller.
    // Keep the current animation width until the chooser has finished.
    composer_animated_width_ = widget_->GetWindowBoundsInScreen().width();
    widget_->SetBounds(ComputeBounds());
  }
  return file_chooser_generation_;
}

void MagicanQuickBox::OnFileChooserClosed(uint64_t generation) {
  // FileSelectHelper can still be unwinding its resize canceller when it calls
  // the listener. Release the hold and apply the new layout on the next turn.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&MagicanQuickBox::FinishFileChooser,
                                weak_factory_.GetWeakPtr(), generation));
}

content::WebContents* MagicanQuickBox::OpenURLFromTab(
    content::WebContents* source,
    const content::OpenURLParams& params,
    base::OnceCallback<void(content::NavigationHandle&)>
        navigation_handle_callback) {
  // A same-tab navigation the browser was asked to perform stays in the box;
  // DidFinishNavigation moves it to a tab if it leaves /hud.
  if (composer_mode_) {
    if (ComposerIsInteractive() && params.user_gesture &&
        IsQuickBoxBrowserDestination(params.url) &&
        !IsComposerPath(params.url)) {
      OpenInBrowser(params.url);
    }
    return nullptr;
  }
  if (params.disposition == WindowOpenDisposition::kCurrentTab) {
    source->GetController().LoadURLWithParams(
        content::NavigationController::LoadURLParams(params));
    return source;
  }
  // Links the page opens elsewhere (new tab, new window, modifier clicks)
  // land in a regular browser tab.
  if (IsQuickBoxBrowserDestination(params.url)) {
    OpenInBrowser(params.url);
  }
  return nullptr;
}

content::WebContents* MagicanQuickBox::AddNewContents(
    content::WebContents* source,
    std::unique_ptr<content::WebContents> new_contents,
    const GURL& target_url,
    WindowOpenDisposition disposition,
    const blink::mojom::WindowFeatures& window_features,
    bool user_gesture,
    bool* was_blocked) {
  // The Composer has an admitted navigation bridge. A popup must be a
  // deliberate ordinary link rather than a new renderer-owned window.
  if (composer_mode_) {
    if (was_blocked) {
      *was_blocked = true;
    }
    if (ComposerIsInteractive() && user_gesture &&
        IsQuickBoxBrowserDestination(target_url) &&
        !IsComposerPath(target_url)) {
      OpenInBrowser(target_url);
    }
    return nullptr;
  }
  // window.open() from the page: the new contents become a regular tab.
  Hide();
  NavigateParams params(profile_.get(), target_url, ui::PAGE_TRANSITION_LINK);
  params.contents_to_insert = std::move(new_contents);
  params.disposition = WindowOpenDisposition::kNewForegroundTab;
  params.window_action = NavigateParams::WindowAction::kShowWindow;
  params.user_gesture = user_gesture;
  ::Navigate(&params);
  return nullptr;
}

bool MagicanQuickBox::IsWebContentsCreationOverridden(
    content::RenderFrameHost* opener,
    content::SiteInstance* source_site_instance,
    content::mojom::WindowContainerType window_container_type,
    const GURL& opener_url,
    const std::string& frame_name,
    const GURL& target_url) {
  // Only the dismiss request is intercepted; it never creates a window.
  return target_url == GURL(kDismissUrl);
}

content::WebContents* MagicanQuickBox::CreateCustomWebContents(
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
  // The page asked to be dismissed. Hide outside the window-creation IPC;
  // returning null makes window.open() return null.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(&MagicanQuickBox::Hide, weak_factory_.GetWeakPtr()));
  return nullptr;
}

void MagicanQuickBox::CloseContents(content::WebContents* source) {
  // window.close() leaves the renderer's page closing for good, so the box
  // starts over with fresh contents on the next show. The contents cannot be
  // destroyed inside their own delegate call.
  Hide();
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&MagicanQuickBox::ResetWebContents,
                                weak_factory_.GetWeakPtr()));
}

bool MagicanQuickBox::HandleKeyboardEvent(
    content::WebContents* source,
    const input::NativeWebKeyboardEvent& event) {
  // Escape the page did not handle (for example on an error page) hides the
  // box. /hud handles its own Escape and asks to be dismissed.
  if (event.GetType() == blink::WebInputEvent::Type::kRawKeyDown &&
      event.windows_key_code == ui::VKEY_ESCAPE) {
    Hide();
    return true;
  }
  return false;
}

bool MagicanQuickBox::HandleContextMenu(
    content::RenderFrameHost& frame,
    const content::ContextMenuParams& params) {
  return composer_mode_ && composer::HandleGoContextMenu(frame, params);
}

void MagicanQuickBox::RunFileChooser(
    content::RenderFrameHost* render_frame_host,
    scoped_refptr<content::FileSelectListener> listener,
    const blink::mojom::FileChooserParams& params) {
  const char* refusal = nullptr;
  if (composer_mode_) {
    if (!IsSurfaceFrame(render_frame_host)) {
      refusal = "frame_refused";
    } else if (!ComposerIsInteractive()) {
      refusal = "panel_inactive";
    } else if (file_chooser_open_) {
      refusal = "chooser_already_open";
    } else {
      const gfx::Size minimum = FileSelectHelper::GetMinimumWindowSize();
      const gfx::Rect work_area =
          composer_work_area_.IsEmpty() ? CursorWorkArea() : composer_work_area_;
      if (work_area.width() < minimum.width() ||
          work_area.height() < minimum.height()) {
        refusal = "work_area_too_small";
      }
    }
  } else if (file_chooser_open_) {
    refusal = "chooser_already_open";
  }
  if (refusal) {
    VLOG(1) << "Composer file chooser canceled: " << refusal;
    listener->FileSelectionCanceled();
    return;
  }
  FileSelectHelper::RunFileChooser(
      render_frame_host,
      base::MakeRefCounted<QuickBoxFileSelectListener>(
          weak_factory_.GetWeakPtr(), std::move(listener)),
      params);
}

std::optional<gfx::Rect> MagicanQuickBox::GetWindowBoundsInScreen() {
  return composer_mode_ && IsShowing()
             ? std::optional(widget_->GetWindowBoundsInScreen())
             : std::nullopt;
}

void MagicanQuickBox::RequestMediaAccessPermission(
    content::WebContents* web_contents,
    const content::MediaStreamRequest& request,
    content::MediaResponseCallback callback) {
  // The packaged panel admits microphone capture from its main document.
  // The fallback HUD keeps its existing media policy.
  auto* frame = content::RenderFrameHost::FromID(request.render_process_id,
                                                 request.render_frame_id);
  if (!IsSurfaceFrame(frame) ||
      !frame->GetLastCommittedOrigin().IsSameOriginWith(request.url_origin) ||
      (composer_mode_ &&
       (!ComposerIsInteractive() ||
        request.audio_type !=
            blink::mojom::MediaStreamType::DEVICE_AUDIO_CAPTURE ||
        request.video_type != blink::mojom::MediaStreamType::NO_SERVICE))) {
    std::move(callback).Run(
        blink::mojom::StreamDevicesSet(),
        blink::mojom::MediaStreamRequestResult::PERMISSION_DENIED,
        /*ui=*/nullptr);
    return;
  }
  MediaCaptureDevicesDispatcher::GetInstance()->ProcessMediaAccessRequest(
      web_contents, request, std::move(callback), /*extension=*/nullptr);
}

bool MagicanQuickBox::CheckMediaAccessPermission(
    content::RenderFrameHost* render_frame_host,
    const url::Origin& security_origin,
    blink::mojom::MediaStreamType type) {
  if (!IsSurfaceFrame(render_frame_host) ||
      !render_frame_host->GetLastCommittedOrigin().IsSameOriginWith(
          security_origin) ||
      (composer_mode_ &&
       (!IsShowing() ||
        type != blink::mojom::MediaStreamType::DEVICE_AUDIO_CAPTURE))) {
    return false;
  }
  return MediaCaptureDevicesDispatcher::GetInstance()
      ->CheckMediaAccessPermission(render_frame_host, security_origin, type);
}

void MagicanQuickBox::DidStartNavigation(content::NavigationHandle* handle) {
  if (!composer_mode_ || !handle->IsInPrimaryMainFrame() ||
      handle->IsSameDocument() || !IsComposerPath(handle->GetURL())) {
    return;
  }
  composer_ready_ = false;
  composer_height_ = 0;
  ResetComposerWidth();
  if (IsShowing()) {
    composer_pending_ = true;
    composer::SetPanelComposerTarget(*web_contents_, nullptr);
    widget_->Hide();
    composer_ready_timeout_.Start(FROM_HERE, kComposerReadyTimeout, this,
                                  &MagicanQuickBox::OnHudLoadFailure);
  }
}

void MagicanQuickBox::DidFinishNavigation(
    content::NavigationHandle* navigation_handle) {
  if (!navigation_handle->IsInPrimaryMainFrame()) {
    return;
  }
  if (composer_mode_) {
    if (navigation_handle->IsErrorPage() ||
        (!navigation_handle->HasCommitted() &&
         IsComposerPath(navigation_handle->GetURL()))) {
      OnHudLoadFailure();
    }
    return;
  }
  // The box's own load of /hud failed (the UI server was not up yet, a
  // network error page, or it never committed): try again on the next show
  // instead of keeping the failure warm.
  if (navigation_handle->IsErrorPage() ||
      (!navigation_handle->HasCommitted() &&
       !navigation_handle->IsRendererInitiated())) {
    reload_on_show_ = true;
    if (!navigation_handle->IsRendererInitiated() &&
        IsHudPath(navigation_handle->GetURL())) {
      OnHudLoadFailure();
    }
    return;
  }
  if (!navigation_handle->HasCommitted()) {
    return;
  }
  const GURL& url = navigation_handle->GetURL();
  // The box's own (browser-initiated) load of magican://hud, resolved by the
  // alias, fixes the UI origin; renderer-initiated loads never do.
  if (!hud_origin_ && !navigation_handle->IsRendererInitiated() &&
      IsHudPath(url)) {
    hud_origin_ = url::Origin::Create(url);
  }
  if (IsHudUrl(url)) {
    on_load_failure_.Reset();
    return;
  }
  // about:blank (the box going quiet) and other internal pages stay put.
  if (!IsQuickBoxBrowserDestination(url)) {
    return;
  }
  // Expand to /chat, a thread pick, /vibe, /login, or a plain link: the page
  // left /hud, so it continues in a tab. Not from inside the observer call.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&MagicanQuickBox::LeaveHud,
                                weak_factory_.GetWeakPtr(), url));
}

void MagicanQuickBox::PrimaryMainFrameRenderProcessGone(
    base::TerminationStatus status) {
  OnHudLoadFailure();
}

void MagicanQuickBox::OnHudLoadFailure() {
  auto fallback = std::move(on_load_failure_);
  const bool try_legacy_hud =
      composer_mode_ && (composer_pending_ || IsShowing());
  Hide();
  reload_on_show_ = true;
  if (try_legacy_hud) {
    // Retire the failed document after its navigation or Mojo callback
    // returns. A newer summon cancels this queued fallback.
    const uint64_t generation = show_generation_;
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE,
        base::BindOnce(
            [](base::WeakPtr<MagicanQuickBox> box, uint64_t generation,
               base::OnceClosure callback) {
              if (box && box->show_generation_ == generation) {
                box->FinishComposerFallback(std::move(callback));
              }
            },
            weak_factory_.GetWeakPtr(), generation, std::move(fallback)));
    return;
  }
  if (fallback) {
    // Avoid presenting a Cocoa menu from inside a WebContents callback.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, std::move(fallback));
  }
}

void MagicanQuickBox::OnWidgetActivationChanged(views::Widget* widget,
                                                bool active) {
  if (active || FileChooserBlocksHide()) {
    return;
  }
  // Click-outside dismiss, as Desktop's HUD does. Activation can flicker
  // while the window is reordered, so check again after this event.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&MagicanQuickBox::HideIfInactive,
                                weak_factory_.GetWeakPtr()));
}

void MagicanQuickBox::OnWidgetDestroying(views::Widget* widget) {
  // Command-W closes the platform window. Hide the session here so the
  // scope drops and the signed window is released once. Hide() would also
  // hide this widget, which is already going away. The chooser flag must
  // not return on the next show: the widget that hosted it is gone.
  if (widget != widget_.get()) {
    return;
  }
  ++show_generation_;
  ClearComposerPresentation();
  on_load_failure_.Reset();
  if (hud_session_) {
    hud_session_->Hide();
  }
  file_chooser_open_ = false;
  if (composer_mode_ && web_contents_) {
    composer::SetGoChrome(*web_contents_, nullptr);
  }
  widget_observation_.Reset();
  web_view_ = nullptr;
}

void MagicanQuickBox::EnsureWebContents() {
  if (web_contents_) {
    return;
  }
  content::WebContents::CreateParams params(profile_.get());
  // The page detects the box by window.name (hudWindow.ts).
  params.main_frame_name = kFrameName;
  web_contents_ = content::WebContents::Create(params);
  web_contents_->SetDelegate(this);
  QuickBoxTag::CreateForWebContents(web_contents_.get(),
                                    weak_factory_.GetWeakPtr());
  // Permission prompts (the composer's first microphone use) take the same
  // path as in a tab. The prompt anchors to the box when no browser window
  // hosts it (permission_prompt_base_view.cc).
  permissions::PermissionRequestManager::CreateForWebContents(
      web_contents_.get());
  // /hud draws its own rounded panel on a transparent stage.
  views::WebContentsSetBackgroundColor::CreateForWebContentsWithColor(
      web_contents_.get(), SK_ColorTRANSPARENT);
  Observe(web_contents_.get());
  if (web_view_) {
    web_view_->SetWebContents(web_contents_.get());
  }
  if (composer_mode_) {
    composer::RegisterPanelComposerContents(
        *web_contents_,
        base::BindRepeating(&MagicanQuickBox::OnComposerConnected,
                            weak_factory_.GetWeakPtr()),
        base::BindRepeating(&MagicanQuickBox::OnComposerHeight,
                            weak_factory_.GetWeakPtr()),
        base::BindRepeating(&MagicanQuickBox::OnComposerExpanded,
                            weak_factory_.GetWeakPtr()),
        base::BindRepeating(&MagicanQuickBox::OnComposerMode,
                            weak_factory_.GetWeakPtr()),
        base::BindRepeating(
            [](base::WeakPtr<MagicanQuickBox> box) {
              return box && box->ComposerIsInteractive();
            },
            weak_factory_.GetWeakPtr()),
        base::BindRepeating(&MagicanQuickBox::Hide, weak_factory_.GetWeakPtr()),
        base::BindRepeating(&MagicanQuickBox::ShowComposerPageInfo,
                            weak_factory_.GetWeakPtr()));
    if (web_view_) {
      composer::SetGoChrome(
          *web_contents_,
          composer::CreateGoChrome(
              *web_view_, /*panel=*/true,
              base::BindRepeating(&MagicanQuickBox::OnComposerMenuClosed,
                                  weak_factory_.GetWeakPtr())));
    }
  }
  LoadBoxDocument();
}

void MagicanQuickBox::EnsureWidget() {
  if (widget_ && !widget_->IsClosed()) {
    return;
  }
  widget_observation_.Reset();
  if (composer_mode_ && web_contents_) {
    composer::SetGoChrome(*web_contents_, nullptr);
  }
  web_view_ = nullptr;
  widget_.reset();
  widget_delegate_.reset();

  auto delegate = std::make_unique<views::WidgetDelegate>();
  delegate->SetCanActivate(true);
  delegate->SetHasWindowSizeControls(false);
  auto web_view = std::make_unique<views::WebView>(profile_.get());
  web_view->SetWebContents(web_contents_.get());
  web_view_ = delegate->SetContentsView(std::move(web_view));
  widget_delegate_ = std::move(delegate);

  views::Widget::InitParams params(
      views::Widget::InitParams::CLIENT_OWNS_WIDGET,
      views::Widget::InitParams::TYPE_WINDOW);
  params.name = "MagicanQuickBox";
  params.delegate = widget_delegate_.get();
  params.remove_standard_frame = true;
  params.opacity = views::Widget::InitParams::WindowOpacity::kTranslucent;
  params.shadow_type = views::Widget::InitParams::ShadowType::kNone;
  params.activatable = views::Widget::InitParams::Activatable::kYes;
  params.z_order = ui::ZOrderLevel::kFloatingWindow;
  params.visible_on_all_workspaces = true;
  params.bounds = ComputeBounds();

  widget_ = std::make_unique<views::Widget>();
  widget_->Init(std::move(params));
#if BUILDFLAG(IS_MAC)
  // A borderless panel over other apps: using it does not bring Magican's
  // browser windows forward.
  widget_->SetActivationIndependence(true);
#endif
  widget_observation_.Observe(widget_.get());
  if (composer_mode_ && web_contents_) {
    composer::SetGoChrome(
        *web_contents_,
        composer::CreateGoChrome(
            *web_view_, /*panel=*/true,
            base::BindRepeating(&MagicanQuickBox::OnComposerMenuClosed,
                                weak_factory_.GetWeakPtr())));
  }
}

void MagicanQuickBox::LoadBoxDocument() {
  reload_on_show_ = false;
  composer_ready_ = false;
  ResetComposerWidth();
  composer_height_ = 0;
  content::NavigationController::LoadURLParams load_params{
      GURL(composer_mode_ ? composer::kComposerUrl : kHudUrl)};
  load_params.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  web_contents_->GetController().LoadURLWithParams(load_params);
}

void MagicanQuickBox::PresentComposerIfReady() {
  if (!composer_pending_ || !composer_ready_ || !composer_height_ || !widget_ ||
      FileChooserBlocksHide()) {
    return;
  }
  composer_pending_ = false;
  composer_ready_timeout_.Stop();
  on_load_failure_.Reset();
  ApplyBounds();
  widget_->Show();
  widget_->Activate();
  web_contents_->Focus();
  composer::SetPanelComposerTarget(*web_contents_, composer_target_.get());
  composer::RequestComposerFocus(*web_contents_,
                                 mojom::ComposerFocusReason::kSummon);
}

void MagicanQuickBox::OnComposerConnected(bool ready) {
  const bool was_ready = std::exchange(composer_ready_, ready);
  if (!ready) {
    composer_height_ = 0;
    ResetComposerWidth();
    if (was_ready && IsShowing()) {
      OnHudLoadFailure();
    }
    return;
  }
  PresentComposerIfReady();
}

void MagicanQuickBox::OnComposerHeight(uint32_t height) {
  if (!composer_ready_ || !height) {
    return;
  }
  composer_height_ = std::min(height, 32768u);
  if (IsShowing()) {
    ApplyBounds();
  }
  PresentComposerIfReady();
}

void MagicanQuickBox::OnComposerExpanded(bool expanded) {
  if (!composer_ready_) {
    return;
  }
  if (composer_expanded_ != expanded) {
    composer_expanded_ = expanded;
    ResizeComposer();
  }
}

void MagicanQuickBox::OnComposerMode(mojom::ComposerMode mode,
                                     mojom::ComposerMotion motion) {
  if (!composer_ready_) {
    return;
  }
  switch (motion) {
    case mojom::ComposerMotion::kFull:
      composer_resize_duration_ = base::Milliseconds(300);
      break;
    case mojom::ComposerMotion::kCalm:
      composer_resize_duration_ = base::Milliseconds(160);
      break;
    case mojom::ComposerMotion::kStill:
      composer_resize_duration_ = base::TimeDelta();
      break;
  }
  composer_go_ = mode == mojom::ComposerMode::kGo;
  ResizeComposer();
}

void MagicanQuickBox::ResetComposerWidth() {
  composer_resize_timer_.Stop();
  composer_animated_width_ = 0;
  composer_expanded_ = false;
  composer_go_ = true;
}

int MagicanQuickBox::ComposerTargetWidth() const {
  const gfx::Rect area =
      composer_work_area_.IsEmpty() ? CursorWorkArea() : composer_work_area_;
  const int requested =
      composer_go_
          ? (composer_expanded_ ? kComposerGoExpandedWidth : kComposerGoWidth)
          : (composer_expanded_ ? kComposerExpandedWidth : kComposerWidth);
  return std::min(requested, std::max(1, area.width() - 2 * kComposerGutter));
}

void MagicanQuickBox::ResizeComposer() {
  if (FileChooserBlocksHide()) {
    return;
  }
  const int target = ComposerTargetWidth();
  if (!IsShowing() || !composer_height_ ||
      composer_resize_duration_.is_zero()) {
    composer_resize_timer_.Stop();
    composer_animated_width_ = 0;
    if (IsShowing() && composer_height_) {
      ApplyBounds();
    }
    return;
  }
  if (composer_resize_timer_.IsRunning() && composer_resize_to_ == target) {
    return;
  }
  composer_resize_from_ = widget_->GetWindowBoundsInScreen().width();
  if (composer_resize_from_ == target) {
    composer_resize_timer_.Stop();
    composer_animated_width_ = 0;
    return;
  }
  composer_resize_to_ = target;
  composer_resize_start_ = base::TimeTicks::Now();
  composer_resize_timer_.Start(FROM_HERE, base::Milliseconds(16), this,
                               &MagicanQuickBox::AnimateComposerWidth);
}

void MagicanQuickBox::AnimateComposerWidth() {
  if (!IsShowing() || FileChooserBlocksHide()) {
    composer_resize_timer_.Stop();
    composer_animated_width_ = 0;
    return;
  }
  const double progress = (base::TimeTicks::Now() - composer_resize_start_) /
                          composer_resize_duration_;
  if (progress >= 1) {
    composer_resize_timer_.Stop();
    composer_animated_width_ = 0;
  } else {
    const double remaining = 1 - progress;
    const double eased = 1 - remaining * remaining * remaining;
    composer_animated_width_ =
        composer_resize_from_ +
        static_cast<int>((composer_resize_to_ - composer_resize_from_) * eased);
  }
  ApplyBounds();
}

void MagicanQuickBox::ApplyBounds() {
  if (widget_ && !widget_->IsClosed() && !FileChooserBlocksHide()) {
    widget_->SetBounds(ComputeBounds());
  }
}

void MagicanQuickBox::FinishFileChooser(uint64_t generation) {
  if (!file_chooser_open_ || generation != file_chooser_generation_) {
    return;
  }
  file_chooser_open_ = false;
  composer_animated_width_ = 0;
  if (hud_session_) {
    hud_session_->SetFilePickerOpen(HudScope::Desktop(), false);
  }
  if (composer_mode_) {
    if (IsShowing()) {
      ApplyBounds();
    }
    PresentComposerIfReady();
  }
}

bool MagicanQuickBox::ComposerIsInteractive() const {
  return IsShowing() && widget_->IsActive();
}

void MagicanQuickBox::ShowComposerPageInfo(content::WebContents& tab) {
  auto* browser = composer_target_.get();
  if (!browser || !browser->GetWindow() ||
      !tab.GetController().GetVisibleEntry()) {
    return;
  }
  browser->GetWindow()->Activate();
  Hide();
  ShowPageInfoDialog(&tab, base::DoNothing(),
                     bubble_anchor_util::Anchor::kLocationBar);
}

bool MagicanQuickBox::IsSurfaceFrame(content::RenderFrameHost* frame) const {
  if (!composer_mode_) {
    return IsHudFrame(frame);
  }
  return frame && web_contents_ && !frame->IsErrorDocument() &&
         frame->IsActive() && frame == web_contents_->GetPrimaryMainFrame() &&
         IsComposerPath(frame->GetLastCommittedURL());
}

void MagicanQuickBox::FinishComposerFallback(
    base::OnceClosure on_load_failure) {
  ResetWebContents();
  composer_mode_ = false;
  on_load_failure_ = std::move(on_load_failure);
  if (!ShowBox()) {
    auto fallback = std::move(on_load_failure_);
    if (fallback) {
      std::move(fallback).Run();
    }
  }
}

void MagicanQuickBox::ClearComposerPresentation() {
  composer_ready_timeout_.Stop();
  composer_pending_ = false;
  composer_target_.reset();
  if (composer_mode_ && web_contents_) {
    composer::SetPanelComposerTarget(*web_contents_, nullptr);
    composer::RequestComposerFocus(*web_contents_,
                                   mojom::ComposerFocusReason::kDismiss);
  }
}

bool MagicanQuickBox::FileChooserBlocksHide() const {
  return file_chooser_open_ ||
         (hud_session_ && hud_session_->file_picker_open());
}

void MagicanQuickBox::HideIfInactive() {
  if (!IsShowing() || widget_->IsActive() || FileChooserBlocksHide()) {
    return;
  }
  // A bubble owned by the box (a permission prompt) has taken key status;
  // hiding the box would take the prompt with it.
  for (views::Widget* child :
       views::Widget::GetAllChildWidgets(widget_->GetNativeView())) {
    if (child != widget_.get() && child->IsActive()) {
      return;
    }
  }
  if (composer_mode_) {
    if (web_contents_ && composer::IsComposerMenuShowing(*web_contents_)) {
      return;
    }
    const auto owned_widgets =
        views::Widget::GetAllOwnedWidgets(widget_->GetNativeView());
    if (std::ranges::any_of(owned_widgets, [&](views::Widget* owned) {
          return owned != widget_.get() && owned->IsVisible() &&
                 owned->IsActive();
        })) {
      return;
    }
  }
  last_auto_hide_ = base::TimeTicks::Now();
  Hide();
}

void MagicanQuickBox::OnComposerMenuClosed() {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&MagicanQuickBox::HideIfInactive,
                                weak_factory_.GetWeakPtr()));
}

void MagicanQuickBox::LeaveHud(const GURL& url) {
  OpenInBrowser(url);
  // Quiet the box so the page does not keep running twice; /hud loads again
  // on the next show.
  reload_on_show_ = true;
  if (web_contents_) {
    content::NavigationController::LoadURLParams blank{GURL("about:blank")};
    web_contents_->GetController().LoadURLWithParams(blank);
  }
}

void MagicanQuickBox::ResetWebContents() {
  if (web_view_) {
    web_view_->SetWebContents(nullptr);
  }
  Observe(nullptr);
  web_contents_.reset();
  reload_on_show_ = false;
}

bool MagicanQuickBox::IsHudFrame(
    content::RenderFrameHost* render_frame_host) const {
  return render_frame_host && web_contents_ &&
         render_frame_host == web_contents_->GetPrimaryMainFrame() &&
         IsHudUrl(render_frame_host->GetLastCommittedURL()) &&
         hud_origin_->IsSameOriginWith(
             render_frame_host->GetLastCommittedOrigin());
}

// static
bool MagicanQuickBox::IsComposerPath(const GURL& url) {
  return url.GetWithoutRef() == GURL(composer::kComposerUrl);
}

// static
bool MagicanQuickBox::IsHudPath(const GURL& url) {
  return IsQuickBoxBrowserDestination(url) &&
         (url.path() == "/hud" || url.path() == "/hud/");
}

bool MagicanQuickBox::IsHudUrl(const GURL& url) const {
  return IsHudPath(url) && hud_origin_ && hud_origin_->IsSameOriginWith(url);
}

gfx::Rect MagicanQuickBox::ComputeBounds() const {
  const gfx::Rect work_area = composer_mode_ && !composer_work_area_.IsEmpty()
                                  ? composer_work_area_
                                  : CursorWorkArea();
  const int width =
      composer_mode_
          ? (composer_animated_width_ > 0 ? composer_animated_width_
                                          : ComposerTargetWidth())
          : std::min(kStageWidth, work_area.width() * kMaxScreenPercent / 100);
  const int height =
      composer_mode_
          ? std::min(std::max(composer_height_, 1), work_area.height())
          : std::min(kStageHeight,
                     work_area.height() * kMaxScreenPercent / 100);
  gfx::Rect bounds(width, height);
  bounds.set_origin(gfx::Point(work_area.x() + (work_area.width() - width) / 2,
                               work_area.y() +
                                   (work_area.height() - height) / 2));
  if (composer_mode_ && file_chooser_open_) {
    const gfx::Size minimum = FileSelectHelper::GetMinimumWindowSize();
    // Leave room for the chooser below the existing card. Preserve the
    // card's location when the work area can fit the larger window there.
    bounds.set_width(std::max(bounds.width(), minimum.width()));
    bounds.set_height(std::max(bounds.height(), minimum.height()));
    bounds.AdjustToFit(work_area);
  }
  return bounds;
}

}  // namespace magican::shell
