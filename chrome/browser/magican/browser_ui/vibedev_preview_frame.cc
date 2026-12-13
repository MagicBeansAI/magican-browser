// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/browser_ui/vibedev_preview_frame.h"

#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/escape.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/unguessable_token.h"
#include "base/values.h"
#include "chrome/common/chrome_isolated_world_ids.h"
#include "chrome/common/magican_ui_origin.h"
#include "content/public/browser/document_user_data.h"
#include "content/public/browser/frame_tree_node_id.h"
#include "content/public/browser/global_routing_id.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/navigation_throttle.h"
#include "content/public/browser/navigation_throttle_registry.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents.h"
#include "content/public/common/url_constants.h"
#include "net/base/isolation_info.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::browser_ui {
namespace {

constexpr std::string_view kFramePath = "/_magican/vibedev-preview/";
constexpr base::TimeDelta kCheckInterval = base::Seconds(3);
constexpr base::TimeDelta kProofLifetime = base::Seconds(8);
constexpr base::TimeDelta kPickTimeout = base::Seconds(2);
constexpr size_t kMaxSelectorBytes = 200;
constexpr size_t kMaxTextBytes = 512;

// The trusted Stage intercepts the pick click. Run a fixed hit test in an
// isolated world of the admitted child. Do not call code supplied by the
// preview or collect attributes, form values, or a subtree's text.
constexpr std::string_view kPickElement = R"JS(
  const hit = document.elementFromPoint(
      Math.min(x * innerWidth, innerWidth - 1),
      Math.min(y * innerHeight, innerHeight - 1));
  const safeTag = /^[a-z][a-z0-9-]{0,31}$/;
  if (!hit || !document.body?.contains(hit) || hit === document.body ||
      hit.closest('input, textarea, select, option, iframe, object, embed, ' +
                  '[contenteditable], [data-private], [data-sensitive], ' +
                  '[aria-hidden=true], [hidden], [inert]')) return null;
  const parts = [];
  let target = hit;
  while (target !== document.body) {
    const name = target.localName;
    const style = getComputedStyle(target);
    if (!safeTag.test(name) || parts.length === 10 ||
        style.visibility !== 'visible' || Number(style.opacity) === 0) {
      return null;
    }
    let rank = 1;
    let examined = 0;
    for (let before = target.previousElementSibling;
         before; before = before.previousElementSibling) {
      if (++examined > 128) return null;
      if (before.localName === name) ++rank;
    }
    parts.unshift(name + ':nth-of-type(' + rank + ')');
    target = target.parentElement;
  }
  const selector = 'body > ' + parts.join(' > ');
  if (selector.length > 200) return null;
  let text = '';
  for (let i = 0; i < Math.min(hit.childNodes.length, 24); ++i) {
    const node = hit.childNodes[i];
    if (node.nodeType !== Node.TEXT_NODE || !node.length) continue;
    const range = document.createRange();
    range.setStart(node, 0);
    range.setEnd(node, Math.min(node.length, 512 - text.length));
    if (range.getClientRects().length) text += range.toString() + ' ';
    if (text.length >= 512) break;
  }
  return { tag: hit.localName, selector, text: text.slice(0, 512) };
)JS";

std::optional<VibeDevPickedElement> DecodePick(const GURL& frame,
                                              base::Value value) {
  const auto* dict = value.GetIfDict();
  const auto* tag = dict ? dict->FindString("tag") : nullptr;
  const auto* selector = dict ? dict->FindString("selector") : nullptr;
  const auto* text = dict ? dict->FindString("text") : nullptr;
  constexpr auto kLower = "abcdefghijklmnopqrstuvwxyz";
  constexpr auto kSelectorChars =
      "abcdefghijklmnopqrstuvwxyz0123456789:()-> ";
  if (!tag || tag->empty() || tag->size() > 32 ||
      !base::ContainsOnlyChars(std::string_view(*tag).substr(0, 1), kLower) ||
      !base::ContainsOnlyChars(*tag, "abcdefghijklmnopqrstuvwxyz0123456789-") ||
      !selector || !selector->starts_with("body > ") ||
      selector->size() > kMaxSelectorBytes ||
      !base::ContainsOnlyChars(*selector, kSelectorChars) || !text ||
      text->size() > 4 * kMaxTextBytes) {
    return std::nullopt;
  }
  return VibeDevPickedElement{
      url::Origin::Create(frame).GetURL().spec(), *tag, *selector,
      std::string(base::TruncateUTF8ToByteSize(*text, kMaxTextBytes))};
}

