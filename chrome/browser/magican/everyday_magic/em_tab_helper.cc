// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/em_tab_helper.h"

#include <optional>
#include <utility>

#include "base/check_op.h"
#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/bind_post_task.h"
#include "build/build_config.h"
#include "chrome/browser/magican/common/automation_link.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/everyday_magic/em_page.h"
#include "chrome/browser/magican/everyday_magic/em_profile_service.h"
#include "chrome/browser/magican/everyday_magic/em_text.h"
#include "chrome/browser/magican/everyday_magic/em_url.h"
#include "chrome/browser/magican/everyday_magic/everyday_magic_enabled.h"
#include "chrome/browser/magican/everyday_magic/tab_audio_capture_session.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/common/magican_features.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/media_player_id.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "components/input/input_event_source.h"
#include "net/base/ip_endpoint.h"
#include "net/base/proxy_chain.h"
#include "third_party/blink/public/common/associated_interfaces/associated_interface_provider.h"
#include "third_party/blink/public/common/input/web_input_event.h"
#include "third_party/blink/public/common/input/web_keyboard_event.h"
#include "third_party/blink/public/common/input/web_mouse_event.h"
#include "ui/base/ime/text_input_type.h"
#include "url/origin.h"

namespace magican::em {
namespace {

bool PersonalCaptureWindow(const BrowserWindowInterface* window) {
  const auto* init = window ? BrowserInitState::From(window) : nullptr;
  // A bound or restoring workspace must not use the Personal broker.
  return init && !init->RequiresMagicanWorkspaceSession();
}

std::string DocumentKey(const content::RenderFrameHost* frame) {
  if (!frame) {
    return std::string();
  }
  const content::GlobalRenderFrameHostId id = frame->GetGlobalId();
  return base::StrCat({base::NumberToString(id.child_id.value()), ":",
                       base::NumberToString(id.frame_routing_id)});
}

// One admitted action. Long enough for the selection debounce and one
// geometry sample, short enough that a later DOM or script change is a
// different event.
constexpr base::TimeDelta kActionCredit = base::Milliseconds(1500);
constexpr base::TimeDelta kSelectionSettle = base::Milliseconds(450);
constexpr base::TimeDelta kVisibleExcerptDeadline = base::Milliseconds(150);
constexpr base::TimeDelta kVideoCaptionDeadline = base::Milliseconds(150);

// Process attribution is not user intent. DevTools forwards input as
// kBrowser and sets kFromDebugger. Magican synthesis, cursor-relative
// motion, and touch compatibility events are not a person's action either.
constexpr int kSyntheticModifiers = blink::WebInputEvent::kFromDebugger |
                                    blink::WebInputEvent::kFromMagican |
                                    blink::WebInputEvent::kRelativeMotionEvent |
                                    blink::WebInputEvent::kIsCompatibilityEventForTouch;

// Windows virtual keys. Admission does not depend on which keyboard_codes
// header the platform flag selects.
constexpr int kKeySpace = 0x20;
constexpr int kKeyPageUp = 0x21;
constexpr int kKeyPageDown = 0x22;
constexpr int kKeyEnd = 0x23;
constexpr int kKeyHome = 0x24;
constexpr int kKeyLeft = 0x25;
constexpr int kKeyUp = 0x26;
constexpr int kKeyRight = 0x27;
constexpr int kKeyDown = 0x28;
constexpr int kKeyA = 0x41;

bool SyntheticInput(const blink::WebInputEvent& event) {
  return (event.GetModifiers() & kSyntheticModifiers) != 0;
}

// Pointer, wheel, and touch hit-testing happens in the renderer. When any
// other frame shares this widget, the browser cannot name the target.
bool PrimaryIsSoleFrame(content::WebContents* contents) {
  content::RenderFrameHost* primary =
      contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (!primary) {
    return false;
  }
  const auto* widget = primary->GetRenderWidgetHost();
  if (!widget) {
    return false;
  }
  bool sole = true;
  primary->ForEachRenderFrameHostWithAction(
      [&](content::RenderFrameHost* host) {
        if (host != primary && host->GetRenderWidgetHost() == widget) {
          sole = false;
          return content::RenderFrameHost::FrameIterationAction::kStop;
        }
        return content::RenderFrameHost::FrameIterationAction::kContinue;
      });
  return sole;
}

bool IsSelectKey(const blink::WebKeyboardEvent& key) {
  const int mods = key.GetModifiers() & blink::WebInputEvent::kKeyModifiers;
  const int code = key.windows_key_code;
  if (mods == blink::WebInputEvent::kControlKey ||
      mods == blink::WebInputEvent::kMetaKey) {
    return code == kKeyA;
  }
  if (mods != blink::WebInputEvent::kShiftKey) {
    return false;
  }
  return code == kKeyLeft || code == kKeyRight || code == kKeyUp ||
         code == kKeyDown || code == kKeyHome || code == kKeyEnd ||
         code == kKeyPageUp || code == kKeyPageDown;
}

bool IsScrollKey(const blink::WebKeyboardEvent& key) {
  if ((key.GetModifiers() & blink::WebInputEvent::kKeyModifiers) != 0) {
    return false;
  }
  const int code = key.windows_key_code;
  return code == kKeySpace || code == kKeyPageUp || code == kKeyPageDown ||
         code == kKeyHome || code == kKeyEnd || code == kKeyUp ||
         code == kKeyDown;
}

bool SocketIsPublic(const net::IPEndPoint& endpoint) {
  const net::IPAddress& address = endpoint.address();
  return address.IsValid() && IsPublicRoutableAddress(address);
}

// The socket peer can be the proxy. A direct public commit is a valid
// zero-proxy chain plus a public peer, and it is not an error or cache
// restore. An invalid chain is not direct.
bool DirectPublicCommit(content::NavigationHandle* handle) {
  if (!handle || handle->IsErrorPage() ||
      handle->IsServedFromBackForwardCache()) {
    return false;
  }
  const net::ProxyChain chain = handle->GetProxyChain();
  if (!chain.IsValid() || !chain.is_direct()) {
    return false;
  }
  return SocketIsPublic(handle->GetSocketAddress());
}

// Reading text is not a focused control. A paragraph selection reports no
// text-input type (nullopt), not TEXT_INPUT_TYPE_NONE. A focused editable
// is refused before that type arrives. Any reported type other than NONE,
// including password (2), is refused.
bool SelectionAllowed(content::RenderFrameHost* frame) {
  if (!frame ||
      frame->GetFocusedEditableLevel() != content::EditableLevel::kNotEditable ||
      frame->IsFocusedElementPasswordLike()) {
    return false;
  }
  const std::optional<ui::TextInputType> type =
      frame->GetFocusedElementTextInputType();
  return !type.has_value() || *type == ui::TEXT_INPUT_TYPE_NONE;
}

PageFacts FactsFor(content::WebContents* contents,
                   Profile* profile,
                   bool network_public) {
  PageFacts facts;
  if (!contents || !profile) {
    facts.off_the_record = true;
    return facts;
  }
  facts.off_the_record = profile->IsOffTheRecord();
  facts.guest = profile->IsGuestSession();
  facts.automation = IsAutomationProfile(profile);
  facts.no_ai = NoAiTab(contents) || HasNoAiSiteRule(contents);
  // IsInPrimaryMainFrame is non-const. Use the mutable primary frame.
  content::RenderFrameHost* frame = contents->GetPrimaryMainFrame();
  if (!frame) {
    return facts;
  }
  facts.primary = frame->IsInPrimaryMainFrame();
  facts.prerender = contents->IsPrerenderedFrame(frame->GetFrameTreeNodeId());
  facts.error_page = frame->IsErrorDocument();
  facts.url = frame->GetLastCommittedURL();
  facts.opaque_origin = frame->GetLastCommittedOrigin().opaque();
  facts.devtools = facts.url.SchemeIs("devtools") ||
                   facts.url.SchemeIs("chrome-devtools");
  facts.network_public = network_public;
  return facts;
}

}  // namespace

EmTabHelper::EmTabHelper(tabs::TabInterface& tab)
    : content::WebContentsObserver(tab.GetContents()),
      tab_(&tab),
      profile_(Profile::FromBrowserContext(
          tab.GetContents()->GetBrowserContext())) {
  discard_subscription_ = tab.RegisterWillDiscardContents(base::BindRepeating(
      &EmTabHelper::WillDiscardContents, base::Unretained(this)));
  activated_subscription_ = tab.RegisterDidActivate(base::BindRepeating(
      &EmTabHelper::OnTabActivated, base::Unretained(this)));
  deactivated_subscription_ = tab.RegisterWillDeactivate(base::BindRepeating(
      &EmTabHelper::OnTabDeactivated, base::Unretained(this)));
  detach_subscription_ = tab.RegisterWillDetach(base::BindRepeating(
      &EmTabHelper::OnWillDetach, base::Unretained(this)));
  insert_subscription_ = tab.RegisterDidInsert(base::BindRepeating(
      &EmTabHelper::OnDidInsert, base::Unretained(this)));
  no_ai_subscription_ = ObserveNoAiTabChanges(base::BindRepeating(
      &EmTabHelper::OnNoAiTabChanged, base::Unretained(this)));
  BindWindow();
  tick_.Start(FROM_HERE, base::Seconds(1), this, &EmTabHelper::OnTick);
  Recheck();
}

EmTabHelper::~EmTabHelper() {
  StopTabAudioCapture();
  capture_subscription_ = {};
  Unwatch();
  Revoke("tab_closed");
}

void EmTabHelper::WillDiscardContents(tabs::TabInterface* tab,
                                      content::WebContents* old_contents,
                                      content::WebContents* new_contents) {
  (void)tab;
  (void)old_contents;
  StopTabAudioCaptureForLifecycle();
  // The replacement document's commit was not observed here.
  ClearNetworkEvidence();
  Revoke("discarded");
  Observe(new_contents);
  Recheck();
}

void EmTabHelper::OnNoAiTabChanged(
    base::WeakPtr<content::WebContents> contents) {
  if (contents && contents.get() == web_contents()) {
    RetireSelection();
    Recheck();
  }
}

void EmTabHelper::OnTabActivated(tabs::TabInterface* tab) {
  (void)tab;
  Recheck();
}

void EmTabHelper::OnTabDeactivated(tabs::TabInterface* tab) {
  (void)tab;
  RetireForeground();
}

void EmTabHelper::OnWillDetach(tabs::TabInterface* tab,
                               tabs::TabInterface::DetachReason reason) {
  (void)tab;
  (void)reason;
  StopTabAudioCaptureForLifecycle();
  RetireForeground();
  window_active_subscription_ = {};
  window_inactive_subscription_ = {};
}

void EmTabHelper::OnDidInsert(tabs::TabInterface* tab) {
  (void)tab;
  BindWindow();
  Recheck();
}

void EmTabHelper::OnWindowActive(BrowserWindowInterface* window) {
  (void)window;
  Recheck();
}

void EmTabHelper::OnWindowInactive(BrowserWindowInterface* window) {
  (void)window;
  RetireForeground();
}

void EmTabHelper::BindWindow() {
  window_active_subscription_ = {};
  window_inactive_subscription_ = {};
  if (!tab_) {
    return;
  }
  BrowserWindowInterface* window = tab_->GetBrowserWindowInterface();
  if (!window) {
    return;
  }
  window_active_subscription_ = window->RegisterDidBecomeActive(
      base::BindRepeating(&EmTabHelper::OnWindowActive, base::Unretained(this)));
  window_inactive_subscription_ = window->RegisterDidBecomeInactive(
      base::BindRepeating(&EmTabHelper::OnWindowInactive,
                          base::Unretained(this)));
}

void EmTabHelper::RetireForeground() {
  RetireSelection();
  selection_timer_.Stop();
  ++selection_epoch_;
  Wipe(&pending_selection_);
  if (service_ && has_identity_) {
    service_->DropQueued(tab_id_);
  }
  Disarm();
  ResetDetectors();
}

bool EmTabHelper::UpdateCaptureService() {
  const auto* window = tab_ ? tab_->GetBrowserWindowInterface() : nullptr;
  if (window && service_ && service_->OwnsWindow(*window)) {
    return false;
  }

  scoped_refptr<EmProfileService> workspace_service;
  EmProfileService* next = nullptr;
  if (PersonalCaptureWindow(window)) {
    next = EmProfileService::Get(profile_);
#if BUILDFLAG(IS_MAC)
  } else if (window) {
    workspace_service = EmProfileService::GetForWorkspace(profile_, *window);
    next = workspace_service.get();
#endif
  }
  if (next == service_.get()) {
    return false;
  }

  // Retire queued and rendered state with the old broker before dropping the
  // last reference to it. The new broker starts without a page identity.
  capture_subscription_ = {};
  RetireForeground();
  if (has_identity_) {
    Revoke("scope_change");
  }
  service_ = next;
  workspace_service_ = std::move(workspace_service);
  if (service_) {
    auto update = base::BindRepeating(
        [](base::WeakPtr<EmTabHelper> helper) {
          if (helper) {
            helper->Recheck();
          }
          if (helper) {
            helper->listening_observers_.Notify();
          }
        },
        weak_factory_.GetWeakPtr());
    // A settings update can withdraw a workspace grant. Release its broker
    // after the notification returns, so the publisher remains alive.
    if (workspace_service_) {
      update = base::BindPostTaskToCurrentDefault(std::move(update));
    }
    capture_subscription_ = service_->AddListener(std::move(update));
  }
  return true;
}

void EmTabHelper::Recheck() {
  WatchFrame();
  UpdateCaptureService();
  if (IsListeningPaused() || IsListeningStopped()) {
    if (!service_ || !service_->CaptureEnabled() ||
        ExcludePage(FactsFor(web_contents(), profile_,
                             NetworkEvidenceCurrent()),
                    service_->CurrentDenylist()) != Exclusion::kNone) {
      StopTabAudioCaptureForLifecycle();
    }
    Disarm();
    return;
  }
  if (!service_ || !service_->CaptureEnabled()) {
    // Off, in flight, and auth loss drop the queue in the service. Keep the
    // tab id so a settings re-read does not mint a new document. A missing
    // service has nothing left to pin. A settings read in flight, and a
    // stream that is still connecting, are not definite off: dwell stays.
    StopTabAudioCaptureForLifecycle();
    Disarm();
    if (!service_) {
      ClearIdentity();
    } else if (!service_->SettingsReadInFlight() &&
               !service_->StreamConnecting()) {
      ResetDetectors();
    }
    return;
  }
  const bool network_public = NetworkEvidenceCurrent();
  const Exclusion exclusion = ExcludePage(
      FactsFor(web_contents(), profile_, network_public),
      service_->CurrentDenylist(),
      /*allow_correspondence_selection=*/PersonalCaptureWindow(
          tab_ ? tab_->GetBrowserWindowInterface() : nullptr));
  if (exclusion != Exclusion::kNone) {
    StopTabAudioCaptureForLifecycle();
    if (has_identity_) {
      Revoke("excluded");
    } else {
      Disarm();
    }
    return;
  }
  content::WebContents* contents = web_contents();
  content::RenderFrameHost* frame =
      contents ? contents->GetPrimaryMainFrame() : nullptr;
  const bool visible =
      contents && contents->GetVisibility() == content::Visibility::VISIBLE;
  const bool live = frame && frame->IsRenderFrameLive() &&
                    frame->IsInPrimaryMainFrame() && !frame->IsErrorDocument();
  if (!visible || !live || !InActivePane()) {
    // Hidden pauses and keeps the document id. It also drops anything not
    // yet accepted, including an upload that already left the queue. Leaving
    // the activated pane or the active window drops unsent bodies too.
    if (!InActivePane()) {
      RetireForeground();
    } else {
      if (!visible) {
        RetireFinishSample();
        if (service_ && has_identity_) {
          service_->DropQueued(tab_id_);
        }
      }
      Disarm();
    }
    return;
  }
  if (!has_identity_) {
    tab_id_ = NewOpaqueId("tab");
    generation_ = 0;
    has_identity_ = true;
    ResetDetectors();
  }
  document_key_ = DocumentKey(frame);
  if (document_key_.empty()) {
    Disarm();
    return;
  }
  PublishPage();
  Arm();
}

void EmTabHelper::OnTick() {
  // Restored windows can acquire their grant after the tab is attached.
  if (UpdateCaptureService()) {
    Recheck();
  }
  const base::TimeTicks now = base::TimeTicks::Now();
  const bool recent_input =
      !last_input_.is_null() && now - last_input_ <= kRecentInput;
  const bool count = AcceptingReports() && recent_input;
  // Both ends of the gap must be admitted, and Disarm or a hide must not
  // have broken the clock in between.
  const base::TimeDelta elapsed = dwell_clock_.Advance(count, now);
  if (!count) {
    return;
  }
  const std::optional<std::string> url = CurrentSanitized();
  if (url) {
    CommitDwell(now, elapsed, *url);
  }
  CommitFinish(now);
}

void EmTabHelper::CommitDwell(base::TimeTicks now,
                              base::TimeDelta elapsed,
                              std::string_view url) {
  if (!dwell_.Tick(true, true, elapsed, url, now, /*commit=*/false)) {
    return;
  }
  if (!service_) {
    return;
  }
  const uint64_t flight = service_->TryReserveAmbient(now);
  if (flight == 0) {
    return;
  }
  if (!dwell_.Tick(true, true, base::TimeDelta(), url, now, /*commit=*/true)) {
    service_->ReleaseAmbient(flight);
    return;
  }
  SendAmbient(MomentKind::kDwell,
              static_cast<int>(kDwellThreshold.InMilliseconds()), flight);
}

void EmTabHelper::CommitFinish(base::TimeTicks now) {
  if (!have_sample_) {
    return;
  }
  if (finish_.Consider(last_sample_, now, /*commit=*/false) !=
      FinishSignal::kFire) {
    return;
  }
  if (!service_) {
    return;
  }
  const uint64_t flight = service_->TryReserveAmbient(now);
  if (flight == 0) {
    return;
  }
  if (finish_.Consider(last_sample_, now, /*commit=*/true) !=
      FinishSignal::kFire) {
    service_->ReleaseAmbient(flight);
    return;
  }
  SendAmbient(MomentKind::kArticleDone, 0, flight);
}

void EmTabHelper::VideoPlaybackEnded(const content::MediaPlayerId& id,
                                     base::TimeDelta ended_at) {
  if (video_ended_sent_ || last_input_.is_null() || !AcceptingReports() ||
      ended_at < base::Milliseconds(1) ||
      ended_at > base::Milliseconds(kMaxVideoPositionMs)) {
    return;
  }
  auto* frame = web_contents()->GetPrimaryMainFrame();
  if (!frame || frame->GetGlobalId() != id.frame_routing_id ||
      frame != committed_document_.AsRenderFrameHostIfValid()) {
    return;
  }
  const uint64_t flight = service_->TryReserveAmbient(base::TimeTicks::Now());
  if (!flight) {
    return;
  }
  video_ended_sent_ = true;
  SendAmbient(MomentKind::kVideoEnded, 0, flight, &id, ended_at);
}

void EmTabHelper::Arm() {
  content::RenderFrameHost* frame =
      web_contents() ? web_contents()->GetPrimaryMainFrame() : nullptr;
  if (!frame || !frame->IsRenderFrameLive()) {
    return;
  }
  if (armed_ && agent_.is_bound() && receiver_.is_bound()) {
    return;
  }
  if (!agent_.is_bound()) {
    frame->GetRemoteAssociatedInterfaces()->GetInterface(&agent_);
    agent_.set_disconnect_handler(base::BindOnce(
        &EmTabHelper::OnAgentDisconnected, weak_factory_.GetWeakPtr()));
  }
  receiver_.reset();
  const auto facts = FactsFor(web_contents(), profile_, NetworkEvidenceCurrent());
  const bool reading_enabled =
      ExcludePage(facts, service_->CurrentDenylist()) == Exclusion::kNone;
  agent_->Arm(receiver_.BindNewEndpointAndPassRemote(), reading_enabled);
  if (!std::exchange(armed_, true)) {
    listening_observers_.Notify();
  }
}

void EmTabHelper::OnAgentDisconnected() {
  CancelVisibleExcerpt();
  CancelVideoCaption();
  const bool was_listening = std::exchange(armed_, false);
  CloseSelectCredit();
  CloseScrollCredit();
  receiver_.reset();
  agent_.reset();
  if (was_listening) {
    listening_observers_.Notify();
  }
}

void EmTabHelper::Disarm() {
  CancelVisibleExcerpt();
  // Capture off, a hide, or leaving the pane lands here. The gap until the
  // next admitted tick does not count.
  dwell_clock_.Break();
  CancelVideoCaption();
  const bool was_listening = std::exchange(armed_, false);
  CloseSelectCredit();
  CloseScrollCredit();
  receiver_.reset();
  if (agent_.is_bound()) {
    // Drop the handler first so resetting the pipe does not re-enter.
    agent_.set_disconnect_handler(base::DoNothing());
    agent_->Disarm();
    agent_.reset();
  }
  if (was_listening) {
    listening_observers_.Notify();
  }
}

void EmTabHelper::ClearIdentity() {
  if (service_ && !tab_id_.empty()) {
    service_->ForgetPage(tab_id_);
  }
  has_identity_ = false;
  tab_id_.clear();
  document_key_.clear();
  generation_ = 0;
  ResetDetectors();
}

void EmTabHelper::ResetDetectors() {
  dwell_.Reset();
  finish_.Reset();
  have_sample_ = false;
  video_ended_sent_ = false;
  last_sample_ = FinishSample();
  dwell_clock_.Break();
  Wipe(&last_digest_);
  last_select_ = base::TimeTicks();
  CancelInputAttribution();
}

void EmTabHelper::CancelInputAttribution() {
  input_frame_ = content::GlobalRenderFrameHostId();
  last_input_ = base::TimeTicks();
  gesture_since_nav_ = false;
  CloseSelectCredit();
  CloseScrollCredit();
}

void EmTabHelper::BindSelectCredit(content::RenderFrameHost* frame) {
  DCHECK(frame);
  select_credit_open_ = true;
  select_credit_frame_ = frame->GetGlobalId();
  select_credit_document_ = frame->GetWeakDocumentPtr();
}

void EmTabHelper::StartSelectCredit() {
  selecting_with_mouse_ = false;
  select_credit_until_ = base::TimeTicks::Now() + kActionCredit;
  if (!pending_selection_.empty()) {
    AnnounceSelection();
    ScheduleSelection();
  }
}

void EmTabHelper::ScheduleSelection() {
  const uint64_t epoch = ++selection_epoch_;
  selection_timer_.Start(
      FROM_HERE, kSelectionSettle,
      base::BindOnce(&EmTabHelper::MaybeSendSelection, weak_factory_.GetWeakPtr(),
                     epoch));
}

void EmTabHelper::CloseSelectCredit() {
  selection_timer_.Stop();
  ++selection_epoch_;
  Wipe(&pending_selection_);
  pending_selection_frame_ = content::GlobalRenderFrameHostId();
  select_credit_open_ = false;
  selecting_with_mouse_ = false;
  select_change_credited_ = false;
  select_credit_until_ = base::TimeTicks();
  select_credit_frame_ = content::GlobalRenderFrameHostId();
  select_credit_document_ = content::WeakDocumentPtr();
}

bool EmTabHelper::CanShowSelectionControls(content::RenderFrameHost* frame) const {
  auto* contents = web_contents();
  return service_ && contents && InActivePane() && frame &&
         frame == contents->GetPrimaryMainFrame() && frame->IsRenderFrameLive() &&
         !frame->IsErrorDocument() &&
         contents->GetVisibility() == content::Visibility::VISIBLE &&
         frame->GetLastCommittedURL().SchemeIsHTTPOrHTTPS() &&
         !NoAiTab(contents) && !HasNoAiSiteRule(contents) &&
         SelectionAllowed(frame);
}

void EmTabHelper::AnnounceSelection() {
  auto* frame = select_credit_document_.AsRenderFrameHostIfValid();
  if (!CanShowSelectionControls(frame) || !SelectCreditLive(frame) ||
      pending_selection_.empty() || !presented_selection_id_.empty()) {
    return;
  }
  presented_selection_document_ = select_credit_document_;
  presented_selection_id_ = NewOpaqueId("m");
  service_->NotifyLocalSelection(presented_selection_document_,
                                 presented_selection_id_,
                                 SelectionStage::kSelected);
}

void EmTabHelper::RetireSelection() {
  if (std::exchange(private_selection_sent_, false) && service_ && has_identity_) {
    service_->DropTab(tab_id_, generation_, "excluded");
    ++generation_;
    PublishPage();
  }
  if (!presented_selection_id_.empty() && service_) {
    service_->NotifyLocalSelection(presented_selection_document_,
                                   std::exchange(presented_selection_id_, {}),
                                   SelectionStage::kRetired);
  }
  presented_selection_document_ = content::WeakDocumentPtr();
}

void EmTabHelper::OpenScrollCredit(content::RenderFrameHost* frame) {
  if (!frame) {
    CloseScrollCredit();
    return;
  }
  scroll_credit_open_ = true;
  scroll_credit_until_ = base::TimeTicks::Now() + kActionCredit;
  scroll_credit_document_ = frame->GetWeakDocumentPtr();
  if (have_sample_) {
    scroll_credit_has_baseline_ = true;
    scroll_credit_baseline_y_ = last_sample_.scroll_y;
  } else {
    scroll_credit_has_baseline_ = false;
    scroll_credit_baseline_y_ = 0;
  }
}

void EmTabHelper::CloseScrollCredit() {
  scroll_credit_open_ = false;
  scroll_credit_has_baseline_ = false;
  scroll_credit_baseline_y_ = 0;
  scroll_credit_until_ = base::TimeTicks();
  scroll_credit_document_ = content::WeakDocumentPtr();
}

void EmTabHelper::ClearNetworkEvidence() {
  excerpt_document_verified_ = false;
  committed_public_network_ = false;
  caption_document_verified_ = false;
  committed_document_ = content::WeakDocumentPtr();
}

void EmTabHelper::ExpireNetworkEvidence() {
  if (NetworkEvidenceCurrent()) {
    return;
  }
  ClearNetworkEvidence();
}

bool EmTabHelper::NetworkEvidenceCurrent() const {
  if (!committed_public_network_) {
    return false;
  }
  content::WebContents* contents = web_contents();
  content::RenderFrameHost* frame =
      contents ? contents->GetPrimaryMainFrame() : nullptr;
  content::RenderFrameHost* committed =
      committed_document_.AsRenderFrameHostIfValid();
  return frame && committed == frame && frame->IsInPrimaryMainFrame();
}

void EmTabHelper::RetireFinishSample() {
  finish_.Reset();
  have_sample_ = false;
  last_sample_ = FinishSample();
  CloseScrollCredit();
  CloseSelectCredit();
}

void EmTabHelper::Revoke(const char* reason) {
  RetireSelection();
  if (has_identity_ && service_) {
    service_->DropTab(tab_id_, generation_, reason);
  }
  Disarm();
  ClearIdentity();
}

bool EmTabHelper::IsListening() const {
  return AcceptingReports(/*allow_correspondence_selection=*/true) ||
         (tab_audio_ && tab_audio_->IsActive());
}

EmProfileService* EmTabHelper::capture_service() const {
  const auto* window = tab_ ? tab_->GetBrowserWindowInterface() : nullptr;
  return window && service_ && service_->OwnsWindow(*window)
             ? service_.get()
             : nullptr;
}

bool EmTabHelper::CanStartTabAudioCapture() const {
  content::WebContents* contents = web_contents();
  auto* owner = capture_service();
  return contents && !contents->GetController().GetPendingEntry() && owner &&
         !IsTabAudioCapturing() &&
         base::FeatureList::IsEnabled(chrome::features::kMagicanEverydayMagic) &&
         everyday_magic::IsEnabled(profile_) && service_ &&
         service_->CaptureEnabled() &&
         ExcludePage(FactsFor(contents, profile_, NetworkEvidenceCurrent()),
                     service_->CurrentDenylist()) == Exclusion::kNone;
}

bool EmTabHelper::StartTabAudioCapture() {
  if (!CanStartTabAudioCapture()) {
    return false;
  }
  content::WebContents* contents = web_contents();
  auto* owner = capture_service();
  auto session = TabAudioCaptureSession::Create();
  base::WeakPtr<EmTabHelper> weak_self = weak_factory_.GetWeakPtr();
  if (!session->Start(
          contents, owner,
          base::BindRepeating(
              [](base::WeakPtr<EmTabHelper> self,
                 TabAudioCaptureSession::State) {
                if (self) {
                  self->listening_observers_.Notify();
                }
              },
              weak_self))) {
    return false;
  }
  paused_document_ = {};
  stopped_document_ = {};
  tab_audio_id_ = base::UnguessableToken::Create();
  tab_audio_ = std::move(session);
  listening_observers_.Notify();
  return true;
}

void EmTabHelper::StopTabAudioCapture() {
  if (!tab_audio_) {
    return;
  }
  tab_audio_->Stop();
  tab_audio_.reset();
  tab_audio_id_ = {};
  listening_observers_.Notify();
}

void EmTabHelper::StopTabAudioCaptureForLifecycle() {
  if (!tab_audio_) {
    return;
  }
  tab_audio_->Stop();
  tab_audio_.reset();
  tab_audio_id_ = {};
}

bool EmTabHelper::IsTabAudioCapturing() const {
  return tab_audio_ && tab_audio_->IsActive();
}

std::optional<std::pair<std::string, std::string>>
EmTabHelper::ActiveTabAudioMeeting() const {
  return tab_audio_ ? tab_audio_->ActiveMeeting() : std::nullopt;
}

bool EmTabHelper::CanControlBackgroundTabAudio() const {
  auto* contents = web_contents();
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  return IsControllableBackgroundCapture(
      IsTabAudioCapturing(),
      frame != nullptr);
}

bool EmTabHelper::IsTabAudioRecording() const {
  return CaptureSnapshot(/*active_tab=*/true).audio_recording();
}

bool EmTabHelper::ControlTabAudio(
    TabAudioControl action,
    const content::WeakDocumentPtr& expected_document,
    const base::UnguessableToken& expected_session) {
  auto* contents = web_contents();
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  auto* owner = capture_service();
  if (!owner || !IsTabAudioCapturing() || !frame ||
      expected_session.is_empty() || expected_session != tab_audio_id_ ||
      expected_document.AsRenderFrameHostIfValid() != frame) {
    return false;
  }

  // The session notifies listeners synchronously. Retain it across those
  // callbacks in case the helper drops its copy.
  auto audio = tab_audio_;
  switch (action) {
    case TabAudioControl::kPause:
      audio->Pause();
      break;
    case TabAudioControl::kResume:
      if (!owner->CaptureEnabled() ||
          contents->GetController().GetPendingEntry() ||
          ExcludePage(FactsFor(contents, profile_, NetworkEvidenceCurrent()),
                      owner->CurrentDenylist()) != Exclusion::kNone) {
        return false;
      }
      audio->Resume();
      break;
    case TabAudioControl::kStop:
      StopTabAudioCapture();
      break;
  }
  return true;
}

void EmTabHelper::PauseListening() {
  if (!IsListening()) {
    return;
  }
  if (tab_audio_) {
    tab_audio_->Pause();
  }
  if (auto* frame = web_contents() ? web_contents()->GetPrimaryMainFrame()
                                   : nullptr) {
    paused_document_ = frame->GetWeakDocumentPtr();
  }
  RetireForeground();
  listening_observers_.Notify();
}

void EmTabHelper::ResumeListening() {
  if (!InActivePane() || !IsListeningPaused()) {
    return;
  }
  if (tab_audio_ && tab_audio_->IsPaused()) {
    if (!service_ || !service_->CaptureEnabled() ||
        ExcludePage(FactsFor(web_contents(), profile_,
                             NetworkEvidenceCurrent()),
                    service_->CurrentDenylist()) != Exclusion::kNone) {
      StopTabAudioCapture();
    } else {
      tab_audio_->Resume();
    }
  }
  if (service_ && service_->CaptureEnabled()) {
    paused_document_ = {};
    Recheck();
  }
  listening_observers_.Notify();
}

void EmTabHelper::StopListening() {
  if (!InActivePane() || (!IsListening() && !IsListeningPaused())) {
    return;
  }
  StopTabAudioCapture();
  if (auto* frame = web_contents() ? web_contents()->GetPrimaryMainFrame()
                                   : nullptr) {
    stopped_document_ = frame->GetWeakDocumentPtr();
  }
  paused_document_ = {};
  RetireForeground();
  // The user excluded this document. Reject delayed results and drop work
  // for this document without disabling capture on other tabs.
  Revoke("excluded");
  listening_observers_.Notify();
}

TabCaptureSnapshot EmTabHelper::CaptureSnapshot(bool active_tab) const {
  if (!capture_service()) {
    return {};
  }
  if (IsTabAudioCapturing()) {
    return {DeriveTabCaptureState(!tab_audio_->IsPaused(),
                                  tab_audio_->IsPaused(), active_tab),
            tab_audio_id_};
  }
  return {DeriveTabCaptureState(
              AcceptingReports(/*allow_correspondence_selection=*/true),
              IsListeningPaused(), active_tab),
          {}};
}

bool EmTabHelper::IsListeningPaused() const {
  auto* paused = paused_document_.AsRenderFrameHostIfValid();
  const bool document_paused =
      paused && web_contents() &&
      paused == web_contents()->GetPrimaryMainFrame();
  return document_paused || (tab_audio_ && tab_audio_->IsPaused());
}

bool EmTabHelper::IsListeningStopped() const {
  auto* stopped = stopped_document_.AsRenderFrameHostIfValid();
  return stopped && web_contents() &&
         stopped == web_contents()->GetPrimaryMainFrame();
}

base::CallbackListSubscription EmTabHelper::ObserveListening(
    base::RepeatingClosure cb) {
  return listening_observers_.Add(std::move(cb));
}

bool EmTabHelper::AcceptingReports(bool allow_correspondence_selection) const {
  if (IsListeningPaused() || IsListeningStopped() || !armed_ ||
      !has_identity_ || !service_ ||
      !service_->CaptureEnabled() || !InActivePane()) {
    return false;
  }
  content::WebContents* contents = web_contents();
  if (!contents || contents->GetVisibility() != content::Visibility::VISIBLE ||
      contents->GetController().GetPendingEntry()) {
    return false;
  }
  content::RenderFrameHost* frame = contents->GetPrimaryMainFrame();
  if (!frame || !frame->IsRenderFrameLive() || !frame->IsInPrimaryMainFrame()) {
    return false;
  }
  return ExcludePage(FactsFor(contents, profile_, NetworkEvidenceCurrent()),
                     service_->CurrentDenylist(),
                     allow_correspondence_selection &&
                         PersonalCaptureWindow(tab_->GetBrowserWindowInterface())) ==
         Exclusion::kNone;
}

std::optional<std::string> EmTabHelper::CurrentSanitized() const {
  const content::RenderFrameHost* frame =
      web_contents() ? web_contents()->GetPrimaryMainFrame() : nullptr;
  if (!frame || !service_) {
    return std::nullopt;
  }
  if (ExcludePage(FactsFor(web_contents(), profile_, NetworkEvidenceCurrent()),
                  service_->CurrentDenylist()) != Exclusion::kNone) {
    return std::nullopt;
  }
  const std::optional<GURL> sanitized = SanitizePageUrl(frame->GetLastCommittedURL());
  if (!sanitized) {
    return std::nullopt;
  }
  return sanitized->spec();
}

std::string EmTabHelper::PageTitle() const {
  if (!web_contents()) {
    return std::string();
  }
  std::string utf8 = base::UTF16ToUTF8(web_contents()->GetTitle());
  std::optional<std::string> cleaned = CleanClip(utf8, kMaxTitleScalars);
  Wipe(&utf8);
  if (!cleaned) {
    return std::string();
  }
  return std::move(*cleaned);
}

bool EmTabHelper::Send(MomentDraft draft,
                       uint64_t flight,
                       std::string selection_sha256) {
  const bool ambient = !IsSelectionMoment(draft.kind);
  std::optional<std::string> json = BuildMomentJson(draft);
  const std::string tab_id = draft.tab_id;
  const int generation = draft.generation;
  const std::string moment_id = draft.moment_id;
  DCHECK_EQ(draft.kind == MomentKind::kSelect, !selection_sha256.empty());
  Wipe(&draft.selection);
  Wipe(&draft.excerpt);
  Wipe(&draft.title);
  Wipe(&draft.url);
  if (!json || !service_) {
    if (json) {
      Wipe(&*json);
    }
    return false;
  }
  if (document_key_.empty() || !NetworkEvidenceCurrent()) {
    Wipe(&*json);
    return false;
  }
  return service_->Enqueue(tab_id, generation, document_key_,
                           committed_document_, moment_id, ambient, flight,
                           std::move(*json), std::move(selection_sha256),
                           IsCorrespondenceOpenMoment(draft.kind));
}

void EmTabHelper::SendAmbient(MomentKind kind,
                              int dwell_ms,
                              uint64_t flight,
                              const content::MediaPlayerId* ended_player,
                              base::TimeDelta ended_at) {
  // A refused send releases the flight without rearming the detector.
  if (!service_ || !service_->AmbientFlightOpen(flight)) {
    return;
  }
  if (!has_identity_ || !AcceptingReports()) {
    service_->ReleaseAmbient(flight);
    return;
  }
  std::optional<std::string> url = CurrentSanitized();
  if (!url) {
    service_->ReleaseAmbient(flight);
    Recheck();
    return;
  }
  MomentDraft draft;
  draft.kind = kind;
  draft.moment_id = NewOpaqueId("m");
  draft.tab_id = tab_id_;
  draft.generation = generation_;
  draft.url = std::move(*url);
  draft.title = PageTitle();
  draft.dwell_ms = dwell_ms;
  if (ended_player) {
    RequestVideoCaption(std::move(draft), flight, *ended_player, ended_at);
    return;
  }
  auto* contents = web_contents();
  if (!excerpt_document_verified_ || excerpt_flight_ || !agent_.is_bound() ||
      contents->IsLoading() || contents->GetController().GetPendingEntry()) {
    FinishAmbient(std::move(draft), flight);
    return;
  }
  auto* window = tab_ ? tab_->GetBrowserWindowInterface() : nullptr;
  if (!window) {
    FinishAmbient(std::move(draft), flight);
    return;
  }
  excerpt_flight_.emplace(flight, committed_document_, std::move(draft),
                          base::RepeatingCallback<bool()>());
  const uint64_t epoch = ++excerpt_epoch_;
  excerpt_deadline_.Start(
      FROM_HERE, kVisibleExcerptDeadline,
      base::BindOnce(&EmTabHelper::OnVisibleExcerpt,
                     weak_factory_.GetWeakPtr(), epoch, std::string()));
  window->RequestVisiblePageCoverageCheck(
      *contents, base::BindOnce(&EmTabHelper::OnNativeExcerptCoverage,
                                weak_factory_.GetWeakPtr(), epoch));
}

void EmTabHelper::OnNativeExcerptCoverage(
    uint64_t epoch,
    base::RepeatingCallback<bool()> coverage) {
  if (!excerpt_flight_ || excerpt_epoch_ != epoch) {
    return;
  }
  auto* contents = web_contents();
  if (!coverage || !agent_.is_bound() || !contents || !AcceptingReports() ||
      !excerpt_document_verified_ || contents->IsLoading() ||
      contents->GetController().GetPendingEntry() ||
      excerpt_flight_->document.AsRenderFrameHostIfValid() !=
          contents->GetPrimaryMainFrame()) {
    OnVisibleExcerpt(epoch, {});
    return;
  }
  excerpt_flight_->native_coverage = std::move(coverage);
  agent_->ReadVisibleExcerpt(base::BindOnce(
      &EmTabHelper::OnVisibleExcerpt, weak_factory_.GetWeakPtr(), epoch));
}

void EmTabHelper::OnVisibleExcerpt(uint64_t epoch, std::string excerpt) {
  if (!excerpt_flight_ || excerpt_epoch_ != epoch) {
    Wipe(&excerpt);
    return;
  }
  auto pending = std::exchange(excerpt_flight_, std::nullopt);
  const uint64_t flight = pending->flight;
  excerpt_deadline_.Stop();
  if (agent_.is_bound()) {
    agent_->CancelVisibleExcerpt();
  }
  auto* contents = web_contents();
  if (!service_ || !service_->AmbientFlightOpen(flight) || !contents ||
      pending->document.AsRenderFrameHostIfValid() !=
          contents->GetPrimaryMainFrame() ||
      pending->draft.generation != generation_ ||
      !excerpt_document_verified_ || !AcceptingReports() ||
      contents->GetController().GetPendingEntry()) {
    Wipe(&excerpt);
    if (service_) {
      service_->ReleaseAmbient(flight);
    }
    return;
  }
  if (IsValidVisibleExcerpt(excerpt) && pending->native_coverage &&
      pending->native_coverage.Run()) {
    pending->draft.excerpt = std::move(excerpt);
  } else {
    Wipe(&excerpt);
  }
  FinishAmbient(std::move(pending->draft), flight);
}

void EmTabHelper::CancelVisibleExcerpt() {
  excerpt_deadline_.Stop();
  if (!excerpt_flight_) {
    return;
  }
  if (agent_.is_bound() && agent_.is_connected()) {
    agent_->CancelVisibleExcerpt();
  }
  if (service_) {
    service_->ReleaseAmbient(excerpt_flight_->flight);
  }
  excerpt_flight_.reset();
}

void EmTabHelper::RequestVideoCaption(MomentDraft draft,
                                      uint64_t flight,
                                      const content::MediaPlayerId& player,
                                      base::TimeDelta ended_at) {
  draft.video_position_ms = static_cast<int>(ended_at.InMilliseconds());
  auto* contents = web_contents();
  const GURL& committed_url =
      contents->GetPrimaryMainFrame()->GetLastCommittedURL();
  // Ambient text is Mac-only. The terminal timestamp still works on Linux.
  if (!BUILDFLAG(IS_MAC) || !caption_document_verified_ ||
      pending_video_caption_ || !committed_url.SchemeIs("https") ||
      committed_url.has_query() || committed_url.has_username() ||
      committed_url.has_password() || contents->IsLoading() ||
      contents->GetController().GetPendingEntry()) {
    FinishAmbient(std::move(draft), flight);
    return;
  }
  const uint64_t epoch = ++video_caption_epoch_;
  pending_video_caption_.emplace(flight, committed_document_, std::move(draft));
  video_caption_deadline_.Start(
      FROM_HERE, kVideoCaptionDeadline,
      base::BindOnce(&EmTabHelper::FinishVideoCaption,
                     weak_factory_.GetWeakPtr(), epoch, std::string()));
  contents->ReadPublicVideoCaptions(
      player, ended_at,
      base::BindOnce(
          [](base::WeakPtr<EmTabHelper> helper, uint64_t epoch,
             std::string text) {
            if (helper) {
              helper->FinishVideoCaption(epoch, std::move(text));
            } else {
              Wipe(&text);
            }
          },
          weak_factory_.GetWeakPtr(), epoch));
}

void EmTabHelper::FinishVideoCaption(uint64_t epoch, std::string text) {
  if (!pending_video_caption_ || video_caption_epoch_ != epoch) {
    Wipe(&text);
    return;
  }
  video_caption_deadline_.Stop();
  auto pending = std::exchange(pending_video_caption_, std::nullopt);
  auto* contents = web_contents();
  if (!service_ || !service_->AmbientFlightOpen(pending->flight) ||
      !AcceptingReports() ||
      pending->document.AsRenderFrameHostIfValid() !=
          contents->GetPrimaryMainFrame() ||
      pending->draft.generation != generation_ || !caption_document_verified_ ||
      contents->GetController().GetPendingEntry()) {
    Wipe(&text);
    if (service_) {
      service_->ReleaseAmbient(pending->flight);
    }
    return;
  }
  // In-document URL changes must not attach the caption to an older route.
  const std::optional<std::string> url = CurrentSanitized();
  if (!url || *url != pending->draft.url ||
      contents->GetPrimaryMainFrame()->GetLastCommittedURL().has_query()) {
    Wipe(&text);
    service_->ReleaseAmbient(pending->flight);
    return;
  }
  if (IsValidVisibleExcerpt(text)) {
    pending->draft.excerpt = std::move(text);
  } else {
    Wipe(&text);
  }
  FinishAmbient(std::move(pending->draft), pending->flight);
}

void EmTabHelper::CancelVideoCaption() {
  video_caption_deadline_.Stop();
  if (!pending_video_caption_) {
    return;
  }
  if (service_) {
    service_->ReleaseAmbient(pending_video_caption_->flight);
  }
  pending_video_caption_.reset();
}

void EmTabHelper::FinishAmbient(MomentDraft draft, uint64_t flight) {
  if (!Send(std::move(draft), flight) && service_ &&
      service_->AmbientFlightOpen(flight)) {
    service_->ReleaseAmbient(flight);
  }
}

void EmTabHelper::MaybeSendCorrespondenceOpen() {
  if (!service_ || !service_->CorrespondenceNoticesEnabled() ||
      !AcceptingReports(/*allow_correspondence_selection=*/true)) {
    return;
  }
  const auto& url =
      web_contents()->GetPrimaryMainFrame()->GetLastCommittedURL();
  const auto kind = service_->CurrentDenylist().CorrespondenceFor(url);
  if (!kind) {
    return;
  }
  const uint64_t flight = service_->TryReserveAmbient(base::TimeTicks::Now());
  if (!flight) {
    return;
  }
  MomentDraft draft;
  draft.kind = kind == CorrespondenceKind::kMail ? MomentKind::kEmailOpened
                                                 : MomentKind::kChatOpened;
  draft.moment_id = NewOpaqueId("m");
  draft.tab_id = tab_id_;
  draft.generation = generation_;
  // The opt-in permits the notice. The notice carries no mailbox identifier,
  // conversation URL, title, selection, or page text.
  draft.url = url::Origin::Create(url).GetURL().spec();
  if (!Send(std::move(draft), flight) && service_->AmbientFlightOpen(flight)) {
    service_->ReleaseAmbient(flight);
  }
}

void EmTabHelper::DidFinishNavigation(
    content::NavigationHandle* navigation_handle) {
  if (!navigation_handle->HasCommitted() ||
      !navigation_handle->IsInPrimaryMainFrame()) {
    return;
  }
  RetireSelection();
  if (navigation_handle->IsSameDocument()) {
    excerpt_document_verified_ = false;
    caption_document_verified_ = false;
    // The cross-document commit still describes this document, and only
    // while that document is the primary frame.
    ExpireNetworkEvidence();
    if (has_identity_ && service_) {
      service_->DropTab(tab_id_, generation_, "navigated");
      ++generation_;
    }
    ResetDetectors();
  } else {
    // A proxy peer, a missing chain, an error page, and a back-forward
    // cache restore do not arm. The flag and the document identity are set
    // together.
    StopTabAudioCaptureForLifecycle();
    ClearNetworkEvidence();
    content::RenderFrameHost* committed =
        navigation_handle->GetRenderFrameHost();
    if (committed && DirectPublicCommit(navigation_handle)) {
      committed_document_ = committed->GetWeakDocumentPtr();
      committed_public_network_ =
          committed_document_.AsRenderFrameHostIfValid() == committed;
      const auto* headers = navigation_handle->GetResponseHeaders();
      excerpt_document_verified_ =
          committed_public_network_ && headers &&
          navigation_handle->HasAnonymousDirectNetworkResponse() &&
          IsPublicStaticArticleResponse(navigation_handle->GetURL(), *headers);
      caption_document_verified_ =
          committed_public_network_ && headers &&
          IsPublicCaptionDocumentResponse(
              navigation_handle->GetURL(), *headers,
              navigation_handle->HasAnonymousDirectNetworkResponse());
    }
    if (has_identity_) {
      Revoke("navigated");
    } else {
      ResetDetectors();
    }
  }
  Disarm();
  Recheck();
  // Notice only a new, foreground navigation initiated by the browser or
  // with a real navigation gesture. Enabling the setting on an existing
  // page does not retroactively notice it.
  if (navigation_handle->HasUserGesture() ||
      (!navigation_handle->IsSameDocument() &&
       !navigation_handle->IsRendererInitiated())) {
    MaybeSendCorrespondenceOpen();
  }
}

void EmTabHelper::RenderFrameHostStateChanged(
    content::RenderFrameHost* host,
    content::RenderFrameHost::LifecycleState old_state,
    content::RenderFrameHost::LifecycleState new_state) {
  (void)old_state;
  if (new_state == content::RenderFrameHost::LifecycleState::kInBackForwardCache &&
      host->IsInPrimaryMainFrame()) {
    StopTabAudioCaptureForLifecycle();
    ClearNetworkEvidence();
    Revoke("discarded");
  }
}

void EmTabHelper::PrimaryMainFrameRenderProcessGone(
    base::TerminationStatus status) {
  (void)status;
  StopTabAudioCaptureForLifecycle();
  ClearNetworkEvidence();
  Revoke("discarded");
}

void EmTabHelper::WebContentsDestroyed() {
  StopTabAudioCaptureForLifecycle();
  Revoke("tab_closed");
}

void EmTabHelper::OnVisibilityChanged(content::Visibility visibility) {
  // OCCLUDED and HIDDEN both fail the visible check. The finish sample and
  // both credits die with the occlusion. Dwell stays until definite off.
  if (visibility != content::Visibility::VISIBLE) {
    RetireSelection();
    dwell_clock_.Break();
    RetireFinishSample();
  }
  Recheck();
}

void EmTabHelper::OnInputEvent(const content::RenderWidgetHost& host,
                               const blink::WebInputEvent& event,
                               input::InputEventSource source) {
  if (&host != watched_ || !service_ || !InActivePane() || IsListeningPaused()) {
    return;
  }
  // kBrowser is the process that dispatched the event, not proof a person
  // produced it. kViz and kUnknown never count. Synthetic bits never count.
  if (source != input::InputEventSource::kBrowser || SyntheticInput(event)) {
    return;
  }
  content::WebContents* contents = web_contents();
  content::RenderFrameHost* frame =
      contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (!frame || !frame->IsRenderFrameLive() || !frame->IsInPrimaryMainFrame() ||
      frame->GetRenderWidgetHost() != &host) {
    return;
  }
  const bool capture = service_->CaptureEnabled() && NetworkEvidenceCurrent() &&
      ExcludePage(FactsFor(contents, profile_, /*network_public=*/true),
                  service_->CurrentDenylist()) == Exclusion::kNone;
  const blink::WebInputEvent::Type type = event.GetType();
  if (type == blink::WebInputEvent::Type::kMouseWheel ||
      type == blink::WebInputEvent::Type::kGestureScrollBegin ||
      type == blink::WebInputEvent::Type::kTouchStart) {
    RetireSelection();
    CloseSelectCredit();
  }
  const bool sole = PrimaryIsSoleFrame(contents);
  const content::RenderFrameHost* focused = contents->GetFocusedFrame();
  const bool focused_primary = focused == frame;

  if (type == blink::WebInputEvent::Type::kRawKeyDown) {
    // The keyboard target is the focused frame at dispatch.
    if (!focused_primary) {
      return;
    }
    const auto& key = static_cast<const blink::WebKeyboardEvent&>(event);
    RetireSelection();
    last_input_ = base::TimeTicks::Now();
    input_frame_ = frame->GetGlobalId();
    const bool correspondence = service_->CurrentDenylist()
                                    .CorrespondenceFor(frame->GetLastCommittedURL())
                                    .has_value();
    const bool select_whole_page = key.windows_key_code == kKeyA;
    if (IsSelectKey(key) && CanShowSelectionControls(frame) &&
        !(correspondence && select_whole_page)) {
      CloseScrollCredit();
      CloseSelectCredit();
      BindSelectCredit(frame);
      StartSelectCredit();
      return;
    }
    if (capture && IsScrollKey(key) && SelectionAllowed(frame)) {
      CloseSelectCredit();
      OpenScrollCredit(frame);
      return;
    }
    CloseSelectCredit();
    CloseScrollCredit();
    return;
  }

  // Pointer, wheel, gesture, and touch are a renderer hit-test. Admit them
  // only when this primary frame is the only frame on the widget.
  if (!sole) {
    if (type == blink::WebInputEvent::Type::kMouseDown) {
      VLOG(1) << "EM selection dropped: ambiguous_widget";
    }
    CloseSelectCredit();
    return;
  }
  if (type == blink::WebInputEvent::Type::kMouseDown ||
      type == blink::WebInputEvent::Type::kMouseUp) {
    const auto& mouse = static_cast<const blink::WebMouseEvent&>(event);
    if (type == blink::WebInputEvent::Type::kMouseUp) {
      if (mouse.button == blink::WebMouseEvent::Button::kLeft &&
          selecting_with_mouse_ && SelectCreditMatches(frame) &&
          (!focused || focused_primary) &&
          SelectionAllowed(frame)) {
        last_input_ = base::TimeTicks::Now();
        StartSelectCredit();
      } else if (selecting_with_mouse_) {
        CloseSelectCredit();
      }
      return;
    }
    RetireSelection();
    last_input_ = base::TimeTicks::Now();
    input_frame_ = frame->GetGlobalId();
    CloseScrollCredit();
    CloseSelectCredit();
    if (mouse.button == blink::WebMouseEvent::Button::kLeft &&
        CanShowSelectionControls(frame)) {
      BindSelectCredit(frame);
      selecting_with_mouse_ = true;
    }
    return;
  }
  if (!capture) {
    return;
  }
  if (type == blink::WebInputEvent::Type::kMouseWheel ||
      type == blink::WebInputEvent::Type::kGestureScrollBegin) {
    last_input_ = base::TimeTicks::Now();
    input_frame_ = frame->GetGlobalId();
    OpenScrollCredit(frame);
    return;
  }
  if (type == blink::WebInputEvent::Type::kTouchStart) {
    last_input_ = base::TimeTicks::Now();
    input_frame_ = frame->GetGlobalId();
    CloseScrollCredit();
  }
}

void EmTabHelper::RenderWidgetHostDestroyed(
    content::RenderWidgetHost* widget_host) {
  // The host is notifying observers. Do not remove this observer here.
  if (widget_host == watched_) {
    watched_ = nullptr;
  }
}

void EmTabHelper::WatchFrame() {
  content::RenderFrameHost* frame =
      web_contents() ? web_contents()->GetPrimaryMainFrame() : nullptr;
  content::RenderWidgetHost* widget =
      frame ? frame->GetRenderWidgetHost() : nullptr;
  if (widget == watched_) {
    return;
  }
  Unwatch();
  CancelInputAttribution();
  if (!widget) {
    return;
  }
  widget->AddInputEventObserver(this);
  widget->AddObserver(this);
  watched_ = widget;
}

void EmTabHelper::Unwatch() {
  if (!watched_) {
    return;
  }
  watched_->RemoveInputEventObserver(this);
  watched_->RemoveObserver(this);
  watched_ = nullptr;
}

void EmTabHelper::PublishPage() {
  if (!service_ || !has_identity_ || tab_id_.empty() || document_key_.empty() ||
      generation_ < 0 || !NetworkEvidenceCurrent()) {
    return;
  }
  service_->NotePage(
      tab_id_, generation_, document_key_, committed_document_,
      base::BindRepeating(&EmTabHelper::AdmitIfAlive,
                          weak_factory_.GetWeakPtr()));
}

bool EmTabHelper::AdmitIfAlive(base::WeakPtr<EmTabHelper> helper,
                               int generation,
                               std::string_view document_key) {
  if (!helper) {
    return false;
  }
  return helper->PageStillEligible(generation, document_key);
}

bool EmTabHelper::InActivePane() const {
  if (!tab_ || !tab_->IsActivated()) {
    return false;
  }
  const BrowserWindowInterface* window = tab_->GetBrowserWindowInterface();
  return window && window->IsActive() && service_ &&
         service_->OwnsWindow(*window);
}

bool EmTabHelper::PageStillEligible(int generation,
                                   std::string_view document_key) const {
  // Revalidates exclusions for a queued body. Must not enqueue or pump.
  // The activated pane, the active window, and visibility are checked again
  // here so a body queued while the page was showing does not upload after
  // it is occluded.
  if (IsListeningPaused() || !has_identity_ || !service_ ||
      generation != generation_ || document_key.empty() ||
      document_key != document_key_ || !InActivePane()) {
    return false;
  }
  content::WebContents* contents = web_contents();
  if (!contents || contents->GetVisibility() != content::Visibility::VISIBLE ||
      contents->GetController().GetPendingEntry()) {
    return false;
  }
  content::RenderFrameHost* frame = contents->GetPrimaryMainFrame();
  if (!frame || !frame->IsRenderFrameLive() || !frame->IsInPrimaryMainFrame() ||
      DocumentKey(frame) != document_key_ || !NetworkEvidenceCurrent()) {
    return false;
  }
  return ExcludePage(FactsFor(contents, profile_, /*network_public=*/true),
                     service_->CurrentDenylist(),
                     /*allow_correspondence_selection=*/PersonalCaptureWindow(
                         tab_->GetBrowserWindowInterface())) == Exclusion::kNone;
}

bool EmTabHelper::SelectCreditMatches(content::RenderFrameHost* frame) const {
  if (!frame || !select_credit_open_ || !frame->IsInPrimaryMainFrame() ||
      frame->GetGlobalId() != select_credit_frame_) {
    return false;
  }
  content::RenderFrameHost* credited =
      select_credit_document_.AsRenderFrameHostIfValid();
  if (credited != frame) {
    return false;
  }
  content::WebContents* contents = web_contents();
  content::RenderFrameHost* primary =
      contents ? contents->GetPrimaryMainFrame() : nullptr;
  return primary == frame;
}

bool EmTabHelper::SelectCreditLive(content::RenderFrameHost* frame) const {
  if (!SelectCreditMatches(frame) || select_change_credited_ ||
      select_credit_until_.is_null() ||
      base::TimeTicks::Now() > select_credit_until_) {
    return false;
  }
  return true;
}

void EmTabHelper::OnTextSelectionChanged(
    content::RenderFrameHost* render_frame_host,
    std::u16string_view selected_text) {
  if (!render_frame_host || !render_frame_host->IsInPrimaryMainFrame()) {
    return;
  }
  // A later notification invalidates an in-flight privacy snapshot even
  // when two distinct ranges have the same text.
  if (select_change_credited_) {
    RetireSelection();
    CloseSelectCredit();
    return;
  }
  const bool user_input = render_frame_host->LastTextSelectionWasUserInput();
  if (!user_input || selected_text.empty()) {
    RetireSelection();
    // Never let an old timer send a snapshot after a script changed it.
    // Clearing does not extend the original gesture deadline.
    selection_timer_.Stop();
    ++selection_epoch_;
    Wipe(&pending_selection_);
    pending_selection_frame_ = content::GlobalRenderFrameHostId();
    return;
  }
  const bool attributable =
      selecting_with_mouse_ ? SelectCreditMatches(render_frame_host)
                            : SelectCreditLive(render_frame_host);
  if (!attributable || !CanShowSelectionControls(render_frame_host)) {
    RetireSelection();
    VLOG(1) << "EM selection dropped: selection_not_admitted";
    CloseSelectCredit();
    return;
  }
  constexpr size_t kMaxUnits = kMaxSelectionScalars * 2;
  std::string next = base::UTF16ToUTF8(selected_text.substr(0, kMaxUnits));
  // Only coalesce within the pending gesture. Fresh input clears pending
  // state. At the clipping boundary equal prefixes cannot prove equality.
  if (selected_text.size() < kMaxUnits &&
      pending_selection_frame_ == render_frame_host->GetGlobalId() &&
      next == pending_selection_) {
    Wipe(&next);
    return;
  }
  RetireSelection();
  Wipe(&pending_selection_);
  pending_selection_ = std::move(next);
  pending_selection_frame_ = render_frame_host->GetGlobalId();
  if (!selecting_with_mouse_) {
    AnnounceSelection();
    ScheduleSelection();
  }
}

void EmTabHelper::MaybeSendSelection(uint64_t epoch) {
  if (epoch != selection_epoch_ || pending_selection_.empty()) {
    return;
  }
  content::RenderFrameHost* frame =
      web_contents() ? web_contents()->GetPrimaryMainFrame() : nullptr;
  if (!frame || !AcceptingReports(/*allow_correspondence_selection=*/true) ||
      !SelectCreditLive(frame) ||
      frame->GetGlobalId() != pending_selection_frame_ ||
      !SelectionAllowed(frame) || !agent_.is_bound()) {
    VLOG(1) << "EM selection dropped: credit_or_document_changed";
    CloseSelectCredit();
    return;
  }
  // One selection moment for this action. Later DOM changes do not open
  // another, and they do not move the deadline.
  select_change_credited_ = true;
  agent_->SelectionIsPrivate(base::BindOnce(&EmTabHelper::OnSelectionPrivate,
                                            weak_factory_.GetWeakPtr(), epoch));
}

void EmTabHelper::OnSelectionPrivate(
    uint64_t epoch,
    bool is_private,
    const std::vector<gfx::Rect>& line_rects) {
  // A newer selection owns pending_selection_. Leave it for that timer.
  if (epoch != selection_epoch_) {
    return;
  }
  std::string text = std::move(pending_selection_);
  pending_selection_.clear();
  content::RenderFrameHost* frame =
      web_contents() ? web_contents()->GetPrimaryMainFrame() : nullptr;
  const bool held = frame && SelectCreditMatches(frame) &&
                    select_change_credited_ && !select_credit_until_.is_null() &&
                    base::TimeTicks::Now() <= select_credit_until_ &&
                    frame->GetGlobalId() == pending_selection_frame_;
  if (is_private || text.empty() || !held ||
      !AcceptingReports(/*allow_correspondence_selection=*/true) ||
      !SelectionAllowed(frame)) {
    VLOG(1) << (is_private ? "EM selection dropped: private"
                            : "EM selection dropped: stale_selection");
    Wipe(&text);
    CloseSelectCredit();
    return;
  }
  const auto correspondence = service_->CurrentDenylist().CorrespondenceFor(
      frame->GetLastCommittedURL());
  std::optional<std::string> url =
      correspondence ? std::make_optional(url::Origin::Create(
                                              frame->GetLastCommittedURL())
                                              .GetURL().spec())
                     : CurrentSanitized();
  if (!url) {
    VLOG(1) << "EM selection dropped: url_not_admitted";
    Wipe(&text);
    CloseSelectCredit();
    Recheck();
    return;
  }
  // Reserve the repeat window only if the queue accepts this moment.
  auto selected_at = last_select_;
  std::string digest = last_digest_;
  std::optional<std::string> selection = ConsiderSelect(
      text, /*editable=*/false, base::TimeTicks::Now(), &selected_at, &digest);
  Wipe(&text);
  if (!selection) {
    VLOG(1) << "EM selection dropped: short_or_duplicate";
    CloseSelectCredit();
    return;
  }
  MomentDraft draft;
  draft.kind = correspondence == CorrespondenceKind::kMail
                   ? MomentKind::kEmailSelected
               : correspondence == CorrespondenceKind::kChat
                   ? MomentKind::kChatSelected
                   : MomentKind::kSelect;
  draft.moment_id = presented_selection_id_.empty() ? NewOpaqueId("m")
                                                    : presented_selection_id_;
  draft.tab_id = tab_id_;
  draft.generation = generation_;
  draft.url = std::move(*url);
  if (!correspondence) {
    draft.title = PageTitle();
  }
  draft.selection = std::move(*selection);
  draft.loudness = service_->selection_loudness();
  // Private correspondence never carries a measurement proof.
  if (!Send(std::move(draft), /*flight=*/0,
            correspondence ? std::string() : digest)) {
    VLOG(1) << "EM selection dropped: enqueue_refused";
  } else {
    private_selection_sent_ = correspondence.has_value();
    last_select_ = selected_at;
    Wipe(&last_digest_);
    last_digest_ = std::move(digest);
    if (!presented_selection_id_.empty()) {
      service_->NotifyLocalSelection(presented_selection_document_,
                                     presented_selection_id_,
                                     SelectionStage::kQueued,
                                     line_rects.size() <= 32
                                         ? line_rects
                                         : std::vector<gfx::Rect>());
    }
  }
  CloseSelectCredit();
}

void EmTabHelper::Reading(int32_t scroll_y,
                          int32_t doc_h,
                          int32_t view_h,
                          bool article,
                          bool user_operation) {
  if (!AcceptingReports()) {
    return;
  }
  bool user_scroll = false;
  content::WebContents* contents = web_contents();
  content::RenderFrameHost* frame =
      contents ? contents->GetPrimaryMainFrame() : nullptr;
  content::RenderFrameHost* credited =
      scroll_credit_document_.AsRenderFrameHostIfValid();
  const bool credit_open = scroll_credit_open_ && frame && credited == frame &&
                           frame->IsInPrimaryMainFrame() &&
                           !scroll_credit_until_.is_null() &&
                           base::TimeTicks::Now() <= scroll_credit_until_;
  if (credit_open) {
    if (!scroll_credit_has_baseline_) {
      // The first sample after the action records where the document was.
      // It is not itself a user scroll.
      scroll_credit_has_baseline_ = true;
      scroll_credit_baseline_y_ = scroll_y;
    } else if (user_operation && scroll_y != scroll_credit_baseline_y_) {
      // This sample is Blink ScrollType::kUser, the scroll credit for this
      // frame is still open, and the offset moved from the baseline.
      user_scroll = true;
      gesture_since_nav_ = true;
    }
  }
  const base::TimeTicks now = base::TimeTicks::Now();
  last_sample_.scroll_y = scroll_y;
  last_sample_.doc_h = doc_h;
  last_sample_.view_h = view_h;
  last_sample_.user_scroll = user_scroll;
  last_sample_.article = article;
  last_sample_.gesture_since_navigation = gesture_since_nav_;
  have_sample_ = true;
  CommitFinish(now);
}

}  // namespace magican::em
