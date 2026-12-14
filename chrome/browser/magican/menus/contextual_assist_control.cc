// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/contextual_assist_control.h"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/check.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/ref_counted.h"
#include "base/memory/ref_counted_delete_on_sequence.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/bind_post_task.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/unguessable_token.h"
#include "build/build_config.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/menus/assist_payloads.h"
#include "chrome/browser/magican/menus/contextual_assist_dom.h"
#include "chrome/browser/magican/menus/visible_tab_capture.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/browser_thread.h"
#include "content/public/browser/frame_tree_node_id.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "ui/base/base_window.h"
#include "ui/gfx/geometry/rect.h"
#include "url/gurl.h"
#include "url/origin.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/menus/contextual_assist_focus_mac.h"
#endif

namespace magican::menus {

namespace {

constexpr std::string_view kNoActiveTab = "no_active_tab";
constexpr std::string_view kTargetChanged = "capture_target_changed";

const std::string& BrowserInstanceId() {
  static const base::NoDestructor<std::string> id(
      base::UnguessableToken::Create().ToString());
  return *id;
}

struct TabSnapshot {
  ContextualAssistCaptureTarget identity;
  int window_id;
  GURL url;
  std::string title;
};

TabSnapshot Snapshot(content::WebContents& contents,
                     content::RenderFrameHost& frame) {
  return {{sessions::SessionTabHelper::IdForTab(&contents).id(),
           base::UnguessableToken::Create().ToString(),
           frame.GetLastCommittedOrigin().Serialize(), BrowserInstanceId()},
          sessions::SessionTabHelper::IdForWindowContainingTab(&contents).id(),
          frame.GetLastCommittedURL(),
          base::UTF16ToUTF8(contents.GetTitle())};
}

bool HasPlatformCaptureFocus(const BrowserWindowInterface& browser) {
  const auto* window = browser.GetWindow();
  if (!window || !window->GetNativeWindow()) {
    return false;
  }
#if BUILDFLAG(IS_MAC)
  return HasMacCaptureFocus(window->GetNativeWindow());
#else
  return window->IsActive();
#endif
}

bool HasCaptureContinuity(const BrowserWindowInterface& browser) {
  const auto* window = browser.GetWindow();
  if (!window || !window->IsVisible() || window->IsMinimized()) {
    return false;
  }
#if BUILDFLAG(IS_MAC)
  return HasMacCaptureContinuity(window->GetNativeWindow());
#else
  return HasPlatformCaptureFocus(browser);
#endif
}

// A request owns an uninterrupted foreground activation of one document.
// Track loss of activation even if the same tab/window returns before the
// async DOM or compositor response. Document access and observer teardown
// stay on the UI sequence, including when the helper discards a pending open.
class ForegroundDocument final
    : public base::RefCountedDeleteOnSequence<ForegroundDocument>,
      public content::WebContentsObserver {
 public:
  ForegroundDocument(tabs::TabInterface& tab,
                     BrowserWindowInterface& window,
                     content::WebContents& contents,
                     content::RenderFrameHost& frame,
                     content::RenderFrameHost& context_frame)
      : base::RefCountedDeleteOnSequence<ForegroundDocument>(
            base::SequencedTaskRunner::GetCurrentDefault()),
        WebContentsObserver(&contents),
        window_(window.GetWeakPtr()),
        document_(frame.GetWeakDocumentPtr()),
        navigation_id_(frame.GetNavigationId()),
        context_document_(context_frame.GetWeakDocumentPtr()),
        context_frame_id_(context_frame.GetFrameTreeNodeId()),
        context_navigation_id_(context_frame.GetNavigationId()),
        snapshot_(Snapshot(contents, frame)),
        window_inactive_subscription_(window.RegisterDidBecomeInactive(
            base::BindRepeating(&ForegroundDocument::OnWindowInactive,
                                base::Unretained(this)))),
        tab_inactive_subscription_(tab.RegisterWillDeactivate(
            base::BindRepeating(&ForegroundDocument::OnTabInactive,
                                base::Unretained(this)))),
        tab_detach_subscription_(tab.RegisterWillDetach(
            base::BindRepeating(&ForegroundDocument::OnTabDetached,
                                base::Unretained(this)))) {
    no_ai_tab_subscription_ = ObserveNoAiTabChanges(base::BindRepeating(
        [](ForegroundDocument* document,
           base::WeakPtr<content::WebContents> changed) {
          if (changed && changed.get() == document->web_contents() &&
              NoAiTab(changed.get())) {
            document->InvalidateTab();
            document->snapshot_.title.clear();
            document->snapshot_.url = GURL();
            document->snapshot_.identity = {};
          }
        },
        base::Unretained(this)));
#if BUILDFLAG(IS_MAC)
    platform_inactive_subscription_ = ObserveMacCaptureFocusLoss(
        window.GetWindow()->GetNativeWindow(),
        base::BindRepeating(&ForegroundDocument::OnPlatformInactive,
                            weak_factory_.GetWeakPtr()));
    continuity_subscription_ = ObserveMacCaptureContinuityLoss(
        window.GetWindow()->GetNativeWindow(),
        base::BindRepeating(&ForegroundDocument::InvalidateWindow,
                            weak_factory_.GetWeakPtr()));
#endif
  }

  void SealProbe(const ForegroundDocument* previous) {
    // The caller echoes this opaque ID. A fresh activation of the same
    // document must not reauthorize a capture from an earlier activation.
    if (previous && previous->FailureReason().empty() &&
        previous->document_.AsRenderFrameHostIfValid() ==
            document_.AsRenderFrameHostIfValid() &&
        previous->navigation_id_ == navigation_id_ &&
        previous->window_.get() == window_.get()) {
      snapshot_.identity.document_id = previous->snapshot_.identity.document_id;
    }
    probe_completed_ = true;
  }

  bool IsForProfile(const Profile* profile) const {
    return window_ && profile && profile->IsRegularProfile() &&
           window_->GetProfile() == profile;
  }

  const TabSnapshot& snapshot() const { return snapshot_; }

  void RecordSelectionSource(const base::DictValue& menu_context) {
    const auto* state = menu_context.FindString("state");
    const auto* text = menu_context.FindString("contextText");
    auto* frame = context_document_.AsRenderFrameHostIfValid();
    auto* contents = web_contents();
    auto* view = frame ? frame->GetView() : nullptr;
    // Only a real admitted main-document selection supplies a source. Field
    // edits and page actions can still save, but carry no selection geometry.
    if (!state || *state != "selection" || !text || text->empty() || !view ||
        !contents || frame != contents->GetPrimaryMainFrame()) {
      return;
    }
    const std::u16string selected = view->GetSelectedText();
    if (base::UTF16ToUTF8(base::TrimWhitespace(selected, base::TRIM_ALL)) !=
        *text) {
      return;
    }
    auto bounds = contents->GetTextSelectionBounds(frame);
    if (!bounds || bounds->IsEmpty() ||
        !view->GetViewBounds().Contains(*bounds)) {
      return;
    }
    selection_source_ = *bounds;
    selection_viewport_ = view->GetViewBounds();
  }

  std::optional<gfx::Rect> CurrentSelectionSource() const {
    auto* frame = context_document_.AsRenderFrameHostIfValid();
    auto* view = frame ? frame->GetView() : nullptr;
    if (!selection_source_ || !view || !web_contents() ||
        view->GetViewBounds() != selection_viewport_ ||
        web_contents()->GetTextSelectionBounds(frame) != selection_source_) {
      return std::nullopt;
    }
    return selection_source_;
  }

  base::RepeatingCallback<bool()> ValidityCheck() {
    return base::BindRepeating(
        [](base::WeakPtr<ForegroundDocument> document) {
          return document && document->FailureReason().empty();
        },
        weak_factory_.GetWeakPtr());
  }

  content::RenderFrameHost* CurrentContextFrame() const {
    return FailureReason().empty()
               ? context_document_.AsRenderFrameHostIfValid()
               : nullptr;
  }

  scoped_refptr<VisibleTabCaptureCancellation> cancellation() const {
    return cancellation_;
  }

  std::string_view FailureReason() const {
    if (window_inactive_ || !window_ ||
        !(probe_completed_ ? HasCaptureContinuity(*window_)
                           : HasPlatformCaptureFocus(*window_))) {
      return kNoActiveTab;
    }
    auto* frame = document_.AsRenderFrameHostIfValid();
    auto* context = context_document_.AsRenderFrameHostIfValid();
    auto* active_tab = window_->GetActiveTabInterface();
    if (tab_changed_ || !frame || !web_contents() || NoAiTab(web_contents()) ||
        !frame->IsActive() || !frame->IsRenderFrameLive() || !context ||
        !context->IsActive() || !context->IsRenderFrameLive() ||
        context->GetNavigationId() != context_navigation_id_ ||
        web_contents()->GetPrimaryMainFrame() != frame ||
        frame->GetNavigationId() != navigation_id_ ||
        frame->GetLastCommittedURL() != snapshot_.url || !active_tab ||
        active_tab->GetContents() != web_contents() ||
        (probe_completed_ &&
         web_contents()->GetVisibility() != content::Visibility::VISIBLE)) {
      return kTargetChanged;
    }
    return {};
  }

 private:
  friend class base::RefCountedDeleteOnSequence<ForegroundDocument>;
  friend class base::DeleteHelper<ForegroundDocument>;
  ~ForegroundDocument() override = default;

  void InvalidateWindow() {
    window_inactive_ = true;
    cancellation_->data.Set();
  }
  void OnPlatformInactive() {
#if BUILDFLAG(IS_MAC)
    // AppKit key loss during the probe is final. After a probe, the separate
    // window/application observer tracks which process actually took focus.
    if (probe_completed_) {
      return;
    }
#endif
    InvalidateWindow();
  }
  void OnWindowInactive(BrowserWindowInterface*) { OnPlatformInactive(); }
  void InvalidateTab() {
    tab_changed_ = true;
    cancellation_->data.Set();
  }
  void OnTabInactive(tabs::TabInterface*) { InvalidateTab(); }
  void OnTabDetached(tabs::TabInterface*, tabs::TabInterface::DetachReason) {
    InvalidateTab();
  }

  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (navigation->HasCommitted() &&
        (navigation->IsInPrimaryMainFrame() ||
         navigation->GetFrameTreeNodeId() == context_frame_id_)) {
      InvalidateTab();
    }
  }