bool IsFrameUrl(const GURL& url) {
  return chrome::IsPackagedMagicanUiUrl(url) &&
         IsVibeDevPreviewFramePath(url.path());
}

bool IsPreviewEndpoint(const GURL& url) {
  return url.SchemeIsHTTPOrHTTPS() && url.host() == "localhost" &&
         url.EffectiveIntPort() > 0 && url.path() == "/" &&
         !url.has_username() && !url.has_password() && !url.has_query() &&
         !url.has_ref();
}

class PreviewFrame;

auto& IssuedFrames() {
  static base::NoDestructor<std::map<GURL, raw_ptr<PreviewFrame>>> frames;
  return *frames;
}

PreviewFrame* FindFrame(const GURL& url) {
  const auto it = IssuedFrames().find(url);
  return it == IssuedFrames().end() ? nullptr : it->second.get();
}

// One grant per current Studio document. The token names a grant but never
// authorizes a second document or frame slot to use it.
class PreviewFrame final : public content::DocumentUserData<PreviewFrame> {
 public:
  ~PreviewFrame() override {
    IssuedFrames().erase(wrapper_);
    if (waiting_navigation_) {
      std::move(waiting_navigation_).Run(false);
    }
    if (pending_pick_) {
      std::move(pending_pick_).Run(false);
    }
  }

  GURL Issue(const GURL& endpoint,
             std::string identity,
             base::RepeatingCallback<bool()> scope_current,
             base::RepeatingCallback<bool()> listener_current) {
    if (IsLive() && endpoint_ == endpoint && identity_ == identity &&
        (!wrapper_slot_ || HasWrapperSlot())) {
      return wrapper_;
    }
    Revoke();
    endpoint_ = endpoint;
    identity_ = std::move(identity);
    scope_current_ = std::move(scope_current);
    listener_current_ = std::move(listener_current);
    wrapper_ =
        GURL(base::StrCat({chrome::kPackagedMagicanUiOrigin, kFramePath,
                           base::UnguessableToken::Create().ToString()}));
    IssuedFrames().emplace(wrapper_, this);
    ArmExpiry();
    return wrapper_;
  }

  bool IsLive() const {
    return wrapper_.is_valid() && base::TimeTicks::Now() < valid_until_ &&
           render_frame_host().IsActive() && scope_current_.Run();
  }

  bool OwnsWrapperSlot(content::FrameTreeNodeId slot) const {
    return wrapper_slot_ == slot;
  }

  bool AdmitWrapper(content::NavigationHandle& navigation) {
    auto* parent = navigation.GetParentFrame();
    const auto& initiator = navigation.GetInitiatorFrameToken();
    if (!IsLive() || !parent || parent != &render_frame_host() ||
        parent != navigation.GetParentFrameOrOuterDocument() || !initiator ||
        content::RenderFrameHost::FromFrameToken(
            {navigation.GetInitiatorProcessId(), *initiator}) != parent) {
      return false;
    }
    const auto slot = navigation.GetFrameTreeNodeId();
    if (wrapper_slot_ && !OwnsWrapperSlot(slot)) {
      return false;
    }
    if (!wrapper_slot_) {
      wrapper_slot_ = slot;
      poll_.Start(FROM_HERE, kCheckInterval, this, &PreviewFrame::PollListener);
    }
    return true;
  }

  bool CanServe(content::BrowserContext* context) const {
    return wrapper_slot_.has_value() && context &&
           render_frame_host().GetBrowserContext() == context && IsLive();
  }

  content::URLDataSource::HtmlDocument Document() const {
    const std::string src = base::EscapeForHTML(endpoint_.spec());
    return {
        base::StrCat(
            {"<!doctype html><meta charset=utf-8><title>VibeDev preview</title>"
             "<style>html,body,iframe{width:100%;height:100%;margin:0;border:0;"
             "display:block}</style><iframe title=\"VibeDev preview\" "
             "credentialless sandbox=\"allow-scripts allow-same-origin\" "
             "referrerpolicy=\"no-referrer\" src=\"",
             src, "\"></iframe>"}),
        base::StrCat({"default-src 'none'; style-src 'unsafe-inline'; "
                      "frame-src ",
                      url::Origin::Create(endpoint_).Serialize(),
                      "; frame-ancestors ", chrome::kPackagedMagicanUiOrigin,
                      "; base-uri 'none'; form-action 'none';"})};
  }

