// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/profiles/magican_peer_signin.h"

#include <algorithm>
#include <atomic>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/base64.h"
#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/ref_counted.h"
#include "base/scoped_observation.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/thread_pool.h"
#include "base/threading/sequence_bound.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/uuid.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/edge/edge_browser.h"
#include "chrome/browser/magican/edge/edge_service.h"
#include "chrome/browser/magican/iroh/pipe_supervisor.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/dialogs/browser_dialogs.h"
#include "net/base/ip_address.h"
#include "services/data_decoder/public/cpp/decode_image.h"
#include "services/data_decoder/public/mojom/image_decoder.mojom.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/base/ime/text_input_type.h"
#include "ui/base/interaction/element_identifier.h"
#include "ui/base/models/dialog_model.h"
#include "ui/base/models/image_model.h"
#include "ui/events/event.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/geometry/vector2d.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/bubble/bubble_dialog_model_host.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/image_view.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican {
namespace {

constexpr std::string_view kInvites =
    "/api/magician/v2/work/circle-handoffs/invites";
constexpr std::string_view kViewer = "/api/magician/v2/auth/browser-signin/";
constexpr auto kPipeBudget = base::Seconds(8);
constexpr auto kRefreshInterval = base::Milliseconds(700);
constexpr int kInviteLifetimeSeconds = 60;
constexpr size_t kMaxInvites = 16;
constexpr size_t kMaxImageBytes = 4 * 1024 * 1024;
constexpr uint64_t kMaxDecodedBytes = 16 * 1024 * 1024;

DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kPeerSignInPanelElement);

using Gate = base::RefCountedData<std::atomic_bool>;

struct Invite {
  std::string id;
  std::string site;
  base::TimeTicks deadline;
};

struct Frame {
  enum class State { kWaiting, kImage, kConnected, kEnded };
  State state = State::kEnded;
  std::string image = {};
  std::string origin = {};
  std::string revision = {};
};

enum class InviteAnswer { kFailed, kDeclined, kConnected, kViewing };
enum class InputResult { kUnconfirmed, kApplied, kConnected };

bool IsSigninToken(std::string_view token) {
  return token.size() == 68 && token.starts_with("bsi_") &&
         base::ContainsOnlyChars(token.substr(4), "0123456789abcdef");
}

bool IsHttpsOrigin(std::string_view value) {
  if (value.empty() || value.size() > 512) {
    return false;
  }
  const GURL url(value);
  return url.SchemeIs("https") && url::Origin::Create(url).Serialize() == value;
}

bool IsTransientSignInOrigin(std::string_view value) {
  if (value == "null") {
    return true;
  }
  if (value.size() > 512) {
    return false;
  }
  const GURL url(value);
  if (!url.SchemeIs("http") || url::Origin::Create(url).Serialize() != value) {
    return false;
  }
  const auto address = net::IPAddress::FromIPLiteral(url.HostNoBracketsPiece());
  return url.host() == "localhost" || (address && address->IsLoopback());
}

bool IsUsableWindow(BrowserWindowInterface& browser) {
  auto* profile = browser.GetProfile();
  return !browser.IsDeleteScheduled() && browser.GetWindow() &&
         browser.GetType() == BrowserWindowInterface::TYPE_NORMAL && profile &&
         profile->IsRegularProfile() && !profile->IsOffTheRecord() &&
         !profile->IsEnterpriseIsolatedModeProfile() &&
         !profile->ShutdownStarted();
}

