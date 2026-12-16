// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/startup/startup_document.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/location.h"
#include "base/memory/self_deleting.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/string_number_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "chrome/browser/magican/startup/startup_exchange.h"
#include "chrome/browser/magican/startup/startup_session.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/magican_feed_first_url.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/common/webui_url_constants.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/document_service.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "crypto/hash.h"
#include "mojo/public/cpp/bindings/callback_helpers.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "ui/base/page_transition_types.h"
#include "url/gurl.h"

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/startup/startup_packaged_exchange.h"
#include "chrome/browser/magican/startup/workspace_session.h"
#elif BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/startup/linux_workspace_window_session.h"
#endif

#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"

namespace magican::startup {
namespace {

RunBarFocusResolver& GetRunBarFocusResolver() {
  static base::NoDestructor<RunBarFocusResolver> resolver;
  return *resolver;
}

FloorDraftResolver& GetFloorDraftResolver() {
  static base::NoDestructor<FloorDraftResolver> resolver;
  return *resolver;
}

FloorLinkDraftResolver& GetFloorLinkDraftResolver() {
  static base::NoDestructor<FloorLinkDraftResolver> resolver;
  return *resolver;
}

bool IsFloorLinkLandingUrl(const GURL& url) {
  return chrome::IsPackagedMagicanUiUrl(url) &&
         chrome::IsMagicanFloorFocusPath(url) &&
         !chrome::IsMagicanFeedPath(url) && url.has_query() &&
         url.query_piece().size() <= 4 * chrome::kMaxMagicanFloorDraftBytes;
}

class FloorLinkLandingTracker
    : public content::WebContentsUserData<FloorLinkLandingTracker>,
      public content::WebContentsObserver {
 public:
  std::optional<GURL> Take(content::RenderFrameHost& frame) {
    if (!landing_ || landing_->document.AsRenderFrameHostIfValid() != &frame ||
        landing_->url != frame.GetLastCommittedURL() ||
        landing_->url != web_contents()->GetVisibleURL()) {
      return std::nullopt;
    }
    auto landing = std::exchange(landing_, std::nullopt);
    return std::move(landing->url);
  }

 private:
  friend class content::WebContentsUserData<FloorLinkLandingTracker>;
  explicit FloorLinkLandingTracker(content::WebContents* contents)
      : content::WebContentsUserData<FloorLinkLandingTracker>(*contents),
        content::WebContentsObserver(contents) {}

  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (!navigation->IsInPrimaryMainFrame() || !navigation->HasCommitted()) {
      return;
    }
    landing_.reset();
    if (navigation->IsSameDocument() || navigation->IsErrorPage() ||
        navigation->IsServedFromBackForwardCache() ||
        navigation->IsPrerenderedPageActivation() ||
        (navigation->IsRendererInitiated() && !navigation->HasUserGesture()) ||
        (navigation->GetPageTransition() & ui::PAGE_TRANSITION_FORWARD_BACK) ||
        ui::PageTransitionCoreTypeIs(navigation->GetPageTransition(),
                                     ui::PAGE_TRANSITION_RELOAD) ||
        !IsFloorLinkLandingUrl(navigation->GetURL())) {
      return;
    }
    auto* frame = navigation->GetRenderFrameHost();
    if (frame && frame->GetWebUI()) {
      landing_.emplace(frame->GetWeakDocumentPtr(), navigation->GetURL());
    }
  }

  struct Landing {
    content::WeakDocumentPtr document;
    GURL url;
  };