  bool AdmitChild(content::NavigationHandle& navigation,
                  content::RenderFrameHost& wrapper) {
    const auto slot = navigation.GetFrameTreeNodeId();
    // A browser-side nonce is required even if a renderer's Blink flags
    // disable the credentialless attribute. The direct-parent check below
    // excludes an outer document (such as a fenced frame).
    if (!IsLive() || !OwnsWrapperSlot(wrapper.GetFrameTreeNodeId()) ||
        wrapper.GetParent() != &render_frame_host() ||
        navigation.GetParentFrameOrOuterDocument() != &wrapper ||
        !navigation.GetIsolationInfo().nonce().has_value() ||
        !navigation.GetURL().SchemeIsHTTPOrHTTPS() ||
        navigation.GetURL().has_username() ||
        navigation.GetURL().has_password() ||
        !url::Origin::Create(endpoint_).IsSameOriginWith(navigation.GetURL())) {
      return false;
    }
    if (child_slot_) {
      if (child_slot_ == slot) {
        // A request or redirect has begun; neither a prior pick nor an
        // outstanding hit test may be reused for the next document.
        selection_.reset();
        child_navigation_ = base::UnguessableToken::Create();
      }
      return child_slot_ == slot;
    }
    const auto& initiator = navigation.GetInitiatorFrameToken();
    if (navigation.GetURL() != endpoint_ || !initiator ||
        content::RenderFrameHost::FromFrameToken(
            {navigation.GetInitiatorProcessId(), *initiator}) != &wrapper) {
      return false;
    }
    child_slot_ = slot;
    return true;
  }

  void Pick(double x, double y, base::OnceCallback<void(bool)> done) {
    auto* child = LiveChild();
    if (!child || pending_pick_ || !std::isfinite(x) || !std::isfinite(y) ||
        x < 0 || x > 1 || y < 0 || y > 1) {
      std::move(done).Run(false);
      return;
    }
    selection_.reset();
    pending_pick_ = std::move(done);
    pick_ = base::UnguessableToken::Create();
    pick_timeout_.Start(
        FROM_HERE, kPickTimeout,
        base::BindOnce(&PreviewFrame::FinishPick, weak_factory_.GetWeakPtr(),
                       pick_, child_navigation_, content::WeakDocumentPtr(),
                       GURL(), base::Value()));
    const auto js = base::StrCat(
        {"((x, y) => {", kPickElement, "})(", base::NumberToString(x), ",",
         base::NumberToString(y), ")"});
    child->ExecuteJavaScriptInIsolatedWorld(
        base::ASCIIToUTF16(js),
        base::BindOnce(&PreviewFrame::FinishPick, weak_factory_.GetWeakPtr(),
                       pick_, child_navigation_, child->GetWeakDocumentPtr(),
                       child->GetLastCommittedURL()),
        ISOLATED_WORLD_ID_CHROME_INTERNAL);
  }

  std::optional<VibeDevPickedElement> ReadSelection() const {
    auto* child = LiveChild();
    if (!child || !selection_ ||
        selection_->child.AsRenderFrameHostIfValid() != child ||
        selection_->url != child->GetLastCommittedURL()) {
      return std::nullopt;
    }
    return selection_->element;
  }