  void PrimaryMainFrameRenderProcessGone(base::TerminationStatus) override {
    InvalidateTab();
  }

  void WebContentsDestroyed() override { InvalidateTab(); }

  void OnVisibilityChanged(content::Visibility visibility) override {
    if (probe_completed_ && visibility != content::Visibility::VISIBLE) {
      InvalidateTab();
    }
  }

  const base::WeakPtr<BrowserWindowInterface> window_;
  const content::WeakDocumentPtr document_;
  const int64_t navigation_id_;
  const content::WeakDocumentPtr context_document_;
  const content::FrameTreeNodeId context_frame_id_;
  const int64_t context_navigation_id_;
  TabSnapshot snapshot_;
  std::optional<gfx::Rect> selection_source_;
  gfx::Rect selection_viewport_;
  const scoped_refptr<VisibleTabCaptureCancellation> cancellation_ =
      base::MakeRefCounted<VisibleTabCaptureCancellation>();
#if BUILDFLAG(IS_MAC)
  base::ScopedClosureRunner platform_inactive_subscription_;
  base::ScopedClosureRunner continuity_subscription_;
#endif
  bool probe_completed_ = false;
  bool window_inactive_ = false;
  bool tab_changed_ = false;
  base::CallbackListSubscription window_inactive_subscription_;
  base::CallbackListSubscription tab_inactive_subscription_;
  base::CallbackListSubscription tab_detach_subscription_;
  base::CallbackListSubscription no_ai_tab_subscription_;
  base::WeakPtrFactory<ForegroundDocument> weak_factory_{this};
};

scoped_refptr<ForegroundDocument>& LastEligibleProbe() {
  static base::NoDestructor<scoped_refptr<ForegroundDocument>> last_probe;
  return *last_probe;
}

// The document the latest assist probe handed to the helper. A new
// Snapshot() mints another id, so this slot is the one to recheck.
scoped_refptr<ForegroundDocument>& LastAssistAdmission() {
  static base::NoDestructor<scoped_refptr<ForegroundDocument>> admission;
  return *admission;
}

base::expected<scoped_refptr<ForegroundDocument>, std::string_view>
PinForegroundDocument(tabs::TabInterface* tab,
                      content::RenderFrameHost* context_frame = nullptr) {
  auto* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
  if (!window || !HasPlatformCaptureFocus(*window)) {
    return base::unexpected(kNoActiveTab);
  }
  auto* contents = tab->GetContents();
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (window->GetActiveTabInterface() != tab || NoAiTab(contents) || !frame ||
      !frame->IsActive() || !frame->IsRenderFrameLive()) {
    return base::unexpected(kTargetChanged);
  }
  if (context_frame &&
      (content::WebContents::FromRenderFrameHost(context_frame) != contents ||
       !context_frame->IsActive() || !context_frame->IsRenderFrameLive())) {
    return base::unexpected(kTargetChanged);
  }
  return base::MakeRefCounted<ForegroundDocument>(
      *tab, *window, *contents, *frame,
      context_frame ? *context_frame : *frame);
}

bool MatchesTarget(const ContextualAssistCaptureTarget& target,
                   const ContextualAssistCaptureTarget& actual) {
  return target.tab_id == actual.tab_id &&
         target.document_id == actual.document_id &&
         target.document_origin == actual.document_origin &&
         target.browser == actual.browser;
}

// Native menu admissions have their own slot. A background browser.sock
// probe does not replace the document of an open helper presentation.
struct PendingMenuProbe {
  scoped_refptr<ForegroundDocument> target;
  base::DictValue menu_context;
  std::string token;
  base::TimeTicks expires;
  base::CallbackListSubscription no_ai_tab_subscription;
};

std::optional<PendingMenuProbe>& PendingMenuAdmission() {
  static base::NoDestructor<std::optional<PendingMenuProbe>> pending;
  return *pending;
}

scoped_refptr<ForegroundDocument>& LastMenuProbe() {
  static base::NoDestructor<scoped_refptr<ForegroundDocument>> last_probe;
  return *last_probe;
}

scoped_refptr<ForegroundDocument> FindProbe(
    const Profile* profile,
    const ContextualAssistCaptureTarget& requested) {
  auto target = LastMenuProbe();
  if (!target || !MatchesTarget(requested, target->snapshot().identity)) {
    target = LastEligibleProbe();
  }
  if (!target || !target->IsForProfile(profile) ||
      !MatchesTarget(requested, target->snapshot().identity)) {
    return nullptr;
  }
  return target;
}

using ExcerptSavedObservers =
    base::RepeatingCallbackList<void(content::WebContents*, int32_t,
                                     const std::string&,
                                     const std::optional<gfx::Rect>&,
                                     bool require_scoped_drop)>;

ExcerptSavedObservers& ContextualAssistExcerptObservers() {
  static base::NoDestructor<ExcerptSavedObservers> observers;
  return *observers;
}

std::map<std::string, base::OnceClosure>& PendingSelectionSaves() {
  static base::NoDestructor<std::map<std::string, base::OnceClosure>> pending;
  return *pending;
}

// `x || null`.
base::Value StringOrNull(const std::string& value) {
  return value.empty() ? base::Value() : base::Value(value);
}

base::Value UrlOrNull(const GURL& url) {
  return url.is_empty() ? base::Value()
                        : base::Value(url.possibly_invalid_spec());
}

// `first || second || null` over strings.
base::Value FirstNonEmpty(const std::string* first, const std::string& second) {
  if (first && !first->empty()) {
    return base::Value(*first);
  }
  return StringOrNull(second);
}

void SetTabFields(base::DictValue& dict, const TabSnapshot& tab) {
  dict.Set("tabId", tab.identity.tab_id);
  dict.Set("windowId", tab.window_id);
  dict.Set("url", UrlOrNull(tab.url));
  dict.Set("title", StringOrNull(tab.title));
}

void SetCaptureIdentityFields(base::DictValue& dict, const TabSnapshot& tab) {
  dict.Set("documentId", tab.identity.document_id);
  dict.Set("documentOrigin", tab.identity.document_origin);
  dict.Set("browser", tab.identity.browser);
}

bool IsSupportedDocument(const TabSnapshot& tab) {
  return tab.url.SchemeIsHTTPOrHTTPS() &&
         tab.identity.document_origin != "null";
}

// The extension saw only its own profile's windows, and none off the record
// (it was not allowed in incognito; an incognito window's profile is not
// `profile`).
bool IsProfileWindow(BrowserWindowInterface* window, const Profile* profile) {
  return profile && profile->IsRegularProfile() && window &&
         window->GetProfile() == profile;
}

// tabs.query({active: true, lastFocusedWindow: true})
// (contextual_assist_background.js:18-24). The last focused window is what
// the extension asked for, so the first match in activation order is the
// point here, not an accident of ordering.
tabs::TabInterface* FocusedActiveTab(const Profile* profile) {
  tabs::TabInterface* found = nullptr;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation(
      [&found, profile](BrowserWindowInterface* window) {
        if (!IsProfileWindow(window, profile) ||
            !HasPlatformCaptureFocus(*window)) {
          return true;
        }
        found = window->GetActiveTabInterface();
        return found == nullptr;
      });
  return found;
}

void Answer(ControlResultCallback callback, base::DictValue result) {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(std::move(callback), ControlResult(std::move(result))));
}

