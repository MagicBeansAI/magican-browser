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
#include "base/strings/string_number_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/file_select_helper.h"
#include "chrome/browser/magican/composer/composer_document.h"
#include "chrome/browser/magican/shell/hud_session.h"
#include "chrome/browser/magican/theme/magican_composer_motion.h"
#include "chrome/browser/media/webrtc/media_capture_devices_dispatcher.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/bubble_anchor_util.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/page_info/page_info_dialog.h"
#include "chrome/browser/ui/views/location_bar/composer_go_chrome.h"
#include "chrome/common/chrome_isolated_world_ids.h"
#include "chrome/common/magican/composer.mojom.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/common/pref_names.h"
#include "components/input/native_web_keyboard_event.h"
#include "components/permissions/permission_request_manager.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "content/public/browser/file_select_listener.h"
#include "content/public/browser/keyboard_event_processing_result.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/page_navigator.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_user_data.h"
#include "third_party/blink/public/common/input/web_input_event.h"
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

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/helpers/desktop_duties.h"
#include "chrome/browser/magican/shell/composer_panel_mac.h"
#endif

namespace magican::shell {

namespace {

// Desktop's HUD stage (desktop/src-tauri/src/overlay.rs:71-75): wide enough
// to clear unified-ui's phone breakpoint, tall enough for popups below the
// panel, and capped to 90% of a small screen.
constexpr int kStageWidth = 1000;
constexpr int kStageHeight = 760;
constexpr int kComposerExpandedWidth = 720;
constexpr int kComposerGoRestWidth = 800;
constexpr int kComposerGoExpandedWidth = 840;
constexpr int kComposerGutter = 16;
constexpr int kComposerRestHeight = 56;
constexpr uint32_t kComposerMaxEnvelope = 32768;
constexpr base::TimeDelta kComposerReadyTimeout = base::Seconds(3);

gfx::Rect CursorWorkArea() {
  display::Screen* screen = display::Screen::Get();
  return screen ? screen->GetDisplayNearestPoint(screen->GetCursorScreenPoint())
                      .work_area()
                : gfx::Rect(kStageWidth, kStageHeight);
}

display::Display ComposerDisplay(std::optional<gfx::Point> ear_anchor) {
  auto* screen = display::Screen::Get();
  if (!screen) {
    display::Display fallback;
    fallback.set_work_area(gfx::Rect(kStageWidth, kStageHeight));
    return fallback;
  }
#if BUILDFLAG(IS_MAC)
  if (!ear_anchor) {
    if (auto status = helpers::GetOrbTrayStatus();
        status && status->composer_anchor) {
      ear_anchor.emplace(status->composer_anchor->x,
                         status->composer_anchor->y);
    }
  }
#endif
  if (ear_anchor) {
    const gfx::Point ear_pixel(ear_anchor->x() - 1, ear_anchor->y());
    const auto display = screen->GetDisplayNearestPoint(ear_pixel);
    if (display.bounds().Contains(ear_pixel)) {
      return display;
    }
  }
  return screen->GetDisplayNearestPoint(screen->GetCursorScreenPoint());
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

MagicanQuickBox::MagicanQuickBox(Profile* profile, Surface surface)
    : profile_(profile),
      surface_(surface),
      composer_enabled_(surface == Surface::kDefault &&
                        chrome::features::IsMagicanComposerPanelEnabled() &&
                        profile && profile->IsRegularProfile() &&
                        !profile->IsOffTheRecord()),
      composer_mode_(composer_enabled_),
      composer_motion_(mojom::ComposerMotion::kFull),
      composer_ear_face_(mojom::ComposerPanelFace::kChat) {}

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
    // The box's own loads: about:blank to go quiet, and the HUD document
    // (after alias resolution, if used) to fix the UI origin.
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
  PublishComposerVoice(composer_dictate_, false, false, composer_ear_face_);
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
  if (IsShowing() && composer_dismiss_timer_.IsRunning()) {
    return Show();
  }
  if (IsShowing() || composer_pending_) {
    DismissComposer();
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
#if BUILDFLAG(IS_MAC)
  if (!composer_enabled_ && surface_ != Surface::kQuickAutomate) {
    return false;
  }
#endif
  return ShowBox();
}

void MagicanQuickBox::ShowForAssist(base::RepeatingCallback<bool()> current,
                                    base::OnceCallback<void(bool)> opened) {
  if (!composer_enabled_ || composer_pending_ || FileChooserBlocksHide() ||
      !current.Run()) {
    std::move(opened).Run(false);
    return;
  }
  assist_open_current_ = std::move(current);
  on_assist_opened_ = std::move(opened);
  if (!Show()) {
    CompleteAssistOpen(false);
  } else if (IsShowing()) {
    CompleteAssistOpen(true);
  }
}

void MagicanQuickBox::CompleteAssistOpen(bool opened) {
  assist_open_current_.Reset();
  if (on_assist_opened_) {
    std::move(on_assist_opened_).Run(opened);
  }
}

void MagicanQuickBox::PrepareVoiceEar() {
  if (composer_enabled_ && !web_contents_) {
    EnsureWebContents();
  }
}

void MagicanQuickBox::ToggleVoice(std::optional<gfx::Point> anchor) {
  if (!composer_enabled_ || FileChooserBlocksHide()) {
    return;
  }
  const auto reason = mojom::ComposerFocusReason::kTogglePanelMic;
  if (IsShowing() && !composer_dismiss_timer_.IsRunning()) {
    widget_->Activate();
    web_contents_->Focus();
    SendComposerGesture(reason);
    return;
  }
  if (pending_composer_gesture_ == reason) {
    pending_composer_gesture_.reset();
    return;
  }
  pending_composer_gesture_ = reason;
  if (IsShowing()) {
    Show();
    if (pending_composer_gesture_ == reason) {
      pending_composer_gesture_.reset();
      SendComposerGesture(reason);
    }
    return;
  }
  next_composer_anchor_ = anchor;
  if (!Show()) {
    pending_composer_gesture_.reset();
  }
  next_composer_anchor_.reset();
}

bool MagicanQuickBox::ShowBox() {
  if (composer_mode_ && composer_pending_) {
    return true;
  }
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
      if (composer_dismiss_timer_.IsRunning()) {
        composer_dismiss_timer_.Stop();
        ApplyBounds();
        AnimateComposer(/*opening=*/true);
#if BUILDFLAG(IS_MAC)
        composer_pointer_timer_.Start(FROM_HERE, base::Milliseconds(16), this,
                                      &MagicanQuickBox::UpdateComposerPointer);
#endif
      }
      widget_->Activate();
      web_contents_->Focus();
      if (!pending_composer_gesture_) {
        composer::RequestComposerFocus(*web_contents_,
                                       mojom::ComposerFocusReason::kSummon);
      }
      return true;
    }
    composer_dismiss_timer_.Stop();
    PlaceComposer();
    composer_pending_ = true;
    EnsureWebContents();
#if BUILDFLAG(IS_MAC)
    reload_on_show_ |= composer::CapturePanelWorkspaceOwner(*web_contents_);
#endif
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
  HideWithDraft(/*preserve_draft=*/false);
}

void MagicanQuickBox::HidePreservingComposerDraft() {
  HideWithDraft(/*preserve_draft=*/composer_mode_);
}

void MagicanQuickBox::HideWithDraft(bool preserve_draft) {
  CompleteAssistOpen(false);
  composer_dismiss_timer_.Stop();
  ClearComposerPresentation(preserve_draft);
  on_load_failure_.Reset();
  if (hud_session_) {
    hud_session_->Hide();
  }
  if (widget_ && !widget_->IsClosed()) {
    widget_->Hide();
#if BUILDFLAG(IS_MAC)
    SetComposerPanelIgnoresMouse(*widget_, false);
#endif
  }
}

void MagicanQuickBox::SetHudSession(HudSession* session) {
  hud_session_ = session;
}

bool MagicanQuickBox::IsShowing() const {
  return widget_ && !widget_->IsClosed() && widget_->IsVisible();
}

void MagicanQuickBox::OpenInBrowser(const GURL& url) {
  HidePreservingComposerDraft();
  if (!url.is_valid()) {
    return;
  }
  NavigateParams params(profile_.get(), url, ui::PAGE_TRANSITION_LINK);
  params.disposition = WindowOpenDisposition::kNewForegroundTab;
  params.window_action = NavigateParams::WindowAction::kShowWindow;
  ::Navigate(&params);
}

uint64_t MagicanQuickBox::OnFileChooserOpened() {
  SettleComposerPosition(/*reset=*/false);
  ++file_chooser_generation_;
  file_chooser_open_ = true;
  // A refusal leaves the local flag, which already blocks auto-hide.
  if (hud_session_) {
    hud_session_->SetFilePickerOpen(HudScope::Desktop(), true);
  }
  if (composer_mode_ && IsShowing()) {
    // Reserve space before FileSelectHelper installs its resize canceller.
    const gfx::Rect bounds = ComputeBounds();
    if (widget_->GetWindowBoundsInScreen() != bounds) {
      widget_->SetBounds(bounds);
    }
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

content::KeyboardEventProcessingResult MagicanQuickBox::PreHandleKeyboardEvent(
    content::WebContents* source,
    const input::NativeWebKeyboardEvent& event) {
  using Result = content::KeyboardEventProcessingResult;
#if BUILDFLAG(IS_MAC)
  using Event = blink::WebInputEvent;
  if (source != web_contents_.get() || !composer_mode_) {
    return Result::NOT_HANDLED;
  }
  // The first Escape can fold Quick Chat in the renderer. Keep repeats
  // from reaching its now-folded dismissal path in the same key hold.
  if (event.windows_key_code == ui::VKEY_ESCAPE &&
      (event.GetType() == Event::Type::kRawKeyDown ||
       event.GetType() == Event::Type::kKeyDown) &&
      (event.GetModifiers() & Event::kIsAutoRepeat) &&
      !FileChooserBlocksHide()) {
    return Result::HANDLED;
  }
  if (event.windows_key_code == ui::VKEY_K) {
    if (event.GetType() == Event::Type::kKeyUp) {
      if (std::exchange(composer_command_key_down_, false)) {
        return Result::HANDLED;
      }
    } else if (composer_command_key_down_) {
      return Result::HANDLED;
    } else if ((event.GetType() == Event::Type::kRawKeyDown ||
                event.GetType() == Event::Type::kKeyDown) &&
               (event.GetModifiers() & Event::kInputModifiers) ==
                   Event::kMetaKey &&
               SendComposerGesture(mojom::ComposerFocusReason::kCommand)) {
      composer_command_key_down_ = true;
      return Result::HANDLED;
    }
  }
#endif
  return Result::NOT_HANDLED;
}

bool MagicanQuickBox::HandleKeyboardEvent(
    content::WebContents* source,
    const input::NativeWebKeyboardEvent& event) {
  if (source != web_contents_.get() ||
      event.GetType() != blink::WebInputEvent::Type::kRawKeyDown ||
      event.windows_key_code != ui::VKEY_ESCAPE) {
    return false;
  }
  if (composer_mode_ && FileChooserBlocksHide()) {
    return false;
  }
  // Quick Chat gets the first unhandled Escape too. Holding Escape must not
  // fold it and then immediately close the composer when the envelope updates.
  if (composer_mode_ &&
      (event.GetModifiers() & blink::WebInputEvent::kIsAutoRepeat)) {
    return true;
  }
  if (!FoldComposerQuickChat()) {
    DismissComposer();
  }
  return true;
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
  ResetComposerGeometry();
  if (IsShowing()) {
    composer_pending_ = true;
    composer::SetPanelComposerVisible(*web_contents_, false);
    composer_pointer_timer_.Stop();
    PublishComposerVoice(composer_dictate_, false, false, composer_ear_face_);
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
  // The box's own browser-initiated HUD load fixes the UI origin.
  // Renderer-initiated loads never do.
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
  Hide();
  reload_on_show_ = true;
  if (fallback) {
    // Avoid presenting a Cocoa menu from inside a WebContents callback.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, std::move(fallback));
  }
}

void MagicanQuickBox::OnWidgetActivationChanged(views::Widget* widget,
                                                bool active) {
  composer_deactivation_timer_.Stop();
  if (active) {
    composer_kept_open_on_blur_ = false;
    return;
  }
#if BUILDFLAG(IS_MAC)
  if (composer_mode_ && web_contents_) {
    composer::CancelComposerLivePtt(*web_contents_);
  }
#endif
  if (FileChooserBlocksHide()) {
    return;
  }
  SettleComposerPosition(/*reset=*/false);
  // The nonactivating helper can borrow key status on a voice-ear click.
  // Give its leased stop request time to arrive, then dismiss if the panel
  // is still inactive. Other click-outside dismissals run on the next turn.
  composer_deactivation_timer_.Start(
      FROM_HERE,
      composer_voice_active_ ? base::Milliseconds(200) : base::TimeDelta(),
      this, &MagicanQuickBox::HideIfInactive);
}

void MagicanQuickBox::OnWidgetDestroying(views::Widget* widget) {
  // Command-W closes the platform window. Hide the session here so the
  // scope drops and the signed window is released once. Hide() would also
  // hide this widget, which is already going away. The chooser flag must
  // not return on the next show: the widget that hosted it is gone.
  if (widget != widget_.get()) {
    return;
  }
  CompleteAssistOpen(false);
  composer_dismiss_timer_.Stop();
  ClearComposerPresentation(/*preserve_draft=*/composer_mode_);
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
  // The HUD detects its floating host by window.name.
  if (!composer_mode_) {
    params.main_frame_name = kFrameName;
  }
  web_contents_ = content::WebContents::Create(params);
  web_contents_->SetDelegate(this);
  QuickBoxTag::CreateForWebContents(web_contents_.get(),
                                    weak_factory_.GetWeakPtr());
  // Permission prompts (the composer's first microphone use) take the same
  // path as in a tab. The prompt anchors to the box when no browser window
  // hosts it (permission_prompt_base_view.cc).
  permissions::PermissionRequestManager::CreateForWebContents(
      web_contents_.get());
  // The document draws its own rounded panel on a transparent stage.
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
        base::BindRepeating(&MagicanQuickBox::OnComposerEnvelope,
                            weak_factory_.GetWeakPtr()),
        base::BindRepeating(
            [](base::WeakPtr<MagicanQuickBox> box) {
              return box ? box->GetComposerRoom()
                         : mojom::ComposerPanelRoom::New();
            },
            weak_factory_.GetWeakPtr()),
        base::BindRepeating(&MagicanQuickBox::AdjustComposerPosition,
                            weak_factory_.GetWeakPtr()),
        base::BindRepeating(&MagicanQuickBox::PublishComposerVoice,
                            weak_factory_.GetWeakPtr()),
        base::BindRepeating(&MagicanQuickBox::OnComposerRegions,
                            weak_factory_.GetWeakPtr()),
        base::BindRepeating(&MagicanQuickBox::OnComposerMode,
                            weak_factory_.GetWeakPtr()),
        base::BindRepeating(
            [](base::WeakPtr<MagicanQuickBox> box) {
              return box && box->ComposerIsInteractive();
            },
            weak_factory_.GetWeakPtr()),
        base::BindRepeating(&MagicanQuickBox::DismissComposer,
                            weak_factory_.GetWeakPtr()),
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
#if BUILDFLAG(IS_MAC)
  if (composer_pending_ && composer_mode_) {
    composer::CapturePanelWorkspaceOwner(*web_contents_);
  }
#endif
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

GURL MagicanQuickBox::BoxDocumentUrl() const {
  if (surface_ == Surface::kQuickAutomate) {
    return GURL("chrome-untrusted://magican-app/hud");
  }
#if BUILDFLAG(IS_MAC)
  return GURL(composer::kComposerUrl);
#else
  return GURL(composer_mode_ ? composer::kComposerUrl : kHudUrl);
#endif
}

void MagicanQuickBox::LoadBoxDocument() {
  composer_expanded_ = false;
  composer_command_key_down_ = false;
  reload_on_show_ = false;
  composer_ready_ = false;
  ResetComposerGeometry();
  composer_height_ = 0;
  content::NavigationController::LoadURLParams load_params(BoxDocumentUrl());
  load_params.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  web_contents_->GetController().LoadURLWithParams(load_params);
}

void MagicanQuickBox::PresentComposerIfReady() {
  if (!composer_pending_ || !composer_ready_ || !composer_height_ || !widget_ ||
      FileChooserBlocksHide()) {
    return;
  }
  if (assist_open_current_ && !assist_open_current_.Run()) {
    HidePreservingComposerDraft();
    return;
  }
  composer_pending_ = false;
  composer_ready_timeout_.Stop();
  on_load_failure_.Reset();
  ApplyBounds();
  AnimateComposer(/*opening=*/true);
  widget_->Show();
  widget_->Activate();
  web_contents_->Focus();
  composer::SetPanelComposerVisible(*web_contents_, true);
  if (pending_composer_gesture_) {
    SendComposerGesture(
        *std::exchange(pending_composer_gesture_, std::nullopt));
  } else {
    composer::RequestComposerFocus(*web_contents_,
                                   mojom::ComposerFocusReason::kSummon);
  }
#if BUILDFLAG(IS_MAC)
  composer_pointer_timer_.Start(FROM_HERE, base::Milliseconds(16), this,
                                &MagicanQuickBox::UpdateComposerPointer);
  UpdateComposerPointer();
#endif
  CompleteAssistOpen(true);
}

bool MagicanQuickBox::SendComposerGesture(mojom::ComposerFocusReason reason) {
  if (!composer_enabled_ || FileChooserBlocksHide()) {
    return false;
  }
  if (reason == mojom::ComposerFocusReason::kDictateStop &&
      pending_composer_gesture_ == mojom::ComposerFocusReason::kDictateStart) {
    pending_composer_gesture_.reset();
    return true;
  }
  if (!IsShowing() && reason == mojom::ComposerFocusReason::kDictateStart) {
    pending_composer_gesture_ = reason;
    if (Show() && composer_mode_) {
      return true;
    }
    pending_composer_gesture_.reset();
    return false;
  }
  // During an ear click AppKit may still be returning key status. Deliver
  // the stop to the visible document. A new microphone request still goes
  // through RequestMediaAccessPermission's interactive-panel check.
  return web_contents_ &&
         (ComposerIsInteractive() ||
          (reason == mojom::ComposerFocusReason::kTogglePanelMic &&
           IsShowing() && !composer_dismiss_timer_.IsRunning())) &&
         composer::RequestComposerFocus(*web_contents_, reason);
}

void MagicanQuickBox::PublishComposerVoice(
    bool dictate,
    bool active,
    bool speaking,
    mojom::ComposerPanelFace resting_face) {
  composer_dictate_ = dictate;
  composer_voice_active_ = active;
  composer_ear_face_ = resting_face;
#if BUILDFLAG(IS_MAC)
  if (surface_ == Surface::kQuickAutomate) {
    return;
  }
  using Face = mojom::ComposerPanelFace;
  const char* face = resting_face == Face::kGlobe   ? "globe"
                     : resting_face == Face::kTutor ? "tutor"
                     : resting_face == Face::kOrb   ? "orb"
                                                    : "chat";
  helpers::SetOrbComposerVoice(dictate, active, speaking, face);
#endif
}

// static
base::TimeDelta MagicanQuickBox::ComposerSettleDuration(
    mojom::ComposerMotion level,
    bool reduced_motion) {
  if (level == mojom::ComposerMotion::kStill || reduced_motion) {
    return base::TimeDelta();
  }
  return level == mojom::ComposerMotion::kCalm ? motion::v2::kComposerCalm
                                               : motion::v2::kComposerFull;
}

// static
std::u16string MagicanQuickBox::ComposerSettleScript(bool opening,
                                                     base::TimeDelta duration,
                                                     int input_top) {
  // Keep the native bounds and the document's layout steady. Animate only
  // the admitted panel's presentation, including its transparent edges.
  // No transform: the input row never moves or scales, so the caret and an
  // IME composition's candidate window stay where the panel opened. The
  // upper part (header, Quick chat) reveals upward from the input line.
  constexpr std::u16string_view kAnimation =
      uR"JS(
    ((opening, duration) => {
      const root = document.documentElement;
      const current = root.getAnimations().find(a => a.id === 'magican-composer-panel');
      if (!duration) {
        current?.cancel();
        return;
      }
      const expanded = {opacity: 1, clipPath: 'inset(0px 0px 0px 0px)'};
      const tucked = {opacity: 0, clipPath: 'inset(__TOP__px 0px 0px 0px)'};
      let first = opening ? tucked : expanded;
      if (current) {
        const style = getComputedStyle(root);
        first = {
          opacity: style.opacity,
          clipPath: style.clipPath === 'none' ? expanded.clipPath : style.clipPath,
        };
        current.cancel();
      }
      const animation = root.animate([first, opening ? expanded : tucked], {
        duration,
        easing: '__EASING__',
        fill: opening ? 'none' : 'forwards',
      });
      animation.id = 'magican-composer-panel';
    })(__OPEN__, __DURATION__)
  )JS";
  std::u16string script(kAnimation);
  script.replace(script.find(u"__OPEN__"), 8, opening ? u"true" : u"false");
  script.replace(script.find(u"__DURATION__"), 12,
                 base::NumberToString16(duration.InMilliseconds()));
  script.replace(script.find(u"__EASING__"), 10, motion::v2::kSettleCss);
  script.replace(script.find(u"__TOP__"), 7,
                 base::NumberToString16(std::max(0, input_top)));
  return script;
}

void MagicanQuickBox::AnimateComposer(bool opening) {
#if BUILDFLAG(IS_MAC)
  auto* frame = web_contents_ ? web_contents_->GetPrimaryMainFrame() : nullptr;
  if (!IsSurfaceFrame(frame) || !frame->IsRenderFrameLive()) {
    return;
  }
  const auto y =
      std::min(composer_above_, static_cast<int>(GetComposerRoom()->above));
  frame->ExecuteJavaScriptInIsolatedWorld(
      ComposerSettleScript(
          opening,
          ComposerSettleDuration(composer_motion_,
                                 ComposerPanelPrefersReducedMotion()),
          y),
      {}, ISOLATED_WORLD_ID_CHROME_INTERNAL);
#endif
}

void MagicanQuickBox::DismissComposer() {
#if BUILDFLAG(IS_MAC)
  const auto duration = ComposerSettleDuration(
      composer_motion_, ComposerPanelPrefersReducedMotion());
  if (composer_mode_ && IsShowing() && !duration.is_zero()) {
    if (!composer_dismiss_timer_.IsRunning()) {
      composer_pointer_timer_.Stop();
      composer_drag_.reset();
      SetComposerPanelIgnoresMouse(*widget_, true);
      AnimateComposer(/*opening=*/false);
      composer_dismiss_timer_.Start(
          FROM_HERE, duration, this,
          &MagicanQuickBox::HidePreservingComposerDraft);
    }
    return;
  }
#endif
  HidePreservingComposerDraft();
}

void MagicanQuickBox::OnComposerConnected(bool ready) {
  const bool was_ready = std::exchange(composer_ready_, ready);
  if (!ready) {
    composer_height_ = 0;
    ResetComposerGeometry();
    if (was_ready && IsShowing()) {
      OnHudLoadFailure();
    }
    return;
  }
  PresentComposerIfReady();
}

void MagicanQuickBox::OnComposerHeight(uint32_t height) {
  if (!composer_has_envelope_) {
    UpdateComposerGeometry(height, 0, std::nullopt);
  }
}

void MagicanQuickBox::OnComposerExpanded(bool expanded) {
  if ((composer_pending_ || IsShowing()) &&
      !composer_dismiss_timer_.IsRunning()) {
    composer_expanded_ = expanded;
  }
}

void MagicanQuickBox::OnComposerEnvelope(uint32_t height,
                                         uint32_t above,
                                         bool quick_chat_open) {
  UpdateComposerGeometry(height, above, quick_chat_open);
}

void MagicanQuickBox::UpdateComposerGeometry(
    uint32_t height,
    uint32_t above,
    std::optional<bool> quick_chat_open) {
  if (!composer_ready_ || !height || above >= height ||
      height > kComposerMaxEnvelope) {
    return;
  }
  composer_has_envelope_ = quick_chat_open.has_value();
  composer_quick_chat_open_ =
      quick_chat_open.value_or(false) && (IsShowing() || composer_pending_);
  composer_height_ = static_cast<int>(height);
  composer_above_ = static_cast<int>(above);
  if (IsShowing()) {
    ApplyBounds();
  }
  PresentComposerIfReady();
}

mojom::ComposerPanelRoomPtr MagicanQuickBox::GetComposerRoom() const {
  const int above = std::max(0, composer_anchor_.y() - composer_work_area_.y());
  const int below =
      std::max(0, composer_work_area_.bottom() - composer_anchor_.y());
  const int below_center = composer_anchor_.y() - CenteredComposerAnchor().y();
  return mojom::ComposerPanelRoom::New(
      above, below, below_center > composer_work_area_.height() * 12 / 100);
}

void MagicanQuickBox::OnComposerMode(mojom::ComposerMode mode,
                                     mojom::ComposerMotion motion) {
  composer_motion_ = motion;
  if ((composer_pending_ || IsShowing()) &&
      !composer_dismiss_timer_.IsRunning()) {
    composer_go_ = mode == mojom::ComposerMode::kGo;
  }
  // The settled envelope for this mode applies the new width and height
  // together. The document animates within that one window resize.
}

void MagicanQuickBox::PlaceComposer() {
  const auto display =
      ComposerDisplay(std::exchange(next_composer_anchor_, std::nullopt));
  composer_work_area_ = display.work_area();
  if (composer_work_area_.IsEmpty()) {
    composer_work_area_ = gfx::Rect(kStageWidth, kStageHeight);
  }
  composer_display_id_ =
      display.is_valid() ? std::optional(display.id()) : std::nullopt;
  composer_anchor_ = CenteredComposerAnchor();
#if BUILDFLAG(IS_MAC)
  if (composer_display_id_) {
    const auto& offsets =
        profile_->GetPrefs()->GetDict(prefs::kMagicanComposerPanelOffset);
    if (const auto* offset =
            offsets.FindDict(base::NumberToString(*composer_display_id_))) {
      const int width = composer_work_area_.width();
      const int height = composer_work_area_.height();
      composer_anchor_.Offset(
          std::clamp(offset->FindInt("x").value_or(0), -width, width),
          std::clamp(offset->FindInt("y").value_or(0), -height, height));
    }
  }
#endif
  composer_anchor_ = ClampComposerAnchor(composer_anchor_);
}

gfx::Point MagicanQuickBox::CenteredComposerAnchor() const {
  gfx::Point centre = composer_work_area_.CenterPoint();
  centre.Offset(0, -kComposerRestHeight / 2);
  return centre;
}

gfx::Point MagicanQuickBox::ClampComposerAnchor(gfx::Point anchor) const {
  const int width = ComposerTargetWidth();
  return gfx::Point(
      std::clamp(anchor.x(), composer_work_area_.x() + width / 2,
                 composer_work_area_.right() - (width - width / 2)),
      std::clamp(
          anchor.y(), composer_work_area_.y(),
          composer_work_area_.bottom() -
              std::min(kComposerRestHeight, composer_work_area_.height())));
}

void MagicanQuickBox::AdjustComposerPosition(bool reset) {
#if BUILDFLAG(IS_MAC)
  if (!ComposerIsInteractive() || FileChooserBlocksHide() ||
      composer::IsComposerMenuShowing(*web_contents_)) {
    return;
  }
  if (reset) {
    composer_anchor_ = ClampComposerAnchor(CenteredComposerAnchor());
    SettleComposerPosition(/*reset=*/true);
    return;
  }
  auto* screen = display::Screen::Get();
  if (!screen || composer_drag_ || !ComposerPanelPrimaryButtonDown() ||
      composer_regions_.empty()) {
    return;
  }
  const gfx::Point cursor = screen->GetCursorScreenPoint();
  const auto window = widget_->GetWindowBoundsInScreen();
  const gfx::Point local(cursor.x() - window.x(), cursor.y() - window.y());
  // The first reported region is the capsule. Only a press on its grip starts
  // a native drag; the renderer cannot specify a screen position.
  const auto& capsule = composer_regions_.front();
  const gfx::Rect grip(capsule.CenterPoint().x() - 32, capsule.y(), 64, 14);
  if (grip.Contains(local)) {
    composer_drag_ = ComposerDrag{cursor, composer_anchor_};
  }
#endif
}

void MagicanQuickBox::SettleComposerPosition(bool reset) {
#if BUILDFLAG(IS_MAC)
  const bool persist = reset || (composer_drag_ && composer_drag_->moved);
  composer_drag_.reset();
  if (!persist) {
    return;
  }
  if (composer_display_id_) {
    ScopedDictPrefUpdate offsets(profile_->GetPrefs(),
                                 prefs::kMagicanComposerPanelOffset);
    const auto key = base::NumberToString(*composer_display_id_);
    if (reset) {
      offsets->Remove(key);
    } else {
      const auto offset = composer_anchor_ - CenteredComposerAnchor();
      offsets->Set(key,
                   base::DictValue().Set("x", offset.x()).Set("y", offset.y()));
    }
  }
  ApplyBounds();
  if (web_contents_) {
    composer::PublishPanelRoom(*web_contents_, GetComposerRoom());
  }
#endif
}

void MagicanQuickBox::OnComposerRegions(
    std::vector<mojom::ComposerDockRegionPtr> regions) {
  composer_got_regions_ = true;
  composer_regions_.clear();
  for (const auto& region : regions) {
    constexpr uint32_t kLimit = 32768;
    if (region->x < kLimit && region->y < kLimit && region->width > 0 &&
        region->width < kLimit && region->height > 0 &&
        region->height < kLimit) {
      composer_regions_.emplace_back(region->x, region->y, region->width,
                                     region->height);
    }
  }
  UpdateComposerPointer();
}

void MagicanQuickBox::UpdateComposerPointer() {
#if BUILDFLAG(IS_MAC)
  if (!composer_mode_ || !IsShowing() || FileChooserBlocksHide() ||
      composer_dismiss_timer_.IsRunning() ||
      (web_contents_ && composer::IsComposerMenuShowing(*web_contents_))) {
    return;
  }
  const gfx::Rect window = widget_->GetWindowBoundsInScreen();
  auto* screen = display::Screen::Get();
  if (!screen) {
    return;
  }
  const gfx::Point cursor = screen->GetCursorScreenPoint();
  if (composer_drag_) {
    const auto delta = cursor - composer_drag_->pointer;
    if (delta.LengthSquared() >= 9 || composer_drag_->moved) {
      composer_drag_->moved = true;
      composer_anchor_ = ClampComposerAnchor(composer_drag_->anchor + delta);
      ApplyBounds();
    }
    if (ComposerPanelPrimaryButtonDown()) {
      return;
    }
    SettleComposerPosition(/*reset=*/false);
    return;
  }
  const gfx::Point local(cursor.x() - window.x(), cursor.y() - window.y());
  const bool hit = composer_got_regions_
                       ? std::ranges::any_of(composer_regions_,
                                             [&](const auto& rect) {
                                               return rect.Contains(local);
                                             })
                       : local.y() >= composer_above_ &&
                             local.y() < composer_above_ + kComposerRestHeight;
  SetComposerPanelIgnoresMouse(*widget_, !hit);
#endif
}

void MagicanQuickBox::ResetComposerGeometry() {
  composer_drag_.reset();
  composer_above_ = 0;
  composer_got_regions_ = false;
  composer_has_envelope_ = false;
  composer_quick_chat_open_ = false;
  composer_regions_.clear();
}

int MagicanQuickBox::ComposerTargetWidth() const {
  int requested = kComposerExpandedWidth;
  if (composer_go_) {
    requested =
        composer_expanded_ ? kComposerGoExpandedWidth : kComposerGoRestWidth;
  }
  const int available = composer_work_area_.width() - 2 * kComposerGutter;
  return std::min(requested, std::max(1, available));
}

void MagicanQuickBox::ApplyBounds() {
  // Keep the fading window fixed. The latest envelope is still recorded and
  // will be applied if the person reopens the panel.
  if (!widget_ || widget_->IsClosed() || FileChooserBlocksHide() ||
      composer_dismiss_timer_.IsRunning()) {
    return;
  }
  const gfx::Rect bounds = ComputeBounds();
  if (widget_->GetWindowBoundsInScreen() != bounds) {
    if (composer_mode_) {
      VLOG(1) << "Mac Composer envelope resize " << bounds.size().ToString();
    }
    widget_->SetBounds(bounds);
  }
}

void MagicanQuickBox::FinishFileChooser(uint64_t generation) {
  if (!file_chooser_open_ || generation != file_chooser_generation_) {
    return;
  }
  file_chooser_open_ = false;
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
  return IsShowing() && widget_->IsActive() &&
         !composer_dismiss_timer_.IsRunning();
}

void MagicanQuickBox::ShowComposerPageInfo(content::WebContents& tab) {
  auto* collection = GlobalBrowserCollection::GetInstance();
  auto* browser = collection ? collection->FindBrowserWithTab(&tab) : nullptr;
  if (!browser || !browser->GetWindow() ||
      !tab.GetController().GetVisibleEntry()) {
    return;
  }
  browser->GetWindow()->Activate();
  HidePreservingComposerDraft();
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

void MagicanQuickBox::ClearComposerPresentation(bool preserve_draft) {
  if (!preserve_draft) {
    composer_expanded_ = false;
  }
  composer_command_key_down_ = false;
  composer_ready_timeout_.Stop();
  composer_deactivation_timer_.Stop();
  composer_pointer_timer_.Stop();
  composer_drag_.reset();
  pending_composer_gesture_.reset();
  PublishComposerVoice(composer_dictate_, false, false, composer_ear_face_);
  composer_pending_ = false;
  composer_quick_chat_open_ = false;
  composer_kept_open_on_blur_ = false;
  if (composer_mode_ && web_contents_) {
    composer::SetPanelComposerVisible(*web_contents_, false);
    const auto reason = preserve_draft ? mojom::ComposerFocusReason::kPanelHidden
                                       : mojom::ComposerFocusReason::kDismiss;
    composer::RequestComposerFocus(*web_contents_, reason);
  }
}

bool MagicanQuickBox::FileChooserBlocksHide() const {
  return file_chooser_open_ ||
         (hud_session_ && hud_session_->file_picker_open());
}

bool MagicanQuickBox::FoldComposerQuickChat() {
  return composer_mode_ && IsShowing() && !composer_dismiss_timer_.IsRunning() &&
         composer_quick_chat_open_ && web_contents_ &&
         composer::RequestComposerFocus(
             *web_contents_, mojom::ComposerFocusReason::kFoldQuickChat);
}

void MagicanQuickBox::HideIfInactive() {
  if (!IsShowing() || widget_->IsActive() || FileChooserBlocksHide() ||
      composer_dismiss_timer_.IsRunning() || composer_kept_open_on_blur_) {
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
#if BUILDFLAG(IS_MAC)
    if (web_contents_ &&
        composer::IsComposerRegionPreviewPending(*web_contents_)) {
      return;
    }
#endif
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
  // The first outside interaction folds Quick Chat. The inactive panel keeps
  // its input and draft, and a subsequent activation starts a new blur cycle.
  if (FoldComposerQuickChat()) {
    composer_kept_open_on_blur_ = true;
    return;
  }
  last_auto_hide_ = base::TimeTicks::Now();
  HidePreservingComposerDraft();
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
  if (composer_mode_ && !composer_work_area_.IsEmpty()) {
    const auto room = GetComposerRoom();
    const int above = std::min(composer_above_, static_cast<int>(room->above));
    const int below = std::clamp(composer_height_ - composer_above_, 1,
                                 std::max(1, static_cast<int>(room->below)));
    int height = above + below;
    int width = ComposerTargetWidth();
    if (file_chooser_open_) {
      const gfx::Size minimum = FileSelectHelper::GetMinimumWindowSize();
      width = std::min(work_area.width(), std::max(width, minimum.width()));
      height = std::min(work_area.height(), std::max(height, minimum.height()));
    }
    const int left = std::clamp(composer_anchor_.x() - width / 2, work_area.x(),
                                work_area.right() - width);
    const int top = std::clamp(composer_anchor_.y() - above, work_area.y(),
                               work_area.bottom() - height);
    return gfx::Rect(left, top, width, height);
  }
  const int width =
      std::min(kStageWidth, work_area.width() * kMaxScreenPercent / 100);
  const int height =
      std::min(kStageHeight, work_area.height() * kMaxScreenPercent / 100);
  return gfx::Rect(work_area.x() + (work_area.width() - width) / 2,
                   work_area.y() + (work_area.height() - height) / 2, width,
                   height);
}

}  // namespace magican::shell