// The lease is the authenticated outer Device Pipe. Its effective loopback
// address and enrolled bearer never leave the browser process.
std::optional<credential::InboundHttp> Request(
    const edge::EdgeSyncPipeAccess& access,
    std::string_view method,
    std::string_view path,
    const Gate* gate,
    std::string body,
    std::string_view signin) {
  if (!access.lease || !access.lease->IsLive() ||
      (gate && !gate->data.load()) || access.device_id.empty() ||
      access.bearer.empty()) {
    return std::nullopt;
  }
  const GURL& origin = access.lease->effective_origin();
  const GURL target = origin.Resolve(path);
  if (!origin.SchemeIs("http") || origin.host() != "127.0.0.1" ||
      !url::Origin::Create(origin).IsSameOriginWith(target)) {
    return std::nullopt;
  }

  auto transport =
      credential::CreateDirectLoopbackUrlSessionTransport(kPipeBudget);
  if (!transport || !access.lease->IsLive() || (gate && !gate->data.load())) {
    return std::nullopt;
  }
  credential::OutboundHttp request;
  request.method = method;
  request.url = target.spec();
  request.headers = {{"Authorization", "Bearer " + access.bearer},
                     {"X-Magician-Device-Id", access.device_id}};
  if (!signin.empty()) {
    request.headers.emplace_back("X-Magician-Signin", signin);
  }
  if (method == "POST") {
    request.headers.emplace_back("Content-Type", "application/json");
    request.has_body = true;
    request.body = std::move(body);
  }
  auto reply = transport->Send(request);
  for (auto& header : request.headers) {
    std::ranges::fill(header.second, '\0');
  }
  std::ranges::fill(request.body, '\0');
  if (!reply || !access.lease->IsLive()) {
    return std::nullopt;
  }
  return std::move(*reply);
}

std::optional<base::DictValue> ReadBody(
    std::optional<credential::InboundHttp> reply) {
  if (!reply || reply->status != 200) {
    return std::nullopt;
  }
  auto data = base::JSONReader::ReadDict(reply->body, base::JSON_PARSE_RFC);
  std::ranges::fill(reply->body, '\0');
  return data;
}

// Only this sequence holds tickets and sends the four viewer requests.
// Destruction runs after queued work, including a claim whose reply was late.
class PeerSignInPipe {
 public:
  PeerSignInPipe(edge::EdgeSyncPipeAccess access, scoped_refptr<Gate> gate)
      : access_(std::move(access)), gate_(std::move(gate)) {}
  ~PeerSignInPipe() {
    Close();
    std::ranges::fill(access_.bearer, '\0');
  }

  std::optional<std::vector<Invite>> ListInvites() {
    const auto requested_at = base::TimeTicks::Now();
    auto body =
        ReadBody(Request(access_, "GET", kInvites, gate_.get(), {}, {}));
    const auto* rows = body ? body->FindList("invites") : nullptr;
    if (!rows || rows->size() > kMaxInvites) {
      return std::nullopt;
    }
    std::vector<Invite> invites;
    for (const auto& row : *rows) {
      const auto* item = row.GetIfDict();
      const auto* id = item ? item->FindString("invite_id") : nullptr;
      const auto* site = item ? item->FindString("site") : nullptr;
      const auto expiry = item ? item->FindInt("expires_in") : std::nullopt;
      if (!id || !base::Uuid::ParseLowercase(*id).is_valid() || !site ||
          (!IsHttpsOrigin(*site) && !IsTransientSignInOrigin(*site)) ||
          !expiry || *expiry < 0 || *expiry > kInviteLifetimeSeconds) {
        continue;
      }
      // A repeated ID is ambiguous even if only one row is displayable.
      const auto matching_rows =
          std::ranges::count_if(*rows, [&](const base::Value& candidate) {
            const auto* dict = candidate.GetIfDict();
            const auto* candidate_id =
                dict ? dict->FindString("invite_id") : nullptr;
            return candidate_id && *candidate_id == *id;
          });
      if (matching_rows != 1) {
        continue;
      }
      const auto deadline = requested_at + base::Seconds(*expiry);
      if (base::TimeTicks::Now() < deadline) {
        invites.push_back({*id, *site, deadline});
      }
    }
    return invites;
  }