  void CheckListener(base::OnceCallback<void(bool)> reply) {
    if (!IsLive()) {
      Revoke();
      if (reply) {
        std::move(reply).Run(false);
      }
      return;
    }
    // At most one blocked navigation joins the periodic probe.
    if (pending_) {
      if (reply && waiting_navigation_) {
        std::move(reply).Run(false);
      } else if (reply) {
        waiting_navigation_ = std::move(reply);
      }
      return;
    }
    waiting_navigation_ = std::move(reply);
    pending_ = true;
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE,
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskPriority::USER_VISIBLE},
            base::BindOnce(
                [](base::RepeatingCallback<bool()> check) {
                  return check.Run();
                },
                listener_current_),
            base::BindOnce(&PreviewFrame::FinishCheck,
                           weak_factory_.GetWeakPtr()))) {
      Revoke();
    }
  }

 private:
  friend class content::DocumentUserData<PreviewFrame>;
  explicit PreviewFrame(content::RenderFrameHost* owner)
      : DocumentUserData(owner) {}

  content::RenderFrameHost* LiveChild() const {
    if (!IsLive() || !wrapper_slot_ || !child_slot_) {
      return nullptr;
    }
    auto* contents =
        content::WebContents::FromRenderFrameHost(&render_frame_host());
    if (!contents || contents->GetController().GetPendingEntry()) {
      return nullptr;
    }
    auto* wrapper = contents->UnsafeFindFrameByFrameTreeNodeId(*wrapper_slot_);
    auto* child = contents->UnsafeFindFrameByFrameTreeNodeId(*child_slot_);
    if (!wrapper || wrapper->GetParent() != &render_frame_host() ||
        wrapper->GetLastCommittedURL() != wrapper_ || !child ||
        child->GetParent() != wrapper || !child->IsActive() ||
        child->IsErrorDocument() || !child->IsCredentialless() ||
        !child->GetPendingCommitCrossDocumentNavigations().empty() ||
        !child->GetLastCommittedURL().SchemeIsHTTPOrHTTPS() ||
        !child->GetLastCommittedOrigin().IsSameOriginWith(endpoint_)) {
      return nullptr;
    }
    return child;
  }

  void FinishPick(base::UnguessableToken pick,
                  base::UnguessableToken child_navigation,
                  content::WeakDocumentPtr document,
                  GURL url,
                  base::Value value) {
    if (!pending_pick_ || pick_ != pick) {
      return;
    }
    pick_timeout_.Stop();
    auto* child = LiveChild();
    if (child && child_navigation_ == child_navigation &&
        document.AsRenderFrameHostIfValid() == child &&
        child->GetLastCommittedURL() == url) {
      if (auto element = DecodePick(url, std::move(value))) {
        selection_ = Selection{std::move(document), std::move(url),
                               std::move(*element)};
      }
    }
    std::move(pending_pick_).Run(selection_.has_value());
  }

  bool HasWrapperSlot() const {
    auto* contents =
        content::WebContents::FromRenderFrameHost(&render_frame_host());
    auto* frame =
        contents && wrapper_slot_
            ? contents->UnsafeFindFrameByFrameTreeNodeId(*wrapper_slot_)
            : nullptr;
    return frame && frame->GetParent() == &render_frame_host();
  }

  void PollListener() {
    if (!HasWrapperSlot()) {
      Revoke();
      return;
    }
    CheckListener({});
  }

  void ArmExpiry() {
    valid_until_ = base::TimeTicks::Now() + kProofLifetime;
    expiry_.Start(
        FROM_HERE, kProofLifetime,
        base::BindOnce(&PreviewFrame::Revoke, weak_factory_.GetWeakPtr()));
  }

  void FinishCheck(bool verified) {
    pending_ = false;
    if (!verified || !IsLive()) {
      Revoke();
      return;
    }
    ArmExpiry();
    if (waiting_navigation_) {
      std::move(waiting_navigation_).Run(true);
    }
  }

  void Revoke() {
    if (!wrapper_.is_valid()) {
      return;
    }
    IssuedFrames().erase(wrapper_);
    pending_ = false;
    poll_.Stop();
    expiry_.Stop();
    pick_timeout_.Stop();
    selection_.reset();
    weak_factory_.InvalidateWeakPtrs();
    const GURL retired = std::exchange(wrapper_, GURL());
    const auto slot = std::exchange(wrapper_slot_, std::nullopt);
    child_slot_.reset();
    if (slot) {
      // NavigationThrottle callbacks cannot synchronously destroy their own
      // navigation. Clear only the retired wrapper, never a newer occupant.
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE,
          base::BindOnce(
              [](content::WeakDocumentPtr document, content::FrameTreeNodeId id,
                 GURL retired) {
                auto* owner = document.AsRenderFrameHostIfValid();
                auto* contents =
                    owner ? content::WebContents::FromRenderFrameHost(owner)
                          : nullptr;
                auto* frame =
                    contents ? contents->UnsafeFindFrameByFrameTreeNodeId(id)
                             : nullptr;
                if (!frame || frame->GetParent() != owner ||
                    frame->GetLastCommittedURL() != retired) {
                  return;
                }
                content::NavigationController::LoadURLParams params(
                    GURL(url::kAboutBlankURL));
                params.frame_tree_node_id = id;
                contents->GetController().LoadURLWithParams(params);
              },
              render_frame_host().GetWeakDocumentPtr(), *slot, retired));
    }
    if (waiting_navigation_) {
      std::move(waiting_navigation_).Run(false);
    }
    if (pending_pick_) {
      std::move(pending_pick_).Run(false);
    }
  }

  struct Selection {
    content::WeakDocumentPtr child;
    GURL url;
    VibeDevPickedElement element;
  };

  GURL wrapper_;
  GURL endpoint_;
  std::string identity_;
  std::optional<content::FrameTreeNodeId> wrapper_slot_;
  std::optional<content::FrameTreeNodeId> child_slot_;
  base::TimeTicks valid_until_;
  base::RepeatingCallback<bool()> scope_current_;
  base::RepeatingCallback<bool()> listener_current_;
  base::OnceCallback<void(bool)> waiting_navigation_;
  base::UnguessableToken child_navigation_ = base::UnguessableToken::Create();
  base::UnguessableToken pick_;
  std::optional<Selection> selection_;
  base::OnceCallback<void(bool)> pending_pick_;
  base::OneShotTimer pick_timeout_;
  bool pending_ = false;
  base::RepeatingTimer poll_;
  base::OneShotTimer expiry_;
  base::WeakPtrFactory<PreviewFrame> weak_factory_{this};
  DOCUMENT_USER_DATA_KEY_DECL();
};