  std::optional<Landing> landing_;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(FloorLinkLandingTracker);

bool AllowDevOrigin() {
#if defined(OFFICIAL_BUILD)
  return false;
#else
  return true;
#endif
}

std::string ProfileStableId(const Profile& profile) {
  return base::HexEncodeLower(
      crypto::hash::Sha256(profile.GetPath().AsUTF8Unsafe()));
}

StartupDocument Describe(content::RenderFrameHost& frame) {
  StartupDocument document;
  auto* profile = Profile::FromBrowserContext(frame.GetBrowserContext());
  document.profile_key = reinterpret_cast<uintptr_t>(profile);
  // Non-regular profiles share the off-the-record rejection. Feed first v1
  // binds the regular profile only.
  document.off_the_record =
      !profile || profile->IsOffTheRecord() || !profile->IsRegularProfile();
  document.primary_main_frame = frame.IsInPrimaryMainFrame();
  if (content::WebContents* contents =
          content::WebContents::FromRenderFrameHost(&frame)) {
    document.visible =
        contents->GetVisibility() == content::Visibility::VISIBLE;
    const auto* browser =
        GlobalBrowserCollection::GetInstance()->FindBrowserWithTab(contents);
    // A Workspace queue is admitted only with the current native window
    // session; otherwise it remains fenced from profile-keyed authority.
#if BUILDFLAG(IS_MAC)
    if (browser && RequiresWorkspaceWindowSession(*browser)) {
      auto session = WorkspaceSessionForWindow(*browser);
      const auto* init = BrowserInitState::From(browser);
      if (session && init) {
        document.workspace_window_key = init->magican_workspace_session_key();
        document.workspace_scope = Scope{
            session->roster().login_scope.principal, session->workspace().id};
      }
      document.off_the_record = true;
    }
#elif BUILDFLAG(IS_LINUX)
    if (browser) {
      const auto* init = BrowserInitState::From(browser);
      if (init && init->RequiresMagicanWorkspaceSession()) {
        const auto key = LinuxWorkspaceWindowSession::CurrentKey(*browser);
        if (key && init->magican_workspace()) {
          document.workspace_window_key = *key;
          document.workspace_scope =
              Scope{init->magican_workspace()->principal,
                    init->magican_workspace()->workspace_id};
        }
        document.off_the_record = true;
      }
    }
#endif
  }
  document.navigation_id = frame.GetNavigationId();
  document.origin = frame.GetLastCommittedOrigin().Serialize();
  const GURL& url = frame.GetLastCommittedURL();
  document.path = std::string(url.path());
  document.query = std::string(url.query());
  return document;
}

bool IsWorkspaceQueueFeed(const StartupDocument& document, const GURL& url) {
  if (!document.off_the_record || !document.workspace_window_key ||
      !document.workspace_scope || !document.primary_main_frame ||
      !chrome::IsPackagedMagicanUiUrl(url)) {
    return false;
  }
  StartupDocument queue_feed = document;
  queue_feed.off_the_record = false;
  return IsFeedFirstDocument(queue_feed, /*allow_dev=*/false);
}

bool IsWorkspaceQueueChild(const StartupDocument& document, const GURL& url) {
  return document.off_the_record && document.workspace_window_key &&
         document.workspace_scope && document.primary_main_frame &&
         chrome::IsPackagedMagicanUiUrl(url);
}

// Blank, the new-tab page, or another welcome feed. Any other page stays.
bool IsSpareWelcomeTab(const content::WebContents& contents) {
  const GURL& url = contents.GetLastCommittedURL();
  if (!url.is_valid()) {
    return false;
  }
  if (url.IsAboutBlank()) {
    return true;
  }
  if (url == GURL(chrome::kChromeUINewTabURL) ||
      url == GURL(chrome::kChromeUINewTabPageURL)) {
    return true;
  }
  return chrome::IsMagicanFeedFirstUrl(url, /*allow_dev=*/false);
}

class FeedFirstDocument final
    : public content::DocumentService<chrome::mojom::MagicanFeedFirst>,
      private content::WebContentsObserver {
 public:
  FeedFirstDocument(
      content::RenderFrameHost& frame,
      mojo::PendingReceiver<chrome::mojom::MagicanFeedFirst> receiver,
      base::SelfDeletingPassKey key)
      : DocumentService(frame, std::move(receiver), key),
        WebContentsObserver(content::WebContents::FromRenderFrameHost(&frame)),
        profile_key_(reinterpret_cast<uintptr_t>(
            Profile::FromBrowserContext(frame.GetBrowserContext()))),
        workspace_key_(Describe(frame).workspace_window_key) {
    listener_ = GetStartupSession().AddListener(base::BindRepeating(
        &FeedFirstDocument::OnSession, weak_factory_.GetWeakPtr()));
  }

 private:
  ~FeedFirstDocument() override {
#if BUILDFLAG(IS_MAC)
    custody_document_->data.store(false);
#endif
    weak_factory_.InvalidateWeakPtrs();
    if (workspace_key_) {
      EndWorkspaceQueueNavigation();
    }
    // The current navigation may already be the replacement. Retire only
    // sources previously attached to this document's queue operations.
    for (const int64_t navigation_id : queue_source_navigations_) {
      if (workspace_key_) {
        GetStartupSession().RetireWorkspaceQueuedSource(*workspace_key_,
                                                        navigation_id);
      } else {
        GetStartupSession().RetireQueuedDevSource(profile_key_, navigation_id);
      }
    }
    // The worker reply is dropped with these weak pointers. Once that
    // post has started, document end still supplies the minted id. A
    // minted claim whose post has not started is demoted only.
    if (inflight_claim_navigation_ != 0) {
      if (claim_post_started_) {
        if (!workspace_key_) {
          GetStartupSession().NoteRetiredNavigation(profile_key_,
                                                    inflight_claim_navigation_);
        }
      }
      if (workspace_key_) {
        GetStartupSession().DemoteWorkspaceSendingQueueClaims(
            *workspace_key_, inflight_claim_navigation_);
      } else {
        GetStartupSession().DemoteSendingQueueClaims(
            profile_key_, inflight_claim_navigation_);
      }
    }
    if (listener_ != 0) {
      GetStartupSession().RemoveListener(listener_);
    }
  }

  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (!navigation->IsInPrimaryMainFrame() || !navigation->HasCommitted()) {
      return;
    }
    const int64_t current = navigation->GetRenderFrameHost()->GetNavigationId();
    if (workspace_navigation_ && workspace_navigation_ != current) {
      EndWorkspaceQueueNavigation();
    }
    std::erase_if(queue_source_navigations_, [&](int64_t old_source) {
      if (old_source == current) {
        return false;
      }
      if (workspace_key_) {
        GetStartupSession().RetireWorkspaceQueuedSource(*workspace_key_,
                                                        old_source);
      } else {
        GetStartupSession().RetireQueuedDevSource(profile_key_, old_source);
      }
      return true;
    });
    // The old document can stay alive in the back-forward cache. Its
    // direct lease needs reconciliation before another source can send.
    if (direct_dev_claim_ && inflight_claim_navigation_ != current) {
      if (workspace_key_) {
        GetStartupSession().DemoteWorkspaceSendingQueueClaims(
            *workspace_key_, inflight_claim_navigation_);
      } else {
        GetStartupSession().DemoteSendingQueueClaims(
            profile_key_, inflight_claim_navigation_);
      }
      inflight_claim_navigation_ = 0;
      direct_dev_claim_ = false;
    }
    ScheduleWorkspaceQueue(base::TimeDelta());
  }

  void OnVisibilityChanged(content::Visibility visibility) override {
    if (visibility == content::Visibility::VISIBLE) {
      ScheduleWorkspaceQueue(base::TimeDelta());
    } else if (workspace_claim_live_) {
      workspace_claim_live_->data.store(false);
    }
  }

  StartupDocument Current() const { return Describe(render_frame_host()); }

  bool IsCurrentWorkspaceQueueDocument() const {
    return workspace_key_ && QueueDocumentIsCurrent(Current());
  }

  bool QueueDocumentIsCurrent(const StartupDocument& document) const {
    return document.workspace_window_key == workspace_key_ &&
           (!workspace_key_ ||
            IsWorkspaceQueueFeed(document,
                                 render_frame_host().GetLastCommittedURL()));
  }

  WorkspaceQueueAccess WorkspaceAccess() const {
    if (!IsCurrentWorkspaceQueueDocument()) {
      return {};
    }
    auto* contents =
        content::WebContents::FromRenderFrameHost(&render_frame_host());
    const auto* browser =
        contents ? GlobalBrowserCollection::GetInstance()->FindBrowserWithTab(
                       contents)
                 : nullptr;
    if (!browser) {
      return {};
    }
#if BUILDFLAG(IS_MAC)
    auto child = WorkspaceSessionForWindow(*browser);
    return child ? child->StartupQueueAccess() : WorkspaceQueueAccess();
#elif BUILDFLAG(IS_LINUX)
    return LinuxWorkspaceWindowSession::BindStartupQueueAccess(*browser,
                                                               *workspace_key_);
#else
    return {};
#endif
  }

  void EndWorkspaceQueueNavigation() {
    if (workspace_claim_live_) {
      workspace_claim_live_->data.store(false);
    }
    workspace_queue_timer_.Stop();
    const int64_t navigation = std::exchange(workspace_navigation_, 0);
    if (!navigation) {
      return;
    }
    GetStartupSession().DemoteWorkspaceSendingQueueClaims(*workspace_key_,
                                                          navigation);
    if (!workspace_retire_children_.empty()) {
      base::ThreadPool::PostTask(
          FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
          base::BindOnce(
              [](std::vector<scoped_refptr<WorkspaceQueueChildPin>> pins,
                 int64_t navigation) {
                std::vector<WorkspaceQueueTransport> retired;
                for (const auto& pin : pins) {
                  const auto child = pin->Read();
                  if (child && std::ranges::find(retired, child->transport) ==
                                   retired.end()) {
                    RetireWorkspaceQueueNavigation(child->transport,
                                                   navigation);
                    retired.push_back(child->transport);
                  }
                }
              },
              std::exchange(workspace_retire_children_, {}), navigation));
    }
  }

