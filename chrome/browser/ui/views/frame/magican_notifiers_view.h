// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_FRAME_MAGICAN_NOTIFIERS_VIEW_H_
#define CHROME_BROWSER_UI_VIEWS_FRAME_MAGICAN_NOTIFIERS_VIEW_H_

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/callback_list.h"
#include "base/containers/circular_deque.h"
#include "base/containers/span.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/common/magican/notifiers.mojom.h"
#include "mojo/public/cpp/bindings/pending_receiver.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/masked_targeter_delegate.h"
#include "ui/views/view_tracker.h"

class BrowserWindowInterface;
class GURL;
class SkPath;

namespace content {
class BrowserContext;
class NavigationHandle;
class NavigationThrottleRegistry;
class RenderFrameHost;
class WebContents;
}  // namespace content

namespace magican::startup {
class WorkspaceWindowSession;
}  // namespace magican::startup

namespace magican {

void MaybeAddNotifiersNavigationThrottle(
    content::NavigationThrottleRegistry& registry);

void BindNotifiers(content::RenderFrameHost* frame,
                   mojo::PendingReceiver<mojom::NotifiersHost> receiver);

// The transparent overlay belongs to a browser window and does not participate
// in its layout. Only an admitted document can report its interactive regions.
class MagicanNotifiersView : public views::WebView,
                             public views::MaskedTargeterDelegate {
  METADATA_HEADER(MagicanNotifiersView, views::WebView)

 public:
  MagicanNotifiersView(content::BrowserContext* context,
                       bool profile_publishers_allowed);
  ~MagicanNotifiersView() override;

  void Load(BrowserWindowInterface* browser = nullptr);
  void SetPageArea(const gfx::Rect& page_area,
                   int window_height,
                   bool presentation);
  void InvalidatePage();
  void SetStartupPublishersSuspended(bool suspended);
  void SetStartupPeerExpected(bool expected);
  void SetDisplayedRunId(const std::string& id);
  void SetEarListening(
      bool listening,
      mojom::NotifiersEarLoudness loudness = mojom::NotifiersEarLoudness::kGraded);
  void SetEarAvailable(bool available);
  void SetEarCaptureState(mojom::NotifiersCaptureState state);
  void SetEarControls(
      base::RepeatingCallback<void(mojom::NotifiersEarLoudness)> set_loudness,
      base::RepeatingClosure pause);
  void SetEarLoudness(content::RenderFrameHost& frame,
                      uint32_t revision,
                      mojom::NotifiersEarLoudness loudness);
  void PauseEar(content::RenderFrameHost& frame, uint32_t revision);
  void SetListenToTabCallback(base::RepeatingClosure listen_to_tab);
  void ListenToTab(content::RenderFrameHost& frame, uint32_t revision);
  void SetOpenReaderCallback(base::RepeatingCallback<bool()> callback);
  void OpenReader(uint32_t revision);
  void SetOpenPageInfoCallback(base::RepeatingCallback<bool()> callback);
  void OpenPageInfo(uint32_t revision);
  void SetPageContextSourceCallback(
      base::RepeatingCallback<content::WebContents*()> callback);
  content::WebContents* PageContextSource() const;
  void SetOpenAppPathCallback(base::RepeatingCallback<bool(const GURL&)> callback);
  void OpenAppPath(content::RenderFrameHost& frame,
                   uint32_t revision,
                   std::string_view path);
  bool CanBind(const content::RenderFrameHost& frame) const;
  using RunsAttentionCallback =
      base::RepeatingCallback<void(bool,
                                   const startup::WorkspaceWindowSession*)>;
  void SetRunsAttentionCallback(RunsAttentionCallback callback);
  bool SetRunsAttention(
      const content::RenderFrameHost& frame,
      uint32_t revision,
      bool active,
      const startup::WorkspaceWindowSession* workspace_session = nullptr);
  bool profile_publishers_allowed() const {
    return profile_publishers_allowed_ && !startup_publishers_suspended_;
  }
  uint32_t revision() const { return revision_; }
  mojom::NotifiersGeometryPtr GetGeometry() const;
  base::CallbackListSubscription ObserveGeometry(base::RepeatingClosure cb);
  using CommandCallback = base::RepeatingCallback<void(
      mojom::NotifiersCommand, int, uint32_t, const std::string&)>;
  base::CallbackListSubscription ObserveCommands(CommandCallback cb);
  bool SendCommand(mojom::NotifiersCommand command,
                   int anchor_x = 0,
                   const std::string& pending_item_id = {});
  base::CallbackListSubscription ObserveExcerptSaves(
      base::RepeatingCallback<void(const std::string&, int32_t, uint32_t,
                                   const std::optional<gfx::Point>&, bool)> cb);
  void NotifyExcerptSaved(
      const std::string& excerpt_id,
      int32_t source_tab,
      const std::optional<gfx::Rect>& selection_screen_bounds,
      bool require_scoped_drop);
  bool SetHitRegions(const content::RenderFrameHost& frame,
                     uint32_t revision,
                     base::span<const gfx::Rect> regions,
                     bool sheet_backdrop = false);
  bool AnimateChipToSheet(const content::RenderFrameHost& frame,
                          uint32_t revision,
                          const gfx::RectF& source);

 private:
  friend class MagicanNotifiersViewTestApi;
  class PointerMonitor;

  void AddedToWidget() override;
  void RemovedFromWidget() override;
  void OnMousePressAt(const gfx::Point& local);
  void DismissWithoutRestoringFocus();
  bool GetHitTestMask(SkPath* mask) const override;
  void DidStartNavigation(content::NavigationHandle* navigation) override;
  void DidFinishNavigation(content::NavigationHandle* navigation) override;
  void PrimaryMainFrameRenderProcessGone(
      base::TerminationStatus status) override;
  void ResetHitRegions();
  void TickChipToSheetAnimation();
  void CancelChipToSheetAnimation();
  bool CanControlEar(const content::RenderFrameHost& frame,
                     uint32_t revision) const;
  void OpenPageUtility(uint32_t revision,
                       const base::RepeatingCallback<bool()>& open);

  const bool profile_publishers_allowed_;
  bool startup_publishers_suspended_ = false;
  bool startup_peer_expected_ = false;
  std::string displayed_run_id_;
  uint32_t revision_ = 0;
  bool presentation_ = false;
  bool ear_listening_ = false;
  bool ear_available_ = false;
  mojom::NotifiersCaptureState capture_state_ = mojom::NotifiersCaptureState::kStopped;
  mojom::NotifiersEarLoudness ear_loudness_ = mojom::NotifiersEarLoudness::kGraded;
  base::RepeatingCallback<void(mojom::NotifiersEarLoudness)> set_ear_loudness_;
  base::RepeatingClosure pause_ear_;
  base::RepeatingClosure listen_to_tab_;
  bool focus_on_report_ = false;
  int max_dropdown_height_ = 0;
  std::optional<int64_t> pending_navigation_;
  std::vector<gfx::Rect> hit_regions_;
  bool sheet_backdrop_ = false;
  gfx::RectF chip_to_sheet_source_;
  base::TimeTicks chip_to_sheet_started_;
  base::TimeDelta chip_to_sheet_duration_;
  base::RepeatingTimer chip_to_sheet_timer_;
  // Revision-bound one-shot /live-work fallback armed only by kOpenRuns.
  std::optional<uint32_t> runs_fallback_revision_;
  views::ViewTracker return_focus_;
  std::unique_ptr<PointerMonitor> pointer_monitor_;
  base::RepeatingCallback<bool()> open_reader_;
  base::RepeatingCallback<bool()> open_page_info_;
  base::RepeatingCallback<content::WebContents*()> page_context_source_;
  base::RepeatingCallback<bool(const GURL&)> open_app_path_;
  RunsAttentionCallback runs_attention_;
  base::RepeatingClosureList geometry_observers_;
  base::RepeatingCallbackList<void(mojom::NotifiersCommand, int, uint32_t,
                                   const std::string&)>
      command_observers_;
  base::RepeatingCallbackList<void(const std::string&, int32_t, uint32_t,
                                   const std::optional<gfx::Point>&, bool)>
      excerpt_save_observers_;
  base::circular_deque<std::string> recent_excerpt_saves_;
  base::WeakPtrFactory<MagicanNotifiersView> weak_factory_{this};
};

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_FRAME_MAGICAN_NOTIFIERS_VIEW_H_
