// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/app_tape_playback.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

#include "base/auto_reset.h"
#include "base/callback_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/raw_ref.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/bind_post_task.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/uuid.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/startup/workspace_session.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/renderer_host/chrome_navigation_ui_data.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/dialogs/browser_dialogs.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "mojo/public/cpp/bindings/receiver_set.h"
#include "net/base/ip_endpoint.h"
#include "services/network/public/mojom/url_request.mojom.h"
#include "ui/base/models/dialog_model.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/base/page_transition_types.h"
#include "ui/views/widget/widget.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::automation {
namespace {

using BrowserReply = AutomationHost::ControlReply;
using network::mojom::ExactNavigationDispatchObserver;

constexpr int kPermitVersion = 2;
constexpr auto kApprovalLifetime = base::Seconds(90);
constexpr auto kGrantLifetime = base::Seconds(30);
constexpr auto kDispatchLifetime = base::Milliseconds(750);

void Refuse(BrowserReply reply) {
  std::move(reply).Run(base::unexpected("App playback was unavailable"));
}

bool BoundedText(const base::DictValue& params, std::string_view name) {
  const auto* value = params.FindString(name);
  return value && !value->empty() && value->size() <= 256 &&
         std::ranges::all_of(
             *value, [](char ch) { return base::IsAsciiPrintable(ch); });
}

std::optional<std::string> ReadUuid(const base::DictValue& params,
                                    std::string_view key) {
  const auto* raw = params.FindString(key);
  if (!raw || !base::Uuid::ParseLowercase(*raw).is_valid() ||
      (*raw)[14] != '4') {
    return std::nullopt;
  }
  return *raw;
}

int64_t NowMs() {
  return base::Time::Now().InMillisecondsSinceUnixEpoch();
}

std::optional<int64_t> ReadDeadline(const base::DictValue& params,
                                    int64_t limit) {
  const auto value = params.FindDouble("deadlineMs");
  if (!value || *value <= NowMs() || *value > limit) {
    return std::nullopt;
  }
  const int64_t integer = static_cast<int64_t>(*value);
  return *value == integer ? std::make_optional(integer) : std::nullopt;
}

bool Matches(const base::DictValue& params,
             std::string_view key,
             std::string_view expected) {
  const auto* value = params.FindString(key);
  return value && *value == expected;
}

bool ValidPrepare(const base::DictValue& params) {
  if (params.size() != 16 ||
      params.FindInt("requestPermitVersion") != kPermitVersion ||
      !params.FindBool("needsSignIn").has_value() ||
      !ReadUuid(params, "requestId")) {
    return false;
  }
  for (std::string_view key :
       {"principal", "workspace", "installationId", "packageRevision",
        "actionId", "executionId", "sourceDigest", "grantDigest", "origin"}) {
    if (!BoundedText(params, key)) {
      return false;
    }
  }
  for (std::string_view key : {"installationGeneration", "surfaceRevision",
                               "sourceRevision", "grantRevision"}) {
    const auto value = params.FindDouble(key);
    if (!value || *value < 0 || *value > 9007199254740991.0 ||
        *value != static_cast<int64_t>(*value)) {
      return false;
    }
  }
  return true;
}

}  // namespace