  void ScheduleWorkspaceQueue(base::TimeDelta delay) {
    if (!workspace_key_ || workspace_claim_live_ ||
        !IsCurrentWorkspaceQueueDocument() || !Current().visible) {
      return;
    }
    workspace_queue_timer_.Start(FROM_HERE, delay, this,
                                 &FeedFirstDocument::DrainWorkspaceQueue);
  }

  void DrainWorkspaceQueue() {
    auto access = WorkspaceAccess();
    if (!access.probe || workspace_claim_live_ || !Current().visible) {
      return;
    }
    auto decision = GetStartupSession().BeginNextWorkspaceQueueClaim(Current());
    if (decision.workspace_claim) {
      StartWorkspaceQueueClaim(std::move(*decision.workspace_claim),
                               std::move(access), {});
    }
  }

  void StartWorkspaceQueueClaim(WorkspaceQueueClaim claim,
                                WorkspaceQueueAccess access,
                                QueueClaimCallback reply) {
    const auto document = Current();
    if (!access.probe || workspace_claim_live_ || !document.visible ||
        !render_frame_host().IsActive() ||
        document.navigation_id != claim.current_navigation) {
      auto page = GetStartupSession().FinishWorkspaceQueueClaim(
          *workspace_key_, claim.lease,
          {.stage = claim.checking ? "checking" : "queued"});
      if (reply) {
        std::move(reply).Run(std::move(page));
      }
      return;
    }
    workspace_navigation_ = claim.current_navigation;
    if (!claim.checking && claim.child &&
        std::ranges::find(workspace_retire_children_, claim.child) ==
            workspace_retire_children_.end()) {
      workspace_retire_children_.push_back(claim.child);
    }
    workspace_claim_live_ =
        base::MakeRefCounted<CustodyLiveness>(std::in_place, true);
    auto live = base::BindRepeating(
        [](scoped_refptr<CustodyLiveness> live) { return live->data.load(); },
        workspace_claim_live_);
    const auto lease = claim.lease;
    const auto navigation = claim.current_navigation;
    const bool checking = claim.checking;
    if (!reply) {
      reply = base::BindOnce([](std::string) {});
    }
    auto [done, refused] =
        base::SplitOnceCallback(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
            std::move(reply), std::string()));
    if (!base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE,
            {base::MayBlock(), base::WithBaseSyncPrimitives(),
             base::TaskPriority::USER_VISIBLE},
            base::BindOnce(&RunWorkspaceQueueClaim, std::move(access),
                           std::move(live), std::move(claim)),
            base::BindOnce(&FeedFirstDocument::OnWorkspaceQueueClaim,
                           weak_factory_.GetWeakPtr(), lease, navigation,
                           std::move(done)))) {
      OnWorkspaceQueueClaim(lease, navigation, std::move(refused),
                            {.stage = checking ? "checking" : "queued"});
    }
  }

  void OnWorkspaceQueueClaim(std::string lease,
                             int64_t navigation,
                             QueueClaimCallback reply,
                             WorkspaceQueueResult result) {
    auto live = std::exchange(workspace_claim_live_, nullptr);
    const auto document = Current();
    std::string page;
    if (document.workspace_window_key == workspace_key_ &&
        document.navigation_id == navigation) {
      if ((!live || !live->data.load()) && result.stage == "noted") {
        result.stage = "queued";
      }
      page = GetStartupSession().FinishWorkspaceQueueClaim(*workspace_key_,
                                                           lease, result);
    }
    if (client_.is_bound()) {
      client_->ContextChanged();
    }
    std::move(reply).Run(std::move(page));
    // The next observation retries the exact row, or picks the next head.
    ScheduleWorkspaceQueue(result.stage == "accepted" ? base::TimeDelta()
                                                      : base::Seconds(3));
  }

  void OnSession(uintptr_t profile_key, bool auth_lost) {
    if (profile_key != profile_key_ || !client_.is_bound()) {
      return;
    }
    // SignOut, RetireCredential and Retry run on the UI thread while the
    // renderer is blocked in that call. Delivering here lets the page call
    // read() before this method returns, and the UI thread cannot answer.
    // The sync reply is written when this method returns; the event follows.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&FeedFirstDocument::DeliverSession,
                                  weak_factory_.GetWeakPtr(), auth_lost));
  }

  void DeliverSession(bool auth_lost) {
    if (!client_.is_bound()) {
      return;
    }
    if (auth_lost && !workspace_key_) {
      client_->AuthLost();
    }
    const auto current = Current();
    const bool profile_feed = IsFeedFirstDocument(current, AllowDevOrigin());
    const bool workspace_queue_feed = IsWorkspaceQueueFeed(
        current, render_frame_host().GetLastCommittedURL());
    if (!profile_feed && !workspace_queue_feed) {
      return;
    }
    client_->ContextChanged();
#if BUILDFLAG(IS_MAC)
    if (profile_feed && IsPackaged()) {
      StartPackaged(false);
    }
#endif
  }

#if BUILDFLAG(IS_MAC)
  bool IsPackaged() const {
    return chrome::IsPackagedMagicanUiUrl(
        render_frame_host().GetLastCommittedURL());
  }

  CustodyOwner Owner() const {
    auto* profile =
        Profile::FromBrowserContext(render_frame_host().GetBrowserContext());
    return MakeCustodyOwner(profile->GetPath());
  }

  bool StartPackaged(bool explicit_retry) {
    return StartPackagedAcquisition(
        Owner(), profile_key_, custody_document_,
        base::BindRepeating(
            [](base::WeakPtr<FeedFirstDocument> document, int64_t navigation) {
              return document && document->IsPackaged() &&
                     document->render_frame_host().IsActive() &&
                     document->Current().navigation_id == navigation &&
                     IsFeedFirstDocument(document->Current(), AllowDevOrigin());
            },
            weak_factory_.GetWeakPtr(), Current().navigation_id),
        explicit_retry);
  }
