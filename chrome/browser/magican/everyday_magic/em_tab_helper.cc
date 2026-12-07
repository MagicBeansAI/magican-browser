// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/em_tab_helper.h"

#include <optional>
#include <utility>

#include "base/functional/bind.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "chrome/browser/magican/common/automation_link.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/everyday_magic/em_page.h"
#include "chrome/browser/magican/everyday_magic/em_profile_service.h"
#include "chrome/browser/magican/everyday_magic/em_text.h"
#include "chrome/browser/magican/everyday_magic/em_url.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "components/input/input_event_source.h"
#include "net/base/ip_endpoint.h"
#include "third_party/blink/public/common/associated_interfaces/associated_interface_provider.h"
#include "third_party/blink/public/common/input/web_input_event.h"
#include "ui/base/ime/text_input_type.h"
#include "url/origin.h"

namespace magican::em {
namespace {

std::string DocumentKey(const content::RenderFrameHost* frame) {
  if (!frame) {
    return std::string();
  }
  const content::GlobalRenderFrameHostId id = frame->GetGlobalId();
  return base::StrCat({base::NumberToString(id.child_id.value()), ":",
                       base::NumberToString(id.frame_routing_id)});
}

bool IsScrollInput(blink::WebInputEvent::Type type) {
  return type == blink::WebInputEvent::Type::kGestureScrollBegin ||
         type == blink::WebInputEvent::Type::kMouseWheel;
}

bool IsHumanInput(blink::WebInputEvent::Type type) {
  return type == blink::WebInputEvent::Type::kMouseDown ||
         type == blink::WebInputEvent::Type::kRawKeyDown ||
         type == blink::WebInputEvent::Type::kTouchStart ||
         IsScrollInput(type);
}

bool SocketIsPublic(const net::IPEndPoint& endpoint) {
  const net::IPAddress& address = endpoint.address();
  return address.IsValid() && IsPublicRoutableAddress(address);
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
  if (profile_) {
    service_ = EmProfileService::Get(profile_);
  }
  if (service_) {
    capture_subscription_ = service_->AddListener(base::BindRepeating(
        &EmTabHelper::Recheck, base::Unretained(this)));
  }
  BindWindow();
  last_tick_ = base::TimeTicks::Now();
  tick_.Start(FROM_HERE, base::Seconds(1), this, &EmTabHelper::OnTick);
  Recheck();
}

EmTabHelper::~EmTabHelper() {
  Unwatch();
  Revoke("tab_closed");
}

void EmTabHelper::WillDiscardContents(tabs::TabInterface* tab,
                                      content::WebContents* old_contents,
                                      content::WebContents* new_contents) {
  (void)tab;
  (void)old_contents;
  // The replacement document's commit was not observed here.
  committed_public_network_ = false;
  Revoke("discarded");
  Observe(new_contents);
  Recheck();
}

void EmTabHelper::OnNoAiTabChanged(
    base::WeakPtr<content::WebContents> contents) {
  if (contents && contents.get() == web_contents()) {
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
  selection_timer_.Stop();
  ++selection_epoch_;
  Wipe(&pending_selection_);
  if (service_ && has_identity_) {
    service_->DropQueued(tab_id_);
  }
  Disarm();
  ResetDetectors();
}

void EmTabHelper::Recheck() {
  WatchFrame();
  if (!service_ || !service_->CaptureEnabled()) {
    // Off, in flight, and auth loss drop the queue in the service. Keep the
    // tab id so a settings re-read does not mint a new document. A missing
    // service has nothing left to pin.
    Disarm();
    if (!service_) {
      ClearIdentity();
    }
    return;
  }
  const Exclusion exclusion = ExcludePage(
      FactsFor(web_contents(), profile_, committed_public_network_),
      service_->CurrentDenylist());
  if (exclusion != Exclusion::kNone) {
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
    // Hidden pauses and keeps the document id. Leaving the activated pane
    // or the active window also drops unsent bodies.
    if (!InActivePane()) {
      RetireForeground();
    } else {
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
  const base::TimeTicks now = base::TimeTicks::Now();
  const bool recent_input =
      (!last_input_.is_null() && now - last_input_ <= kRecentInput) ||
      (!last_user_scroll_.is_null() && now - last_user_scroll_ <= kRecentInput);
  const bool count = AcceptingReports() && recent_input;
  base::TimeDelta elapsed;
  if (count && was_counting_) {
    elapsed = now - last_tick_;
    if (elapsed > base::Seconds(2)) {
      elapsed = base::Seconds(2);
    }
  }
  last_tick_ = now;
  was_counting_ = count;
  if (!count) {
    return;
  }
  const std::optional<std::string> url = CurrentSanitized();
  if (url && dwell_.Tick(true, true, elapsed, *url, now)) {
    BeginExcerpt(MomentKind::kDwell,
                 static_cast<int>(kDwellThreshold.InMilliseconds()));
  }
  if (!have_sample_) {
    return;
  }
  if (finish_.Consider(last_sample_, now) == FinishSignal::kFire) {
    BeginExcerpt(MomentKind::kArticleDone, 0);
  }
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
  agent_->Arm(receiver_.BindNewEndpointAndPassRemote());
  armed_ = true;
}

void EmTabHelper::OnAgentDisconnected() {
  armed_ = false;
  ++excerpt_epoch_;
  selection_timer_.Stop();
  ++selection_epoch_;
  Wipe(&pending_selection_);
  receiver_.reset();
  agent_.reset();
}

void EmTabHelper::Disarm() {
  armed_ = false;
  ++excerpt_epoch_;
  selection_timer_.Stop();
  ++selection_epoch_;
  Wipe(&pending_selection_);
  receiver_.reset();
  if (!agent_.is_bound()) {
    return;
  }
  // Drop the handler first so resetting the pipe does not re-enter.
  agent_.set_disconnect_handler(base::DoNothing());
  agent_->Disarm();
  agent_.reset();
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
  last_sample_ = FinishSample();
  was_counting_ = false;
  Wipe(&last_prefix_);
  last_select_ = base::TimeTicks();
  CancelInputAttribution();
}

void EmTabHelper::CancelInputAttribution() {
  selection_timer_.Stop();
  ++selection_epoch_;
  Wipe(&pending_selection_);
  pending_selection_at_ = base::TimeTicks();
  pending_selection_frame_ = content::GlobalRenderFrameHostId();
  input_frame_ = content::GlobalRenderFrameHostId();
  last_input_ = base::TimeTicks();
  last_user_scroll_ = base::TimeTicks();
  scroll_since_sample_ = false;
  gesture_since_nav_ = false;
}

void EmTabHelper::Revoke(const char* reason) {
  if (has_identity_ && service_) {
    service_->DropTab(tab_id_, generation_, reason);
  }
  Disarm();
  ClearIdentity();
}

bool EmTabHelper::AcceptingReports() const {
  if (!armed_ || !has_identity_ || !service_ || !service_->CaptureEnabled() ||
      !InActivePane()) {
    return false;
  }
  content::WebContents* contents = web_contents();
  if (!contents || contents->GetVisibility() != content::Visibility::VISIBLE) {
    return false;
  }
  content::RenderFrameHost* frame = contents->GetPrimaryMainFrame();
  if (!frame || !frame->IsRenderFrameLive() || !frame->IsInPrimaryMainFrame()) {
    return false;
  }
  return ExcludePage(FactsFor(contents, profile_, committed_public_network_),
                     service_->CurrentDenylist()) == Exclusion::kNone;
}

std::optional<std::string> EmTabHelper::CurrentSanitized() const {
  const content::RenderFrameHost* frame =
      web_contents() ? web_contents()->GetPrimaryMainFrame() : nullptr;
  if (!frame || !service_) {
    return std::nullopt;
  }
  if (ExcludePage(FactsFor(web_contents(), profile_, committed_public_network_),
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

void EmTabHelper::Send(MomentDraft draft) {
  std::optional<std::string> json = BuildMomentJson(draft);
  const std::string tab_id = draft.tab_id;
  const int generation = draft.generation;
  const std::string moment_id = draft.moment_id;
  Wipe(&draft.selection);
  Wipe(&draft.excerpt);
  Wipe(&draft.title);
  Wipe(&draft.url);
  if (!json || !service_) {
    if (json) {
      Wipe(&*json);
    }
    return;
  }
  if (document_key_.empty()) {
    Wipe(&*json);
    return;
  }
  if (!service_->Enqueue(tab_id, generation, document_key_, moment_id,
                         std::move(*json))) {
    return;
  }
}

void EmTabHelper::BeginExcerpt(MomentKind kind, int dwell_ms) {
  if (!agent_.is_bound() || !has_identity_) {
    return;
  }
  // Disarm bumps the epoch. A pull started while armed stays valid until then.
  const uint64_t epoch = excerpt_epoch_;
  agent_->PullExcerpt(
      kind == MomentKind::kArticleDone,
      base::BindOnce(&EmTabHelper::OnExcerpt, weak_factory_.GetWeakPtr(), epoch,
                     kind, dwell_ms, tab_id_, generation_));
}

void EmTabHelper::OnExcerpt(uint64_t epoch,
                            MomentKind kind,
                            int dwell_ms,
                            std::string tab_id,
                            int generation,
                            const std::string& text) {
  std::string copy = text;
  if (epoch != excerpt_epoch_ || tab_id != tab_id_ || generation != generation_ ||
      !AcceptingReports()) {
    Wipe(&copy);
    return;
  }
  std::optional<std::string> url = CurrentSanitized();
  if (!url) {
    Wipe(&copy);
    Recheck();
    return;
  }
  std::string excerpt;
  if (!copy.empty()) {
    if (std::optional<std::string> cleaned = CleanClip(copy, kMaxExcerptScalars)) {
      excerpt = std::move(*cleaned);
    }
  }
  Wipe(&copy);
  MomentDraft draft;
  draft.kind = kind;
  draft.moment_id = NewOpaqueId("m");
  draft.tab_id = tab_id_;
  draft.generation = generation_;
  draft.url = std::move(*url);
  draft.title = PageTitle();
  draft.excerpt = std::move(excerpt);
  draft.dwell_ms = dwell_ms;
  Send(std::move(draft));
}

void EmTabHelper::DidFinishNavigation(
    content::NavigationHandle* navigation_handle) {
  if (!navigation_handle->HasCommitted() ||
      !navigation_handle->IsInPrimaryMainFrame()) {
    return;
  }
  if (navigation_handle->IsSameDocument()) {
    // The socket from the cross-document commit still describes this document.
    if (has_identity_ && service_) {
      service_->DropTab(tab_id_, generation_, "navigated");
      ++generation_;
    }
    ResetDetectors();
  } else {
    // An empty socket, including some back-forward cache restores, does not
    // arm. A private address does not arm.
    committed_public_network_ =
        SocketIsPublic(navigation_handle->GetSocketAddress());
    if (has_identity_) {
      Revoke("navigated");
    } else {
      ResetDetectors();
    }
  }
  Disarm();
  Recheck();
}

void EmTabHelper::RenderFrameHostStateChanged(
    content::RenderFrameHost* host,
    content::RenderFrameHost::LifecycleState old_state,
    content::RenderFrameHost::LifecycleState new_state) {
  (void)old_state;
  if (new_state == content::RenderFrameHost::LifecycleState::kInBackForwardCache &&
      host->IsInPrimaryMainFrame()) {
    committed_public_network_ = false;
    Revoke("discarded");
  }
}

void EmTabHelper::PrimaryMainFrameRenderProcessGone(
    base::TerminationStatus status) {
  (void)status;
  committed_public_network_ = false;
  Revoke("discarded");
}

void EmTabHelper::WebContentsDestroyed() {
  Revoke("tab_closed");
}

void EmTabHelper::OnVisibilityChanged(content::Visibility visibility) {
  (void)visibility;
  Recheck();
}

void EmTabHelper::OnInputEvent(const content::RenderWidgetHost& host,
                               const blink::WebInputEvent& event,
                               input::InputEventSource source) {
  if (&host != watched_ || !service_ || !service_->CaptureEnabled() ||
      !InActivePane()) {
    return;
  }
  if (source != input::InputEventSource::kBrowser &&
      source != input::InputEventSource::kViz) {
    return;
  }
  if (!IsHumanInput(event.GetType())) {
    return;
  }
  content::WebContents* contents = web_contents();
  content::RenderFrameHost* frame =
      contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (!frame || !frame->IsRenderFrameLive() || !frame->IsInPrimaryMainFrame() ||
      frame->GetRenderWidgetHost() != &host) {
    return;
  }
  // A same-process subframe can share this widget. Input while that subframe
  // is focused does not authorize the primary document.
  content::RenderFrameHost* focused = contents->GetFocusedFrame();
  if (focused && focused != frame) {
    return;
  }
  if (ExcludePage(FactsFor(contents, profile_, committed_public_network_),
                  service_->CurrentDenylist()) != Exclusion::kNone) {
    return;
  }
  const base::TimeTicks now = base::TimeTicks::Now();
  last_input_ = now;
  input_frame_ = frame->GetGlobalId();
  // Keyboard, mouse down, and touch start are recent activity. They do not
  // count as the user scroll article-done requires.
  if (IsScrollInput(event.GetType())) {
    last_user_scroll_ = now;
    gesture_since_nav_ = true;
    scroll_since_sample_ = true;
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
      generation_ < 0) {
    return;
  }
  service_->NotePage(
      tab_id_, generation_, document_key_,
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
  return window && window->IsActive();
}

bool EmTabHelper::PageStillEligible(int generation,
                                   std::string_view document_key) const {
  // Revalidates exclusions for a queued body. Must not enqueue or pump.
  if (!has_identity_ || !service_ || generation != generation_ ||
      document_key.empty() || document_key != document_key_) {
    return false;
  }
  content::WebContents* contents = web_contents();
  content::RenderFrameHost* frame =
      contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (!frame || !frame->IsRenderFrameLive() || !frame->IsInPrimaryMainFrame() ||
      DocumentKey(frame) != document_key_) {
    return false;
  }
  return ExcludePage(FactsFor(contents, profile_, committed_public_network_),
                     service_->CurrentDenylist()) == Exclusion::kNone;
}

bool EmTabHelper::PrimaryInputFresh(
    const content::RenderFrameHost* frame) const {
  if (!frame || !input_frame_ || frame->GetGlobalId() != input_frame_ ||
      last_input_.is_null() ||
      base::TimeTicks::Now() - last_input_ > kRecentInput) {
    return false;
  }
  content::WebContents* contents = web_contents();
  content::RenderFrameHost* primary =
      contents ? contents->GetPrimaryMainFrame() : nullptr;
  return primary && primary->GetGlobalId() == frame->GetGlobalId() &&
         primary->IsInPrimaryMainFrame();
}

void EmTabHelper::OnTextSelectionChanged(
    content::RenderFrameHost* render_frame_host,
    std::u16string_view selected_text) {
  std::string utf8 = base::UTF16ToUTF8(selected_text);
  if (!render_frame_host || !render_frame_host->IsInPrimaryMainFrame()) {
    Wipe(&utf8);
    return;
  }
  if (!AcceptingReports() || !PrimaryInputFresh(render_frame_host) ||
      render_frame_host->GetGlobalId() != input_frame_ ||
      !SelectionAllowed(render_frame_host) || utf8.empty()) {
    selection_timer_.Stop();
    ++selection_epoch_;
    Wipe(&pending_selection_);
    Wipe(&utf8);
    pending_selection_frame_ = content::GlobalRenderFrameHostId();
    return;
  }
  pending_selection_ = std::move(utf8);
  pending_selection_frame_ = render_frame_host->GetGlobalId();
  pending_selection_at_ = base::TimeTicks::Now();
  const uint64_t epoch = ++selection_epoch_;
  selection_timer_.Start(
      FROM_HERE, base::Milliseconds(450),
      base::BindOnce(&EmTabHelper::MaybeSendSelection, weak_factory_.GetWeakPtr(),
                     epoch));
}

void EmTabHelper::MaybeSendSelection(uint64_t epoch) {
  if (epoch != selection_epoch_ || pending_selection_.empty()) {
    return;
  }
  content::RenderFrameHost* frame =
      web_contents() ? web_contents()->GetPrimaryMainFrame() : nullptr;
  if (!frame || !AcceptingReports() || !PrimaryInputFresh(frame) ||
      frame->GetGlobalId() != pending_selection_frame_ ||
      !SelectionAllowed(frame) || !agent_.is_bound()) {
    ++selection_epoch_;
    Wipe(&pending_selection_);
    return;
  }
  agent_->SelectionIsPrivate(base::BindOnce(&EmTabHelper::OnSelectionPrivate,
                                            weak_factory_.GetWeakPtr(), epoch));
}

void EmTabHelper::OnSelectionPrivate(uint64_t epoch, bool is_private) {
  // A newer selection owns pending_selection_. Leave it for that timer.
  if (epoch != selection_epoch_) {
    return;
  }
  std::string text = std::move(pending_selection_);
  pending_selection_.clear();
  if (is_private || text.empty()) {
    Wipe(&text);
    return;
  }
  content::RenderFrameHost* frame =
      web_contents() ? web_contents()->GetPrimaryMainFrame() : nullptr;
  if (!frame || !AcceptingReports() || !PrimaryInputFresh(frame) ||
      frame->GetGlobalId() != pending_selection_frame_ ||
      !SelectionAllowed(frame)) {
    Wipe(&text);
    return;
  }
  std::optional<std::string> url = CurrentSanitized();
  if (!url) {
    Wipe(&text);
    Recheck();
    return;
  }
  std::optional<std::string> selection = ConsiderSelect(
      text, /*editable=*/false, base::TimeTicks::Now(), &last_select_,
      &last_prefix_);
  Wipe(&text);
  if (!selection) {
    return;
  }
  MomentDraft draft;
  draft.kind = MomentKind::kSelect;
  draft.moment_id = NewOpaqueId("m");
  draft.tab_id = tab_id_;
  draft.generation = generation_;
  draft.url = std::move(*url);
  draft.title = PageTitle();
  draft.selection = std::move(*selection);
  Send(std::move(draft));
}

void EmTabHelper::Reading(int32_t scroll_y,
                          int32_t doc_h,
                          int32_t view_h,
                          bool article) {
  if (!AcceptingReports()) {
    return;
  }
  const base::TimeTicks now = base::TimeTicks::Now();
  last_sample_.scroll_y = scroll_y;
  last_sample_.doc_h = doc_h;
  last_sample_.view_h = view_h;
  last_sample_.user_scroll = scroll_since_sample_;
  scroll_since_sample_ = false;
  last_sample_.article = article;
  last_sample_.gesture_since_navigation = gesture_since_nav_;
  have_sample_ = true;
  if (finish_.Consider(last_sample_, now) == FinishSignal::kFire) {
    BeginExcerpt(MomentKind::kArticleDone, 0);
  }
}

}  // namespace magican::em
