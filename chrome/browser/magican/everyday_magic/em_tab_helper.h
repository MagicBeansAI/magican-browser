// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_TAB_HELPER_H_
#define CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_TAB_HELPER_H_

#include <stdint.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/process/kill.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/browser/magican/everyday_magic/em_capture_state.h"
#include "chrome/browser/magican/everyday_magic/em_detectors.h"
#include "chrome/browser/magican/everyday_magic/em_moment.h"
#include "chrome/common/magican/em_page.mojom.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/global_routing_id.h"
#include "content/public/browser/render_widget_host.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/render_widget_host_observer.h"
#include "content/public/browser/web_contents_observer.h"
#include "mojo/public/cpp/bindings/associated_receiver.h"
#include "mojo/public/cpp/bindings/associated_remote.h"
#include "ui/gfx/geometry/rect.h"

class BrowserWindowInterface;
class Profile;

namespace magican::em {

class EmProfileService;
class TabAudioCaptureSession;

// One regular tab's select, linger and finish detectors. Created only for a
// non-incognito, non-guest, non-automation profile. The renderer is armed
// only while capture is on, the tab is the activated pane of the active
// window, and the page passes the browser denylist. A moment needs input
// the browser can attribute to the primary document, not a process tag.
// The renderer reports geometry and whether the selection is private.
// Selection and excerpt bytes stay in memory until they are sent or wiped.
// Dwell and article completion can request a bounded visible-text excerpt
// from a positively verified public document.
// UI thread.
class EmTabHelper : public content::WebContentsObserver,
                    public content::RenderWidgetHost::InputEventObserver,
                    public content::RenderWidgetHostObserver,
                    public mojom::EmPageHost {
 public:
  explicit EmTabHelper(tabs::TabInterface& tab);
  EmTabHelper(const EmTabHelper&) = delete;
  EmTabHelper& operator=(const EmTabHelper&) = delete;
  ~EmTabHelper() override;

  bool IsListening() const;
  EmProfileService* capture_service() const;
  void PauseListening();
  void ResumeListening();
  void StopListening();
  // The Ear's state on this tab for the capture strip. `active_tab` is whether
  // this is the window's active tab.
  TabCaptureSnapshot CaptureSnapshot(bool active_tab) const;
  bool IsListeningPaused() const;
  base::CallbackListSubscription ObserveListening(base::RepeatingClosure cb);

  // Explicit "Listen to this tab" consent: starts per-WebContents loopback
  // audio capture for the current HTTP(S) document. Never called by polling.
  bool CanStartTabAudioCapture() const;
  bool StartTabAudioCapture();
  void StopTabAudioCapture();
  bool IsTabAudioCapturing() const;
  // The engine capture and thread IDs once this tab's listen is admitted.
  std::optional<std::pair<std::string, std::string>> ActiveTabAudioMeeting()
      const;
  // True when a live tab-audio session and its primary document exist.
  bool CanControlBackgroundTabAudio() const;
  // Applies a native control to the exact audio session and document.
  // Never changes page observation.
  bool ControlTabAudio(TabAudioControl action,
                       const content::WeakDocumentPtr& expected_document,
                       const base::UnguessableToken& expected_session);
  base::WeakPtr<EmTabHelper> GetWeakPtr() { return weak_factory_.GetWeakPtr(); }
  bool IsTabAudioRecording() const;

 private:
  void StopTabAudioCaptureForLifecycle();
  bool IsListeningStopped() const;
  void WillDiscardContents(tabs::TabInterface* tab,
                           content::WebContents* old_contents,
                           content::WebContents* new_contents);
  void OnNoAiTabChanged(base::WeakPtr<content::WebContents> contents);
  void OnTabActivated(tabs::TabInterface* tab);
  void OnTabDeactivated(tabs::TabInterface* tab);
  void OnWillDetach(tabs::TabInterface* tab,
                    tabs::TabInterface::DetachReason reason);
  void OnDidInsert(tabs::TabInterface* tab);
  void OnWindowActive(BrowserWindowInterface* window);
  void OnWindowInactive(BrowserWindowInterface* window);
  void BindWindow();
  bool UpdateCaptureService();
  void RetireForeground();
  void Recheck();
  void OnTick();
  void Arm();
  void Disarm();
  void OnAgentDisconnected();
  void ClearIdentity();
  void ResetDetectors();
  void Revoke(const char* reason);
  void WatchFrame();
  void Unwatch();
  void PublishPage();
  void CancelInputAttribution();
  void BindSelectCredit(content::RenderFrameHost* frame);
  void StartSelectCredit();
  void ScheduleSelection();
  void CloseSelectCredit();
  void AnnounceSelection();
  void RetireSelection();
  void OpenScrollCredit(content::RenderFrameHost* frame);
  void CloseScrollCredit();
  void ClearNetworkEvidence();
  void ExpireNetworkEvidence();
  bool NetworkEvidenceCurrent() const;
  void RetireFinishSample();
  bool InActivePane() const;
  bool AcceptingReports(bool allow_correspondence_selection = false) const;
  bool PageStillEligible(int generation, std::string_view document_key) const;
  // WeakPtr cannot bind a method that returns a value. This thunk returns
  // false when the helper is gone.
  static bool AdmitIfAlive(base::WeakPtr<EmTabHelper> helper,
                           int generation,
                           std::string_view document_key);
  bool SelectCreditMatches(content::RenderFrameHost* frame) const;
  bool SelectCreditLive(content::RenderFrameHost* frame) const;
  bool CanShowSelectionControls(content::RenderFrameHost* frame) const;
  void MaybeSendSelection(uint64_t epoch);
  void OnSelectionPrivate(uint64_t epoch,
                          bool is_private,
                          const std::vector<gfx::Rect>& line_rects);
  std::optional<std::string> CurrentSanitized() const;
  std::string PageTitle() const;
  bool Send(MomentDraft draft,
            uint64_t flight,
            std::string selection_sha256 = {});
  void CommitDwell(base::TimeTicks now,
                   base::TimeDelta elapsed,
                   std::string_view url);
  void CommitFinish(base::TimeTicks now);
  void MaybeSendCorrespondenceOpen();
  void SendAmbient(MomentKind kind,
                   int dwell_ms,
                   uint64_t flight,
                   const content::MediaPlayerId* ended_player = nullptr,
                   base::TimeDelta ended_at = {});
  void FinishVideoCaption(uint64_t epoch, std::string text);
  void CancelVideoCaption();
  void RequestVideoCaption(MomentDraft draft,
                           uint64_t flight,
                           const content::MediaPlayerId& player,
                           base::TimeDelta ended_at);
  void FinishAmbient(MomentDraft draft, uint64_t flight);
  void OnVisibleExcerpt(uint64_t epoch, std::string excerpt);
  void OnNativeExcerptCoverage(uint64_t epoch,
                               base::RepeatingCallback<bool()> coverage);
  void CancelVisibleExcerpt();

  struct ExcerptFlight {
    uint64_t flight;
    content::WeakDocumentPtr document;
    MomentDraft draft;
    base::RepeatingCallback<bool()> native_coverage;
  };

  // content::WebContentsObserver:
  void DidFinishNavigation(
      content::NavigationHandle* navigation_handle) override;
  void RenderFrameHostStateChanged(
      content::RenderFrameHost* host,
      content::RenderFrameHost::LifecycleState old_state,
      content::RenderFrameHost::LifecycleState new_state) override;
  void PrimaryMainFrameRenderProcessGone(
      base::TerminationStatus status) override;
  void WebContentsDestroyed() override;
  void OnTextSelectionChanged(content::RenderFrameHost* render_frame_host,
                              std::u16string_view selected_text) override;
  void OnVisibilityChanged(content::Visibility visibility) override;
  void VideoPlaybackEnded(const content::MediaPlayerId& id,
                          base::TimeDelta ended_at) override;

  // content::RenderWidgetHost::InputEventObserver:
  void OnInputEvent(const content::RenderWidgetHost& host,
                    const blink::WebInputEvent& event,
                    input::InputEventSource source) override;

  // content::RenderWidgetHostObserver:
  void RenderWidgetHostDestroyed(
      content::RenderWidgetHost* widget_host) override;

  // mojom::EmPageHost:
  void Reading(int32_t scroll_y,
               int32_t doc_h,
               int32_t view_h,
               bool article,
               bool user_operation) override;

  struct PendingVideoCaption {
    uint64_t flight;
    content::WeakDocumentPtr document;
    MomentDraft draft;
  };
  std::optional<PendingVideoCaption> pending_video_caption_;
  base::OneShotTimer video_caption_deadline_;
  uint64_t video_caption_epoch_ = 0;

  raw_ptr<tabs::TabInterface> tab_ = nullptr;
  raw_ptr<Profile> profile_ = nullptr;
  scoped_refptr<EmProfileService> workspace_service_;
  raw_ptr<EmProfileService> service_ = nullptr;
  raw_ptr<content::RenderWidgetHost> watched_ = nullptr;
  base::CallbackListSubscription discard_subscription_;
  base::CallbackListSubscription no_ai_subscription_;
  base::CallbackListSubscription capture_subscription_;
  base::CallbackListSubscription activated_subscription_;
  base::CallbackListSubscription deactivated_subscription_;
  base::CallbackListSubscription detach_subscription_;
  base::CallbackListSubscription insert_subscription_;
  base::CallbackListSubscription window_active_subscription_;
  base::CallbackListSubscription window_inactive_subscription_;

  std::string tab_id_;
  std::string document_key_;
  int generation_ = 0;
  bool has_identity_ = false;
  bool armed_ = false;
  base::RepeatingClosureList listening_observers_;
  bool gesture_since_nav_ = false;
  bool have_sample_ = false;
  bool video_ended_sent_ = false;
  bool committed_public_network_ = false;
  bool excerpt_document_verified_ = false;
  std::optional<ExcerptFlight> excerpt_flight_;
  uint64_t excerpt_epoch_ = 0;
  base::OneShotTimer excerpt_deadline_;
  bool caption_document_verified_ = false;
  bool select_credit_open_ = false;
  bool selecting_with_mouse_ = false;
  bool select_change_credited_ = false;
  bool private_selection_sent_ = false;
  bool scroll_credit_open_ = false;
  bool scroll_credit_has_baseline_ = false;
  int scroll_credit_baseline_y_ = 0;

  DwellDetector dwell_;
  DwellClock dwell_clock_;
  FinishDetector finish_;
  FinishSample last_sample_;
  base::TimeTicks last_input_;
  base::TimeTicks last_select_;
  base::TimeTicks select_credit_until_;
  base::TimeTicks scroll_credit_until_;
  std::string last_digest_;
  std::string pending_selection_;
  content::GlobalRenderFrameHostId input_frame_;
  content::GlobalRenderFrameHostId select_credit_frame_;
  content::GlobalRenderFrameHostId pending_selection_frame_;
  content::WeakDocumentPtr committed_document_;
  content::WeakDocumentPtr paused_document_;
  content::WeakDocumentPtr stopped_document_;
  content::WeakDocumentPtr select_credit_document_;
  content::WeakDocumentPtr scroll_credit_document_;
  content::WeakDocumentPtr presented_selection_document_;
  std::string presented_selection_id_;
  uint64_t selection_epoch_ = 0;

  mojo::AssociatedRemote<mojom::EmPageAgent> agent_;
  mojo::AssociatedReceiver<mojom::EmPageHost> receiver_{this};
  scoped_refptr<TabAudioCaptureSession> tab_audio_;
  base::UnguessableToken tab_audio_id_;
  base::RepeatingTimer tick_;
  base::OneShotTimer selection_timer_;
  base::WeakPtrFactory<EmTabHelper> weak_factory_{this};
};

}  // namespace magican::em

#endif  // CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EM_TAB_HELPER_H_