base::DictValue Refusal(std::string_view result_key, std::string_view reason) {
  base::DictValue result;
  result.Set("ok", true);
  result.Set(result_key, false);
  result.Set("reason", reason);
  return result;
}

void OnFramesProbed(ControlResultCallback callback,
                    scoped_refptr<ForegroundDocument> target,
                    std::vector<base::DictValue> answers,
                    bool complete) {
  if (!target->FailureReason().empty()) {
    std::move(callback).Run(Refusal("eligible", kNoActiveTab));
    return;
  }
  const auto& tab = target->snapshot();
  const base::DictValue* best = BestProbe(answers);
  const bool eligible = best && best->FindBool("eligible").value_or(false);
  base::DictValue result;
  if (eligible) {
    result = best->Clone();
    result.Set("windowFocused", true);
    result.Set("tabId", tab.identity.tab_id);
    result.Set("windowId", tab.window_id);
    result.Set("tabUrl", UrlOrNull(tab.url));
    result.Set("tabTitle", StringOrNull(tab.title));
    result.Set("title", FirstNonEmpty(best->FindString("title"), tab.title));
    result.Set("url", FirstNonEmpty(best->FindString("url"), tab.url.spec()));
    target->SealProbe(LastEligibleProbe().get());
    SetCaptureIdentityFields(result, tab);
  } else {
    result = Refusal("eligible", SummarizeIneligible(answers, complete));
    result.Set("windowFocused", true);
    SetTabFields(result, tab);
    SetCaptureIdentityFields(result, tab);
  }
  const std::string_view reason = target->FailureReason();
  if (!reason.empty()) {
    std::move(callback).Run(Refusal("eligible", reason));
    return;
  }
  if (!tab.identity.document_id.empty()) {
    LastAssistAdmission() = target;
  }
  if (eligible) {
    LastEligibleProbe() = std::move(target);
  }
  std::move(callback).Run(std::move(result));
}