  InviteAnswer Answer(Invite invite, bool accept) {
    if (!token_.empty() || base::TimeTicks::Now() >= invite.deadline) {
      return InviteAnswer::kFailed;
    }
    const auto path = base::StrCat({kInvites, "/", invite.id, "/answer"});
    auto reply = Request(
        access_, "POST", path, gate_.get(),
        accept ? R"({"decision":"accept"})" : R"({"decision":"decline"})", {});
    if (!accept) {
      return reply && reply->status == 204 ? InviteAnswer::kDeclined
                                           : InviteAnswer::kFailed;
    }
    auto accepted = ReadBody(std::move(reply));
    auto* ticket = accepted ? accepted->FindString("ticket") : nullptr;
    const auto* viewer =
        accepted ? accepted->FindString("viewer_path") : nullptr;
    const auto* marker = accepted ? accepted->FindString("transport") : nullptr;
    const auto expiry =
        accepted ? accepted->FindInt("expires_in") : std::nullopt;
    if (!ticket || !IsSigninToken(*ticket) || !viewer ||
        *viewer != base::StrCat({kViewer, "view"}) || !marker ||
        *marker != "device_pipe" || !expiry || *expiry <= 0 ||
        *expiry > kInviteLifetimeSeconds) {
      if (ticket) {
        std::ranges::fill(*ticket, '\0');
      }
      return InviteAnswer::kFailed;
    }
    token_ = std::move(*ticket);
    // Never pass the ticket to a page or load the generic viewer.
    auto claim = ReadBody(ViewerRequest("claim", "{}"));
    const auto* status = claim ? claim->FindString("status") : nullptr;
    if (status && *status == "connected") {
      Close();
      return InviteAnswer::kConnected;
    }
    auto* session = claim ? claim->FindString("session_token") : nullptr;
    if (!session || !IsSigninToken(*session)) {
      if (session) {
        std::ranges::fill(*session, '\0');
      }
      Close();
      return InviteAnswer::kFailed;
    }
    std::ranges::fill(token_, '\0');
    token_ = std::move(*session);
    return InviteAnswer::kViewing;
  }

  Frame GetFrame() {
    auto reply = ReadBody(ViewerRequest("frame", "{}"));
    const auto* status = reply ? reply->FindString("status") : nullptr;
    if (status && *status == "connected") {
      return {.state = Frame::State::kConnected};
    }
    if (!status || *status != "waiting") {
      return {};
    }
    const auto* jpeg = reply->FindString("image");
    if (!jpeg) {
      return {.state = Frame::State::kWaiting};
    }
    const auto* origin = reply->FindString("origin");
    if (origin && IsTransientSignInOrigin(*origin)) {
      // The existing viewer can reach blank or loopback OAuth callbacks.
      // Keep checking for completion without displaying an actionable frame.
      return {.state = Frame::State::kWaiting};
    }
    const auto* revision = reply->FindString("frame_revision");
    std::string image;
    if (!origin || !IsHttpsOrigin(*origin) || !revision || revision->empty() ||
        revision->size() > 128 || jpeg->size() > (kMaxImageBytes * 4 / 3 + 4) ||
        !base::Base64Decode(*jpeg, &image) || image.size() > kMaxImageBytes) {
      return {};
    }
    return {Frame::State::kImage, std::move(image), *origin, *revision};
  }

  InputResult SendInput(std::string revision, base::DictValue input) {
    // A transport error or refusal ends the native viewer. Never replay input.
    auto json = base::WriteJson(base::DictValue()
                                    .Set("sequence", ++sequence_)
                                    .Set("frame_revision", std::move(revision))
                                    .Set("input", std::move(input)));
    if (!json || json->size() > 8192) {
      return InputResult::kUnconfirmed;
    }
    auto reply = ReadBody(ViewerRequest("input", std::move(*json)));
    const auto* status = reply ? reply->FindString("status") : nullptr;
    if (status && *status == "connected") {
      return InputResult::kConnected;
    }
    return reply && reply->FindBool("ok").value_or(false)
               ? InputResult::kApplied
               : InputResult::kUnconfirmed;
  }

  void Close() {
    if (IsSigninToken(token_)) {
      Request(access_, "POST", base::StrCat({kViewer, "close"}), nullptr, "{}",
              token_);
    }
    std::ranges::fill(token_, '\0');
    token_.clear();
  }