#endif

  void ReadWelcomeCompletion(ReadWelcomeCompletionCallback reply) override {
#if BUILDFLAG(IS_MAC)
    const auto document = Current();
    if (IsPackaged() && render_frame_host().IsActive() &&
        IsFeedFirstDocument(document, /*allow_dev=*/false) &&
        !welcome_completion_pending_) {
      auto proof = GetStartupSession().GetWelcomeProfileProof(profile_key_);
      if (!proof) {
        StartPackaged(false);
      } else {
        auto owner = Owner();
        auto ticket = ObserveCustody(owner);
        ticket.document = custody_document_;
        welcome_completion_pending_ = true;
        auto callbacks = base::SplitOnceCallback(base::BindOnce(
            &FeedFirstDocument::OnWelcomeCompletion, weak_factory_.GetWeakPtr(),
            document.navigation_id, *proof, std::move(reply)));
        if (!base::ThreadPool::PostTaskAndReplyWithResult(
                FROM_HERE,
                {base::MayBlock(), base::WithBaseSyncPrimitives(),
                 base::TaskPriority::USER_VISIBLE},
                base::BindOnce(&FetchWelcomeProfile, std::move(owner), ticket,
                               *proof, kWelcomeProfileCompletionPath,
                               std::nullopt),
                std::move(callbacks.first))) {
          std::move(callbacks.second).Run(std::nullopt);
        }
        return;
      }
    }
#endif
    std::move(reply).Run(std::string());
  }

#if BUILDFLAG(IS_MAC)
  void OnWelcomeCompletion(int64_t navigation,
                           StartupSession::WelcomeProfileProof proof,
                           ReadWelcomeCompletionCallback reply,
                           std::optional<credential::InboundHttp> response) {
    welcome_completion_pending_ = false;
    const auto document = Current();
    if (!response || response->status != 200 || !IsPackaged() ||
        !render_frame_host().IsActive() ||
        document.navigation_id != navigation ||
        !IsFeedFirstDocument(document, /*allow_dev=*/false) ||
        GetStartupSession().GetWelcomeProfileProof(profile_key_) != proof) {
      std::move(reply).Run(std::string());
      return;
    }
    const auto payload =
        base::JSONReader::ReadDict(response->body, base::JSON_PARSE_RFC);
    const auto* timestamp = payload ? payload->Find("completed_at") : nullptr;
    std::string result;
    if (timestamp && timestamp->is_none() && payload->size() == 1) {
      result = R"({"completed_at":null})";
    } else if (payload && timestamp) {
      const auto at = timestamp->GetIfDouble();
      const auto* engine = payload->FindString("engine_id");
      const auto* setup = payload->FindString("setup_id");
      if (at && *at > 0 && *at <= 9007199254740991.0 &&
          std::trunc(*at) == *at && engine && !engine->empty() &&
          engine->size() <= 128 && setup && !setup->empty() &&
          setup->size() <= 128) {
        result = base::WriteJson(base::DictValue()
                                     .Set("completed_at", *at)
                                     .Set("engine_id", *engine)
                                     .Set("setup_id", *setup))
                     .value_or(std::string());
      }
    }
    std::move(reply).Run(result);
  }