void OnCaptured(ControlResultCallback callback,
                scoped_refptr<ForegroundDocument> target,
                base::expected<std::string, std::string> png_base64) {
  const auto reason = target->FailureReason();
  if (!reason.empty()) {
    std::move(callback).Run(Refusal("captured", reason));
    return;
  }
  if (!png_base64.has_value()) {
    std::move(callback).Run(Refusal("captured", "capture_visible_tab_failed"));
    return;
  }
  base::DictValue result;
  result.Set("ok", true);
  result.Set("captured", true);
  result.Set("captureMode", "chrome_visible_tab");
  result.Set("mimeType", "image/png");
  result.Set("imageB64", std::move(png_base64).value());
  SetTabFields(result, target->snapshot());
  SetCaptureIdentityFields(result, target->snapshot());
  result.Set(
      "timestamp",
      static_cast<double>(base::Time::Now().InMillisecondsSinceUnixEpoch()));
  std::move(callback).Run(std::move(result));
}

}  // namespace

void ProbeContextualAssist(Profile* profile, ControlResultCallback callback) {
  auto target = PinForegroundDocument(FocusedActiveTab(profile));
  if (!target.has_value()) {
    Answer(std::move(callback), Refusal("eligible", kNoActiveTab));
    return;
  }
  if (!IsSupportedDocument((*target)->snapshot())) {
    Answer(std::move(callback), Refusal("eligible", "unsupported_tab_url"));
    return;
  }
  auto* contents = (*target)->web_contents();
  auto still_valid = (*target)->ValidityCheck();
  ProbeAllFrames(
      contents, std::move(still_valid),
      base::BindOnce(&OnFramesProbed, std::move(callback), std::move(*target)));
}