class AppTapePlaybackController::Playback final
    : public content::WebContentsObserver,
      public ExactNavigationDispatchObserver {
 public:
  Playback(LaneRegistry& registry,
           AutomationSession& session,
           BrowserWindowInterface& owner,
           content::WebContents& contents,
           startup::WindowScopeAuthority authority,
           url::Origin origin,
           std::string request,
           BrowserReply reply)
      : WebContentsObserver(&contents),
        registry_(registry),
        session_(session),
        owner_(owner.GetWeakPtr()),
        document_(contents.GetPrimaryMainFrame()->GetWeakDocumentPtr()),
        authority_(std::move(authority)),
        origin_(std::move(origin)),
        request_(std::move(request)),
        tab_(sessions::SessionTabHelper::IdForTab(&contents).id()),
        lane_(
            base::StrCat({"native-app-playback-",
                          base::Uuid::GenerateRandomV4().AsLowercaseString()})),
        approval_(base::BindPostTaskToCurrentDefault(std::move(reply))) {
    receivers_.set_disconnect_handler(base::BindRepeating(
        &Playback::OnReceiverDisconnected, weak_.GetWeakPtr()));
    if (auto* tab = tabs::TabInterface::MaybeGetFromContents(&contents)) {
      deactivate_ = tab->RegisterWillDeactivate(base::BindRepeating(
          [](base::WeakPtr<Playback> self, tabs::TabInterface*) {
            if (self) {
              self->Retire();
            }
          },
          weak_.GetWeakPtr()));
    }
    no_ai_ = ObserveNoAiTabChanges(base::BindRepeating(
        [](base::WeakPtr<Playback> self,
           base::WeakPtr<content::WebContents> tab) {
          if (self && tab && self->web_contents() == tab.get() &&
              NoAiTab(tab.get())) {
            self->Retire();
          }
        },
        weak_.GetWeakPtr()));
  }

  ~Playback() override { Retire(); }

  bool busy() const {
    return !retired_ || (permit_ && permit_deadline_ > NowMs());
  }

  void Confirm(bool needs_sign_in) {
    timer_.Start(FROM_HERE, kApprovalLifetime,
                 base::BindOnce(&Playback::Retire, weak_.GetWeakPtr()));
    auto dialog =
        ui::DialogModel::Builder()
            .SetTitle(u"Allow this app to open a page?")
            .AddParagraph(ui::DialogModelLabel(base::UTF8ToUTF16(
                base::StrCat({"Magican will open one page on ",
                              origin_.Serialize(), " in this tab."}))))
            .AddParagraph(ui::DialogModelLabel(
                needs_sign_in ? u"Sign in yourself before continuing. Magican "
                                u"will not enter your password."
                              : u"The app gets a run status. It does not "
                                u"receive the page or your browser data."))
            .AddOkButton(base::BindPostTaskToCurrentDefault(base::BindOnce(
                             &Playback::Approve, weak_.GetWeakPtr())),
                         ui::DialogModel::Button::Params().SetLabel(u"Allow"))
            .AddCancelButton(
                base::BindOnce(&Playback::Retire, weak_.GetWeakPtr()))
            .SetCloseActionCallback(
                base::BindOnce(&Playback::Retire, weak_.GetWeakPtr()))
            .OverrideDefaultButton(ui::mojom::DialogButton::kCancel)
            .SetEnableInputProtection(true)
            .Build();
    if (auto* widget =
            chrome::ShowBrowserModal(owner_.get(), std::move(dialog))) {
      confirmation_ = widget->GetWeakPtr();
    } else {
      Retire();
    }
  }

  void Stage(const base::DictValue& params, BrowserReply reply) {
    const auto* navigations = params.FindList("navigations");
    const auto* url = navigations && navigations->size() == 1
                          ? navigations->front().GetIfString()
                          : nullptr;
    const GURL navigation(url ? *url : std::string());
    const auto deadline = ReadDeadline(params, grant_deadline_);
    if (!CurrentSource() || !grant_ || stage_ || issued_ || !deadline ||
        params.size() != 5 ||
        params.FindInt("requestPermitVersion") != kPermitVersion ||
        !Matches(params, "requestId", request_) ||
        !Matches(params, "grantToken", *grant_) || !url ||
        navigation.spec() != *url || navigation.has_ref() ||
        navigation.has_username() || navigation.has_password() ||
        !origin_.IsSameOriginWith(navigation)) {
      Refuse(std::move(reply));
      return;
    }
    navigation_ = navigation;
    stage_deadline_ = *deadline;
    stage_ = base::BindPostTaskToCurrentDefault(std::move(reply));
    timer_.Start(FROM_HERE, base::Milliseconds(stage_deadline_ - NowMs()),
                 base::BindOnce(&Playback::Retire, weak_.GetWeakPtr()));
    content::NavigationController::LoadURLParams load(navigation_);
    load.transition_type = ui::PAGE_TRANSITION_LINK;
    load.navigation_ui_data =
        ChromeNavigationUIData::CreateForMainFrameNavigation(
            web_contents(), /*is_using_https_as_default_scheme=*/false,
            /*force_no_https_upgrade=*/false);
    mojo::PendingRemote<ExactNavigationDispatchObserver> observer;
    receivers_.Add(this, observer.InitWithNewPipeAndPassReceiver());
    load.navigation_ui_data->SetExactNavigationDispatch(std::move(observer));
    base::AutoReset<bool> launching(&launching_, true);
    auto handle = web_contents()->GetController().LoadURLWithParams(load);
    if (!handle || retired_ || !navigation_id_ ||
        *navigation_id_ != handle->GetNavigationId()) {
      Retire();
    }
  }

  void Permit(const base::DictValue& params, BrowserReply reply) {
    const auto deadline = ReadDeadline(
        params, std::min(stage_deadline_,
                         NowMs() + kDispatchLifetime.InMilliseconds()));
    if (!CurrentSource() || !grant_ || !stage_ || !network_reply_ ||
        !permit_id_ || issued_ || !deadline || params.size() != 6 ||
        !Matches(params, "requestId", request_) ||
        !Matches(params, "grantToken", *grant_) ||
        !Matches(params, "permitRequestId", *permit_id_) ||
        !Matches(params, "navigation", navigation_.spec()) ||
        !Matches(params, "destination", destination_)) {
      Refuse(std::move(reply));
      return;
    }
    issued_ = true;
    permit_deadline_ = *deadline;
    permit_ = base::BindPostTaskToCurrentDefault(std::move(reply));
    std::move(network_reply_).Run(*deadline);
  }

 private:
  bool OwnerStillCurrent() const {
    return !retired_ && owner_ && !owner_->IsDeleteScheduled() &&
           owner_->IsActive() && web_contents() &&
           owner_->GetTabStripModel()->GetActiveWebContents() ==
               web_contents() &&
           web_contents()->GetVisibility() == content::Visibility::VISIBLE &&
           !NoAiTab(web_contents()) &&
           startup::LiveWindowScope(*owner_) == authority_ &&
           (!lane_acquired_ ||
            (registry_->IsOwned(lane_, tab_) &&
             registry_->GetControl(tab_) == Control::kAgent));
  }

  bool CurrentSource() const {
    auto* frame = document_.AsRenderFrameHostIfValid();
    return OwnerStillCurrent() && frame && frame->IsActive() &&
           frame == web_contents()->GetPrimaryMainFrame();
  }

  void Approve() {
    if (!CurrentSource() || !approval_ || tab_ <= 0 ||
        registry_->LaneOf(tab_)) {
      Retire();
      return;
    }
    // No other socket receives this lane's token. The native producer does
    // not attach to DevTools or hand the admitted tab to an app renderer.
    registry_->GrantLane(lane_);
    if (!registry_->Bind(lane_, tab_)) {
      registry_->RevokeLane(lane_);
      Retire();
      return;
    }
    lane_acquired_ = true;
    grant_ = base::Uuid::GenerateRandomV4().AsLowercaseString();
    grant_deadline_ = NowMs() + kGrantLifetime.InMilliseconds();
    timer_.Start(FROM_HERE, kGrantLifetime,
                 base::BindOnce(&Playback::Retire, weak_.GetWeakPtr()));
    std::move(approval_).Run(
        base::DictValue()
            .Set("requestId", request_)
            .Set("grantToken", *grant_)
            .Set("requestPermitVersion", kPermitVersion)
            .Set("expiresAtMs", static_cast<double>(grant_deadline_)));
  }

  void Clone(
      mojo::PendingReceiver<ExactNavigationDispatchObserver> clone) override {
    if (!retired_) {
      receivers_.Add(this, std::move(clone));
    }
  }

  void RequestPermit(const GURL& url,
                     const net::IPEndPoint& peer,
                     RequestPermitCallback callback) override {
    if (!CurrentSource() || !stage_ || !grant_ || !navigation_id_ ||
        permit_id_ || url != navigation_ || stage_deadline_ <= NowMs() ||
        !peer.address().IsIPv4() || !peer.address().IsPubliclyRoutable() ||
        peer.port() != url.EffectiveIntPort()) {
      std::move(callback).Run(0);
      return;
    }
    permit_id_ = base::Uuid::GenerateRandomV4().AsLowercaseString();
    destination_ = peer.ToString();
    network_reply_ = std::move(callback);
    auto weak = weak_.GetWeakPtr();
    if (!session_->RequestAppTapePermit(
            base::DictValue()
                .Set("requestId", request_)
                .Set("grantToken", *grant_)
                .Set("permitRequestId", *permit_id_)
                .Set("navigation", url.spec())
                .Set("destination", destination_)) &&
        weak) {
      weak->Retire();
    }
  }

  void Settled(bool dispatched) override {
    if (!issued_ || !permit_ || !permit_id_) {
      return;
    }
    std::move(permit_).Run(base::DictValue()
                               .Set("requestId", request_)
                               .Set("permitRequestId", *permit_id_)
                               .Set("dispatched", dispatched));
    dispatched_ = dispatched;
    if (!dispatched) {
      Retire();
      return;
    }
    MaybeComplete();
  }

  void OnReceiverDisconnected() {
    if (receivers_.empty() && stage_ && !dispatched_) {
      Retire();
    }
  }

  void DidStartNavigation(content::NavigationHandle* navigation) override {
    if (!navigation->IsInPrimaryMainFrame() || navigation->IsSameDocument()) {
      return;
    }
    if (launching_ && navigation->GetURL() == navigation_ && !navigation_id_) {
      navigation_id_ = navigation->GetNavigationId();
      return;
    }
    Retire();
  }

  void DidRedirectNavigation(content::NavigationHandle* navigation) override {
    if (navigation_id_ && *navigation_id_ == navigation->GetNavigationId()) {
      Retire();
    }
  }

  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (!navigation_id_ || *navigation_id_ != navigation->GetNavigationId()) {
      return;
    }
    if (!navigation->HasCommitted() || navigation->IsErrorPage() ||
        navigation->GetURL() != navigation_) {
      Retire();
      return;
    }
    committed_ = true;
    MaybeComplete();
  }

  void DidGetUserInteraction(const blink::WebInputEvent&) override {
    if (!approval_) {
      Retire();
    }
  }

  void OnVisibilityChanged(content::Visibility visibility) override {
    if (visibility == content::Visibility::HIDDEN) {
      Retire();
    }
  }

  void WebContentsDestroyed() override { Retire(); }

  void MaybeComplete() {
    if (OwnerStillCurrent() && stage_ && dispatched_ && committed_ &&
        permit_id_) {
      std::move(stage_).Run(base::DictValue()
                                .Set("requestId", request_)
                                .Set("permitRequestId", *permit_id_)
                                .Set("completed", true));
      Retire();
    }
  }

  void Retire() {
    if (std::exchange(retired_, true)) {
      return;
    }
    timer_.Stop();
    if (confirmation_ && !confirmation_->IsClosed()) {
      confirmation_->Close();
    }
    if (approval_) {
      Refuse(std::move(approval_));
    }
    if (network_reply_) {
      std::move(network_reply_).Run(0);
    }
    if (stage_) {
      Refuse(std::move(stage_));
    }
    // Disconnection cancels the native request. A dispatched or lost
    // acknowledgement can still race that cancellation. Let the engine
    // retain its write fence through the enforced deadline.
    receivers_.Clear();
    if (std::exchange(lane_acquired_, false)) {
      registry_->CloseLane(lane_, /*keep_tabs=*/true);
      registry_->RevokeLane(lane_);
    }
  }

  const raw_ref<LaneRegistry> registry_;
  const raw_ref<AutomationSession> session_;
  const base::WeakPtr<BrowserWindowInterface> owner_;
  const content::WeakDocumentPtr document_;
  const startup::WindowScopeAuthority authority_;
  const url::Origin origin_;
  const std::string request_;
  const TabKey tab_;
  const std::string lane_;
  BrowserReply approval_;
  BrowserReply stage_;
  BrowserReply permit_;
  std::optional<std::string> grant_;
  std::optional<std::string> permit_id_;
  std::optional<int64_t> navigation_id_;
  int64_t grant_deadline_ = 0;
  int64_t stage_deadline_ = 0;
  int64_t permit_deadline_ = 0;
  GURL navigation_;
  std::string destination_;
  RequestPermitCallback network_reply_;
  mojo::ReceiverSet<ExactNavigationDispatchObserver> receivers_;
  base::OneShotTimer timer_;
  base::WeakPtr<views::Widget> confirmation_;
  base::CallbackListSubscription deactivate_;
  base::CallbackListSubscription no_ai_;
  bool lane_acquired_ = false;
  bool launching_ = false;
  bool issued_ = false;
  bool dispatched_ = false;
  bool committed_ = false;
  bool retired_ = false;
  base::WeakPtrFactory<Playback> weak_{this};
};