#endif

  void Attach(mojo::PendingRemote<chrome::mojom::MagicanFeedFirstClient> client,
              AttachCallback reply) override {
    client_.reset();
    if (client) {
      client_.Bind(std::move(client));
    }
    const StartupDocument document = Current();
    const bool workspace_queue_feed = IsWorkspaceQueueFeed(
        document, render_frame_host().GetLastCommittedURL());
    std::move(reply).Run(IsStartupSurface(document, AllowDevOrigin()),
                         IsFeedFirstDocument(document, AllowDevOrigin()) ||
                             workspace_queue_feed);
    if (IsFeedFirstDocument(document, AllowDevOrigin())) {
#if BUILDFLAG(IS_MAC)
      if (IsPackaged()) {
        StartPackaged(false);
        return;
      }
#endif
      const StartupSession::FeedAttachPlan plan =
          GetStartupSession().OnFeedAttach(profile_key_,
                                           document.navigation_id);
      if (plan.retire) {
        DeliverPendingRetire(profile_key_);
      } else {
        if (plan.cold) {
          StartOfflineGrantExchange(profile_key_);
        }
        if (plan.revalidate) {
          StartOfflineGrantRevalidate(profile_key_, document.navigation_id);
        }
      }
    }
    if (workspace_queue_feed) {
      ScheduleWorkspaceQueue(base::TimeDelta());
    }
  }

  void Admit(AdmitCallback reply) override {
    const StartupDocument document = Current();
    const bool workspace_queue_feed = IsWorkspaceQueueFeed(
        document, render_frame_host().GetLastCommittedURL());
    std::move(reply).Run(IsStartupSurface(document, AllowDevOrigin()),
                         IsFeedFirstDocument(document, AllowDevOrigin()) ||
                             workspace_queue_feed);
  }

  void Read(ReadCallback reply) override {
    StartupDocument document = Current();
    const bool allow_dev = AllowDevOrigin();
    const FeedReadKind kind = ClassifyFeedRead(document, allow_dev);
    if (kind == FeedReadKind::kDenied) {
      std::move(reply).Run(std::string());
      return;
    }
    bool native_composer = false;
    // Other admitted app pages receive window presentation only.
    if (auto* contents =
            content::WebContents::FromRenderFrameHost(&render_frame_host())) {
      const auto* window =
          BrowserWindow::FindBrowserWindowWithWebContents(contents);
      document.native_left_loom = window && window->IsLeftLoomRailReserved();
      native_composer = window &&
                        chrome::IsPackagedMagicanUiUrl(
                            render_frame_host().GetLastCommittedURL()) &&
                        window->CanReplyFromComposer(*contents);
      document.native_composer = native_composer;
    }
    if (kind == FeedReadKind::kReservation) {
      std::move(reply).Run(
          LoomReservationJson(document.native_left_loom, native_composer));
      return;
    }
    std::move(reply).Run(GetStartupSession().ContextJson(document, allow_dev,
                                                         base::Time::Now()));
  }

  void AllowsSaved(const std::string& authority,
                   const std::string& revision,
                   AllowsSavedCallback reply) override {
    if (workspace_key_) {
      std::move(reply).Run(false);
      return;
    }
    std::move(reply).Run(GetStartupSession().AllowsSaved(
        Current(), AllowDevOrigin(), authority, revision, base::Time::Now()));
  }

  void ClaimLaunch(ClaimLaunchCallback reply) override {
    if (workspace_key_) {
      std::move(reply).Run(false);
      return;
    }
    std::move(reply).Run(
        GetStartupSession().ClaimLaunch(Current(), AllowDevOrigin()));
  }

  void SignOut(bool logout,
               const std::string& expected_bearer,
               SignOutCallback reply) override {
    if (workspace_key_) {
      std::move(reply).Run(chrome::mojom::StartupRetirementResult::kFailed);
      return;
    }
    using Result = chrome::mojom::StartupRetirementResult;
#if BUILDFLAG(IS_MAC)
    if (IsPackaged()) {
      if (!IsStartupSurface(Current(), AllowDevOrigin()) ||
          !render_frame_host().IsActive() || expected_bearer.empty() ||
          expected_bearer.size() > 4096) {
        std::move(reply).Run(Result::kFailed);
        return;
      }
      RetirePackagedCredential(
          Owner(), profile_key_, crypto::hash::Sha256(expected_bearer), logout,
          base::BindOnce(
              [](SignOutCallback reply, CustodyResult result) {
                if (result == CustodyResult::kRetired) {
                  std::move(reply).Run(Result::kRetired);
                } else if (result == CustodyResult::kStale) {
                  std::move(reply).Run(Result::kStale);
                } else {
                  std::move(reply).Run(Result::kFailed);
                }
              },
              std::move(reply)));
      return;
    }
#endif
    std::move(reply).Run(
        GetStartupSession().SignOut(Current(), AllowDevOrigin())
            ? Result::kRetired
            : Result::kFailed);
  }

  void RetireCredential(const std::string& expected_bearer,
                        RetireCredentialCallback reply) override {
    if (workspace_key_) {
      std::move(reply).Run(false);
      return;
    }
#if BUILDFLAG(IS_MAC)
    if (IsPackaged()) {
      if (!IsStartupSurface(Current(), AllowDevOrigin()) ||
          !render_frame_host().IsActive() || expected_bearer.empty() ||
          expected_bearer.size() > 4096) {
        std::move(reply).Run(false);
        return;
      }
      RetirePackagedCredential(
          Owner(), profile_key_, crypto::hash::Sha256(expected_bearer), false,
          base::BindOnce(
              [](RetireCredentialCallback reply, CustodyResult result) {
                std::move(reply).Run(result == CustodyResult::kRetired);
              },
              std::move(reply)));
      return;
    }
#endif
    std::move(reply).Run(GetStartupSession().RetireCredential(
        Current(), AllowDevOrigin(), expected_bearer));
  }

  void QueueRead(QueueReadCallback reply) override {
    const auto document = Current();
    if (!QueueDocumentIsCurrent(document)) {
      std::move(reply).Run("[]");
      return;
    }
    std::move(reply).Run(
        GetStartupSession().ReadStartupQueue(document, AllowDevOrigin()));
  }

  void QueueEnqueue(const std::string& kind,
                    const std::string& text,
                    const std::string& authority,
                    bool has_scope,
                    const std::string& principal,
                    const std::string& workspace,
                    QueueEnqueueCallback reply) override {
    const auto document = Current();
    if (!QueueDocumentIsCurrent(document) ||
        (workspace_key_ &&
         (!document.visible || !render_frame_host().IsActive()))) {
      std::move(reply).Run(false);
      return;
    }
    if (kind == "connect") {
      auto& frame = render_frame_host();
      const bool initial =
          text == "fd3-start:whatsapp" || text == "fd3-start:telegram";
      const bool feed_document =
          workspace_key_ ? IsCurrentWorkspaceQueueDocument()
                         : IsFeedFirstDocument(document, /*allow_dev=*/false);
      if (!has_scope || !feed_document ||
          (workspace_key_ &&
           document.workspace_scope != Scope{principal, workspace}) ||
          !document.visible || !frame.IsActive() ||
          (!initial && !frame.ConsumeTransientUserActivation())) {
        std::move(reply).Run(false);
        return;
      }
    }
    std::optional<Scope> scope;
    if (workspace_key_) {
      // Bind every Workspace row to the native child scope even when the
      // page has no Personal startup grant to provide a scope.
      if (has_scope &&
          document.workspace_scope != Scope{principal, workspace}) {
        std::move(reply).Run(false);
        return;
      }
      scope = document.workspace_scope;
    } else if (has_scope) {
      scope = Scope{principal, workspace};
    }
    const bool accepted = GetStartupSession().EnqueueStartupRequest(
        document, AllowDevOrigin(), kind, text, authority, std::move(scope));
    if (accepted && workspace_key_) {
      queue_source_navigations_.insert(document.navigation_id);
      ScheduleWorkspaceQueue(base::TimeDelta());
    }
    std::move(reply).Run(accepted);
  }

  void QueueEnqueueDev(const std::string& text,
                       const std::string& project_id,
                       const std::string& authority,
                       const std::string& principal,
                       const std::string& workspace,
                       QueueEnqueueDevCallback reply) override {
    if (workspace_key_) {
      std::move(reply).Run(false);
      return;
    }
    auto& frame = render_frame_host();
    const auto document = Current();
    const bool accepted =
        QueueDocumentIsCurrent(document) &&
        IsFeedFirstDocument(document, /*allow_dev=*/false) &&
        document.visible && frame.IsActive() &&
        frame.ConsumeTransientUserActivation() &&
        GetStartupSession().EnqueueStartupRequest(
            document, /*allow_dev=*/false, "dev", text, authority,
            Scope{principal, workspace}, project_id);
    if (accepted) {
      queue_source_navigations_.insert(document.navigation_id);
    }
    std::move(reply).Run(accepted);
  }

  void QueueInspect(const std::string& id,
                    const std::string& authority,
                    QueueInspectCallback reply) override {
    const auto document = Current();
    if (!QueueDocumentIsCurrent(document)) {
      std::move(reply).Run(false, std::string());
      return;
    }
    std::optional<std::string> text = GetStartupSession().InspectStartupRequest(
        document, AllowDevOrigin(), id, authority);
    if (!text) {
      std::move(reply).Run(false, std::string());
      return;
    }
    std::move(reply).Run(true, std::move(*text));
  }

  void QueueCancel(const std::string& id,
                   const std::string& authority,
                   QueueCancelCallback reply) override {
    const auto document = Current();
    if (!QueueDocumentIsCurrent(document)) {
      std::move(reply).Run(false);
      return;
    }
    if (workspace_key_) {
      auto cancel = GetStartupSession().BeginWorkspaceQueueCancel(document, id);
      if (!cancel) {
        std::move(reply).Run(false);
        return;
      }
      if (!cancel->transport || cancel->note_only_connect) {
        if (cancel->transport) {
          // No Connect proof was handed out. Retire the old note without
          // making the next user attempt wait for an obsolete child.
          base::ThreadPool::PostTask(
              FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
              base::BindOnce(
                  [](WorkspaceQueueTransport transport, std::string id) {
                    CancelWorkspaceQueueRequest(transport, std::move(id));
                  },
                  std::move(cancel->transport), id));
        }
        GetStartupSession().FinishWorkspaceQueueCancel(*workspace_key_, id);
        ScheduleWorkspaceQueue(base::TimeDelta());
        std::move(reply).Run(true);
        return;
      }
      auto [done, refused] = base::SplitOnceCallback(
          mojo::WrapCallbackWithDefaultInvokeIfNotRun(std::move(reply), false));
      if (!base::ThreadPool::PostTaskAndReplyWithResult(
              FROM_HERE, {base::MayBlock(), base::WithBaseSyncPrimitives()},
              base::BindOnce(&CancelWorkspaceQueueRequest,
                             std::move(cancel->transport), id),
              base::BindOnce(
                  [](base::WeakPtr<FeedFirstDocument> document,
                     base::UnguessableToken window, std::string id,
                     QueueCancelCallback reply, bool canceled) {
                    if (canceled) {
                      GetStartupSession().FinishWorkspaceQueueCancel(window,
                                                                     id);
                      if (document) {
                        document->ScheduleWorkspaceQueue(base::TimeDelta());
                      }
                    }
                    std::move(reply).Run(canceled);
                  },
                  weak_factory_.GetWeakPtr(), *workspace_key_, id,
                  std::move(done)))) {
        std::move(refused).Run(false);
      }
      return;
    }
    std::move(reply).Run(GetStartupSession().CancelStartupRequest(
        document, AllowDevOrigin(), id, authority));
  }

  void QueueBind(const std::string& id,
                 const std::string& authority,
                 const std::string& principal,
                 const std::string& workspace,
                 QueueBindCallback reply) override {
    const auto document = Current();
    if (!QueueDocumentIsCurrent(document)) {
      std::move(reply).Run(false);
      return;
    }
    const bool bound = GetStartupSession().BindStartupRequest(
        document, AllowDevOrigin(), id, authority, Scope{principal, workspace});
    if (bound) {
      queue_source_navigations_.insert(document.navigation_id);
      ScheduleWorkspaceQueue(base::TimeDelta());
    }
    std::move(reply).Run(bound);
  }

  void QueueRefreshSource(const std::string& id,
                          const std::string& authority,
                          const std::string& principal,
                          const std::string& workspace,
                          QueueRefreshSourceCallback reply) override {
    const auto document = Current();
    if (!QueueDocumentIsCurrent(document)) {
      std::move(reply).Run(false);
      return;
    }
    const Scope scope{principal, workspace};
    const bool refreshed =
        document.workspace_window_key
            ? document.visible && render_frame_host().IsActive() &&
                  GetStartupSession().RefreshWorkspaceStartupSource(document,
                                                                    id, scope)
            : GetStartupSession().RefreshStartupSource(
                  document, AllowDevOrigin(), id, authority, scope);
    if (refreshed) {
      queue_source_navigations_.insert(document.navigation_id);
      ScheduleWorkspaceQueue(base::TimeDelta());
    }
    std::move(reply).Run(refreshed);
  }

  void QueueClaim(const std::string& id,
                  const std::string& stage,
                  const std::string& authority,
                  const std::string& principal,
                  const std::string& workspace,
                  QueueClaimCallback reply) override {
    const StartupDocument document = Current();
    if (!QueueDocumentIsCurrent(document)) {
      std::move(reply).Run(std::string());
      return;
    }
    QueueClaimDecision decision = GetStartupSession().BeginQueueClaim(
        document, AllowDevOrigin(), id, stage, authority, principal, workspace,
        document.navigation_id);
    if (decision.workspace_claim) {
      StartWorkspaceQueueClaim(std::move(*decision.workspace_claim),
                               WorkspaceAccess(), std::move(reply));
      return;
    }
    if (decision.send != QueueClaimSend::kPost) {
      if (decision.send == QueueClaimSend::kDirectDev) {
        if (stage == "queued") {
          queue_source_navigations_.insert(decision.navigation_id);
        }
        inflight_claim_navigation_ = decision.navigation_id;
        claim_post_started_ = false;
        direct_dev_claim_ = true;
      }
      std::move(reply).Run(std::move(decision.page_json));
      return;
    }
    const int64_t minted = decision.navigation_id;
    inflight_claim_navigation_ = minted;
    claim_post_started_ = false;
    direct_dev_claim_ = false;
    // A committed navigation can land before the worker sends. Recheck
    // on this sequence and drop the claim without retiring it.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&FeedFirstDocument::SendQueueClaimIfCurrent,
                                  weak_factory_.GetWeakPtr(), std::string(id),
                                  minted, std::move(decision.wire_json),
                                  mojo::WrapCallbackWithDefaultInvokeIfNotRun(
                                      std::move(reply), std::string())));
  }

  void SendQueueClaimIfCurrent(std::string id,
                               int64_t minted,
                               std::string wire_json,
                               QueueClaimCallback reply) {
    const StartupDocument current = Current();
    if (current.navigation_id != minted || !QueueDocumentIsCurrent(current)) {
      inflight_claim_navigation_ = 0;
      claim_post_started_ = false;
      GetStartupSession().DiscardUnsentQueueClaim(profile_key_, id);
      std::move(reply).Run(std::string());
      return;
    }
    // Set before the post. The worker is not bound to this document, so
    // teardown can record the id even when the reply never lands.
    claim_post_started_ = true;
    const bool feed_first_header = GetStartupSession().offline_grants_enabled();
    base::OnceCallback<std::optional<int>()> post;
#if BUILDFLAG(IS_MAC)
    if (IsPackaged()) {
      const auto owner = Owner();
      post = base::BindOnce(&PostPackagedClaim, owner, ObserveCustody(owner),
                            std::move(wire_json), feed_first_header);
    } else
#endif
    {
      post = base::BindOnce(&PostDocumentClaimBlocking, std::move(wire_json),
                            feed_first_header);
    }
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE,
        {base::MayBlock(), base::WithBaseSyncPrimitives(),
         base::TaskPriority::USER_VISIBLE},
        std::move(post),
        base::BindOnce(&FeedFirstDocument::OnQueueClaim,
                       weak_factory_.GetWeakPtr(), std::move(id), minted,
                       std::move(reply)));
  }

  void OnQueueClaim(std::string id,
                    int64_t minted_navigation,
                    QueueClaimCallback reply,
                    std::optional<int> status) {
    std::move(reply).Run(GetStartupSession().FinishQueueClaim(
        profile_key_, id, minted_navigation, Current().navigation_id, status));
  }

  void QueueFinish(const std::string& lease,
                   const std::string& stage,
                   const std::string& receipt_id,
                   QueueFinishCallback reply) override {
    if (QueueDocumentIsCurrent(Current())) {
      if (workspace_key_) {
        GetStartupSession().FinishWorkspaceStartupRequest(
            *workspace_key_, lease, stage, receipt_id);
        ScheduleWorkspaceQueue(base::TimeDelta());
      } else {
        GetStartupSession().FinishStartupRequest(profile_key_, lease, stage,
                                                 receipt_id);
      }
    }
    std::move(reply).Run();
  }

  void Retry(const std::string& generation, RetryCallback reply) override {
    if (workspace_key_) {
      std::move(reply).Run(false);
      return;
    }
#if BUILDFLAG(IS_MAC)
    if (IsPackaged() &&
        GetStartupSession().acquisition_state(profile_key_) ==
            StartupSession::AcquisitionState::kRetry &&
        generation == GetStartupSession().RecoveryGeneration(profile_key_)) {
      std::move(reply).Run(StartPackaged(true));
      return;
    }
#endif
    // Accept or reject from memory. S1 owns the supervisor attempt. A stale
    // generation, origin, subframe or off-the-record document is rejected.
    std::move(reply).Run(
        GetStartupSession().Retry(Current(), AllowDevOrigin(), generation));
  }

  void FocusAddressBar(FocusAddressBarCallback reply) override;
  void FocusComposerBar(FocusComposerBarCallback reply) override;
  void OpenFloorDraft(const std::string& text,
                      OpenFloorDraftCallback reply) override;
  void OpenFloorLinkDraft(OpenFloorLinkDraftCallback reply) override;
  void FocusRunBar(chrome::mojom::RunBarMode mode,
                   FocusRunBarCallback reply) override;
  void BrowseWelcomeTab(BrowseWelcomeTabCallback reply) override;
  void ReturnToWelcomeStage(ReturnToWelcomeStageCallback reply) override;

  struct WelcomeTabGate {
    bool allowed = false;
    BrowserWindow* window = nullptr;
  };
  // Closes spare welcome tabs when every other tab is one. A page that is
  // already open stays, and nothing closes in that case.
  WelcomeTabGate CollapseSpareWelcomeTabs();

  const uintptr_t profile_key_;
  const std::optional<base::UnguessableToken> workspace_key_;
  base::OneShotTimer workspace_queue_timer_;
  std::vector<scoped_refptr<WorkspaceQueueChildPin>> workspace_retire_children_;
  scoped_refptr<CustodyLiveness> workspace_claim_live_;
  int64_t workspace_navigation_ = 0;