bool AssistAdmissionCurrent(const base::DictValue& body) {
  DCHECK(content::BrowserThread::CurrentlyOn(content::BrowserThread::UI));
  const scoped_refptr<ForegroundDocument> admitted = LastAssistAdmission();
  if (!admitted || !admitted->FailureReason().empty()) {
    return false;
  }
  const ContextualAssistCaptureTarget& identity = admitted->snapshot().identity;
  const std::string* document = body.FindString("documentId");
  const std::string* origin = body.FindString("documentOrigin");
  const std::optional<int> tab = body.FindInt("tabId");
  return document && !document->empty() && *document == identity.document_id &&
         origin && *origin == identity.document_origin && tab &&
         *tab == identity.tab_id;
}

std::optional<std::string> PrepareContextualAssistMenuProbe(
    content::RenderFrameHost& frame,
    const base::DictValue& menu_context) {
  auto& pending = PendingMenuAdmission();
  pending.reset();
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  if (!contents || !IsScriptableFrame(frame)) {
    return std::nullopt;
  }
  auto target = PinForegroundDocument(
      tabs::TabInterface::MaybeGetFromContents(contents), &frame);
  if (!target.has_value() || !IsSupportedDocument((*target)->snapshot()) ||
      IsWebstorePage((*target)->snapshot().url)) {
    return std::nullopt;
  }
  const auto& tab = (*target)->snapshot();
  const auto* state = menu_context.FindString("state");
  if (!state || menu_context.FindInt("tabId") != tab.identity.tab_id) {
    return std::nullopt;
  }
  (*target)->RecordSelectionSource(menu_context);
  auto pinned_context = menu_context.Clone();
  if (*state != "secure") {
    pinned_context.Set("frameUrl", frame.GetLastCommittedURL().spec());
  }
  std::string token = base::UnguessableToken::Create().ToString();
  constexpr auto kMenuProbeLifetime = base::Seconds(20);
  pending.emplace(PendingMenuProbe{std::move(*target),
                                   std::move(pinned_context),
                                   token,
                                   base::TimeTicks::Now() + kMenuProbeLifetime,
                                   {}});
  pending->no_ai_tab_subscription = ObserveNoAiTabChanges(
      base::BindRepeating([](base::WeakPtr<content::WebContents> contents) {
        auto& queued = PendingMenuAdmission();
        if (queued && contents && NoAiTab(contents.get()) &&
            queued->target->web_contents() == contents.get()) {
          queued.reset();
        }
      }));
  base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE,
      base::BindOnce(
          [](std::string token) {
            auto& pending = PendingMenuAdmission();
            if (pending && pending->token == token) {
              pending.reset();
            }
          },
          token),
      kMenuProbeLifetime);
  return token;
}

