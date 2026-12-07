// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/em_tab_helper.h"

#include <optional>
#include <utility>

#include "base/functional/bind.h"
#include "base/strings/utf_string_conversions.h"
#include "chrome/browser/magican/common/automation_link.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/everyday_magic/em_page.h"
#include "chrome/browser/magican/everyday_magic/em_profile_service.h"
#include "chrome/browser/magican/everyday_magic/em_text.h"
#include "chrome/browser/magican/everyday_magic/em_url.h"
#include "chrome/browser/profiles/profile.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "third_party/blink/public/common/associated_interfaces/associated_interface_provider.h"
#include "url/origin.h"

namespace magican::em {
namespace {

PageFacts FactsFor(content::WebContents* contents, Profile* profile) {
  PageFacts facts;
  if (!contents || !profile) {
    facts.off_the_record = true;
    return facts;
  }
  facts.off_the_record = profile->IsOffTheRecord();
  facts.guest = profile->IsGuestSession();
  facts.automation = IsAutomationProfile(profile);
  facts.no_ai = NoAiTab(contents) || HasNoAiSiteRule(contents);
  const content::RenderFrameHost* frame = contents->GetPrimaryMainFrame();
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
  return facts;
}

}  // namespace

EmTabHelper::EmTabHelper(tabs::TabInterface& tab)
    : content::WebContentsObserver(tab.GetContents()),
      profile_(Profile::FromBrowserContext(
          tab.GetContents()->GetBrowserContext())) {
  discard_subscription_ = tab.RegisterWillDiscardContents(base::BindRepeating(
      &EmTabHelper::WillDiscardContents, base::Unretained(this)));
  no_ai_subscription_ = ObserveNoAiTabChanges(base::BindRepeating(
      &EmTabHelper::OnNoAiTabChanged, base::Unretained(this)));
  if (profile_) {
    service_ = EmProfileService::Get(profile_);
  }
  if (service_) {
    capture_subscription_ = service_->AddListener(base::BindRepeating(
        &EmTabHelper::Recheck, base::Unretained(this)));
  }
  last_tick_ = base::TimeTicks::Now();
  tick_.Start(FROM_HERE, base::Seconds(1), this, &EmTabHelper::OnTick);
  Recheck();
}

EmTabHelper::~EmTabHelper() {
  Revoke("tab_closed");
}

void EmTabHelper::WillDiscardContents(tabs::TabInterface* tab,
                                      content::WebContents* old_contents,
                                      content::WebContents* new_contents) {
  (void)tab;
  (void)old_contents;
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

void EmTabHelper::Recheck() {
  if (!service_ || !service_->CaptureEnabled()) {
    // The service already revoked every moment when capture turned off.
    Disarm();
    ClearIdentity();
    return;
  }
  const Exclusion exclusion =
      ExcludePage(FactsFor(web_contents(), profile_), service_->CurrentDenylist());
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
  if (!visible || !live) {
    // Hidden pauses. It does not revoke, and it keeps the document id.
    Disarm();
    return;
  }
  if (!has_identity_) {
    tab_id_ = NewOpaqueId("tab");
    generation_ = 0;
    has_identity_ = true;
    ResetDetectors();
  }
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
  receiver_.reset();
  agent_.reset();
}

void EmTabHelper::Disarm() {
  armed_ = false;
  ++excerpt_epoch_;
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
  has_identity_ = false;
  tab_id_.clear();
  generation_ = 0;
  ResetDetectors();
}

void EmTabHelper::ResetDetectors() {
  dwell_.Reset();
  finish_.Reset();
  have_sample_ = false;
  last_sample_ = FinishSample();
  was_counting_ = false;
  gesture_since_nav_ = false;
  Wipe(&last_prefix_);
  last_select_ = base::TimeTicks();
}

void EmTabHelper::Revoke(const char* reason) {
  if (has_identity_ && service_) {
    service_->DropTab(tab_id_, generation_, reason);
  }
  Disarm();
  ClearIdentity();
}

bool EmTabHelper::AcceptingReports() const {
  if (!armed_ || !has_identity_ || !service_ || !service_->CaptureEnabled()) {
    return false;
  }
  content::WebContents* contents = web_contents();
  if (!contents || contents->GetVisibility() != content::Visibility::VISIBLE) {
    return false;
  }
  return ExcludePage(FactsFor(contents, profile_),
                     service_->CurrentDenylist()) == Exclusion::kNone;
}

std::optional<std::string> EmTabHelper::CurrentSanitized() const {
  const content::RenderFrameHost* frame =
      web_contents() ? web_contents()->GetPrimaryMainFrame() : nullptr;
  if (!frame || !service_) {
    return std::nullopt;
  }
  if (ExcludePage(FactsFor(web_contents(), profile_),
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
  if (!service_->Enqueue(tab_id, generation, moment_id, std::move(*json))) {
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
    if (has_identity_ && service_) {
      service_->DropTab(tab_id_, generation_, "navigated");
      ++generation_;
      ResetDetectors();
    }
  } else if (has_identity_) {
    Revoke("navigated");
  } else {
    ResetDetectors();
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
    Revoke("discarded");
  }
}

void EmTabHelper::PrimaryMainFrameRenderProcessGone(
    base::TerminationStatus status) {
  (void)status;
  Revoke("discarded");
}

void EmTabHelper::WebContentsDestroyed() {
  Revoke("tab_closed");
}

void EmTabHelper::DidGetUserInteraction(const blink::WebInputEvent& event) {
  (void)event;
  last_input_ = base::TimeTicks::Now();
  gesture_since_nav_ = true;
}

void EmTabHelper::OnVisibilityChanged(content::Visibility visibility) {
  (void)visibility;
  Recheck();
}

void EmTabHelper::Select(const std::string& text, bool editable) {
  std::string copy = text;
  if (!AcceptingReports() || editable) {
    Wipe(&copy);
    return;
  }
  std::optional<std::string> url = CurrentSanitized();
  if (!url) {
    Wipe(&copy);
    Recheck();
    return;
  }
  std::optional<std::string> selection = ConsiderSelect(
      copy, /*editable=*/false, base::TimeTicks::Now(), &last_select_,
      &last_prefix_);
  Wipe(&copy);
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
                          bool user_scroll,
                          bool article) {
  if (!AcceptingReports()) {
    return;
  }
  const base::TimeTicks now = base::TimeTicks::Now();
  if (user_scroll) {
    last_user_scroll_ = now;
    gesture_since_nav_ = true;
  }
  last_sample_.scroll_y = scroll_y;
  last_sample_.doc_h = doc_h;
  last_sample_.view_h = view_h;
  last_sample_.user_scroll = user_scroll;
  last_sample_.article = article;
  last_sample_.gesture_since_navigation = gesture_since_nav_;
  have_sample_ = true;
  if (finish_.Consider(last_sample_, now) == FinishSignal::kFire) {
    BeginExcerpt(MomentKind::kArticleDone, 0);
  }
}

}  // namespace magican::em