#if BUILDFLAG(IS_MAC)
  bool welcome_completion_pending_ = false;
  const scoped_refptr<CustodyLiveness> custody_document_ =
      base::MakeRefCounted<CustodyLiveness>(std::in_place, true);
#endif
  // Navigation id of a claim this document minted and has not discarded.
  // Teardown demotes that row. It records the id only after the post.
  int64_t inflight_claim_navigation_ = 0;
  std::set<int64_t> queue_source_navigations_;
  bool direct_dev_claim_ = false;
  // True once PostDocumentClaim has been handed to the worker.
  bool claim_post_started_ = false;
  uint64_t listener_ = 0;
  mojo::Remote<chrome::mojom::MagicanFeedFirstClient> client_;
  base::WeakPtrFactory<FeedFirstDocument> weak_factory_{this};
};

void FeedFirstDocument::FocusComposerBar(FocusComposerBarCallback reply) {
  if (workspace_key_) {
    std::move(reply).Run(false);
    return;
  }
  auto& frame = render_frame_host();
  const auto document = Current();
#if BUILDFLAG(IS_MAC)
  const bool packaged = IsPackaged();
#else
  const bool packaged =
      chrome::IsPackagedMagicanUiUrl(frame.GetLastCommittedURL());
#endif
  // The browser admits the page, not the payload: only a visible, active
  // packaged document on a floor-focus path (feed or chat family) may ask
  // its window's floor bar to take focus.
  if (!packaged || !document.visible || !frame.IsActive() ||
      !frame.IsInPrimaryMainFrame() ||
      !chrome::IsMagicanFloorFocusPath(frame.GetLastCommittedURL())) {
    std::move(reply).Run(false);
    return;
  }
  std::move(reply).Run(FocusFloorBarFromPage(frame));
}