bool AdmitContextualAssistMenuProbe(
    Profile* profile,
    std::string_view token,
    base::FunctionRef<bool(base::DictValue, base::DictValue,
                           base::OnceClosure)> admit) {
  auto& pending = PendingMenuAdmission();
  if (!pending || pending->token != token) {
    return false;
  }
  auto request = std::move(*pending);
  pending.reset();
  if (base::TimeTicks::Now() >= request.expires ||
      !request.target->IsForProfile(profile) ||
      !request.target->FailureReason().empty()) {
    return false;
  }
  request.target->SealProbe(nullptr);
  const auto& tab = request.target->snapshot();
  base::DictValue probe;
  const auto& state = *request.menu_context.FindString("state");
  probe.Set("state", state);
  if (state != "secure") {
    SetCaptureIdentityFields(probe, tab);
    probe.Set("tabId", tab.identity.tab_id);
    probe.Set("tabUrl", tab.url.spec());
    probe.Set("tabTitle", tab.title);
    probe.Set("frameUrl", *request.menu_context.FindString("frameUrl"));
  }
  if (state == "admission-failed" || state == "secure") {
    request.menu_context.Remove("contextText");
    request.menu_context.Set("hasSelection", false);
    request.menu_context.Set("selectedTextLength", 0);
  } else if (const auto* text = request.menu_context.FindString("contextText")) {
    probe.Set("contextText", *text);
  }
  if (state == "secure") {
    // A rendered refusal is never a capture or action lease.
    request.target.reset();
  } else if (state == "admission-failed") {
    if (const auto retry = request.menu_context.FindBool("retryEditable")) {
      if (const auto* action = request.menu_context.FindString("retryAction")) {
        probe.Set("retryAction", *action);
        probe.Set("retryEditable", *retry);
        request.menu_context.Set("retryable", true);
      }
    }
  }
  request.menu_context.Remove("retryAction");
  request.menu_context.Remove("retryEditable");
  auto publish_document = base::BindPostTask(
      base::SequencedTaskRunner::GetCurrentDefault(),
      base::BindOnce(
          [](scoped_refptr<ForegroundDocument> target) {
            LastMenuProbe() = std::move(target);
          },
          std::move(request.target)));
  return admit(std::move(request.menu_context), std::move(probe),
               std::move(publish_document));
}