 private:
  std::optional<credential::InboundHttp> ViewerRequest(std::string_view action,
                                                       std::string body) {
    if (!IsSigninToken(token_)) {
      return std::nullopt;
    }
    return Request(access_, "POST", base::StrCat({kViewer, action}),
                   gate_.get(), std::move(body), token_);
  }

  edge::EdgeSyncPipeAccess access_;
  const scoped_refptr<Gate> gate_;
  std::string token_;
  int sequence_ = 0;
};

class PeerFrameView : public views::ImageView {
 public:
  explicit PeerFrameView(base::RepeatingCallback<void(double, double)> tap)
      : tap_(std::move(tap)) {}

  void CancelPress() { pressed_at_.reset(); }

  bool OnMousePressed(const ui::MouseEvent& event) override {
    const auto bounds = GetImageBounds();
    if (!event.IsOnlyLeftMouseButton() || !bounds.Contains(event.location())) {
      return false;
    }
    pressed_at_ = event.location();
    return true;
  }

  void OnMouseReleased(const ui::MouseEvent& event) override {
    const auto pressed_at = std::exchange(pressed_at_, std::nullopt);
    const auto bounds = GetImageBounds();
    if (!pressed_at || !bounds.Contains(event.location()) ||
        (event.location() - *pressed_at).LengthSquared() > 16) {
      return;
    }
    tap_.Run(static_cast<double>(event.x() - bounds.x()) / bounds.width(),
             static_cast<double>(event.y() - bounds.y()) / bounds.height());
  }

 private:
  std::optional<gfx::Point> pressed_at_;
  base::RepeatingCallback<void(double, double)> tap_;
};