void FeedFirstDocument::OpenFloorDraft(const std::string& text,
                                       OpenFloorDraftCallback reply) {
  if (workspace_key_) {
    std::move(reply).Run(false);
    return;
  }
  auto& frame = render_frame_host();
  const auto document = Current();
#if BUILDFLAG(IS_MAC)
  const bool packaged = IsPackaged();
#else
  const bool packaged =
      chrome::IsPackagedMagicanUiUrl(frame.GetLastCommittedURL());
#endif
  // The same page admission as FocusComposerBar, plus the words check and a
  // live gesture. The registered Composer resolves the floor window (origin,
  // active normal window, active tab, regular profile), consumes the gesture
  // and fills the draft; it never sends. Where the draft lease cannot be
  // granted (Linux, see MagicanFloorDraftAdvertised) the composer registers
  // no resolver, so a stray call is refused here.
  auto resolver = GetFloorDraftResolver();
  if (!packaged || !document.visible || !frame.IsActive() ||
      !frame.IsInPrimaryMainFrame() ||
      !chrome::IsMagicanFloorFocusPath(frame.GetLastCommittedURL()) ||
      !chrome::IsMagicanFloorDraftText(text) ||
      !frame.HasTransientUserActivation() || !resolver) {
    std::move(reply).Run(false);
    return;
  }
  resolver.Run(frame, text, std::move(reply));
}

void FeedFirstDocument::OpenFloorLinkDraft(OpenFloorLinkDraftCallback reply) {
  if (workspace_key_) {
    std::move(reply).Run(false);
    return;
  }
  auto& frame = render_frame_host();
  const auto current = Current();
  const auto& url = frame.GetLastCommittedURL();
  auto resolver = GetFloorLinkDraftResolver();
  if (!resolver || !current.visible || !frame.IsActive() ||
      !frame.IsInPrimaryMainFrame() || !chrome::IsPackagedMagicanUiUrl(url) ||
      !chrome::IsMagicanFloorFocusPath(url)) {
    std::move(reply).Run(false);
    return;
  }
  auto landing = TakeFloorLinkLanding(frame);
  if (!landing) {
    std::move(reply).Run(false);
    return;
  }
  resolver.Run(frame, *landing, std::move(reply));
}

void FeedFirstDocument::FocusRunBar(chrome::mojom::RunBarMode mode,
                                    FocusRunBarCallback reply) {
  if (workspace_key_) {
    std::move(reply).Run(false);
    return;
  }
  auto& frame = render_frame_host();
  auto resolver = GetRunBarFocusResolver();
  if (!resolver) {
    std::move(reply).Run(false);
    return;
  }
  // The registered Composer verifies the exact active source and consumes
  // its gesture. Only that window can finish the request.
  resolver.Run(frame, mode, std::move(reply));
}