void RetryContextualAssistMenuProbe(
    Profile* profile,
    const ContextualAssistCaptureTarget& requested,
    bool editable,
    base::RepeatingCallback<bool()> is_current,
    MenuRetryCallback callback) {
  auto target = LastMenuProbe();
  if (!target || !is_current.Run() || !target->IsForProfile(profile) ||
      !MatchesTarget(requested, target->snapshot().identity)) {
    std::move(callback).Run(std::nullopt, {});
    return;
  }
  auto* frame = target->CurrentContextFrame();
  if (!frame || !IsScriptableFrame(*frame)) {
    std::move(callback).Run(std::nullopt, {});
    return;
  }
  RunAssistScriptInFrame(
      frame, AssistScript::kContext, base::Seconds(2),
      base::BindOnce(
          [](scoped_refptr<ForegroundDocument> target, bool editable,
             base::RepeatingCallback<bool()> is_current,
             MenuRetryCallback callback,
             std::optional<base::DictValue> context) {
            auto* frame = target->CurrentContextFrame();
            const auto secure =
                context ? context->FindBool("secure") : std::nullopt;
            if (!frame || !is_current.Run() || !secure.has_value()) {
              std::move(callback).Run(std::nullopt, {});
              return;
            }
            std::optional<base::DictValue> refreshed;
            if (*secure) {
              refreshed = base::DictValue().Set("state", "secure");
            } else {
              const auto& page = target->snapshot();
              MenuClick click;
              click.editable = editable;
              click.page_url = page.url;
              click.frame_url = frame->GetLastCommittedURL();
              click.tab_url = page.url;
              click.tab_id = page.identity.tab_id;
              click.window_id = page.window_id;
              refreshed = BuildAskPayload(click, &*context);
            }
            auto deliver = base::BindRepeating(
                [](scoped_refptr<VisibleTabCaptureCancellation> cancellation,
                   base::RepeatingCallback<bool()> is_current) {
                  return !cancellation->data.IsSet() && is_current.Run();
                },
                target->cancellation(), std::move(is_current));
            std::move(callback).Run(std::move(refreshed), std::move(deliver));
          },
          std::move(target), editable, std::move(is_current),
          std::move(callback)));
}