AppTapePlaybackController::AppTapePlaybackController(LaneRegistry& registry)
    : registry_(registry) {}
AppTapePlaybackController::~AppTapePlaybackController() = default;

void AppTapePlaybackController::Handle(AutomationSession& session,
                                       BrowserLevelAction action,
                                       const base::DictValue& params,
                                       BrowserReply reply) {
  auto existing = playbacks_.find(&session);
  if (action != BrowserLevelAction::kPrepareAppTapePlayback) {
    if (existing == playbacks_.end()) {
      Refuse(std::move(reply));
    } else if (action == BrowserLevelAction::kCommitAppTapePlayback) {
      existing->second->Stage(params, std::move(reply));
    } else {
      existing->second->Permit(params, std::move(reply));
    }
    return;
  }
  auto* owner = GlobalBrowserCollection::GetInstance()->GetActiveBrowser();
  auto* contents =
      owner && owner->GetType() == BrowserWindowInterface::TYPE_NORMAL
          ? owner->GetTabStripModel()->GetActiveWebContents()
          : nullptr;
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  auto authority = owner ? startup::LiveWindowScope(*owner) : std::nullopt;
  if (!ValidPrepare(params) || !frame || !frame->IsActive() || !authority ||
      owner->IsDeleteScheduled() || owner->GetProfile()->IsOffTheRecord() ||
      !owner->GetProfile()->IsRegularProfile() || NoAiTab(contents) ||
      contents->GetVisibility() != content::Visibility::VISIBLE ||
      contents->GetController().GetPendingEntry() ||
      !Matches(params, "principal", authority->scope.principal) ||
      !Matches(params, "workspace", authority->scope.workspace) ||
      std::ranges::any_of(
          playbacks_, [](const auto& entry) { return entry.second->busy(); })) {
    Refuse(std::move(reply));
    return;
  }
  const auto& origin = frame->GetLastCommittedOrigin();
  if (origin.opaque() || origin.scheme() != "https" ||
      !Matches(params, "origin", origin.Serialize())) {
    Refuse(std::move(reply));
    return;
  }
  auto playback = std::make_unique<Playback>(
      *registry_, session, *owner, *contents, std::move(*authority), origin,
      *params.FindString("requestId"), std::move(reply));
  auto* confirmation = playback.get();
  playbacks_.insert_or_assign(&session, std::move(playback));
  confirmation->Confirm(*params.FindBool("needsSignIn"));
}

void AppTapePlaybackController::Forget(AutomationSession* session) {
  playbacks_.erase(session);
}

}  // namespace magican::automation