DOCUMENT_USER_DATA_KEY_IMPL(PreviewFrame);

content::RenderFrameHost* WrapperAncestor(
    content::NavigationHandle& navigation) {
  for (auto* frame = navigation.GetParentFrameOrOuterDocument(); frame;
       frame = frame->GetParentOrOuterDocument()) {
    if (IsFrameUrl(frame->GetLastCommittedURL())) {
      return frame;
    }
  }
  return nullptr;
}

bool IsNavigatingWrapper(content::NavigationHandle& navigation) {
  if (!navigation.GetParentFrameOrOuterDocument() ||
      !chrome::IsPackagedMagicanUiUrl(
          navigation.GetWebContents()->GetLastCommittedURL())) {
    return false;
  }
  auto* current = navigation.GetWebContents()->UnsafeFindFrameByFrameTreeNodeId(
      navigation.GetFrameTreeNodeId());
  return current && IsFrameUrl(current->GetLastCommittedURL());
}

class PreviewFrameThrottle final : public content::NavigationThrottle {
 public:
  explicit PreviewFrameThrottle(content::NavigationThrottleRegistry& registry)
      : NavigationThrottle(registry) {}

  const char* GetNameForLogging() override { return "VibeDevPreviewFrame"; }

  ThrottleCheckResult WillStartRequest() override { return Check(true); }
  ThrottleCheckResult WillRedirectRequest() override { return Check(true); }
  ThrottleCheckResult WillProcessResponse() override {
    if (protected_navigation_ && navigation_handle()->IsDownload()) {
      return CANCEL_AND_IGNORE;
    }
    return Check(true);
  }
  ThrottleCheckResult WillCommitWithoutUrlLoader() override {
    return Check(false);
  }