bool HasCurrentContextualAssistProbe(
    Profile* profile,
    const ContextualAssistCaptureTarget& requested) {
  auto target = FindProbe(profile, requested);
  return target && target->FailureReason().empty();
}

void NotifyContextualAssistExcerptSaved(
    Profile* profile,
    const ContextualAssistCaptureTarget& source,
    const std::string& excerpt_id) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  auto target = FindProbe(profile, source);
  if (target && target->FailureReason().empty()) {
    ContextualAssistExcerptObservers().Notify(
        target->web_contents(), source.tab_id, excerpt_id,
        target->CurrentSelectionSource(), false);
  }
}

bool TrackSelectionSaveReceipt(content::RenderFrameHost& frame,
                               const std::string& capture_id,
                               const std::string& text) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  auto& pending = PendingSelectionSaves();
  constexpr size_t kMaxPendingSelectionSaves = 16;
  if (pending.size() >= kMaxPendingSelectionSaves) {
    return false;
  }
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  if (!contents || contents->GetController().GetPendingEntry()) {
    return false;
  }
  auto target = PinForegroundDocument(
      tabs::TabInterface::MaybeGetFromContents(contents), &frame);
  if (!target.has_value() || !(*target)->FailureReason().empty()) {
    return false;
  }
  (*target)->RecordSelectionSource(
      base::DictValue().Set("state", "selection").Set("contextText", text));
  constexpr auto kReceiptLifetime = base::Seconds(15);
  auto complete = base::BindOnce(
      [](scoped_refptr<ForegroundDocument> target,
         const std::string& capture_id, base::TimeTicks expires) {
        if (base::TimeTicks::Now() >= expires ||
            !target->FailureReason().empty()) {
          return;
        }
        auto* contents = target->web_contents();
        if (contents->GetController().GetPendingEntry()) {
          return;
        }
        ContextualAssistExcerptObservers().Notify(
            contents, target->snapshot().identity.tab_id, "excerpt:" + capture_id,
            target->CurrentSelectionSource(), true);
      },
      std::move(*target), capture_id,
      base::TimeTicks::Now() + kReceiptLifetime);
  const bool inserted =
      pending.try_emplace(capture_id, std::move(complete)).second;
  if (inserted) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE,
        base::BindOnce(
            [](const std::string& capture_id) {
              PendingSelectionSaves().erase(capture_id);
            },
            capture_id),
        kReceiptLifetime);
  }
  return inserted;
}

void CompleteSelectionSaveReceipt(const std::string& capture_id) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  auto receipt = PendingSelectionSaves().extract(capture_id);
  if (!receipt.empty()) {
    std::move(receipt.mapped()).Run();
  }
}

base::CallbackListSubscription ObserveContextualAssistExcerptSaves(
    base::RepeatingCallback<void(content::WebContents*, int32_t,
                                 const std::string&,
                                 const std::optional<gfx::Rect>&,
                                 bool require_scoped_drop)> observer) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  return ContextualAssistExcerptObservers().Add(std::move(observer));
}

void CaptureContextualAssistTab(
    Profile* profile,
    std::optional<ContextualAssistCaptureTarget> requested,
    ControlResultCallback callback) {
  auto target = requested ? FindProbe(profile, *requested) : nullptr;
  if (!target) {
    Answer(std::move(callback), Refusal("captured", kTargetChanged));
    return;
  }
  if (const auto reason = target->FailureReason(); !reason.empty()) {
    Answer(std::move(callback), Refusal("captured", reason));
    return;
  }
  const auto& snapshot = target->snapshot();
  if (!IsSupportedDocument(snapshot) || IsWebstorePage(snapshot.url)) {
    Answer(std::move(callback), Refusal("captured", "unsupported_tab_url"));
    return;
  }
  auto* contents = target->web_contents();
  auto still_valid = target->ValidityCheck();
  auto cancellation = target->cancellation();
  CaptureVisibleTabPng(
      contents, std::move(still_valid), std::move(cancellation),
      base::BindOnce(&OnCaptured, std::move(callback), std::move(target)));
}

}  // namespace magican::menus