class PeerSignInView : public views::View, public views::WidgetObserver {
 public:
  explicit PeerSignInView(edge::EdgeSyncPipeAccess access)
      : lease_(access.lease),
        pipe_(base::ThreadPool::CreateSequencedTaskRunner(
                  {base::MayBlock(), base::TaskPriority::USER_VISIBLE}),
              std::move(access),
              gate_) {
    SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets(), 8));
    SetPreferredSize(gfx::Size(600, 460));
    status_ = AddChildView(std::make_unique<views::Label>());
    status_->SetMultiLine(true);
    auto scroll = std::make_unique<views::ScrollView>();
    scroll->ClipHeightTo(0, 420);
    list_ = scroll->SetContents(std::make_unique<views::View>());
    list_->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets(), 8));
    AddChildView(std::move(scroll));
  }

  ~PeerSignInView() override { gate_->data.store(false); }

  base::WeakPtr<PeerSignInView> GetWeakPtr() {
    return weak_factory_.GetWeakPtr();
  }

  void Start(views::Widget* widget) {
    widget_observation_.Observe(widget);
    gate_->data.store(true);
    ReloadInvites();
  }

  void OnWidgetActivationChanged(views::Widget* widget, bool active) override {
    if (!active && viewer_started_) {
      End(u"The private sign-in viewer closed when it lost focus.");
    }
  }

  void OnWidgetVisibilityChanged(views::Widget* widget, bool visible) override {
    if (!visible && viewer_started_) {
      End(u"The private sign-in viewer closed.");
    }
  }

  void OnWidgetDestroying(views::Widget* widget) override {
    gate_->data.store(false);
    widget_observation_.Reset();
  }

 private:
  void ReloadInvites() {
    status_->SetText(u"Checking paired sign-in invitations…");
    list_->RemoveAllChildViews();
    pipe_.AsyncCall(&PeerSignInPipe::ListInvites)
        .Then(base::BindOnce(&PeerSignInView::ShowInvites,
                             weak_factory_.GetWeakPtr()));
  }

  void ShowInvites(std::optional<std::vector<Invite>> invites) {
    if (!invites || !lease_->IsLive()) {
      status_->SetText(u"The paired device connection is unavailable.");
      return;
    }
    if (invites->empty()) {
      status_->SetText(u"No pending sign-in invitations.");
      return;
    }
    status_->SetText(u"Continue sign-in on your paired browser?");
    list_->RemoveAllChildViews();
    auto expires = invites->front().deadline;
    for (const auto& invite : *invites) {
      expires = std::min(expires, invite.deadline);
      auto* label = list_->AddChildView(std::make_unique<views::Label>(
          invite.site == "null" ? u"Sign-in page loading"
                                : base::UTF8ToUTF16(invite.site)));
      label->SetMultiLine(true);
      auto* actions = list_->AddChildView(std::make_unique<views::View>());
      actions->SetLayoutManager(std::make_unique<views::BoxLayout>(
          views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 8));
      for (bool accept : {true, false}) {
        actions->AddChildView(std::make_unique<views::LabelButton>(
            base::BindRepeating(&PeerSignInView::Answer,
                                weak_factory_.GetWeakPtr(), invite, accept),
            accept ? u"Accept" : u"Decline"));
      }
    }
    invite_timer_.Start(
        FROM_HERE,
        std::max(expires - base::TimeTicks::Now(), base::TimeDelta()), this,
        &PeerSignInView::ReloadInvites);
  }

  void Answer(const Invite& invite, bool accept) {
    if (answering_ || !gate_->data.load() || !GetWidget() ||
        !GetWidget()->IsActive() || !lease_->IsLive()) {
      return;
    }
    answering_ = true;
    viewer_started_ = accept;
    invite_timer_.Stop();
    list_->SetEnabled(false);
    status_->SetText(accept ? u"Opening the private sign-in viewer…"
                            : u"Declining this invitation…");
    pipe_.AsyncCall(&PeerSignInPipe::Answer)
        .WithArgs(invite, accept)
        .Then(base::BindOnce(&PeerSignInView::OnAnswer,
                             weak_factory_.GetWeakPtr()));
  }

  void OnAnswer(InviteAnswer answer) {
    if (!gate_->data.load()) {
      return;
    }
    if (answer == InviteAnswer::kFailed) {
      End(u"This invitation is no longer available.");
      return;
    }
    if (answer == InviteAnswer::kConnected) {
      End(u"Connected. You can return to Magican.");
      return;
    }
    if (answer == InviteAnswer::kDeclined) {
      answering_ = false;
      list_->SetEnabled(true);
      ReloadInvites();
      return;
    }

    list_->RemoveAllChildViews();
    list_->SetEnabled(true);
    frame_ = list_->AddChildView(std::make_unique<PeerFrameView>(
        base::BindRepeating(&PeerSignInView::Tap, weak_factory_.GetWeakPtr())));
    frame_->SetPreferredSize(gfx::Size(580, 320));
    origin_ = list_->AddChildView(std::make_unique<views::Label>());
    controls_ = list_->AddChildView(std::make_unique<views::View>());
    controls_->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets(), 8));
    auto* buttons = controls_->AddChildView(std::make_unique<views::View>());
    buttons->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 4));
    AddInputButton(*buttons, u"Scroll up", "scroll", "delta",
                   base::Value(-400));
    AddInputButton(*buttons, u"Scroll down", "scroll", "delta",
                   base::Value(400));
    for (const auto* key : {"Tab", "Enter", "Backspace"}) {
      AddInputButton(*buttons, base::ASCIIToUTF16(key), "key", "key",
                     base::Value(key));
    }
    text_ = controls_->AddChildView(std::make_unique<views::Textfield>());
    text_->SetTextInputType(ui::TEXT_INPUT_TYPE_PASSWORD);
    text_->SetPlaceholderText(u"Type in the other browser");
    text_->GetViewAccessibility().SetName(u"Type in the other browser");
    controls_->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&PeerSignInView::SubmitText,
                            weak_factory_.GetWeakPtr()),
        u"Send text"));
    SetFrameReady(false);
    status_->SetText(u"Waiting for the sign-in page…");
    Refresh();
  }

  void AddInputButton(views::View& parent,
                      const std::u16string& label,
                      std::string_view kind,
                      std::string_view key,
                      base::Value value) {
    auto input = base::DictValue().Set("kind", kind).Set(key, std::move(value));
    parent.AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(
            [](base::WeakPtr<PeerSignInView> view,
               const base::DictValue& input) {
              if (view) {
                view->SendInput(input.Clone());
              }
            },
            weak_factory_.GetWeakPtr(), std::move(input)),
        label));
  }

  void Tap(double x, double y) {
    SendInput(base::DictValue().Set("kind", "tap").Set("x", x).Set("y", y));
  }

  void SubmitText() {
    if (text_->GetText().size() > 4096) {
      text_->SetText(std::u16string());
      status_->SetText(u"Enter less text and try again.");
      return;
    }
    auto value = base::UTF16ToUTF8(text_->GetText());
    text_->SetText(std::u16string());
    if (!value.empty() && value.size() <= 4096) {
      SendInput(base::DictValue().Set("kind", "text").Set("value", value));
    }
    std::ranges::fill(value, '\0');
  }

  bool IsViewerCurrent() const {
    return gate_->data.load() && lease_->IsLive() && GetWidget() &&
           GetWidget()->IsActive();
  }

  void SendInput(base::DictValue input) {
    if (!IsViewerCurrent() || revision_.empty()) {
      return;
    }
    if (busy_) {
      if (!pending_input_) {
        pending_input_ = PendingInput{revision_, std::move(input)};
      }
      return;
    }
    refresh_timer_.Stop();
    busy_ = true;
    SetFrameReady(false);
    pipe_.AsyncCall(&PeerSignInPipe::SendInput)
        .WithArgs(std::exchange(revision_, std::string()), std::move(input))
        .Then(base::BindOnce(&PeerSignInView::OnInput,
                             weak_factory_.GetWeakPtr()));
  }

  void OnInput(InputResult result) {
    busy_ = false;
    if (result == InputResult::kConnected) {
      End(u"Connected. You can return to Magican.");
      return;
    }
    if (result == InputResult::kUnconfirmed) {
      End(u"The input could not be confirmed. It will not be sent again.");
      return;
    }
    Refresh();
  }

  void Refresh() {
    if (!IsViewerCurrent()) {
      End(u"The paired sign-in connection closed.");
      return;
    }
    busy_ = true;
    pipe_.AsyncCall(&PeerSignInPipe::GetFrame)
        .Then(base::BindOnce(&PeerSignInView::OnFrame,
                             weak_factory_.GetWeakPtr()));
  }

  void OnFrame(Frame frame) {
    if (!IsViewerCurrent()) {
      End(u"The paired sign-in connection closed.");
      return;
    }
    switch (frame.state) {
      case Frame::State::kConnected:
        End(u"Connected. You can return to Magican.");
        return;
      case Frame::State::kEnded:
        End(u"The private sign-in viewer is no longer available.");
        return;
      case Frame::State::kWaiting:
        ClearFrame();
        ScheduleRefresh();
        return;
      case Frame::State::kImage:
        break;
    }
    data_decoder::DecodeImageIsolated(
        base::as_byte_span(frame.image),
        data_decoder::mojom::ImageCodec::kDefault,
        /*shrink_to_fit=*/false, kMaxDecodedBytes, gfx::Size(),
        base::BindOnce(&PeerSignInView::OnDecoded, weak_factory_.GetWeakPtr(),
                       std::move(frame.origin), std::move(frame.revision)));
  }

  void OnDecoded(std::string origin,
                 std::string revision,
                 const SkBitmap& decoded) {
    if (!IsViewerCurrent() || decoded.drawsNothing()) {
      End(u"The paired sign-in image is unavailable.");
      return;
    }
    const double scale =
        std::min(580.0 / decoded.width(), 320.0 / decoded.height());
    frame_->SetImageSize(
        gfx::Size(std::max(1, static_cast<int>(decoded.width() * scale)),
                  std::max(1, static_cast<int>(decoded.height() * scale))));
    frame_->CancelPress();
    frame_->SetImage(ui::ImageModel::FromImageSkia(
        gfx::ImageSkia::CreateFrom1xBitmap(decoded)));
    status_->SetText(u"Sign in on the paired browser");
    origin_->SetText(base::UTF8ToUTF16(origin));
    revision_ = std::move(revision);
    SetFrameReady(true);
    if (pending_input_) {
      auto input = std::exchange(pending_input_, std::nullopt);
      if (input->revision == revision_) {
        busy_ = false;
        SendInput(std::move(input->value));
        return;
      }
      status_->SetText(u"The sign-in page changed. Review it and try again.");
    }
    ScheduleRefresh();
  }

  void ScheduleRefresh() {
    busy_ = false;
    refresh_timer_.Start(FROM_HERE, kRefreshInterval, this,
                         &PeerSignInView::Refresh);
  }

  void SetFrameReady(bool ready) {
    frame_->SetEnabled(ready);
    controls_->SetEnabled(ready);
  }

  void ClearFrame() {
    revision_.clear();
    pending_input_.reset();
    if (frame_) {
      SetFrameReady(false);
      frame_->CancelPress();
      frame_->SetImage(ui::ImageModel());
      origin_->SetText(std::u16string());
      text_->SetText(std::u16string());
    }
  }

  void End(const std::u16string& message) {
    if (!gate_->data.exchange(false)) {
      return;
    }
    invite_timer_.Stop();
    refresh_timer_.Stop();
    ClearFrame();
    status_->SetText(message);
    pipe_.AsyncCall(&PeerSignInPipe::Close);
  }

  const scoped_refptr<Gate> gate_ =
      base::MakeRefCounted<Gate>(std::in_place, false);
  const scoped_refptr<iroh::VerifiedPipeLease> lease_;
  base::SequenceBound<PeerSignInPipe> pipe_;
  raw_ptr<views::Label> status_ = nullptr;
  raw_ptr<views::View> list_ = nullptr;
  raw_ptr<PeerFrameView> frame_ = nullptr;
  raw_ptr<views::Label> origin_ = nullptr;
  raw_ptr<views::View> controls_ = nullptr;
  raw_ptr<views::Textfield> text_ = nullptr;
  bool answering_ = false;
  bool viewer_started_ = false;
  bool busy_ = false;
  std::string revision_;
  struct PendingInput {
    std::string revision;
    base::DictValue value;
  };
  std::optional<PendingInput> pending_input_;
  base::OneShotTimer invite_timer_;
  base::OneShotTimer refresh_timer_;
  base::ScopedObservation<views::Widget, views::WidgetObserver>
      widget_observation_{this};
  base::WeakPtrFactory<PeerSignInView> weak_factory_{this};
};

}  // namespace