void FeedFirstDocument::FocusAddressBar(FocusAddressBarCallback reply) {
  if (workspace_key_) {
    std::move(reply).Run(false);
    return;
  }
  auto& frame = render_frame_host();
  const auto document = Current();
  if (!IsFeedFirstDocument(document, /*allow_dev=*/false) ||
      !document.visible || !frame.IsActive()) {
    std::move(reply).Run(false);
    return;
  }
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  auto* tab =
      contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
  if (!tab || !tab->IsActivated()) {
    std::move(reply).Run(false);
    return;
  }
  auto* window = BrowserWindow::FindBrowserWindowWithWebContents(contents);
  if (!window || !window->IsActive() || !window->IsLocationBarVisible() ||
      !frame.ConsumeTransientUserActivation()) {
    std::move(reply).Run(false);
    return;
  }
  window->SetFocusToLocationBar(/*is_user_initiated=*/true);
  std::move(reply).Run(true);
}

FeedFirstDocument::WelcomeTabGate
FeedFirstDocument::CollapseSpareWelcomeTabs() {
  WelcomeTabGate gate;
  auto& frame = render_frame_host();
  const StartupDocument document = Current();
  if (!IsFeedFirstDocument(document, /*allow_dev=*/false) ||
      !document.visible || !frame.IsActive()) {
    return gate;
  }
  content::WebContents* contents =
      content::WebContents::FromRenderFrameHost(&frame);
  tabs::TabInterface* tab =
      contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
  if (!tab || !tab->IsActivated()) {
    return gate;
  }
  BrowserWindow* window =
      BrowserWindow::FindBrowserWindowWithWebContents(contents);
  BrowserWindowInterface* browser = tab->GetBrowserWindowInterface();
  TabStripModel* strip = browser ? browser->GetTabStripModel() : nullptr;
  if (!window || !strip || !window->IsActive() ||
      !window->IsLocationBarVisible() || strip->closing_all() ||
      strip->GetActiveWebContents() != contents ||
      !frame.ConsumeTransientUserActivation()) {
    return gate;
  }
  std::vector<content::WebContents*> spare;
  bool blocked = false;
  for (int index = 0; index < strip->count(); ++index) {
    content::WebContents* other = strip->GetWebContentsAt(index);
    if (!other || other == contents) {
      continue;
    }
    tabs::TabInterface* other_tab =
        tabs::TabInterface::MaybeGetFromContents(other);
    if (!other_tab || !strip->IsTabClosable(other_tab) ||
        !IsSpareWelcomeTab(*other)) {
      blocked = true;
      break;
    }
    spare.push_back(other);
  }
  if (!blocked) {
    for (auto it = spare.rbegin(); it != spare.rend(); ++it) {
      strip->CloseWebContents(*it,
                              TabCloseTypes::CLOSE_USER_GESTURE |
                                  TabCloseTypes::CLOSE_CREATE_HISTORICAL_TAB);
    }
  }
  gate.allowed = true;
  gate.window = window;
  return gate;
}

void FeedFirstDocument::BrowseWelcomeTab(BrowseWelcomeTabCallback reply) {
  if (workspace_key_) {
    std::move(reply).Run(false);
    return;
  }
  const WelcomeTabGate gate = CollapseSpareWelcomeTabs();
  if (!gate.allowed || !gate.window) {
    std::move(reply).Run(false);
    return;
  }
  gate.window->SetFocusToLocationBar(/*is_user_initiated=*/true);
  std::move(reply).Run(true);
}

void FeedFirstDocument::ReturnToWelcomeStage(
    ReturnToWelcomeStageCallback reply) {
  if (workspace_key_) {
    std::move(reply).Run(false);
    return;
  }
  const WelcomeTabGate gate = CollapseSpareWelcomeTabs();
  std::move(reply).Run(gate.allowed);
}

}  // namespace

void TouchStartupProfile(const Profile& profile) {
  GetStartupSession().Touch(reinterpret_cast<uintptr_t>(&profile),
                            ProfileStableId(profile));
}

void BindFeedFirst(
    content::RenderFrameHost* frame,
    mojo::PendingReceiver<chrome::mojom::MagicanFeedFirst> receiver) {
  if (!frame) {
    return;
  }
  auto* profile = Profile::FromBrowserContext(frame->GetBrowserContext());
  if (!profile || !profile->IsRegularProfile() || profile->IsOffTheRecord()) {
    return;
  }
  const StartupDocument document = Describe(*frame);
  const bool workspace_queue_child =
      IsWorkspaceQueueChild(document, frame->GetLastCommittedURL());
  const bool workspace_queue_feed =
      IsWorkspaceQueueFeed(document, frame->GetLastCommittedURL());
  if (!workspace_queue_child && !workspace_queue_feed &&
      !IsStartupSurface(document, AllowDevOrigin())) {
    return;
  }
  if (workspace_queue_child || workspace_queue_feed) {
    base::MakeSelfDeleting<FeedFirstDocument>(*frame, std::move(receiver));
    return;
  }
  TouchStartupProfile(*profile);
  base::MakeSelfDeleting<FeedFirstDocument>(*frame, std::move(receiver));
}

namespace {

base::RepeatingCallback<bool(content::RenderFrameHost&)>&
FloorBarFocusResolver() {
  static base::NoDestructor<
      base::RepeatingCallback<bool(content::RenderFrameHost&)>>
      resolver;
  return *resolver;
}

}  // namespace

void SetFloorBarFocusResolver(
    base::RepeatingCallback<bool(content::RenderFrameHost&)> resolver) {
  FloorBarFocusResolver() = std::move(resolver);
}

void SetRunBarFocusResolver(RunBarFocusResolver resolver) {
  GetRunBarFocusResolver() = std::move(resolver);
}

void SetFloorDraftResolver(FloorDraftResolver resolver) {
  GetFloorDraftResolver() = std::move(resolver);
}

void ObserveFloorLinkLanding(content::NavigationHandle& navigation) {
  if (!navigation.IsInPrimaryMainFrame() ||
      !IsFloorLinkLandingUrl(navigation.GetURL())) {
    return;
  }
  auto* contents = navigation.GetWebContents();
  const auto* profile =
      Profile::FromBrowserContext(contents->GetBrowserContext());
  if (profile && profile->IsRegularProfile() && !profile->IsOffTheRecord()) {
    FloorLinkLandingTracker::CreateForWebContents(contents);
  }
}

std::optional<GURL> TakeFloorLinkLanding(content::RenderFrameHost& source) {
  auto* contents = content::WebContents::FromRenderFrameHost(&source);
  auto* tracker =
      contents ? FloorLinkLandingTracker::FromWebContents(contents) : nullptr;
  return tracker ? tracker->Take(source) : std::nullopt;
}

void SetFloorLinkDraftResolver(FloorLinkDraftResolver resolver) {
  GetFloorLinkDraftResolver() = std::move(resolver);
}

bool FocusFloorBarFromPage(content::RenderFrameHost& frame) {
  auto& resolver = FloorBarFocusResolver();
  return !resolver.is_null() && resolver.Run(frame);
}

}  // namespace magican::startup