 private:
  ThrottleCheckResult Check(bool verify_child) {
    auto& navigation = *navigation_handle();
    const auto& url = navigation.GetURL();
    if (auto* wrapper = WrapperAncestor(navigation)) {
      protected_navigation_ = true;
      auto* grant = FindFrame(wrapper->GetLastCommittedURL());
      if (!grant || wrapper != navigation.GetParentFrame() ||
          !grant->AdmitChild(navigation, *wrapper)) {
        return CANCEL_AND_IGNORE;
      }
      if (!verify_child) {
        return verified_wrapper_ == wrapper->GetLastCommittedURL()
                   ? PROCEED
                   : CANCEL_AND_IGNORE;
      }
      verified_wrapper_ = GURL();
      // The grant can decline synchronously. Post the continuation so the
      // throttle has returned DEFER before Resume or cancellation.
      grant->CheckListener(base::BindOnce(
          [](base::WeakPtr<PreviewFrameThrottle> throttle, GURL wrapper_url,
             bool verified) {
            base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
                FROM_HERE,
                base::BindOnce(&PreviewFrameThrottle::FinishAdmission,
                               std::move(throttle), std::move(wrapper_url),
                               verified));
          },
          weak_factory_.GetWeakPtr(), wrapper->GetLastCommittedURL()));
      return DEFER;
    }
    if (IsFrameUrl(url)) {
      protected_navigation_ = true;
      auto* grant = FindFrame(url);
      return grant && grant->AdmitWrapper(navigation) ? PROCEED
                                                      : CANCEL_AND_IGNORE;
    }
    if (IsNavigatingWrapper(navigation)) {
      return url.IsAboutBlank() && !navigation.IsRendererInitiated()
                 ? PROCEED
                 : CANCEL_AND_IGNORE;
    }
    // This throttle was installed for a protected navigation. It must
    // never turn an originally admitted URL into an unrestricted redirect.
    return protected_navigation_ ? CANCEL_AND_IGNORE : PROCEED;
  }

  void FinishAdmission(GURL wrapper_url, bool verified) {
    if (verified) {
      verified_wrapper_ = std::move(wrapper_url);
    }
    if (verified && Check(false).action() == PROCEED) {
      Resume();
    } else {
      CancelDeferredNavigation(CANCEL_AND_IGNORE);
    }
  }

  bool protected_navigation_ = false;
  GURL verified_wrapper_;
  base::WeakPtrFactory<PreviewFrameThrottle> weak_factory_{this};
};

}  // namespace

bool IsVibeDevPreviewFramePath(std::string_view path) {
  if (path.starts_with('/')) {
    path.remove_prefix(1);
  }
  constexpr auto prefix = kFramePath.substr(1);
  return path == prefix.substr(0, prefix.size() - 1) ||
         path.starts_with(prefix);
}

GURL IssueVibeDevPreviewFrame(
    content::RenderFrameHost& owner,
    const GURL& endpoint,
    std::string identity,
    base::RepeatingCallback<bool()> scope_current,
    base::RepeatingCallback<bool()> listener_current) {
  if (!owner.IsInPrimaryMainFrame() || owner.GetParentOrOuterDocument() ||
      !chrome::IsPackagedMagicanUiUrl(owner.GetLastCommittedURL()) ||
      owner.GetLastCommittedURL().path() != "/vibe" ||
      !IsPreviewEndpoint(endpoint) || identity.empty() || !scope_current ||
      !listener_current || !scope_current.Run()) {
    return GURL();
  }
  return PreviewFrame::GetOrCreateForCurrentDocument(&owner)->Issue(
      endpoint, std::move(identity), std::move(scope_current),
      std::move(listener_current));
}

std::optional<content::URLDataSource::HtmlDocument> ReadVibeDevPreviewFrame(
    const GURL& url,
    content::BrowserContext* context) {
  auto* grant = IsFrameUrl(url) ? FindFrame(url) : nullptr;
  return grant && grant->CanServe(context) ? std::optional(grant->Document())
                                           : std::nullopt;
}

void PickVibeDevPreviewElement(content::RenderFrameHost& owner,
                               double x,
                               double y,
                               base::OnceCallback<void(bool)> done) {
  auto* grant = PreviewFrame::GetForCurrentDocument(&owner);
  if (!grant) {
    std::move(done).Run(false);
    return;
  }
  grant->Pick(x, y, std::move(done));
}

std::optional<VibeDevPickedElement> ReadVibeDevPickedElement(
    content::RenderFrameHost& owner) {
  auto* grant = PreviewFrame::GetForCurrentDocument(&owner);
  return grant ? grant->ReadSelection() : std::nullopt;
}

void MaybeAddVibeDevPreviewFrameThrottle(
    content::NavigationThrottleRegistry& registry) {
  // Also see ordinary navigations that redirect to a protected route.
  registry.AddThrottle(std::make_unique<PreviewFrameThrottle>(registry));
}

}  // namespace magican::browser_ui