bool CanShowPeerSignInInvitations(BrowserWindowInterface& browser) {
  return IsUsableWindow(browser) &&
         edge::GetSelectedIrohPipeLease(*browser.GetProfile());
}

void ShowPeerSignInInvitations(base::WeakPtr<BrowserWindowInterface> browser) {
  if (!browser || !CanShowPeerSignInInvitations(*browser)) {
    return;
  }
  auto access = edge::GetSyncPipeAccess();
  if (!access || !access->lease || !access->lease->IsLive() ||
      access->owner_profile_path != browser->GetProfile()->GetPath() ||
      access->lease != edge::GetSelectedIrohPipeLease(*browser->GetProfile())) {
    return;
  }
  auto panel = std::make_unique<PeerSignInView>(std::move(*access));
  auto panel_view = panel->GetWeakPtr();
  auto dialog =
      ui::DialogModel::Builder()
          .SetTitle(u"Paired sign-in invitations")
          .SetEnableInputProtection(true)
          .AddCustomField(
              std::make_unique<views::BubbleDialogModelHost::CustomView>(
                  std::move(panel),
                  views::BubbleDialogModelHost::FieldType::kControl),
              kPeerSignInPanelElement)
          .AddCancelButton(base::DoNothing(),
                           ui::DialogModel::Button::Params().SetLabel(u"Close"))
          .Build();
  if (auto* widget = chrome::ShowBrowserModal(browser.get(), std::move(dialog));
      widget && panel_view) {
    panel_view->Start(widget);
  }
}

}  // namespace magican
