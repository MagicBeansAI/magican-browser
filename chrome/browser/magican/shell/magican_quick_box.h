// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_QUICK_BOX_H_
#define CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_QUICK_BOX_H_

#include <stdint.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/functional/callback.h"
#include "base/gtest_prod_util.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/common/magican/composer.mojom-forward.h"
#include "content/public/browser/web_contents_delegate.h"
#include "content/public/browser/web_contents_observer.h"
#include "ui/gfx/geometry/rect.h"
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

class HudSession;

// A borderless browser-owned window in the regular profile's storage
// partition. The default Mac box hosts the packaged Composer. The Orb's
// Quick Automate box hosts the packaged HUD.
//
// The page asks the box to hide by opening kDismissUrl (see
// ui/unified-ui/src/lib/shell/hudWindow.ts); it detects the box through the
// main frame name kFrameName. Any navigation away from /hud (expand to
// /chat, a thread pick, /login) opens in a regular browser tab instead.
class MagicanQuickBox : public content::WebContentsDelegate,
                        public content::WebContentsObserver,
                        public views::WidgetObserver {
 public:
  // window.name of the box's main frame.
  static constexpr char kFrameName[] = "magican-quickbox";
  // The URL the page opens to dismiss the box.
  static constexpr char kDismissUrl[] = "about:blank#magican-quickbox-dismiss";
  // The page the box hosts.
  static constexpr char kHudUrl[] = "magican://hud";

  enum class Surface { kDefault, kQuickAutomate };

  explicit MagicanQuickBox(Profile* profile,
                           Surface surface = Surface::kDefault);
  MagicanQuickBox(const MagicanQuickBox&) = delete;
  MagicanQuickBox& operator=(const MagicanQuickBox&) = delete;
  ~MagicanQuickBox() override;

  // The box hosting `web_contents`, or null.
  static MagicanQuickBox* FromWebContents(content::WebContents* web_contents);

  // True when `render_frame_host` is the box's main frame showing /hud.
  bool IsHudFrame(content::RenderFrameHost* render_frame_host) const;

  // Called by the box's navigation throttle for every main-frame document
  // navigation, at start (`is_start`) and at each redirect. Returns false to
  // cancel; packaged UI and HTTP(S) destinations outside /hud continue in a
  // browser tab.
  bool AllowNavigation(content::NavigationHandle& handle, bool is_start);

  // A close counts as handled. A show refused before loading returns false.
  // If the initial HUD load fails, runs the optional callback after hiding.
  bool Toggle(base::OnceClosure on_load_failure = {});
  bool Show();
  void ShowForAssist(base::RepeatingCallback<bool()> current,
                     base::OnceCallback<void(bool)> opened);
  void Hide();
  bool IsShowing() const;
  bool IsComposerAvailable() const { return composer_enabled_; }
  void PrepareVoiceEar();
  void ToggleVoice(std::optional<gfx::Point> anchor);
  bool SendComposerGesture(mojom::ComposerFocusReason reason);
  content::WebContents* GetInteractiveComposerContents() const {
    return ComposerIsInteractive() ? web_contents_.get() : nullptr;
  }

  // The shell's HUD session, or null. Not owned. Show, Hide, and the file
  // chooser report through it. A Show that the session refuses does not
  // open the panel.
  void SetHudSession(HudSession* session);

  // Hides the box and opens `url` in a regular tab of the box's profile.
  void OpenInBrowser(const GURL& url);

  // Called by the file chooser wrapper; an open chooser takes key status
  // from the box, which must not hide it.
  uint64_t OnFileChooserOpened();
  void OnFileChooserClosed(uint64_t generation);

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
  content::KeyboardEventProcessingResult PreHandleKeyboardEvent(
      content::WebContents* source,
      const input::NativeWebKeyboardEvent& event) override;
  bool HandleKeyboardEvent(content::WebContents* source,
                           const input::NativeWebKeyboardEvent& event) override;
  bool HandleContextMenu(content::RenderFrameHost& frame,
                         const content::ContextMenuParams& params) override;
  void RunFileChooser(content::RenderFrameHost* render_frame_host,
                      scoped_refptr<content::FileSelectListener> listener,
                      const blink::mojom::FileChooserParams& params) override;
  std::optional<gfx::Rect> GetWindowBoundsInScreen() override;
  void RequestMediaAccessPermission(
      content::WebContents* web_contents,
      const content::MediaStreamRequest& request,
      content::MediaResponseCallback callback) override;
  bool CheckMediaAccessPermission(content::RenderFrameHost* render_frame_host,
                                  const url::Origin& security_origin,
                                  blink::mojom::MediaStreamType type) override;

  // content::WebContentsObserver:
  void DidStartNavigation(content::NavigationHandle* handle) override;
  void DidFinishNavigation(
      content::NavigationHandle* navigation_handle) override;
  void PrimaryMainFrameRenderProcessGone(
      base::TerminationStatus status) override;

  // views::WidgetObserver:
  void OnWidgetActivationChanged(views::Widget* widget, bool active) override;
  void OnWidgetDestroying(views::Widget* widget) override;

 private:
  FRIEND_TEST_ALL_PREFIXES(ComposerPanelKeyTest, EscapeRepeatStaysNative);
  FRIEND_TEST_ALL_PREFIXES(MagicanQuickBoxTest, AcceptsPackagedHudDocument);
  FRIEND_TEST_ALL_PREFIXES(MagicanQuickBoxTest, ChoosesDocumentForSurface);
  FRIEND_TEST_ALL_PREFIXES(MagicanQuickBoxTest, PinsPackagedComposerDocument);
  FRIEND_TEST_ALL_PREFIXES(MagicanQuickBoxTest, CentersAndClampsComposer);
  FRIEND_TEST_ALL_PREFIXES(MagicanQuickBoxTest, ComposerSheetOpensAboveWhenLow);
  FRIEND_TEST_ALL_PREFIXES(MagicanQuickBoxTest,
                           ComposerQuickChatKeepsInputAtAnchor);
  FRIEND_TEST_ALL_PREFIXES(MagicanQuickBoxTest,
                           ComposerSettleUsesTheSharedMotion);
  FRIEND_TEST_ALL_PREFIXES(MagicanQuickBoxTest,
                           ComposerSettleKeepsTheInputStill);

  bool ShowBox();
  void EnsureWebContents();
  void EnsureWidget();
  GURL BoxDocumentUrl() const;
  void LoadBoxDocument();
  void PresentComposerIfReady();
  void OnComposerConnected(bool ready);
  void DismissComposer();
  void OnComposerHeight(uint32_t height);
  void OnComposerExpanded(bool expanded);
  void OnComposerMode(mojom::ComposerMode mode, mojom::ComposerMotion motion);
  void OnComposerEnvelope(uint32_t height,
                          uint32_t above,
                          bool quick_chat_open);
  void UpdateComposerGeometry(uint32_t height,
                              uint32_t above,
                              std::optional<bool> quick_chat_open);
  mojom::ComposerPanelRoomPtr GetComposerRoom() const;
  void PlaceComposer();
  gfx::Point CenteredComposerAnchor() const;
  gfx::Point ClampComposerAnchor(gfx::Point anchor) const;
  void AdjustComposerPosition(bool reset);
  void SettleComposerPosition(bool reset);
  void OnComposerRegions(std::vector<mojom::ComposerDockRegionPtr> regions);
  void ResetComposerGeometry();
  void UpdateComposerPointer();
  void PublishComposerVoice(bool dictate,
                            bool active,
                            bool speaking,
                            mojom::ComposerPanelFace resting_face);
  void AnimateComposer(bool opening);
  void ApplyBounds();
  void FinishFileChooser(uint64_t generation);
  int ComposerTargetWidth() const;
  bool ComposerIsInteractive() const;
  void ShowComposerPageInfo(content::WebContents& tab);
  bool IsSurfaceFrame(content::RenderFrameHost* frame) const;
  void HideWithDraft(bool preserve_draft);
  void HidePreservingComposerDraft();
  bool FoldComposerQuickChat();
  void ClearComposerPresentation(bool preserve_draft = false);
  void OnHudLoadFailure();
  void CompleteAssistOpen(bool opened);
  void HideIfInactive();
  void OnComposerMenuClosed();
  // The chooser's own flag, or the session's, holds the panel up.
  bool FileChooserBlocksHide() const;
  void LeaveHud(const GURL& url);
  void ResetWebContents();
  // True for /hud at the packaged origin or an HTTP(S) preview.
  static bool IsHudPath(const GURL& url);
  static bool IsComposerPath(const GURL& url);
  // The panel's open and close (composer.html "One motion"): the shared
  // settle, 320 ms in Full, 160 ms in Calm, none in Still or when the
  // system asks for reduced motion.
  static base::TimeDelta ComposerSettleDuration(mojom::ComposerMotion level,
                                                bool reduced_motion);
  // The document-side settle. `input_top` is the capsule's top in the
  // window. The panel grows upward from that line and nothing moves the
  // input, so focus, the caret and an IME composition stay put.
  static std::u16string ComposerSettleScript(bool opening,
                                             base::TimeDelta duration,
                                             int input_top);
  // True for /hud on the UI origin pinned by the box's own load.
  bool IsHudUrl(const GURL& url) const;
  gfx::Rect ComputeBounds() const;

  const raw_ptr<Profile> profile_;
  const Surface surface_;
  const bool composer_enabled_;

  // Declared before `widget_` so the widget goes first.
  std::unique_ptr<content::WebContents> web_contents_;
  std::unique_ptr<views::WidgetDelegate> widget_delegate_;
  std::unique_ptr<views::Widget> widget_;
  raw_ptr<views::WebView> web_view_ = nullptr;
  base::ScopedObservation<views::Widget, views::WidgetObserver>
      widget_observation_{this};

  // The UI origin, learned from the first committed /hud page.
  std::optional<url::Origin> hud_origin_;
  // The page left /hud or died; load it again on the next show.
  bool reload_on_show_ = false;
  bool composer_mode_;
  bool composer_pending_ = false;
  bool composer_ready_ = false;
  bool composer_go_ = true;
  bool composer_expanded_ = false;
  bool composer_command_key_down_ = false;
  mojom::ComposerMotion composer_motion_;
  std::optional<mojom::ComposerFocusReason> pending_composer_gesture_;
  base::RepeatingTimer composer_pointer_timer_;
  base::OneShotTimer composer_dismiss_timer_;
  base::OneShotTimer composer_deactivation_timer_;
  std::vector<gfx::Rect> composer_regions_;
  bool composer_got_regions_ = false;
  bool composer_has_envelope_ = false;
  bool composer_quick_chat_open_ = false;
  bool composer_kept_open_on_blur_ = false;
  bool composer_dictate_ = false;
  bool composer_voice_active_ = false;
  mojom::ComposerPanelFace composer_ear_face_;
  int composer_height_ = 0;
  int composer_above_ = 0;
  struct ComposerDrag {
    gfx::Point pointer;
    gfx::Point anchor;
    bool moved = false;
  };
  gfx::Rect composer_work_area_;
  // Centre of the capsule horizontally and its top edge vertically.
  gfx::Point composer_anchor_;
  std::optional<int64_t> composer_display_id_;
  std::optional<ComposerDrag> composer_drag_;
  std::optional<gfx::Point> next_composer_anchor_;
  base::OneShotTimer composer_ready_timeout_;
  base::OnceClosure on_load_failure_;
  base::RepeatingCallback<bool()> assist_open_current_;
  base::OnceCallback<void(bool)> on_assist_opened_;
  bool file_chooser_open_ = false;
  uint64_t file_chooser_generation_ = 0;
  raw_ptr<HudSession> hud_session_ = nullptr;
  // When the box last hid itself on losing key status.
  base::TimeTicks last_auto_hide_;

  base::WeakPtrFactory<MagicanQuickBox> weak_factory_{this};
};

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_MAGICAN_QUICK_BOX_H_
