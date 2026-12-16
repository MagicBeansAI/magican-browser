// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/automation_session.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include "base/auto_reset.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/location.h"
#include "base/logging.h"
#include "base/notreached.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/task/bind_post_task.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "chrome/browser/magican/automation/cookie_scope.h"
#include "chrome/browser/magican/automation/evaluate_params.h"
#include "chrome/browser/magican/automation/method_policy.h"
#include "chrome/browser/magican/automation/nul_framing.h"
#include "chrome/browser/magican/automation/tabless_policy.h"
#include "chrome/browser/magican/automation/url_policy.h"
#include "mojo/public/cpp/bindings/callback_helpers.h"
#include "url/gurl.h"

namespace magican::automation {

namespace {

constexpr int kNativeAssistantVersion = 1;
constexpr auto kNativeInputRefLifetime = base::Seconds(10);
constexpr auto kOriginalLessonGrantLifetime = base::Seconds(10);
constexpr auto kTapeBranchGrantLifetime = base::Minutes(2);
constexpr size_t kMaxTapeBranchGrants = 32;
constexpr size_t kMaxNativeSelectorBytes = 512;
constexpr size_t kMaxNativeEditBytes = 4096;

bool IsNativeControlSelector(std::string_view selector) {
  // These references select an ID directly. General CSS selectors can use
  // other controls and their attribute values as part of a match condition.
  return selector.size() >= 2 && selector.size() <= kMaxNativeSelectorBytes &&
         selector[0] == '#' &&
         (base::IsAsciiAlpha(selector[1]) || selector[1] == '_') &&
         std::ranges::all_of(selector.substr(2), [](char ch) {
           return base::IsAsciiAlpha(ch) || base::IsAsciiDigit(ch) ||
                  ch == '_' || ch == '-';
         });
}

std::optional<AutomationHost::NativeControlAction> ParseNativeControlAction(
    const std::string* action) {
  using Action = AutomationHost::NativeControlAction;
  if (action && *action == "focus") {
    return Action::kFocus;
  }
  if (action && *action == "activate") {
    return Action::kActivate;
  }
  if (action && *action == "edit") {
    return Action::kEdit;
  }
  return std::nullopt;
}
constexpr int kMaxNativeScrollDelta = 1200;

constexpr int kProtocolVersion = 0;
constexpr int kFirstInternalId = -1'000'000'000;

// JSON-RPC codes for malformed input.
constexpr int kErrorParse = -32700;
constexpr int kErrorInvalidRequest = -32600;
constexpr int kErrorInvalidParams = -32602;

constexpr char kClientAgentBrowser[] = "agent-browser";
constexpr char kClientMagicVault[] = "magicvault";
constexpr char kClientMagician[] = "magician";
constexpr char kWorkActionReceiptEvent[] = "Magican.workActionReceipt";
constexpr char kSaveSelectionToNotesEvent[] = "Magican.saveSelectionToNotes";
constexpr char kSelectionSavedToNotesEvent[] = "Magican.selectionSavedToNotes";

bool ValidWorkActionExecutionId(std::string_view execution) {
  return !execution.empty() && execution.size() <= 256 &&
         std::ranges::all_of(execution, [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == '-' || c == '_' ||
                  c == '.' || c == ':';
         });
}

std::optional<PeerGrant> ReadPeerGrant(const base::Value& value) {
  const base::Value::Dict* dict = value.GetIfDict();
  if (!dict || dict->size() != 5) {
    return std::nullopt;
  }
  const std::string* workspace = dict ? dict->FindString("workspaceId") : nullptr;
  const std::optional<int> tab = dict->FindInt("tabId");
  const std::string* lane = dict ? dict->FindString("lane") : nullptr;
  const std::string* execution =
      dict ? dict->FindString("executionId") : nullptr;
  const std::string* generation =
      dict ? dict->FindString("generation") : nullptr;
  if (!workspace || workspace->empty() || workspace->size() > 128 || !tab ||
      *tab <= 0 || !lane || lane->empty() ||
      lane->size() > 128 || !execution || execution->empty() ||
      execution->size() > 256 || !generation ||
      !base::Uuid::ParseCaseInsensitive(*generation).is_valid()) {
    return std::nullopt;
  }
  return PeerGrant{*workspace, *tab, *lane, *execution, *generation};
}

std::optional<TeachStagePurpose> ReadTeachStagePurpose(
    std::string_view lane,
    const base::Value& value) {
  if (!lane.starts_with("stage-") || lane.size() != 38 ||
      !base::ContainsOnlyChars(lane.substr(6), "0123456789abcdef")) {
    return std::nullopt;
  }
  const auto* dict = value.GetIfDict();
  const auto* lesson = dict ? dict->FindString("lessonId") : nullptr;
  const auto* scope = dict ? dict->FindString("scopeKey") : nullptr;
  if (!lesson || !ValidWorkActionExecutionId(*lesson) || !scope ||
      scope->size() != 64 ||
      !base::ContainsOnlyChars(*scope, "0123456789abcdef")) {
    return std::nullopt;
  }
  return TeachStagePurpose{*lesson, *scope, base::UnguessableToken::Create()};
}

// Only known commands that do something on this lane. Report the action
// connotation without retaining the command body's target, data or values.
std::string_view WorkActionName(std::string_view method,
                                const base::DictValue& params) {
  if (method == "Page.navigate" || method == "Page.navigateToHistoryEntry" ||
      method == "Page.reload") {
    return "navigate";
  }
  if (method == "Input.insertText") {
    return "type";
  }
  if (method == "Page.captureScreenshot") {
    return "capture";
  }
  const std::string* type = params.FindString("type");
  if (!type) {
    return {};
  }
  if (method == "Input.dispatchMouseEvent") {
    if (*type == "mouseReleased") {
      return "pointer_release";
    }
    if (*type == "mouseWheel") {
      return "scroll";
    }
  }
  if (method == "Input.dispatchKeyEvent" &&
      (*type == "keyDown" || *type == "rawKeyDown")) {
    return "key";
  }
  if (method == "Input.dispatchTouchEvent" && *type == "touchEnd") {
    return "touch";
  }
  return {};
}


// T1: agent-browser picks its download path on this exact product
// (agent-browser actions.rs:8214-8221), so the parity answer stays.
constexpr char kBridgeProduct[] = "Chrome/magicutor-bridge";

// Integral numbers go out without a fraction, as JSON.stringify and content
// write them. Base's reader keeps integers above 2^31 as doubles, and the
// default writer would append ".0" (base/json/json_writer.cc:85-98), so
// Date.now() would reach the client as 1764600000000.0.
std::optional<std::string> ToJson(const base::DictValue& message) {
  return base::WriteJsonWithOptions(
      message, base::JSONWriter::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION);
}

// DM8: magicutor/extension/debugger_actions.js:184-193.
std::string ExceptionMessage(const base::DictValue& details) {
  if (const base::DictValue* exception = details.FindDict("exception")) {
    if (const std::string* description = exception->FindString("description");
        description && !description->empty()) {
      return *description;
    }
    if (const base::Value* value = exception->Find("value")) {
      if (value->is_string() && !value->GetString().empty()) {
        return value->GetString();
      }
      if (!value->is_none()) {
        if (std::optional<std::string> json = base::WriteJson(*value)) {
          return *json;
        }
      }
    }
  }
  if (const std::string* text = details.FindString("text");
      text && !text->empty()) {
    return *text;
  }
  return "JavaScript execution error";
}

// grantFill's targetId: non-empty, at most 256 chars, ASCII alphanumeric
// or '-'. The message that refuses one never includes the text.
bool FillTargetIdOk(std::string_view id) {
  if (id.empty() || id.size() > 256) {
    return false;
  }
  for (char c : id) {
    const bool digit = c >= '0' && c <= '9';
    const bool upper = c >= 'A' && c <= 'Z';
    const bool lower = c >= 'a' && c <= 'z';
    if (!digit && !upper && !lower && c != '-') {
      return false;
    }
  }
  return true;
}

// These Wheel-only operations can release existing debugger or network
// state without editing a request, providing credentials or injecting code.
bool IsWheelRelease(std::string_view method, const base::DictValue& params) {
  if (method == "Fetch.continueRequest" || method == "Fetch.continueResponse") {
    return params.size() == 1 && params.FindString("requestId");
  }
  if (method == "Fetch.failRequest") {
    return params.size() == 2 && params.FindString("requestId") &&
           params.FindString("errorReason");
  }
  if (method == "Fetch.continueWithAuth") {
    const auto* response = params.FindDict("authChallengeResponse");
    if (params.size() != 2 || !params.FindString("requestId") || !response ||
        response->size() != 1) {
      return false;
    }
    const auto* action = response->FindString("response");
    return action && (*action == "Default" || *action == "CancelAuth");
  }
  return params.empty() &&
         (method == "Fetch.disable" || method == "Debugger.resume" ||
          method == "Debugger.disable" ||
          method == "Runtime.runIfWaitingForDebugger");
}

// An optional param: null counts as absent (contract v1 §4), so a client
// that writes unset optionals as null is not refused.
const base::Value* FindOptional(const base::DictValue& params,
                                std::string_view key) {
  const base::Value* value = params.Find(key);
  return value && !value->is_none() ? value : nullptr;
}

// Fixed texts: error messages never echo params (contract v1 §2).
std::string_view BindRefusalMessage(BindRefusal refusal) {
  switch (refusal) {
    case BindRefusal::kNoSuchTab:
      return "no such tab";
    case BindRefusal::kNotHttp:
      return "the tab is not an http(s) page";
    case BindRefusal::kMagicianPage:
      return "the tab is a Magician page";
    case BindRefusal::kOwnedByAnotherLane:
      return "the tab belongs to another lane";
    case BindRefusal::kNoTicket:
      return "a valid bind ticket is required";
  }
  NOTREACHED();
}

bool IsTraceableResource(std::string_view type) {
  return type == "XHR" || type == "Fetch" || type == "Document" ||
         type == "Other";
}

bool IsTextMimeType(std::string_view mime_type) {
  return mime_type.starts_with("text/") ||
         mime_type.find("json") != std::string_view::npos ||
         mime_type.find("xml") != std::string_view::npos ||
         mime_type.find("javascript") != std::string_view::npos ||
         mime_type == "application/x-www-form-urlencoded";
}

std::pair<std::string, std::string> TraceRequestKey(
    const std::string& session_id,
    const base::DictValue& params) {
  const std::string* request_id = params.FindString("requestId");
  return {session_id, request_id ? *request_id : std::string()};
}

// An attention item id is an opaque token; anything else is no link.
bool IsPendingItemId(std::string_view value) {
  return !value.empty() && value.size() <= 128 &&
         std::ranges::all_of(value, [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == '-' || c == '_' ||
                  c == '.' || c == ':';
         });
}

}  // namespace

LanePresentation::LanePresentation() = default;
LanePresentation::LanePresentation(const LanePresentation&) = default;
LanePresentation& LanePresentation::operator=(const LanePresentation&) =
    default;
LanePresentation::~LanePresentation() = default;

void AutomationHost::ReadSnapshotStructure(TabKey tab, SnapshotReply reply) {
  std::move(reply).Run(base::unexpected(SnapshotError::kUnavailable));
}

void AutomationHost::PreparePagePayment(const std::string& lane,
                                        const std::string& execution_id,
                                        const std::string& payment_ref,
                                        const std::string& selector,
                                        PagePaymentReply reply) {
  std::move(reply).Run(base::unexpected(NativeInputError::kUnavailable));
}

void AutomationHost::CommitPagePayment(const std::string& lane,
                                       const std::string& execution_id,
                                       const std::string& payment_ref,
                                       const std::string& document_revision,
                                       const std::string& action_revision,
                                       int64_t permit_expires_at_ms,
                                       PagePaymentCommitReply reply) {
  std::move(reply).Run(base::unexpected(NativeInputError::kUnavailable));
}

void AutomationHost::RetirePagePayment(const std::string&) {}

bool AutomationHost::IsPagePaymentBlocked(TabKey tab) const {
  return false;
}

bool AutomationHost::HasNativeControls() const {
  return false;
}

void AutomationHost::PrepareNativeControl(const std::string& lane,
                                          TabKey tab,
                                          const std::string& selector,
                                          NativeControlAction action,
                                          PrepareNativeControlReply reply) {
  std::move(reply).Run(base::unexpected(NativeInputError::kUnavailable));
}

bool AutomationHost::HasNativeScroll() const {
  return false;
}

AutomationHost::PreparedNativeScroll AutomationHost::PrepareNativeScroll(
    const std::string& lane,
    TabKey tab) {
  return base::unexpected(NativeInputError::kUnavailable);
}

bool AutomationHost::ContextualAssistAvailable() {
  return false;
}

void AutomationHost::ProbeContextualAssist(ControlReply reply) {
  std::move(reply).Run(
      base::unexpected(std::string("contextual assist is unavailable")));
}

bool AutomationHost::IsUserDrivingLane(const std::string& lane,
                                       std::string_view execution_id) const {
  return false;
}

void AutomationHost::CaptureTapeFrame(
    const std::string& lane,
    const std::string& execution_id,
    const std::optional<std::string>& target_id,
    std::optional<int64_t> tape_receipt_id,
    ControlReply reply) {
  std::move(reply).Run(base::unexpected(std::string("tape frame unavailable")));
}

void AutomationHost::CaptureContextualAssistTab(
    std::optional<ContextualAssistCaptureTarget> target,
    ControlReply reply) {
  std::move(reply).Run(
      base::unexpected(std::string("contextual assist is unavailable")));
}

std::optional<TabTarget> AutomationHost::BindTapeBranchSource(
    const std::string& lane,
    int window_id,
    int tab_id) {
  return std::nullopt;
}

std::optional<OriginalLessonExecution>
AutomationHost::ReadOriginalLessonExecution(std::string_view stage_id,
                                            std::string_view lesson_id,
                                            std::string_view tab_revision,
                                            std::string_view scope_key) {
  return std::nullopt;
}

bool AutomationHost::SetWhatsAppRing(std::string_view phase,
                                     std::string_view call_id,
                                     std::string_view reason) {
  return false;
}

bool AutomationHost::SetSyncEndpoint(std::string_view origin,
                                     std::string_view token) {
  return false;
}

void AutomationHost::OnControlSessionOpened(AutomationSession* session) {}

bool AutomationHost::TabManagementAvailable() {
  return false;
}

void AutomationHost::HandleTabManagementRequest(AutomationSession* session,
                                                BrowserLevelAction action,
                                                const base::DictValue& params,
                                                ControlReply reply) {
  std::move(reply).Run(base::unexpected("tab management unavailable"));
}

bool AutomationHost::CheckFirstDropNoteSource(const base::DictValue&) {
  return false;
}

void AutomationHost::OnControlSessionClosed(AutomationSession* session) {}
void AutomationHost::OnSelectionSaveReceipt(const std::string& capture_id) {}

bool AutomationHost::CloseTabUnlessUserKeepsIt(TabKey tab) {
  return CloseTab(tab);
}

void AutomationHost::NoteLaneEnd(const std::string&,
                                 bool,
                                 const std::vector<TabKey>&) {}

void AutomationHost::CutScopedSessions(const std::string&) {}

void AutomationHost::CutDelegatedSessions(const std::string&) {}

scoped_refptr<TabOutputCancellation> AutomationHost::GetTabOutputCancellation(
    TabKey) {
  return nullptr;
}

scoped_refptr<TabOutputCancellation>
AutomationHost::GetSnapshotOutputCancellation() {
  return nullptr;
}

bool AutomationHost::IsTabPrivate(TabKey) const {
  return false;
}

std::optional<std::string> AutomationHost::TargetIdFor(TabKey) const {
  return std::nullopt;
}

void AutomationHost::OnScopedSessionOpened(AutomationSession*) {}

void AutomationHost::OnScopedSessionClosed(AutomationSession*) {}

bool AutomationHost::AcceptsLaneStatus(const LaneStatus& status) const {
  return true;
}

std::optional<uint64_t> AutomationHost::WheelMutationRevision(
    TabKey tab) const {
  return 0;
}

bool AutomationHost::IsTabVisible(TabKey tab) const {
  return false;
}

bool AutomationHost::TablessAvailable() const {
  return false;
}

AutomationHost::TablessGrant AutomationHost::GrantTablessLane(
    const std::string&) {
  return TablessGrant::kUnavailable;
}

bool AutomationHost::IsTablessLane(const std::string&) const {
  return false;
}

void AutomationHost::EndTablessLane(const std::string&) {}

bool AutomationHost::IsolatedVisibleAvailable() const {
  return false;
}

bool AutomationHost::IsHeadless() const {
  return false;
}

AutomationHost::TablessGrant AutomationHost::GrantIsolatedLane(
    const std::string&) {
  return TablessGrant::kUnavailable;
}

bool AutomationHost::IsIsolatedLane(const std::string&) const {
  return false;
}

base::expected<TabTarget, AutomationHost::TablessCreateError>
AutomationHost::CreateTablessTarget(const std::string&,
                                    const std::string&,
                                    gfx::Size) {
  return base::unexpected(TablessCreateError::kUnavailable);
}

base::expected<TabTarget, std::string> AutomationHost::PromoteTarget(
    const std::string&,
    std::string_view,
    bool) {
  return base::unexpected(std::string("tab-less lanes are unavailable"));
}

base::ListValue AutomationHost::ListTablessTargets() {
  return base::ListValue();
}

bool AutomationHost::InLanePartition(TabKey) const {
  return false;
}

AutomationSession::Attachment::Attachment() = default;
AutomationSession::Attachment::~Attachment() = default;

AutomationSession::AutomationSession(AutomationHost* host,
                                     PeerIdentity peer,
                                     SendCallback send,
                                     base::OnceClosure close)
    : host_(host),
      peer_(std::move(peer)),
      send_(std::move(send)),
      close_(std::move(close)),
      next_internal_id_(kFirstInternalId) {}

void AutomationSession::SetCancellableSender(SendCancellableCallback send) {
  send_cancellable_ = std::move(send);
}

AutomationSession::~AutomationSession() {
  // An observer leaves its lane (contract v1 §4.8).
  host_->registry().observers().RemoveTraceSink(this);
  LeaveControlSessions();
  // Gap 5: the Edge worker's control connection went away without revoking
  // its lanes (the Edge service or the endpoint died first). Nobody else may
  // manage them, so their authority ends with it: the lanes' scoped
  // connections are cut on their next message, and their observers close.
  // Tabs stay; the revoke's own rules apply (contract v1 §4.2).
  if (edge_control_) {
    for (const std::string& lane : edge_lanes_) {
      host_->registry().RevokeLane(lane);
      host_->registry().observers().EndTrace(lane, /*end_marker=*/false);
      host_->EndLanePresentation(lane);
    }
    edge_lanes_.clear();
  }
  // A scoped connection may disappear while an internal body reply is still
  // pending. Finish those frames without a body before dropping attachments.
  std::vector<std::pair<std::string, int>> pending_trace_bodies;
  for (const auto& entry : attachments_) {
    for (const auto& pending : entry.second->trace_bodies) {
      pending_trace_bodies.push_back(pending.first);
    }
  }
  for (const auto& [session_id, internal_id] : pending_trace_bodies) {
    FinishTraceBody(session_id, internal_id, nullptr);
  }
  // Closing the socket detaches every session this connection opened
  // (contract §Scope). Channels detach in their destructors, and content
  // calls back into this session while they do (DetachClient disposes the
  // DevTools session, whose Target handler reports each auto-attached iframe
  // as detached). So the map is moved out first and callbacks are ignored.
  destroying_ = true;
  child_to_main_.clear();
  std::map<std::string, std::unique_ptr<Attachment>> attachments =
      std::move(attachments_);
  attachments_.clear();
  attachments.clear();
  if (hello_done_ && lane_) {
    // When the count reaches 0 the lane's automation UI ends
    // (cdp_proxy.rs:1107-1142, session_ended): LaneStatusObservers hear of
    // it from the registry (contract v1 §9.1).
    host_->registry().RemoveConnection(*lane_);
    host_->OnScopedSessionClosed(this);
  }
}

void AutomationSession::OnClientMessage(std::string_view message) {
  if (closing_) {
    return;
  }
  std::optional<base::DictValue> parsed =
      base::JSONReader::ReadDict(message, base::JSON_PARSE_RFC);
  std::optional<int> id = parsed ? parsed->FindInt("id") : std::nullopt;
  const std::string* method = parsed ? parsed->FindString("method") : nullptr;

  if (!hello_done_) {
    if (!id || !method || *method != kHelloMethod) {
      SendError(id.value_or(0), kErrorHelloRequired, "hello required");
      RequestClose();
      return;
    }
    const base::DictValue* params = parsed->FindDict("params");
    HandleHello(*id, params ? params->Clone() : base::DictValue());
    return;
  }

  if (!parsed) {
    base::DictValue error;
    error.Set("code", kErrorParse);
    error.Set("message", "parse error");
    base::DictValue response;
    response.Set("error", std::move(error));
    SendToClient(std::move(response));
    return;
  }
  if (!parsed->Find("id") && method &&
      *method == kSelectionSavedToNotesEvent) {
    if (control_only_ && !edge_control_ && !observe_only_ && !observed_lane_ &&
        client_ == kClientMagician && peer_.verified) {
      const auto* params = parsed->FindDict("params");
      const auto* capture_id =
          params ? params->FindString("capture_id") : nullptr;
      if (capture_id) {
        const auto it =
            std::ranges::find(pending_selection_save_receipts_, *capture_id);
        if (it != pending_selection_save_receipts_.end()) {
          pending_selection_save_receipts_.erase(it);
          host_->OnSelectionSaveReceipt(*capture_id);
        }
      }
    }
    return;
  }
  if (!parsed->Find("id") && method &&
      *method == "Magican.peerGrantReleaseAcknowledged") {
    const base::DictValue* params = parsed->FindDict("params");
    if (params) {
      PeerGrantReleaseAcknowledged(*params);
    }
    return;
  }
  if (!id || !method) {
    SendError(id.value_or(0), kErrorInvalidRequest,
              "a message needs an integer id and a method");
    return;
  }
  // Ids at or below kFirstInternalId belong to the session's own commands
  // (bootstrap, child detach); their replies are dropped.
  if (*id <= kFirstInternalId) {
    SendError(*id, kErrorInvalidRequest, "request id is reserved");
    return;
  }

  if (!LaneAuthorityHolds()) {
    SendError(*id, kErrorHelloRequired, "lane authority revoked");
    RequestClose();
    return;
  }
  // Contract v1 §4.8: an observer only receives.
  if (observed_lane_) {
    SendError(*id, kErrorMethodNotAllowed,
              "method not allowed on an observer connection");
    return;
  }
  if (observe_only_ && *method != "Magican.observeLane") {
    SendError(*id, kErrorMethodNotAllowed,
              "method not allowed: this connection may only observe a lane");
    return;
  }

  base::DictValue params;
  if (base::DictValue* found = parsed->FindDict("params")) {
    params = std::move(*found);
  }
  if (const std::string* session_id = parsed->FindString("sessionId")) {
    HandleSessionMessage(*id, *session_id, *method, std::move(params));
    return;
  }
  HandleBrowserLevel(*id, *method, params);
}

void AutomationSession::HandleHello(int id, const base::DictValue& params) {
  auto refuse = [&](std::string_view why) {
    SendError(id, kErrorHelloRequired, base::StrCat({"hello refused: ", why}));
    RequestClose();
  };

  if (!host_->accepts_sessions()) {
    refuse("browser driver unavailable");
    return;
  }
  if (params.FindInt("protocol") != kProtocolVersion) {
    refuse("unsupported protocol");
    return;
  }
  const std::string* client = params.FindString("client");
  if (!client || (*client != kClientAgentBrowser &&
                  *client != kClientMagicVault && *client != kClientMagician)) {
    refuse("unknown client");
    return;
  }
  // Lane authority B: a signed peer speaks only for the clients its
  // signature stands for, so `client` is no longer a bare claim.
  if (!MayClaimClient(peer_, *client)) {
    refuse("client does not match the peer's code signature");
    return;
  }
  std::optional<std::string> lane;
  if (const base::Value* lane_value = params.Find("lane");
      lane_value && !lane_value->is_none()) {
    if (!lane_value->is_string() || lane_value->GetString().empty()) {
      refuse("lane must be a non-empty string or null");
      return;
    }
    lane = lane_value->GetString();
  }
  const base::Value* token_value = FindOptional(params, "token");
  if (token_value && !token_value->is_string()) {
    refuse("token must be a string");
    return;
  }
  const std::string* token = token_value ? &token_value->GetString() : nullptr;
  // Gap 5: an Edge lane is spoken for only by the Edge worker's private
  // scoped endpoint, and that endpoint speaks only for an Edge lane. The
  // private control endpoint is lane-less. A public peer naming an Edge lane
  // gets the same answer as a wrong token, so it learns nothing.
  const bool edge_lane = lane && IsEdgeLane(*lane);
  if (peer_.supervisor_channel && lane) {
    refuse("this client needs no lane");
    return;
  }
  switch (peer_.internal_role) {
    case InternalRole::kEdgeControl:
      if (lane) {
        refuse("this client needs no lane");
        return;
      }
      break;
    case InternalRole::kEdgeWorker:
      if (!edge_lane) {
        refuse("this client needs an Edge lane");
        return;
      }
      break;
    case InternalRole::kNone:
      if (edge_lane) {
        refuse("lane token missing, wrong or revoked");
        return;
      }
      break;
  }
  LaneRegistry& registry = host_->registry();
  bool control_only = false;
  bool fill = false;
  std::optional<TabKey> viewer_root;
  uint64_t viewer_after = 0;
  std::string viewer_target_id;
  uint64_t delegated_generation = 0;
  if (lane) {
    const base::TimeTicks now = base::TimeTicks::Now();
    if (*client == kClientMagicVault) {
      // A fill token only. A grantLane token, a viewer token, or a miss
      // is refused, and the fill token is not consumed.
      const std::optional<FillMatch> match =
          token ? registry.PeekFill(*lane, *token, now) : std::nullopt;
      if (!token || !match || match->role != FillRole::kFill ||
          !registry.ConsumeFill(*lane, *token, now)) {
        refuse("fill token missing, wrong or used");
        return;
      }
      fill = true;
      delegated_generation = registry.GrantGeneration(*lane);
    } else if (*client == kClientMagician && token) {
      const std::optional<FillMatch> match =
          registry.PeekFill(*lane, *token, now);
      if (match && match->role == FillRole::kViewer) {
        const std::optional<TabTarget> target =
            host_->FindTarget(match->target_id);
        if (!target || !registry.IsOwned(*lane, target->tab)) {
          // The target is gone. Leave the token for a later hello.
          refuse("fill token missing, wrong or used");
          return;
        }
        const uint64_t after = registry.PopupSequence();
        if (!registry.ConsumeFill(*lane, *token, now)) {
          refuse("fill token missing, wrong or used");
          return;
        }
        viewer_root = target->tab;
        viewer_after = after;
        viewer_target_id = match->target_id;
        delegated_generation = registry.GrantGeneration(*lane);
      } else if (registry.AdmitLane(*lane, token) ==
                 LaneAdmission::kRefused) {
        refuse("lane token missing, wrong or revoked");
        return;
      }
    } else if (registry.AdmitLane(*lane, token) == LaneAdmission::kRefused) {
      refuse("lane token missing, wrong or revoked");
      return;
    }
  } else if (*client == kClientMagicVault) {
    // Unscoped access is retired (P5-5, 3 Dec): MagicVault speaks only for
    // a lane, with a fill token from `grantFill`. The text is the old one.
    refuse("unscoped access needs a grant from Magician");
    return;
  } else if (*client == kClientMagician) {
    // Magician's control connection manages lanes and sees no tab. Where
    // the supervisor passed its control channel (the Linux headless
    // browser), that channel is the only way in: the public socket's peer
    // check can't bind a connection to Magician (X3 r1 C1, Opus r1 A). The
    // browser's own Edge control endpoint is not a public peer.
    // Such a public hello may only become a lane observer: Magican.
    // observeLane, with the lane's token minted over the channel.
    if (registry.ControlOnlyOverSupervisorChannel() &&
        !peer_.supervisor_channel &&
        peer_.internal_role != InternalRole::kEdgeControl) {
      observe_only_ = true;
    }
    control_only = true;
  } else {
    // Every agent run gets an owned set.
    refuse("this client needs a lane");
    return;
  }
  hello_done_ = true;
  client_ = *client;
  lane_ = std::move(lane);
  control_only_ = control_only;
  edge_control_ =
      control_only && peer_.internal_role == InternalRole::kEdgeControl;
  fill_ = fill;
  viewer_root_ = viewer_root;
  viewer_after_ = viewer_after;
  viewer_target_id_ = std::move(viewer_target_id);
  delegated_generation_ = delegated_generation;
  // A fill or viewer token is single-use and is not the lane token.
  if (lane_ && token && !fill_ && !viewer_root_) {
    lane_token_ = *token;
  }
  if (lane_) {
    trace_stopped_subscription_ =
        registry.observers().RegisterTraceStoppedCallback(base::BindRepeating(
            &AutomationSession::ClearTraceState, weak_factory_.GetWeakPtr()));
    host_->registry().AddConnection(*lane_);
    host_->OnScopedSessionOpened(this);
  }
  base::DictValue result;
  result.Set("protocol", kProtocolVersion);
  result.Set("browser", host_->BrowserProduct());
  // Contract v1.3: a verified Magician control connection learns whether it
  // may grant tab-less lanes. The developer escape, the Edge worker's
  // control connection and an observe-only public hello under the
  // supervisor's channel (P5-headless) never see it.
  if (control_only_ && !edge_control_ && !observe_only_ && peer_.verified &&
      host_->TablessAvailable()) {
    base::DictValue tabless_info;
    tabless_info.Set("version", tabless::kVersion);
    tabless_info.Set("maxLanes", static_cast<int>(tabless::kMaxLanes));
    tabless_info.Set("maxTargetsPerLane",
                     static_cast<int>(tabless::kMaxTargetsPerLane));
    // Contract v1.3.1: isolated visible lanes, absent on an old browser and
    // on a headless one, which has no window.
    if (host_->IsolatedVisibleAvailable()) {
      tabless_info.Set("isolatedVisible", true);
    }
    result.Set("tabless", std::move(tabless_info));
  }
  if (lane_ && client_ == kClientAgentBrowser) {
    base::ListValue reads;
    reads.Append("structure");
    base::DictValue native;
    native.Set("version", kNativeAssistantVersion);
    native.Set("reads", std::move(reads));
    base::ListValue inputs;
    if (host_->HasNativeScroll()) {
      inputs.Append("scroll");
    }
    if (host_->HasNativeControls()) {
      inputs.Append("focus");
      inputs.Append("activate");
      inputs.Append("edit");
    }
    if (!inputs.empty()) {
      native.Set("inputs", std::move(inputs));
    }
    result.Set("nativeAssistant", std::move(native));
  }
  SendResult(id, std::move(result));
  // A refused hello reply means the connection is already closing. The Edge
  // worker's control connection is not Magician's: it receives no control
  // events (contract v1 §5.1, §5.2) and does not count as Magician present.
  if (control_only_ && !edge_control_ && !observe_only_ &&
      !transport_refused_) {
    host_->OnControlSessionOpened(this);
    control_registered_ = true;
  }
}

bool AutomationSession::ControlMayAct(BrowserLevelAction action,
                                      const base::DictValue& params) const {
  const std::string* lane = params.FindString("lane");
  if (!edge_control_) {
    // Magician's control connection never reaches an Edge lane: granting
    // one would hand its token out of the browser (Gap 5).
    return !lane || !IsEdgeLane(*lane);
  }
  switch (action) {
    case BrowserLevelAction::kHello:
    case BrowserLevelAction::kGetVersion:
      return true;
    case BrowserLevelAction::kGrantLane:
      // A new Edge lane, or a repeat grant of one of its own. Never a lane
      // another connection granted.
      return lane && IsEdgeLane(*lane) &&
             (edge_lanes_.contains(*lane) ||
              !host_->registry().IsGranted(*lane));
    case BrowserLevelAction::kCloseLane:
    case BrowserLevelAction::kRevokeLane:
      return lane && edge_lanes_.contains(*lane);
    default:
      return false;
  }
}

void AutomationSession::HandleBrowserLevel(int id,
                                           const std::string& method,
                                           const base::DictValue& params) {
  const BrowserLevelAction action = ClassifyBrowserLevel(method);
  if (control_only_ && !ControlMayAct(action, params)) {
    // Fixed text: error messages never echo params (contract v1 §2).
    SendError(id, kErrorMethodNotAllowed,
              base::StrCat({"method not allowed on this connection: ",
                            method}));
    return;
  }
  if (edge_control_ && action == BrowserLevelAction::kGrantLane) {
    // ControlMayAct checked the lane: an Edge lane this connection granted,
    // or one nobody holds a grant for.
    edge_lanes_.insert(*params.FindString("lane"));
  }
  if (control_only_) {
    switch (action) {
      case BrowserLevelAction::kHello:
      case BrowserLevelAction::kGetVersion:
      case BrowserLevelAction::kCloseLane:
      case BrowserLevelAction::kClosedTabs:
      case BrowserLevelAction::kPinClosedTab:
      case BrowserLevelAction::kUnpinClosedTab:
      case BrowserLevelAction::kGrantLane:
      case BrowserLevelAction::kRevokeLane:
      case BrowserLevelAction::kGrantFill:
      case BrowserLevelAction::kSetLaneStatus:
      case BrowserLevelAction::kPeerGrantReleaseAcknowledged:
      case BrowserLevelAction::kLiveRevision:
      case BrowserLevelAction::kReadWheelDriver:
      case BrowserLevelAction::kBindTab:
      case BrowserLevelAction::kCheckTapeBranch:
      case BrowserLevelAction::kCheckFirstDropNote:
      case BrowserLevelAction::kBindTapeBranch:
      case BrowserLevelAction::kObserveLane:
      case BrowserLevelAction::kPreparePagePayment:
      case BrowserLevelAction::kCommitPagePayment:
      case BrowserLevelAction::kProbeContextualAssist:
      case BrowserLevelAction::kCaptureTapeFrame:
      case BrowserLevelAction::kCaptureContextualAssistTab:
      case BrowserLevelAction::kReadOriginalLessonExecution:
      case BrowserLevelAction::kPrepareAppTapePlayback:
      case BrowserLevelAction::kCommitAppTapePlayback:
      case BrowserLevelAction::kPermitAppTapePlaybackRequest:
      case BrowserLevelAction::kRunOriginalLessonStep:
      case BrowserLevelAction::kListTabs:
      case BrowserLevelAction::kFindDuplicateTabs:
      case BrowserLevelAction::kSwitchTab:
      case BrowserLevelAction::kCloseTabs:
      case BrowserLevelAction::kGroupTabs:
      case BrowserLevelAction::kUngroupTabs:
      case BrowserLevelAction::kMoveTabs:
      case BrowserLevelAction::kSetTabsPinned:
      case BrowserLevelAction::kBookmarkTabs:
      case BrowserLevelAction::kSetWhatsAppRing:
      case BrowserLevelAction::kSetSyncEndpoint:
      case BrowserLevelAction::kPromoteTarget:
      case BrowserLevelAction::kListTablessTargets:
        break;
      default:
        SendError(id, kErrorMethodNotAllowed,
                  base::StrCat({"method not allowed on a control connection: ",
                                method}));
        return;
    }
  }
  switch (action) {
    case BrowserLevelAction::kHello:
      SendError(id, kErrorInvalidRequest, "hello already done");
      return;
    case BrowserLevelAction::kGetVersion: {
      base::DictValue result;
      result.Set("protocolVersion", "1.3");
      result.Set("product", kBridgeProduct);
      result.Set("revision", "");
      result.Set("userAgent", "magicutor-cdp-proxy");
      result.Set("jsVersion", "");
      SendResult(id, std::move(result));
      return;
    }
    case BrowserLevelAction::kNoop:
      SendResult(id, base::DictValue());
      return;
    case BrowserLevelAction::kActivateTarget:
      // TODO(magican): SD3, un-discard the tab and load it in the
      // background, never focusing the window. A no-op today, as in
      // cdp_proxy.rs:1695.
      SendResult(id, base::DictValue());
      return;
    case BrowserLevelAction::kGetTargets:
      GetTargets(id);
      return;
    case BrowserLevelAction::kCreateTarget:
      CreateTarget(id, params);
      return;
    case BrowserLevelAction::kAttachToTarget:
      AttachToTarget(id, params);
      return;
    case BrowserLevelAction::kDetachFromTarget:
      DetachFromTarget(id, params, nullptr);
      return;
    case BrowserLevelAction::kCloseTarget:
      CloseTarget(id, params);
      return;
    case BrowserLevelAction::kCloseLane:
      CloseLane(id, params);
      return;
    case BrowserLevelAction::kClosedTabs:
      ClosedTabs(id, params);
      return;
    case BrowserLevelAction::kPinClosedTab:
      PinClosedTab(id, params);
      return;
    case BrowserLevelAction::kUnpinClosedTab:
      UnpinClosedTab(id, params);
      return;
    case BrowserLevelAction::kGrantLane:
      GrantLane(id, params);
      return;
    case BrowserLevelAction::kRevokeLane:
      RevokeLane(id, params);
      if (edge_control_) {
        // ControlMayAct checked that the lane is one of this connection's.
        edge_lanes_.erase(*params.FindString("lane"));
      }
      return;
    case BrowserLevelAction::kGrantFill:
      GrantFill(id, params);
      return;
    case BrowserLevelAction::kSetLaneStatus:
      SetLaneStatus(id, params);
      return;
    case BrowserLevelAction::kPeerGrantReleaseAcknowledged:
      if (!PeerGrantReleaseAcknowledged(params)) {
        SendError(id, kErrorInvalidParams,
                  "peer grant release acknowledgement is not current");
      } else {
        SendResult(id, base::DictValue());
      }
      return;
    case BrowserLevelAction::kLiveRevision:
      ReadLiveRevision(id, params);
      return;
    case BrowserLevelAction::kReadWheelDriver:
      ReadWheelDriver(id, params);
      return;
    case BrowserLevelAction::kBindTab:
      BindTab(id, params);
      return;
    case BrowserLevelAction::kCheckTapeBranch:
      CheckOrBindTapeBranch(id, params, /*bind=*/false);
      return;
    case BrowserLevelAction::kCheckFirstDropNote:
      if (!control_only_ || client_ != kClientMagician || !peer_.verified ||
          edge_control_ || observe_only_ || peer_.supervisor_channel ||
          peer_.internal_role != InternalRole::kNone) {
        SendError(id, kErrorMethodNotAllowed,
                  "method not allowed: Magican.checkFirstDropNote");
        return;
      }
      if (!host_->CheckFirstDropNoteSource(params)) {
        SendError(id, kErrorInvalidParams,
                  "First Drop note source is not current");
        return;
      }
      SendResult(id, base::DictValue().Set("admitted", true));
      return;
    case BrowserLevelAction::kBindTapeBranch:
      CheckOrBindTapeBranch(id, params, /*bind=*/true);
      return;
    case BrowserLevelAction::kObserveLane:
      ObserveLane(id, params);
      return;
    case BrowserLevelAction::kSnapshotStructure:
      ReadSnapshotStructure(
          id, params.size() == 1 ? params.FindString("targetId") : nullptr);
      return;
    case BrowserLevelAction::kPreparePagePayment:
      PreparePagePayment(id, params);
      return;
    case BrowserLevelAction::kCommitPagePayment:
      CommitPagePayment(id, params);
      return;
    case BrowserLevelAction::kReadNative:
      HandleNativeRead(id, params);
      return;
    case BrowserLevelAction::kPrepareNativeScroll:
      PrepareNativeScroll(id, params);
      return;
    case BrowserLevelAction::kScrollNative:
      ScrollNative(id, params);
      return;
    case BrowserLevelAction::kPrepareNativeControl:
      PrepareNativeControl(id, params);
      return;
    case BrowserLevelAction::kControlNative:
      ControlNative(id, params);
      return;
    case BrowserLevelAction::kProbeContextualAssist:
      HandleProbeContextualAssist(id);
      return;
    case BrowserLevelAction::kCaptureTapeFrame:
      HandleCaptureTapeFrame(id, params);
      return;
    case BrowserLevelAction::kCaptureContextualAssistTab:
      HandleCaptureContextualAssistTab(id, params);
      return;
    case BrowserLevelAction::kReadOriginalLessonExecution:
      ReadOriginalLessonExecution(id, params);
      return;
    case BrowserLevelAction::kPrepareAppTapePlayback:
    case BrowserLevelAction::kCommitAppTapePlayback:
    case BrowserLevelAction::kPermitAppTapePlaybackRequest:
      if (!IsVerifiedMainControl()) {
        SendError(id, kErrorMethodNotAllowed,
                  "App playback requires verified Main");
        return;
      }
      host_->HandleAppTapePlayback(
          this, action, params,
          base::BindOnce(
              [](base::WeakPtr<AutomationSession> session, int id,
                 base::expected<base::DictValue, std::string> result) {
                if (!session) {
                  return;
                }
                if (result) {
                  session->SendResult(id, std::move(*result));
                } else {
                  session->SendError(id, kErrorInvalidParams, result.error());
                }
              },
              weak_factory_.GetWeakPtr(), id));
      return;
    case BrowserLevelAction::kRunOriginalLessonStep:
      RunOriginalLessonStep(id, params);
      return;
    case BrowserLevelAction::kSetWhatsAppRing:
      HandleSetWhatsAppRing(id, params);
      return;
    case BrowserLevelAction::kSetSyncEndpoint:
      HandleSetSyncEndpoint(id, params);
      return;
    case BrowserLevelAction::kListTabs:
    case BrowserLevelAction::kFindDuplicateTabs:
    case BrowserLevelAction::kSwitchTab:
    case BrowserLevelAction::kCloseTabs:
    case BrowserLevelAction::kGroupTabs:
    case BrowserLevelAction::kUngroupTabs:
    case BrowserLevelAction::kMoveTabs:
    case BrowserLevelAction::kSetTabsPinned:
    case BrowserLevelAction::kBookmarkTabs:
      if (!control_only_ || client_ != kClientMagician || !peer_.verified ||
          !host_->TabManagementAvailable()) {
        SendError(id, kErrorMethodNotAllowed, "tab management unavailable");
        return;
      }
      if (pending_control_replies_.contains(id)) {
        SendError(id, kErrorInvalidRequest, "request already pending");
        return;
      }
      pending_control_replies_.insert(id);
      host_->HandleTabManagementRequest(
          this, action, params,
          base::BindOnce(&AutomationSession::ReplyPrivacySensitiveControl,
                         weak_factory_.GetWeakPtr(), id,
                         host_->GetSnapshotOutputCancellation()));
      return;
    case BrowserLevelAction::kPromoteTarget:
      PromoteTarget(id, params);
      return;
    case BrowserLevelAction::kListTablessTargets:
      ListTablessTargets(id);
      return;
    case BrowserLevelAction::kDenied:
      SendError(id, kErrorMethodNotAllowed,
                base::StrCat({"method not allowed: ", method}));
      return;
  }
}

void AutomationHost::HandleAppTapePlayback(AutomationSession*,
                                           BrowserLevelAction,
                                           const base::DictValue&,
                                           ControlReply reply) {
  std::move(reply).Run(base::unexpected("App playback is unavailable"));
}

bool AutomationHost::KeepWheelHeldTab(TabKey tab) const {
  return false;
}

int AutomationHost::ComposerBottomInset(TabKey tab) const {
  return 0;
}

bool AutomationSession::LiveGuardAllows(TabKey tab, bool start) {
  if (!lane_ || client_ != kClientAgentBrowser) {
    return true;
  }
  auto* guard = host_->registry().GetLiveGuard(*lane_);
  if (!guard) {
    return true;
  }
  if (guard->tab != tab || guard->expires <= base::TimeTicks::Now() ||
      !MayReadSnapshotStructure(tab) ||
      guard->wheel != host_->WheelMutationRevision(tab) ||
      guard->document != host_->LiveDocument(tab)) {
    return false;
  }
  // A click or edit can itself dirty accessibility. After the first input
  // keep the document and ownership fence through the rest of this command.
  const std::string guard_id = guard->id;
  const auto revision = host_->LiveRevision(*lane_, tab);
  guard = host_->registry().GetLiveGuard(*lane_);
  if (!guard || guard->id != guard_id || !revision ||
      guard->document != host_->LiveDocument(tab) ||
      (!guard->started && guard->revision != *revision)) {
    return false;
  }
  guard->started |= start;
  return true;
}

void AutomationSession::HandleSessionMessage(int id,
                                             const std::string& session_id,
                                             const std::string& method,
                                             base::DictValue params) {
  Attachment* attachment = FindAttachmentBySession(session_id);
  if (!attachment) {
    // Parity with cdp_proxy.rs:2163-2174.
    SendError(id, kErrorGeneric, "no tab attached for this session",
              &session_id);
    return;
  }
  if (!LaneStillOwns(*attachment)) {
    DetachAndNotify(attachment->main_session_id);
    SendError(id, kErrorGeneric, "the tab is no longer owned by this execution",
              &session_id);
    return;
  }
  if (lane_ && host_->IsPagePaymentBlocked(attachment->target.tab)) {
    SendError(id, kErrorMethodNotAllowed,
              "agent access paused for owner-confirmed page payment",
              &session_id);
    return;
  }

  // Contract v1.3 (review C1, X1 C-1; C1 ruling): content's
  // Storage.getCookies and Storage.setCookies resolve the profile's
  // *default* jar, whatever the target's own partition
  // (storage_handler.cc FindStoragePartition). On a target in a lane slot
  // that is the user's jar: refused. Network.getAllCookies and
  // Network.setCookies act on the target's own partition.
  if ((method == "Storage.getCookies" || method == "Storage.setCookies") &&
      host_->InLanePartition(attachment->target.tab)) {
    SendError(id, kErrorMethodNotAllowed,
              base::StrCat({"method not allowed on a tab-less lane target: ",
                            method}),
              &session_id);
    return;
  }

  switch (ClassifySessionMethod(method)) {
    case SessionAction::kDenied:
      SendError(id, kErrorMethodNotAllowed,
                base::StrCat({"method not allowed: ", method}), &session_id);
      return;
    case SessionAction::kNoop:
      SendResult(id, base::DictValue(), &session_id);
      return;
    case SessionAction::kDetachFromTarget:
      DetachFromTarget(id, params, &session_id);
      return;
    case SessionAction::kForward:
      break;
  }

  const TabKey tab = attachment->target.tab;
  const bool read_only = IsAllowedUnderUserControl(method);
  // G3 quarantine is independent of Wheel and takes precedence.
  if (!read_only && host_->registry().GetControl(tab) == Control::kUser) {
    SendError(id, kErrorUnderUserControl, "tab is under user control",
              &session_id);
    return;
  }
  // A full-page screenshot can temporarily override the user's metrics.
  const bool wheel_read_only =
      read_only && !(method == "Page.captureScreenshot" &&
                     params.FindBool("captureBeyondViewport").value_or(false));
  const bool guarded_method = method.starts_with("Input.") ||
      method.starts_with("Runtime.") || method.starts_with("DOM.") ||
      method == "Page.navigate";
  const auto* pin = lane_ && guarded_method && client_ == kClientAgentBrowser
                        ? host_->registry().GetLiveGuard(*lane_)
                        : nullptr;
  const std::string pin_id = pin ? pin->id : std::string();
  if (pin && (session_id != attachment->main_session_id ||
              !LiveGuardAllows(tab, false))) {
    SendError(id, kErrorNativeDocumentChanged, "browser reference expired", &session_id);
    return;
  }
  const bool wheel_release = IsWheelRelease(method, params);
  std::optional<uint64_t> wheel_revision;
  if (lane_ && !wheel_read_only && !wheel_release) {
    wheel_revision = host_->WheelMutationRevision(tab);
    if (!wheel_revision) {
      SendError(id, kErrorWheelHeld, "wheel held by user", &session_id);
      return;
    }
  }

  if (!attachment->deferred_bootstrap.empty()) {
    const auto bootstrap_revision = host_->WheelMutationRevision(tab);
    if (bootstrap_revision &&
        host_->registry().GetControl(tab) != Control::kUser) {
      const std::string main_id = attachment->main_session_id;
      const int generation = attachment->generation;
      auto weak = weak_factory_.GetWeakPtr();
      ReplayDeferredBootstrap(main_id, generation, *bootstrap_revision);
      if (!weak) {
        return;
      }
      if (!LaneAuthorityHolds()) {
        SendError(id, kErrorHelloRequired, "lane authority revoked",
                  &session_id);
        RequestClose();
        return;
      }
      attachment = FindAttachmentBySession(session_id);
      if (!attachment || attachment->generation != generation ||
          !LaneStillOwns(*attachment)) {
        SendError(id, kErrorGeneric, "no tab attached for this session",
                  &session_id);
        return;
      }
      if (!read_only && host_->registry().GetControl(tab) == Control::kUser) {
        SendError(id, kErrorUnderUserControl, "tab is under user control",
                  &session_id);
        return;
      }
      if (wheel_revision &&
          host_->WheelMutationRevision(tab) != wheel_revision) {
        SendError(id, kErrorWheelHeld, "wheel held by user", &session_id);
        return;
      }
    }
  }

  // Cookie scope B2: a lane's cookie methods reach only the sites its tabs
  // committed.
  int wire_id = id;
  if (lane_) {
    // Only contexts known to be outside extensions' content-script worlds
    // may be named (WorldGuard).
    if (!attachment->world_guard.Allows(session_id, params)) {
      SendError(id, kErrorMethodNotAllowed,
                base::StrCat({"method not allowed: ", method,
                              " names an execution context this session may "
                              "not use"}),
                &session_id);
      return;
    }
    attachment->world_guard.PinToUniqueContext(session_id, method, params);
    // Runtime stays enabled on scoped sessions, so WorldGuard keeps learning
    // which contexts are extension worlds.
    if (method == "Runtime.disable") {
      SendResult(id, base::DictValue(), &session_id);
      return;
    }
    if (method == "Page.createIsolatedWorld") {
      wire_id = next_internal_id_--;
      attachment->pending_replies[wire_id] = {
          id, session_id, Attachment::ReplyWork::kAllowIsolatedWorld};
    }
    const std::set<std::string> sites = host_->registry().SitesOf(*lane_);
    CookieMethodDecision cookies = ClassifyCookieMethod(method, params, sites);
    // A viewer is one target. Profile-wide cookie methods are refused,
    // not filtered down to the lane's sites. A fill keeps the lane filter.
    if (viewer_root_ && cookies.action != CookieMethodAction::kNotCookie) {
      SendError(id, kErrorMethodNotAllowed,
                base::StrCat({"method not allowed: ", method}), &session_id);
      return;
    }
    switch (cookies.action) {
      case CookieMethodAction::kRefuse:
        SendError(id, kErrorOutsideLaneSites, cookies.reason, &session_id);
        return;
      case CookieMethodAction::kDeny:
        SendError(id, kErrorMethodNotAllowed, cookies.reason, &session_id);
        return;
      case CookieMethodAction::kFilterResult:
        // Sent under an internal id; OnTabMessage filters the reply and
        // restores the client's id.
        wire_id = next_internal_id_--;
        attachment->pending_replies[wire_id] = {
            id, session_id, Attachment::ReplyWork::kFilterCookies};
        break;
      case CookieMethodAction::kScopeBatch: {
        // Contract v1 §7.1 (C1 decision on state load): the lane's sites'
        // cookies are written, the others dropped and listed in the reply.
        std::vector<std::string> dropped = DropCookiesOutside(params, sites);
        if (!dropped.empty()) {
          wire_id = next_internal_id_--;
          attachment->pending_replies[wire_id] = {
              id, session_id, Attachment::ReplyWork::kListDroppedSites};
          attachment->dropped_sites[wire_id] = std::move(dropped);
        }
        break;
      }
      case CookieMethodAction::kForward:
      case CookieMethodAction::kNotCookie:
        break;
    }
    if (base::StartsWith(method, "Fetch.")) {
      const std::string* request_id = params.FindString("requestId");
      bool request_in_lane = false;
      if (request_id) {
        auto paused = attachment->paused_request_urls.find(*request_id);
        if (paused != attachment->paused_request_urls.end()) {
          std::optional<std::string> site = SiteForUrl(GURL(paused->second));
          request_in_lane = site && sites.contains(*site);
        }
      }
      CookieMethodDecision override_decision =
          ScrubResponseOverride(method, params, request_in_lane);
      if (override_decision.action == CookieMethodAction::kRefuse) {
        SendError(id, kErrorOutsideLaneSites, override_decision.reason,
                  &session_id);
        return;
      }
      if (method == "Fetch.continueWithAuth") {
        const AuthChallenge* challenge = nullptr;
        auto seen = request_id ? attachment->auth_challenges.find(*request_id)
                               : attachment->auth_challenges.end();
        if (seen != attachment->auth_challenges.end()) {
          challenge = &seen->second;
        }
        // Credentials for a server outside the lane become CancelAuth.
        CheckAuthResponse(method, params, challenge, sites);
      }
    }
  }

  if (method == "Runtime.evaluate") {
    params = PrepareEvaluateParams(params);
    attachment->pending_evaluates.emplace(session_id, id);
  }
  const int generation = attachment->generation;
  auto weak = weak_factory_.GetWeakPtr();
  ReportCommand(*attachment, session_id, wire_id, method, params);
  if (!weak) {
    return;
  }
  if (!LaneAuthorityHolds()) {
    SendError(id, kErrorHelloRequired, "lane authority revoked", &session_id);
    RequestClose();
    return;
  }

  // Observers can run native UI code synchronously. Verify the attachment and
  // the original admission before sending to either the main or child target.
  attachment = FindAttachmentBySession(session_id);
  if (!attachment || attachment->generation != generation) {
    SendError(id, kErrorGeneric, "no tab attached for this session",
              &session_id);
    return;
  }
  if (!LaneStillOwns(*attachment)) {
    DetachAndNotify(attachment->main_session_id);
    SendError(id, kErrorGeneric, "the tab is no longer owned by this execution",
              &session_id);
    return;
  }
  const bool payment_blocked = lane_ && host_->IsPagePaymentBlocked(tab);
  const auto* current_pin = lane_ && guarded_method && client_ == kClientAgentBrowser
                                ? host_->registry().GetLiveGuard(*lane_)
                                : nullptr;
  const bool stale =
      !payment_blocked &&
      (current_pin ? current_pin->id != pin_id ||
                         !LiveGuardAllows(tab, method.starts_with("Input."))
                   : !pin_id.empty());
  const int refusal =
      payment_blocked ? kErrorMethodNotAllowed
      : stale         ? kErrorNativeDocumentChanged
      : !read_only && host_->registry().GetControl(tab) == Control::kUser
          ? kErrorUnderUserControl
      : wheel_revision && host_->WheelMutationRevision(tab) != wheel_revision
          ? kErrorWheelHeld
          : 0;
  if (refusal) {
    const char* reason =
        payment_blocked ? "agent access paused for owner-confirmed page payment"
        : stale         ? "browser reference expired"
        : refusal == kErrorUnderUserControl ? "tab is under user control"
                                            : "wheel held by user";
    attachment->pending_evaluates.erase({session_id, id});
    attachment->pending_replies.erase(wire_id);
    attachment->dropped_sites.erase(wire_id);
    ReportCompletion(*attachment, session_id, wire_id,
                     base::DictValue().Set(
                         "error", base::DictValue().Set("message", reason)));
    if (weak) {
      SendError(id, refusal, reason, &session_id);
    }
    return;
  }

  // Only forget an intercepted request after its release passed the final
  // fence. A retry still needs the original site and authentication scope.
  if (lane_) {
    if (const auto* request_id = params.FindString("requestId")) {
      if (method == "Fetch.continueWithAuth") {
        attachment->auth_challenges.erase(*request_id);
      } else if (method == "Fetch.fulfillRequest" ||
                 method == "Fetch.continueRequest" ||
                 method == "Fetch.continueResponse" ||
                 method == "Fetch.failRequest") {
        attachment->paused_request_urls.erase(*request_id);
      }
    }
  }

  if (method == "DOM.scrollIntoViewIfNeeded") {
    // Only the browser's actual Composer bounds can supply this inset.
    params.Remove("viewportBottomInset");
    if (const int inset = host_->ComposerBottomInset(tab); inset > 0) {
      params.Set("viewportBottomInset", inset);
    }
  }
  base::DictValue message;
  message.Set("id", wire_id);
  message.Set("method", method);
  message.Set("params", std::move(params));
  // The main session is the channel itself; child sessions are Chrome's own
  // ids on that channel and travel as they are (cdp_proxy.rs:2040-2062).
  if (session_id != attachment->main_session_id) {
    message.Set("sessionId", session_id);
  }
  std::optional<std::string> json = ToJson(message);
  if (!json) {
    return;
  }
  if (session_id == attachment->main_session_id) {
    const auto observed =
        attachment->observed_commands.find({session_id, wire_id});
    if (observed != attachment->observed_commands.end()) {
      if (method == "Input.dispatchMouseEvent" &&
          observed->second.work_action == "pointer_release") {
        const auto token = host_->PrepareTapePointerRelease(observed->second);
        if (!token.is_empty()) {
          attachment->channel->SendWithPointerReleaseWitness(std::move(*json),
                                                             wire_id, token);
          return;
        }
      } else if (method == "Input.insertText" ||
                 method == "Input.dispatchKeyEvent" ||
                 method == "Input.dispatchTouchEvent" ||
                 method == "Input.dispatchMouseEvent") {
        const auto token = host_->PrepareTapeInputWitness(observed->second);
        if (!token.is_empty()) {
          attachment->channel->SendWithTapeInputWitness(std::move(*json),
                                                        wire_id, token);
          return;
        }
      }
    }
  }
  attachment->channel->Send(std::move(*json));
}

bool AutomationSession::ClosedTabLaneAllowed(int id,
                                             const std::string& lane,
                                             std::string_view refused) {
  if (control_only_ || lane_ == lane) {
    return true;
  }
  SendError(id, kErrorMethodNotAllowed, refused);
  return false;
}

ClosedTabLog::Clock AutomationSession::ClosedTabClock(
    const std::string& lane) const {
  ClosedTabLog::Clock clock;
  clock.run_is_open = host_->registry().RunIsOpen(lane);
  clock.live_connections = host_->registry().LiveConnections(lane);
  return clock;
}

void AutomationSession::NoteTabsLeftOpen(
    const LaneRegistry::CloseResult& closed) {
  for (TabKey tab : closed.owned) {
    if (std::ranges::find(closed.to_close, tab) == closed.to_close.end()) {
      host_->closed_tab_log().NoteReleased(tab);
    }
  }
}

void AutomationSession::ClosedTabs(int id, const base::DictValue& params) {
  // Authorization before the params, so an unscoped caller gets -32601
  // even when `lane` is missing.
  if (!control_only_ && !lane_) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Magican.closedTabs for another lane");
    return;
  }
  const std::string* lane = params.FindString("lane");
  if (!lane || lane->empty()) {
    SendError(id, kErrorInvalidParams, "lane is required");
    return;
  }
  if (!ClosedTabLaneAllowed(
      id, *lane,
      "method not allowed: Magican.closedTabs for another lane")) {
    return;
  }
  // A viewer is one target. The lane's closed-tab log is not that target.
  if (viewer_root_) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Magican.closedTabs");
    return;
  }
  const std::vector<std::string> closed = host_->closed_tab_log().ClosedTabs(
      *lane, base::TimeTicks::Now(),
      [this](const std::string& named) { return ClosedTabClock(named); });
  base::ListValue tabs;
  for (const std::string& target_id : closed) {
    tabs.Append(target_id);
  }
  base::DictValue result;
  result.Set("tabs", std::move(tabs));
  SendResult(id, std::move(result));
}

void AutomationSession::PinClosedTab(int id, const base::DictValue& params) {
  if (!control_only_ && !lane_) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Magican.pinClosedTab for another lane");
    return;
  }
  const std::string* lane = params.FindString("lane");
  if (!lane || lane->empty()) {
    SendError(id, kErrorInvalidParams, "lane is required");
    return;
  }
  // A foreign lane is refused before targetId is read, so a missing
  // targetId is still this refusal and not -32602.
  if (!ClosedTabLaneAllowed(
          id, *lane,
          "method not allowed: Magican.pinClosedTab for another lane")) {
    return;
  }
  if (viewer_root_) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Magican.pinClosedTab");
    return;
  }
  const std::string* target_id = params.FindString("targetId");
  if (!target_id || target_id->empty()) {
    SendError(id, kErrorInvalidParams, "targetId is required");
    return;
  }
  const ClosedTabLog::PinResult pinned = host_->closed_tab_log().Pin(
      *lane, *target_id, base::TimeTicks::Now(),
      [this](const std::string& named) { return ClosedTabClock(named); });
  base::DictValue result;
  result.Set("pinned", pinned.pinned);
  if (pinned.pinned) {
    result.Set("generation", pinned.generation);
  } else {
    result.Set("reason", pinned.reason);
  }
  SendResult(id, std::move(result));
}

void AutomationSession::UnpinClosedTab(int id, const base::DictValue& params) {
  if (!control_only_ && !lane_) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Magican.unpinClosedTab for another lane");
    return;
  }
  const std::string* lane = params.FindString("lane");
  if (!lane || lane->empty()) {
    SendError(id, kErrorInvalidParams, "lane is required");
    return;
  }
  // A foreign lane is refused before targetId and generation are read.
  if (!ClosedTabLaneAllowed(
          id, *lane,
          "method not allowed: Magican.unpinClosedTab for another lane")) {
    return;
  }
  if (viewer_root_) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Magican.unpinClosedTab");
    return;
  }
  const std::string* target_id = params.FindString("targetId");
  const std::optional<int> generation = params.FindInt("generation");
  if (!target_id || target_id->empty()) {
    SendError(id, kErrorInvalidParams, "targetId is required");
    return;
  }
  if (!generation) {
    SendError(id, kErrorInvalidParams, "generation is required");
    return;
  }
  const ClosedTabLog::UnpinResult unpinned = host_->closed_tab_log().Unpin(
      *lane, *target_id, *generation, base::TimeTicks::Now(),
      [this](const std::string& named) { return ClosedTabClock(named); });
  base::DictValue result;
  result.Set("unpinned", unpinned.unpinned);
  if (!unpinned.unpinned) {
    result.Set("reason", unpinned.reason);
  }
  SendResult(id, std::move(result));
}

void AutomationSession::GetTargets(int id) {
  base::AutoReset output_scope(&output_cancellation_,
                               host_->GetSnapshotOutputCancellation());
  base::ListValue infos;
  for (const TabTarget& target : host_->ListTabs()) {
    // A3, O5, O6: a lane sees only what it owns; MagicVault's unscoped
    // connection sees every attachable tab.
    if (lane_ && !host_->registry().IsOwned(*lane_, target.tab)) {
      continue;
    }
    // A viewer sees its target and popups opened while it is up.
    if (!MaySeeTab(target.tab)) {
      continue;
    }
    // The sign-in viewer follows an admitted popup by this opener link.
    // The browser has already checked the ancestry. Other clients omit it.
    const std::string* opener_field = nullptr;
    std::string opener_id;
    if (viewer_root_ && target.tab != *viewer_root_) {
      if (std::optional<TabKey> opener =
              host_->registry().PopupOpener(target.tab)) {
        if (auto opener_target_id = host_->TargetIdFor(*opener)) {
          opener_id = std::move(*opener_target_id);
          opener_field = &opener_id;
        }
      }
    }
    infos.Append(TargetInfo(target, /*attached=*/false, /*attachable=*/true,
                            opener_field));
  }
  // An owned tab TargetFor hid (chrome://, file:, the other non-web
  // schemes) is still open. A scoped list says so. An unscoped list does
  // not gain those rows. A viewer does not learn the lane's other tabs.
  if (lane_ && !viewer_root_) {
    for (const TabTarget& target : host_->ListUnattachableOwned(*lane_)) {
      // The id and the refusal only. The url and the title stay in the
      // browser, so a file path or a chrome:// title never reaches the agent.
      base::DictValue info;
      info.Set("targetId", target.target_id);
      info.Set("type", "page");
      info.Set("attachable", false);
      infos.Append(std::move(info));
    }
  }
  base::DictValue result;
  result.Set("targetInfos", std::move(infos));
  SendResult(id, std::move(result));
}

void AutomationSession::CreateTarget(int id, const base::DictValue& params) {
  // A fill or a sign-in viewer does not open tabs. Checked before the lane
  // and the run, so the reply does not depend on the URL.
  if (fill_ || viewer_root_) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Target.createTarget");
    return;
  }
  if (!lane_) {
    SendError(id, kErrorGeneric,
              "Creating a tab requires a scoped browser session");
    return;
  }
  // Checked before the URL, so a closed run does not open a tab and the
  // reply does not depend on the params. Hello stays admitted until revoke.
  if (!host_->registry().RunIsOpen(*lane_)) {
    SendError(id, kErrorGeneric, "the lane's run has ended");
    return;
  }
  if (const std::string* context = params.FindString("browserContextId");
      context && *context != "default") {
    SendError(id, kErrorGeneric, "browser contexts are not supported");
    return;
  }
  const std::string* url_param = params.FindString("url");
  const std::string url =
      url_param && !url_param->empty() ? *url_param : "about:blank";
  // GURL strips ASCII whitespace before it parses, so "https://exa mple.com"
  // would become a real host. Refuse the raw string first.
  if (std::ranges::any_of(url, [](char c) {
        return base::IsAsciiWhitespace(c);
      })) {
    SendError(id, kErrorGeneric, "Cannot navigate to invalid URL");
    return;
  }
  // A schemeless string parses to an empty GURL, and Navigate() DCHECKs on
  // empty URLs; refuse anything invalid, as Page.navigate does
  // (page_handler.cc:1022-1026).
  const GURL gurl(url);
  if (!gurl.is_valid()) {
    SendError(id, kErrorGeneric, "Cannot navigate to invalid URL");
    return;
  }
  // The tab is opened by the browser, not by the page, so the URL policy is
  // checked here: content's own check (target_handler.cc:1398) never runs.
  if (!MayAttachToURL(gurl, /*is_webui=*/false)) {
    SendError(id, kErrorGeneric, "Not allowed");
    return;
  }
  std::optional<TabTarget> created;
  if (host_->IsTablessLane(*lane_)) {
    // Contract v1.3: an offscreen target. CDP's own width and height
    // (Target.createTarget) size it.
    base::expected<TabTarget, AutomationHost::TablessCreateError> offscreen =
        host_->CreateTablessTarget(
            *lane_, url,
            tabless::ClampSize(params.FindInt("width"),
                               params.FindInt("height")));
    if (!offscreen.has_value()) {
      if (offscreen.error() ==
          AutomationHost::TablessCreateError::kCapacity) {
        SendError(id, kErrorTablessCapacity, "tab-less capacity reached");
      } else {
        SendError(id, kErrorGeneric,
                  "The task's browser window is unavailable");
      }
      return;
    }
    created = std::move(*offscreen);
  } else {
    const bool background = params.FindBool("background").value_or(false);
    created = host_->CreateTab(*lane_, url, background);
  }
  if (!created) {
    SendError(id, kErrorGeneric, "The task's browser window is unavailable");
    return;
  }
  if (host_->registry().Own(*lane_, created->tab)) {
    host_->closed_tab_log().NoteTracked(
        *lane_, created->tab, created->target_id, base::TimeTicks::Now(),
        [this](const std::string& named) { return ClosedTabClock(named); });
  }
  base::DictValue result;
  result.Set("targetId", created->target_id);
  SendResult(id, std::move(result));
}

void AutomationSession::AttachToTarget(int id, const base::DictValue& params) {
  // Before the target lookup, so a closed run does not reveal whether the
  // id exists. An unscoped connection has no lane and is unchanged.
  if (lane_ && !host_->registry().RunIsOpen(*lane_)) {
    SendError(id, kErrorGeneric, "the lane's run has ended");
    return;
  }
  const std::string* target_id = params.FindString("targetId");
  if (!target_id) {
    SendError(id, kErrorInvalidParams, "targetId is required");
    return;
  }
  std::optional<TabTarget> target = host_->FindTarget(*target_id);
  if (!target) {
    // Fixed texts from here on: error messages never echo params
    // (contract v1 §2).
    SendError(id, kErrorGeneric, "invalid targetId");
    return;
  }
  if ((lane_ && !host_->registry().IsOwned(*lane_, target->tab)) ||
      !MaySeeTab(target->tab)) {
    // O5, wording from cdp_proxy.rs:1487 without the id.
    SendError(id, kErrorGeneric,
              "the tab is not owned by this execution; attach is only "
              "allowed on task-created tabs, the bound owner tab, and their "
              "popups");
    return;
  }
  auto attachment = std::make_unique<Attachment>();
  attachment->channel = host_->Attach(*target, this);
  if (!attachment->channel) {
    SendError(id, kErrorGeneric, "Failed to attach to the tab");
    return;
  }
  attachment->target = *target;
  attachment->generation = host_->registry().observers().NextGeneration();
  attachment->main_session_id =
      base::Uuid::GenerateRandomV4().AsLowercaseString();
  const std::string session_id = attachment->main_session_id;
  attachments_.emplace(session_id, std::move(attachment));

  // T5: the reply, then the attachedToTarget event real Chrome sends
  // (cdp_proxy.rs:1832-1846), then the bootstrap.
  base::DictValue result;
  result.Set("sessionId", session_id);
  SendResult(id, std::move(result));
  base::DictValue event;
  event.Set("sessionId", session_id);
  event.Set("targetInfo", TargetInfo(*target, /*attached=*/true));
  event.Set("waitingForDebugger", false);
  SendEvent("Target.attachedToTarget", std::move(event));
  SendBootstrap(session_id);
}

void AutomationSession::SendBootstrap(const std::string& main_session_id) {
  // cdp_proxy.rs:2357-2418.
  std::vector<std::pair<std::string, base::DictValue>> commands;
  commands.emplace_back("Network.enable", base::DictValue());
  commands.emplace_back("Runtime.enable", base::DictValue());
  commands.emplace_back("DOM.enable", base::DictValue());
  commands.emplace_back("Page.enable", base::DictValue());
  {
    base::DictValue filter_entry;
    filter_entry.Set("type", "iframe");
    filter_entry.Set("exclude", false);
    base::ListValue filter;
    filter.Append(std::move(filter_entry));
    base::DictValue auto_attach;
    auto_attach.Set("autoAttach", true);
    auto_attach.Set("waitForDebuggerOnStart", false);
    auto_attach.Set("flatten", true);
    auto_attach.Set("filter", std::move(filter));
    commands.emplace_back("Target.setAutoAttach", std::move(auto_attach));
  }
  if (lane_) {
    // A task tab renders in the background; emulated focus keeps its
    // timers and load events normal (cdp_proxy.rs:2350-2356).
    base::DictValue focus;
    focus.Set("enabled", true);
    commands.emplace_back("Emulation.setFocusEmulationEnabled",
                          std::move(focus));
    base::DictValue lifecycle;
    lifecycle.Set("state", "active");
    commands.emplace_back("Page.setWebLifecycleState", std::move(lifecycle));
  }
  for (auto& [method, params] : commands) {
    // Each Send reaches content synchronously; look the attachment up again
    // in case the tab went away during the previous one.
    auto it = attachments_.find(main_session_id);
    if (it == attachments_.end()) {
      return;
    }
    auto& attachment = *it->second;
    const TabKey tab = attachment.target.tab;
    if (lane_ && !IsAllowedUnderUserControl(method) &&
        LaneStillOwns(attachment) &&
        host_->registry().GetControl(tab) != Control::kUser &&
        !host_->WheelMutationRevision(tab)) {
      attachment.deferred_bootstrap.emplace_back(std::move(method),
                                                 std::move(params));
    } else {
      SendInternal(attachment, method, std::move(params));
    }
  }
}

void AutomationSession::ReplayDeferredBootstrap(
    const std::string& main_session_id,
    int generation,
    uint64_t revision) {
  auto weak = weak_factory_.GetWeakPtr();
  while (weak && LaneAuthorityHolds()) {
    auto it = attachments_.find(main_session_id);
    if (it == attachments_.end() || it->second->generation != generation ||
        it->second->deferred_bootstrap.empty() || !LaneStillOwns(*it->second)) {
      return;
    }
    auto& attachment = *it->second;
    const TabKey tab = attachment.target.tab;
    if (host_->registry().GetControl(tab) == Control::kUser ||
        host_->WheelMutationRevision(tab) != revision) {
      return;
    }
    auto command = std::move(attachment.deferred_bootstrap.front());
    attachment.deferred_bootstrap.pop_front();
    SendInternal(attachment, command.first, std::move(command.second));
  }
}

void AutomationSession::SendInternal(Attachment& attachment,
                                     std::string_view method,
                                     base::DictValue params,
                                     const std::string* child_session_id) {
  // A visible tab (e.g. the stage presenter) is never frozen, and content
  // DCHECKs on any SetPageFrozen for it; the lifecycle nudge is only for
  // background task tabs. Checked at send time so deferred replays agree.
  if (method == "Page.setWebLifecycleState" &&
      host_->IsTabVisible(attachment.target.tab)) {
    return;
  }
  if (!IsAllowedUnderUserControl(method) &&
      (host_->registry().GetControl(attachment.target.tab) == Control::kUser ||
       (lane_ && (!LaneStillOwns(attachment) ||
                  !host_->WheelMutationRevision(attachment.target.tab))))) {
    return;
  }
  base::DictValue message;
  message.Set("id", next_internal_id_--);
  message.Set("method", method);
  message.Set("params", std::move(params));
  if (child_session_id) {
    message.Set("sessionId", *child_session_id);
  }
  if (std::optional<std::string> json = ToJson(message)) {
    attachment.channel->Send(std::move(*json));
  }
}

void AutomationSession::EnableRuntimeOnChild(
    const std::string& main_session_id,
    const std::string& child_session_id) {
  auto it = attachments_.find(main_session_id);
  if (it == attachments_.end() ||
      !it->second->child_session_ids.contains(child_session_id)) {
    return;
  }
  SendInternal(*it->second, "Runtime.enable", base::DictValue(),
               &child_session_id);
}

void AutomationSession::DetachFromTarget(
    int id,
    const base::DictValue& params,
    const std::string* message_session_id) {
  // T6: params.sessionId, else every session on params.targetId, else the
  // message's own sessionId (cdp_proxy.rs:1191-1214).
  std::vector<std::string> sessions;
  if (const std::string* session_id = params.FindString("sessionId")) {
    sessions.push_back(*session_id);
  } else if (const std::string* target_id = params.FindString("targetId")) {
    for (const auto& [main_id, attachment] : attachments_) {
      if (attachment->target.target_id == *target_id) {
        sessions.push_back(main_id);
      }
    }
  } else if (message_session_id) {
    sessions.push_back(*message_session_id);
  }

  for (const std::string& session_id : sessions) {
    if (attachments_.contains(session_id)) {
      DetachMainSession(session_id);
      continue;
    }
    // A child session rides its parent's attachment. Content is told too,
    // so the child's events stop; anything already queued is dropped in
    // OnTabMessage because the id is no longer registered.
    auto child = child_to_main_.find(session_id);
    if (child != child_to_main_.end()) {
      auto parent = attachments_.find(child->second);
      child_to_main_.erase(child);
      if (parent != attachments_.end()) {
        parent->second->child_session_ids.erase(session_id);
        base::DictValue detach;
        detach.Set("sessionId", session_id);
        SendInternal(*parent->second, "Target.detachFromTarget",
                     std::move(detach));
      }
    }
  }
  SendResult(id, base::DictValue(), message_session_id);
}

void AutomationSession::DetachMainSession(const std::string& main_session_id) {
  auto it = attachments_.find(main_session_id);
  if (it == attachments_.end()) {
    return;
  }
  for (const std::string& child : it->second->child_session_ids) {
    child_to_main_.erase(child);
  }
  std::vector<std::pair<std::string, int>> pending_trace_bodies;
  for (const auto& pending : it->second->trace_bodies) {
    pending_trace_bodies.push_back(pending.first);
  }
  for (const auto& [session_id, internal_id] : pending_trace_bodies) {
    FinishTraceBody(session_id, internal_id, nullptr);
  }
  // Destroying the channel detaches the restricted client.
  attachments_.erase(it);
}

void AutomationSession::CloseTarget(int id, const base::DictValue& params) {
  const std::string* target_id = params.FindString("targetId");
  std::optional<TabTarget> target =
      target_id ? host_->FindTarget(*target_id) : std::nullopt;
  if (!target) {
    SendError(id, kErrorGeneric, "invalid targetId");
    return;
  }
  if ((lane_ && !host_->registry().IsOwned(*lane_, target->tab)) ||
      !MaySeeTab(target->tab)) {
    SendError(id, kErrorGeneric,
              "the tab is not owned by this execution; close is only "
              "allowed on task-created tabs, the bound owner tab, and their "
              "popups");
    return;
  }
  // G3: closing is a write; refused while the user holds the tab.
  if (host_->registry().GetControl(target->tab) == Control::kUser) {
    SendError(id, kErrorUnderUserControl, "tab is under user control");
    return;
  }
  if (lane_ && !host_->WheelMutationRevision(target->tab)) {
    SendError(id, kErrorWheelHeld, "wheel held by user");
    return;
  }
  if (!host_->CloseTab(target->tab)) {
    SendError(id, kErrorGeneric, "Failed to close the tab");
    return;
  }
  host_->registry().DropTab(target->tab);
  base::DictValue result;
  result.Set("success", true);
  SendResult(id, std::move(result));
}

void AutomationSession::CloseLane(int id, const base::DictValue& params) {
  // Fill and viewer are scoped connections, and neither may close the lane.
  // Checked before the params, so a missing lane is still this refusal.
  if (fill_ || viewer_root_) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Magican.closeLane for another lane");
    return;
  }
  const std::string* lane = params.FindString("lane");
  if (!lane || lane->empty()) {
    SendError(id, kErrorInvalidParams, "lane is required");
    return;
  }
  // Only the lane itself, or Magician's control connection, may close a
  // lane (spec §4.2, contract v1 §4.4).
  if (!control_only_ && lane_ != *lane) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Magican.closeLane for another lane");
    return;
  }
  // A wrong type is refused rather than read as false, which would close
  // tabs the caller meant to keep (contract v1 §4).
  const base::Value* keep_tabs_value = FindOptional(params, "keepTabs");
  if (keep_tabs_value && !keep_tabs_value->is_bool()) {
    SendError(id, kErrorInvalidParams, "keepTabs must be a boolean");
    return;
  }
  const bool keep_tabs = keep_tabs_value && keep_tabs_value->GetBool();
  host_->registry().DropFillGrants(*lane);
  std::map<TabKey, uint64_t> close_revisions;
  base::RepeatingCallback<bool(TabKey)> may_close;
  if (control_only_) {
    may_close = base::BindRepeating(
        [](const AutomationHost* host, TabKey tab) {
          return !host->KeepWheelHeldTab(tab);
        },
        base::Unretained(host_.get()));
  } else {
    may_close = base::BindRepeating(
        [](const AutomationHost* host, std::map<TabKey, uint64_t>* revisions,
           TabKey tab) {
          const auto revision = host->WheelMutationRevision(tab);
          if (revision) {
            revisions->emplace(tab, *revision);
          }
          return revision.has_value();
        },
        base::Unretained(host_.get()), &close_revisions);
  }
  LaneRegistry::CloseResult closed =
      host_->registry().CloseLane(*lane, keep_tabs, std::move(may_close));
  NoteTabsLeftOpen(closed);
  // Gap 4 records this classification before any detach, session teardown
  // or CloseTab. A scoped closeLane does not end the run and does not cut
  // the lane's other agent sessions. It does end the lane's fill and
  // viewer. Those agents let go of a tab they no longer own on their next
  // message.
  if (control_only_) {
    host_->NoteLaneEnd(*lane, keep_tabs, closed.to_close);
    host_->CutScopedSessions(*lane);
  } else {
    host_->CutDelegatedSessions(*lane);
  }
  // Handed-off and closed tabs leave this connection now, as the extension
  // detached the debugger from the session's tabs (background.js:1614-1618).
  std::vector<std::string> released;
  for (const auto& [main_id, attachment] : attachments_) {
    if (std::ranges::find(closed.owned, attachment->target.tab) !=
        closed.owned.end()) {
      released.push_back(main_id);
    }
  }
  for (const std::string& main_id : released) {
    DetachAndNotify(main_id);
  }
  // A tab whose close went out leaves the lane at once, so no connection of
  // the lane can drive it while it closes. If its page keeps it open
  // (beforeunload, "Stay"), the user chose to keep it: it is theirs, like a
  // handed-off tab. A tab whose close could not even be requested stays in
  // the lane for a retry, and `cleared` is false.
  int closed_count = 0;
  int failed_count = 0;
  for (TabKey tab : closed.to_close) {
    if (control_only_ && host_->registry().IsOwned(*lane, tab) &&
        host_->KeepWheelHeldTab(tab)) {
      host_->registry().DropTab(tab);
      continue;
    }
    // Detach and earlier closes can reenter the browser. Do not close into a
    // document or run that changed while this scoped batch was in progress.
    if (!control_only_ &&
        (!LaneAuthorityHolds() || !host_->registry().IsOwned(*lane, tab) ||
         host_->registry().GetControl(tab) == Control::kUser ||
         host_->WheelMutationRevision(tab) != close_revisions.at(tab))) {
      ++failed_count;
      continue;
    }
    if (host_->CloseTab(tab)) {
      host_->registry().DropTab(tab);
      ++closed_count;
    } else {
      ++failed_count;
    }
  }
  // Tabs that stay open leave the task group, as the extension ungrouped on
  // keepTabs (background.js:1610-1611); the run is over either way.
  host_->ReleaseLaneSurface(*lane, closed.owned);
  // Only Magician's closeLane ends the run: the lane's pushed status goes
  // (contract v1 §4.4, §4.5, amendments 2 and 3). A lane closing its own
  // tabs keeps it.
  if (control_only_) {
    host_->registry().EndRun(*lane, keep_tabs);
    host_->registry().observers().ClearStatus(*lane);
    host_->EndLanePresentation(*lane);
    // The observer gets traceEnd after every earlier frame, then closes
    // (contract v1 §4.8, §5.3).
    host_->registry().observers().EndTrace(*lane, /*end_marker=*/true);
  }
  base::DictValue result;
  result.Set("cleared", failed_count == 0);
  result.Set("closedTabs", closed_count);
  result.Set("failedTabs", failed_count);
  result.Set("ownedTabs", static_cast<int>(closed.owned.size()));
  SendResult(id, std::move(result));
}

void AutomationSession::GrantLane(int id, const base::DictValue& params) {
  // Contract v1 §4: Magician's control connection only, not a Magician
  // connection that said hello with a lane.
  if (!control_only_) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Magican.grantLane");
    return;
  }
  const std::string* lane = params.FindString("lane");
  if (!lane || lane->empty()) {
    SendError(id, kErrorInvalidParams, "lane is required");
    return;
  }
  const base::Value* work_execution =
      FindOptional(params, "workActionExecutionId");
  const base::Value* work_tape = params.Find("workActionTape");
  if (work_tape && (!work_execution || !work_tape->is_bool())) {
    SendError(id, kErrorInvalidParams, "invalid Tape work receipt option");
    return;
  }
  if (work_execution &&
      (!peer_.verified || edge_control_ || lane->size() > 256 ||
       !work_execution->is_string() ||
       !ValidWorkActionExecutionId(work_execution->GetString()))) {
    SendError(id, kErrorInvalidParams, "work action receipts are unavailable");
    return;
  }
  // Contract v1 §4.1: how the lane's task surface looks.
  const base::Value* label = FindOptional(params, "label");
  const base::Value* surface = FindOptional(params, "surface");
  const base::Value* focus = FindOptional(params, "focus");
  if ((label && !label->is_string()) || (surface && !surface->is_string()) ||
      (focus && !focus->is_bool())) {
    SendError(id, kErrorInvalidParams,
              "label and surface must be strings, focus a boolean");
    return;
  }
  // Contract v1.3.1: `partition:"isolated"` with `surface:"own_window"`
  // makes the run's tabs open in a window of its own on a partition slot.
  const base::Value* partition = FindOptional(params, "partition");
  if (partition && !partition->is_string()) {
    SendError(id, kErrorInvalidParams, "partition must be a string");
    return;
  }
  const bool wants_isolated = partition != nullptr;
  std::optional<TeachStagePurpose> teach_stage;
  if (const auto* value = params.Find("teachStage")) {
    if (!peer_.verified || edge_control_ || host_->IsHeadless() ||
        wants_isolated || !surface || surface->GetString() != "own_window" ||
        !(teach_stage = ReadTeachStagePurpose(*lane, *value))) {
      SendError(id, kErrorInvalidParams, "invalid Teach stage presentation");
      return;
    }
  }
  if (wants_isolated) {
    tabless::IsolatedGrantRequest request;
    if (surface) {
      request.surface = surface->GetString();
    }
    request.partition = partition->GetString();
    request.headless = host_->IsHeadless();
    request.available = !edge_control_ && peer_.verified &&
                        host_->IsolatedVisibleAvailable();
    if (std::optional<std::string_view> refusal =
            tabless::IsolatedGrantRefusal(request)) {
      SendError(id, kErrorInvalidParams, std::string(*refusal));
      return;
    }
  }
  // Contract v1.3: `surface:"tabless"` makes the run's targets offscreen.
  // The surface is fixed for the run, and the check runs before the token
  // is minted, so a refused grant changes nothing.
  const bool wants_tabless =
      surface && surface->GetString() == tabless::kSurfaceName;
  bool is_tabless = host_->IsTablessLane(*lane);
  bool is_isolated = host_->IsIsolatedLane(*lane);
  if (((is_tabless && !wants_tabless) || (is_isolated && !wants_isolated)) &&
      !host_->registry().RunIsOpen(*lane)) {
    // A new run of a lane whose tab-less or isolated run ended or was
    // revoked: that run is over, and this grant does not ask for another.
    host_->EndTablessLane(*lane);
    is_tabless = false;
    is_isolated = false;
  }
  // An isolated run keeps its window and jar: a grant that names another
  // surface during it is refused; one that names none keeps the run, and
  // only a verified Magician control connection may renew it (as a
  // tab-less run).
  if (is_isolated && !wants_isolated && surface) {
    SendError(id, kErrorInvalidParams,
              "surface cannot change during an isolated run");
    return;
  }
  if (is_isolated && (edge_control_ || !peer_.verified)) {
    SendError(id, kErrorInvalidParams, "isolated lanes are unavailable");
    return;
  }
  if (wants_tabless || is_tabless) {
    if (edge_control_ || !peer_.verified || !host_->TablessAvailable()) {
      SendError(id, kErrorInvalidParams, "tab-less lanes are unavailable");
      return;
    }
    if (is_tabless && surface && !wants_tabless) {
      SendError(id, kErrorInvalidParams,
                "surface cannot change during a tab-less run");
      return;
    }
    if (!is_tabless && !host_->registry().OwnedTabs(*lane).empty()) {
      SendError(id, kErrorInvalidParams,
                "surface cannot change while the lane holds tabs");
      return;
    }
    switch (host_->GrantTablessLane(*lane)) {
      case AutomationHost::TablessGrant::kOk:
        break;
      case AutomationHost::TablessGrant::kNoCapacity:
        SendError(id, kErrorTablessCapacity, "tab-less capacity reached");
        return;
      case AutomationHost::TablessGrant::kUnavailable:
        SendError(id, kErrorInvalidParams, "tab-less lanes are unavailable");
        return;
    }
  }
  if (wants_isolated) {
    // A visible lane that already holds tabs in the user's jar cannot move
    // them into a partition.
    if (!is_isolated && !host_->registry().OwnedTabs(*lane).empty()) {
      SendError(id, kErrorInvalidParams,
                "surface cannot change while the lane holds tabs");
      return;
    }
    // Same accounting as a tab-less lane: one slot from the same pool.
    switch (host_->GrantIsolatedLane(*lane)) {
      case AutomationHost::TablessGrant::kOk:
        break;
      case AutomationHost::TablessGrant::kNoCapacity:
        SendError(id, kErrorTablessCapacity, "tab-less capacity reached");
        return;
      case AutomationHost::TablessGrant::kUnavailable:
        SendError(id, kErrorInvalidParams, "isolated lanes are unavailable");
        return;
    }
  }
  LanePresentation presentation;
  presentation.teach_stage = std::move(teach_stage);
  if (label) {
    // Empty after trimming counts as absent.
    presentation.label = NormalizeLaneLabel(label->GetString());
  }
  // A tab-less grant leaves the visible surface at its default: a promoted
  // target opens as `auto` would.
  if (surface && !wants_tabless) {
    presentation.surface = ParseSurfaceKind(surface->GetString());
  }
  if (focus) {
    presentation.focus = focus->GetBool();
  }
  LaneRegistry& registry = host_->registry();
  const bool fresh_grant = !registry.IsGranted(*lane);
  base::DictValue result;
  result.Set("token", registry.GrantLane(*lane));
  if (work_execution) {
    auto send = base::BindRepeating(
        [](base::WeakPtr<AutomationSession> owner,
           const base::DictValue& receipt) {
          if (owner && owner->has_verified_peer()) {
            owner->SendControlEvent(kWorkActionReceiptEvent, receipt);
          }
        },
        weak_factory_.GetWeakPtr());
    std::string epoch = registry.BindWorkActionReceipts(
        *lane, work_execution->GetString(), fresh_grant,
        work_tape && work_tape->GetBool(), std::move(send));
    if (!epoch.empty()) {
      result.Set("workActionEpoch", std::move(epoch));
      if (work_tape && work_tape->GetBool()) {
        result.Set("workActionTape", true);
      }
    }
  } else {
    registry.ClearWorkActionReceipts(*lane);
  }

  host_->SetLanePresentation(*lane, presentation);
  SendResult(id, std::move(result));
}

void AutomationSession::RevokeLane(int id, const base::DictValue& params) {
  // Contract v1 §4: Magician's control connection only, not a Magician
  // connection that said hello with a lane.
  if (!control_only_) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Magican.revokeLane");
    return;
  }
  const std::string* lane = params.FindString("lane");
  if (!lane || lane->empty()) {
    SendError(id, kErrorInvalidParams, "lane is required");
    return;
  }
  // Read the ended-run disposition before RevokeLane erases it. A revoke
  // while the run is open only drops the token. A revoke of a run a control
  // closeLane already ended sweeps what the lane still owns, with that
  // closeLane's keepTabs, and does not open the late-popup window.
  const std::optional<bool> ended_keep_tabs =
      host_->registry().EndedRunKeepTabs(*lane);
  if (ended_keep_tabs.has_value() && host_->registry().IsGranted(*lane)) {
    SweepEndedRun(*lane, *ended_keep_tabs);
  }
  // Unused fill tokens go now. A live fill or viewer is bound to this
  // grant: the generation moves, and the connection closes now. A later
  // grant does not revive it. An agent stays up and loses authority on
  // its next command.
  host_->registry().DropFillGrants(*lane);
  base::DictValue result;
  result.Set("revoked", host_->registry().RevokeLane(*lane));
  host_->CutDelegatedSessions(*lane);
  // The lane's observer closes without traceEnd (contract v1 §4.8).
  host_->registry().observers().EndTrace(*lane, /*end_marker=*/false);
  host_->EndLanePresentation(*lane);
  SendResult(id, std::move(result));
}

void AutomationSession::SweepEndedRun(const std::string& lane,
                                      bool keep_tabs) {
  // No EndRun, no status clear, no traceEnd, no NoteLaneEnd. closeLane
  // already did those. Tabs to close stay owned until this close is
  // requested, as in closeLane.
  LaneRegistry::CloseResult closed =
      host_->registry().CloseLane(lane, keep_tabs);
  NoteTabsLeftOpen(closed);
  for (TabKey tab : closed.to_close) {
    if (host_->CloseTabUnlessUserKeepsIt(tab)) {
      host_->registry().DropTab(tab);
    }
  }
  host_->ReleaseLaneSurface(lane, closed.owned);
}

void AutomationSession::GrantFill(int id, const base::DictValue& params) {
  // Control only, and before the params, so a scoped caller is refused
  // even when lane is missing (contract v1 §4.3b).
  if (!control_only_) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Magican.grantFill");
    return;
  }
  const std::string* lane = params.FindString("lane");
  if (!lane || lane->empty()) {
    SendError(id, kErrorInvalidParams, "lane is required");
    return;
  }
  if (!host_->registry().IsGranted(*lane)) {
    SendError(id, kErrorInvalidParams, "lane not granted");
    return;
  }
  std::optional<std::string> target_id;
  if (const base::Value* target = FindOptional(params, "targetId")) {
    if (!target->is_string() || !FillTargetIdOk(target->GetString())) {
      SendError(id, kErrorInvalidParams, "targetId is invalid");
      return;
    }
    const std::string& requested_target_id = target->GetString();
    const std::optional<TabTarget> found =
        host_->FindTarget(requested_target_id);
    if (!found || host_->IsTabPrivate(found->tab) ||
        !host_->registry().IsOwned(*lane, found->tab)) {
      SendError(id, kErrorInvalidParams, "targetId is invalid");
      return;
    }
    target_id = requested_target_id;
  }
  const std::string token = host_->registry().GrantFill(
      *lane, target_id, base::TimeTicks::Now());
  if (token.empty()) {
    SendError(id, kErrorInvalidParams, "lane not granted");
    return;
  }
  base::DictValue result;
  result.Set("token", token);
  result.Set(
      "expiresInMs",
      static_cast<int>(LaneRegistry::kFillGrantLifetime.InMilliseconds()));
  SendResult(id, std::move(result));
}

void AutomationSession::SetLaneStatus(int id, const base::DictValue& params) {
  if (!control_only_) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Magican.setLaneStatus");
    return;
  }
  const std::string* lane = params.FindString("lane");
  const std::string* execution_id = params.FindString("executionId");
  const std::string* status_name = params.FindString("status");
  if (!lane || lane->empty() || !execution_id || execution_id->empty() ||
      !status_name) {
    SendError(id, kErrorInvalidParams,
              "lane, executionId and status are required");
    return;
  }
  std::optional<LaneRunStatus> status = ParseLaneRunStatus(*status_name);
  if (!status) {
    // Fixed text: error messages never echo params (contract v1 §2).
    SendError(id, kErrorInvalidParams, "unknown status");
    return;
  }
  const base::Value* escalation = FindOptional(params, "escalation");
  const base::Value* input_type = FindOptional(params, "inputType");
  const base::Value* control_request_id =
      FindOptional(params, "controlRequestId");
  const base::Value* handoff_target_id =
      FindOptional(params, "handoffTargetId");
  const base::Value* submission_request_id =
      FindOptional(params, "submissionRequestId");
  // X2 names the field pending_item_id; the other fields are camelCase, so
  // both spellings are read and an empty or unsafe id is simply no link.
  const base::Value* pending_item_id = FindOptional(params, "pendingItemId");
  if (!pending_item_id) {
    pending_item_id = FindOptional(params, "pending_item_id");
  }
  const base::Value* peer = FindOptional(params, "peer");
  const base::Value* peer_grant = FindOptional(params, "peerGrant");
  const std::optional<PeerGrant> parsed_peer_grant =
      peer_grant ? ReadPeerGrant(*peer_grant) : std::nullopt;
  if ((peer && !peer->is_string()) ||
      (peer_grant && !parsed_peer_grant) ||
      (pending_item_id && !pending_item_id->is_string()) ||
      (escalation && !escalation->is_string()) ||
      (input_type && !input_type->is_string()) ||
      (control_request_id && !control_request_id->is_string()) ||
      (handoff_target_id && !handoff_target_id->is_string()) ||
      (submission_request_id && !submission_request_id->is_string())) {
    SendError(id, kErrorInvalidParams,
              "optional status fields must be strings");
    return;
  }
  // An ungranted lane, or one whose run Magician closed, stores nothing: a
  // final status that races Magician's closeLane cannot outlive the run
  // (contract v1 §4.5).
  if (host_->registry().RunIsOpen(*lane)) {
    LaneStatus lane_status;
    lane_status.lane = *lane;
    lane_status.execution_id = *execution_id;
    lane_status.status = *status;
    if (escalation) {
      lane_status.escalation = escalation->GetString();
    }
    if (input_type) {
      lane_status.input_type = base::ToLowerASCII(input_type->GetString());
    }
    if (control_request_id) {
      lane_status.control_request_id = control_request_id->GetString();
    }
    if (handoff_target_id) {
      lane_status.handoff_target_id = handoff_target_id->GetString();
    }
    // Empty and missing leave the field unset. needs_user and
    // browser_handoff do not invent a submission id.
    if (submission_request_id &&
        !submission_request_id->GetString().empty()) {
      lane_status.submission_request_id =
          submission_request_id->GetString();
    }
    if (pending_item_id && IsPendingItemId(pending_item_id->GetString())) {
      lane_status.pending_item_id = pending_item_id->GetString();
    }
    // A peer-driven run names who drives, so the chip can show the identity
    // and not an icon alone. Empty and missing leave the field unset; the
    // bound keeps the chip a chip and not a second title.
    if (client_ == kClientMagician && peer_.verified && !edge_control_ &&
        !observe_only_ && peer && !peer->GetString().empty() &&
        peer->GetString().size() <= 32) {
      lane_status.peer = peer->GetString();
    }
    if (parsed_peer_grant && peer && lane_status.peer &&
        parsed_peer_grant->lane == *lane &&
        parsed_peer_grant->execution_id == *execution_id &&
        client_ == kClientMagician && peer_.verified && !edge_control_ &&
        !observe_only_) {
      lane_status.peer_grant = parsed_peer_grant;
    } else if (peer_grant) {
      SendError(id, kErrorInvalidParams, "peer grant is not current");
      return;
    }
    if (host_->AcceptsLaneStatus(lane_status)) {
      host_->registry().observers().SetStatus(std::move(lane_status));
    }
  }
  SendResult(id, base::DictValue());
}

bool AutomationSession::PeerGrantReleaseAcknowledged(
    const base::DictValue& params) {
  if (!control_only_ || client_ != kClientMagician || !peer_.verified ||
      edge_control_ || observe_only_) {
    return false;
  }
  const std::string* request_id = params.FindString("requestId");
  const base::Value::Dict* grant_dict = params.FindDict("peerGrant");
  const std::string* outcome = params.FindString("outcome");
  const base::Value grant_value(grant_dict ? grant_dict->Clone()
                                           : base::Value::Dict());
  const std::optional<PeerGrant> grant = ReadPeerGrant(grant_value);
  if (params.size() != 3 || !request_id ||
      !base::Uuid::ParseCaseInsensitive(*request_id).is_valid() || !grant ||
      !outcome || (*outcome != "released" && *outcome != "refused" &&
                   *outcome != "uncertain" && *outcome != "disconnected" &&
                   *outcome != "stale")) {
    return false;
  }
  return host_->PeerGrantReleaseAcknowledged(*request_id, *grant, *outcome);
}

void AutomationSession::ReadLiveRevision(int id, const base::DictValue& params) {
  if (client_ != kClientMagician || !control_only_ || !peer_.verified ||
      edge_control_ || observe_only_) {
    SendError(id, kErrorMethodNotAllowed, "live revision requires control");
    return;
  }
  const auto* lane = params.FindString("lane");
  const auto* token = params.FindString("token");
  auto& registry = host_->registry();
  // v1 remains single-tab. The targeted form is opt-in and cannot
  // enumerate tabs. An empty target requests the single-tab fast path.
  const auto* target = params.FindString("targetId");
  const auto* arm = params.FindString("arm");
  const auto* expected = params.FindString("expected");
  const auto* finish = params.FindString("finish");
  if ((arm && (!expected || !target || finish || arm->size() != 32 ||
               expected->size() != 32)) ||
      (finish && (target || expected || finish->size() != 32)) ||
      (!arm && expected) ||
      params.size() != (arm ? 5u : finish || target ? 3u : 2u) ||
      (target && (target->size() > 128 || target->find('\0') != std::string::npos)) ||
      !lane || lane->empty() || lane->size() > 128 ||
      !token || token->size() != 64 || !registry.RunIsOpen(*lane) ||
      registry.AdmitLane(*lane, token) != LaneAdmission::kTokenValid) {
    SendError(id, kErrorInvalidParams, "live revision unavailable");
    return;
  }
  base::DictValue result;
  if (finish) {
    result.Set("released", registry.FinishLiveGuard(*lane, *finish));
    SendResult(id, std::move(result));
    return;
  }
  if (arm) {
    result.Set("armed", false);
  }
  std::optional<TabKey> selected;
  if (target && !target->empty()) {
    selected = host_->LiveTarget(*target);
  } else {
    const auto tabs = registry.OwnedTabs(*lane);
    if (tabs.size() == 1) {
      selected = tabs.front();
    } else if (!arm && target && tabs.size() > 1) {
      result.Set("needsTarget", true);
    }
  }
  if (selected && registry.IsOwned(*lane, *selected) &&
      registry.GetControl(*selected) == Control::kAgent &&
      !host_->IsTabPrivate(*selected)) {
    if (auto revision = host_->LiveRevision(*lane, *selected)) {
      if (arm) {
        const auto wheel = host_->WheelMutationRevision(*selected);
        const auto document = host_->LiveDocument(*selected);
        result.Set("armed", wheel && !document.empty() && *revision == *expected &&
            registry.ArmLiveGuard(*lane, {*selected, *arm, *expected, document, *wheel}));
      } else if (revision->empty()) {
        result.Set("warming", true);
      } else {
        result.Set("revision", *revision);
      }
    }
  }
  SendResult(id, std::move(result));
}

void AutomationSession::ReadWheelDriver(int id, const base::DictValue& params) {
  if (client_ != kClientMagician || !control_only_ || !peer_.verified ||
      edge_control_ || observe_only_) {
    SendError(id, kErrorMethodNotAllowed, "wheel status requires control");
    return;
  }
  const auto* lane = params.FindString("lane");
  const auto* execution = params.FindString("executionId");
  if (params.size() != 2 || !lane || lane->empty() || lane->size() > 128 ||
      !execution || execution->empty() || execution->size() > 256) {
    SendError(id, kErrorInvalidParams, "invalid wheel identity");
    return;
  }
  base::DictValue result;
  if (host_->IsUserDrivingLane(*lane, *execution)) {
    result.Set("driver", "you");
  }
  SendResult(id, std::move(result));
}

void AutomationSession::BindTab(int id, const base::DictValue& params) {
  if (!control_only_) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Magican.bindTab");
    return;
  }
  const std::string* lane = params.FindString("lane");
  const std::optional<int> tab_id = params.FindInt("tabId");
  if (!lane || lane->empty() || !tab_id) {
    SendError(id, kErrorInvalidParams, "lane and tabId are required");
    return;
  }
  // Session ids are positive: anything else names no tab.
  if (*tab_id <= 0) {
    SendError(id, kErrorInvalidParams,
              BindRefusalMessage(BindRefusal::kNoSuchTab));
    return;
  }
  // The user's click on Magician's page binds a tab to a run Magician
  // started: the lane must be granted.
  if (!host_->registry().IsGranted(*lane)) {
    SendError(id, kErrorInvalidParams, "lane not granted");
    return;
  }
  // Contract v1.3: a tab-less run keeps its own partition; the user's tab
  // never joins it.
  if (host_->IsTablessLane(*lane)) {
    SendError(id, kErrorInvalidParams, "a tab-less lane cannot bind a tab");
    return;
  }
  // Contract v1.3.1: nor an isolated one. The user's tab lives in their own
  // jar, which the lane never shares.
  if (host_->IsIsolatedLane(*lane)) {
    SendError(id, kErrorInvalidParams, "an isolated lane cannot bind a tab");
    return;
  }
  // The user's consent (C1, 1 Dec 03:50): a one-time ticket the side panel
  // minted on the click. Never logged or echoed.
  const std::string* ticket = params.FindString("bindTicket");
  base::expected<TabTarget, BindRefusal> bound = host_->BindTab(
      *lane, *tab_id, ticket ? std::string_view(*ticket) : std::string_view());
  if (!bound.has_value()) {
    SendError(id, kErrorInvalidParams, BindRefusalMessage(bound.error()));
    return;
  }
  base::DictValue result;
  result.Set("targetId", bound->target_id);
  // Only a verified Magician process on the public Device Pipe can opt the
  // engine into peer-wheel tracking. Agents, the supervisor channel and
  // browser-internal endpoints must keep the peer takeover rollout hidden.
  if (client_ == kClientMagician && peer_.verified &&
      !peer_.supervisor_channel && peer_.internal_role == InternalRole::kNone &&
      !edge_control_ && !observe_only_) {
    result.Set("peerWheelTakeover", 1);
  }
  SendResult(id, std::move(result));
}

void AutomationSession::PromoteTarget(int id, const base::DictValue& params) {
  // Promotion is the user's "Show me" in Magician, or Magician's handoff:
  // a verified Magician control connection only, never an agent.
  if (!control_only_ || edge_control_ || client_ != kClientMagician ||
      !peer_.verified) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Magican.promoteTarget");
    return;
  }
  const std::string* lane = params.FindString("lane");
  const std::string* target_id = params.FindString("targetId");
  const base::Value* focus = FindOptional(params, "focus");
  if (!lane || lane->empty() || !target_id || target_id->empty() ||
      (focus && !focus->is_bool())) {
    SendError(id, kErrorInvalidParams,
              "lane and targetId are required, focus a boolean");
    return;
  }
  base::expected<TabTarget, std::string> promoted = host_->PromoteTarget(
      *lane, *target_id, focus && focus->GetBool());
  if (!promoted.has_value()) {
    // A fixed text from the host; never the params.
    SendError(id, kErrorInvalidParams, promoted.error());
    return;
  }
  base::DictValue result;
  result.Set("targetId", promoted->target_id);
  SendResult(id, std::move(result));
}

void AutomationSession::ListTablessTargets(int id) {
  if (!control_only_ || edge_control_ || client_ != kClientMagician ||
      !peer_.verified) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Magican.listTablessTargets");
    return;
  }
  base::DictValue result;
  result.Set("lanes", host_->ListTablessTargets());
  SendResult(id, std::move(result));
}

void AutomationSession::OnTabPrivacyEnabled(TabKey tab,
                                            const std::string& target_id,
                                            bool lane_owned_tab) {
  if (prepared_scroll_ && prepared_scroll_->tab == tab) {
    prepared_scroll_.reset();
  }
  if (prepared_control_ && prepared_control_->tab == tab) {
    prepared_control_.reset();
  }

  std::vector<std::string> affected;
  for (const auto& [id, attachment] : attachments_) {
    if (attachment->target.tab == tab) {
      affected.push_back(id);
    }
  }
  for (const std::string& id : affected) {
    DetachAndNotify(id);
  }

  if (lane_owned_tab || !affected.empty()) {
    base::DictValue params;
    params.Set("targetId", target_id);
    SendEvent("Magican.noAi", std::move(params));
  }
  if (viewer_root_ == tab) {
    RequestClose();
  }
}

void AutomationSession::OnTabRekeyed(TabKey from, TabKey to) {
  for (auto& [main_id, attachment] : attachments_) {
    if (attachment->target.tab != from) {
      continue;
    }
    attachment->target.tab = to;
    for (auto& [key, command] : attachment->observed_commands) {
      command.tab = to;
    }
    for (auto& [key, body] : attachment->trace_bodies) {
      body.tab = to;
    }
  }
  if (viewer_root_ == from) {
    viewer_root_ = to;
  }
  // A prepared native action was pinned to the old key. The Wheel revision
  // moved with the promotion anyway; drop it so it cannot be replayed.
  if (prepared_scroll_ && prepared_scroll_->tab == from) {
    prepared_scroll_.reset();
  }
  if (prepared_control_ && prepared_control_->tab == from) {
    prepared_control_.reset();
  }
}

void AutomationSession::ObserveLane(int id, const base::DictValue& params) {
  if (!control_only_) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Magican.observeLane");
    return;
  }
  const std::string* lane = params.FindString("lane");
  const std::string* token = params.FindString("token");
  // Observe authority needs a verified Magician peer, a current grant and
  // the lane's token; the developer escape and the ungranted-lane
  // transition confer none (contract v1 §4.8).
  if (!lane || lane->empty() || !token || !peer_.verified ||
      !host_->registry().IsGranted(*lane) ||
      host_->registry().AdmitLane(*lane, token) != LaneAdmission::kTokenValid) {
    SendError(id, kErrorHelloRequired, "observe refused");
    RequestClose();
    return;
  }
  // One way: no longer a control connection, never counted as a live lane
  // connection. It leaves the host's control-session list first, so it gets
  // no control events (§5.1, §5.2) and is not left there once it closes
  // (contract v1 §11, wire r2 I-2).
  LeaveControlSessions();
  // Contextual-assist requests still pending are settled now, before the
  // acknowledgement: an observer receives trace frames only, so their late
  // replies are dropped (Codex swap r1, I2).
  for (int pending : pending_control_replies_) {
    SendError(pending, kErrorGeneric,
              "cancelled: the connection became an observer");
  }
  pending_control_replies_.clear();
  control_only_ = false;
  observed_lane_ = *lane;
  host_->registry().observers().SetTraceSink(*lane, this);
  SendResult(id, base::DictValue());
}

void AutomationSession::SendTraceFrame(std::string_view method,
                                       base::DictValue params) {
  const auto tab = params.FindInt("tabId");
  base::AutoReset output_scope(
      &output_cancellation_,
      tab ? host_->GetTabOutputCancellation(*tab) : nullptr);
  if (!closing_) {
    SendEvent(method, std::move(params));
  }
}

void AutomationSession::EndTrace(const std::string& lane, bool end_marker) {
  if (closing_) {
    return;
  }
  if (end_marker) {
    base::DictValue params;
    params.Set("lane", lane);
    SendEvent("Magican.traceEnd", std::move(params));
  }
  RequestClose();
}

bool AutomationSession::MayReadSnapshotStructure(TabKey tab) const {
  return lane_ && client_ == kClientAgentBrowser && LaneAuthorityHolds() &&
         !host_->IsPagePaymentBlocked(tab) &&
         host_->registry().RunIsOpen(*lane_) &&
         host_->registry().IsOwned(*lane_, tab) &&
         host_->registry().GetControl(tab) == Control::kAgent;
}

void AutomationSession::PrepareNativeScroll(int id,
                                            const base::DictValue& params) {
  if (!lane_ || client_ != kClientAgentBrowser || !host_->HasNativeScroll()) {
    SendError(id, kErrorMethodNotAllowed, "native scroll unavailable");
    return;
  }
  const auto* target_id = params.FindString("targetId");
  if (params.size() != 2 ||
      params.FindInt("version") != kNativeAssistantVersion || !target_id ||
      target_id->empty() || target_id->size() > 128) {
    SendError(id, kErrorInvalidParams,
              "native scroll requires version and targetId");
    return;
  }
  const auto target = host_->FindTarget(*target_id);
  auto& registry = host_->registry();
  if (!target || !registry.RunIsOpen(*lane_) ||
      !registry.IsOwned(*lane_, target->tab)) {
    SendError(id, kErrorMethodNotAllowed, "native scroll unavailable");
    return;
  }
  if (host_->IsPagePaymentBlocked(target->tab)) {
    SendError(id, kErrorMethodNotAllowed, "page payment is pending");
    return;
  }
  if (registry.GetControl(target->tab) == Control::kUser) {
    SendNativeInputError(id,
                         AutomationHost::NativeInputError::kUnderUserControl);
    return;
  }
  auto run = host_->PrepareNativeScroll(*lane_, target->tab);
  if (!run.has_value()) {
    SendNativeInputError(id, run.error());
    return;
  }
  prepared_scroll_.emplace(PreparedScroll{
      base::Uuid::GenerateRandomV4().AsLowercaseString(), target->tab,
      base::TimeTicks::Now() + kNativeInputRefLifetime,
      std::move(run).value()});
  SendResult(id, base::DictValue()
                     .Set("version", kNativeAssistantVersion)
                     .Set("scrollRef", prepared_scroll_->ref));
}

void AutomationSession::ScrollNative(int id, const base::DictValue& params) {
  if (!lane_ || client_ != kClientAgentBrowser || !host_->HasNativeScroll()) {
    SendError(id, kErrorMethodNotAllowed, "native scroll unavailable");
    return;
  }
  const auto* ref = params.FindString("scrollRef");
  auto dx = params.FindInt("deltaX");
  auto dy = params.FindInt("deltaY");
  if (params.size() != 4 ||
      params.FindInt("version") != kNativeAssistantVersion || !ref || !dx ||
      !dy || (*dx == 0 && *dy == 0) || *dx < -kMaxNativeScrollDelta ||
      *dx > kMaxNativeScrollDelta || *dy < -kMaxNativeScrollDelta ||
      *dy > kMaxNativeScrollDelta) {
    SendError(id, kErrorInvalidParams, "invalid native scroll request");
    return;
  }
  if (!prepared_scroll_ || *ref != prepared_scroll_->ref) {
    SendError(id, kErrorMethodNotAllowed,
              "native scroll reference unavailable");
    return;
  }
  if (native_scroll_timeout_.IsRunning()) {
    SendError(id, kErrorNativeReadBusy, "native scroll busy");
    return;
  }
  auto prepared = std::move(*prepared_scroll_);
  prepared_scroll_.reset();
  auto& registry = host_->registry();
  if (base::TimeTicks::Now() >= prepared.expiry ||
      !registry.RunIsOpen(*lane_) || !registry.IsOwned(*lane_, prepared.tab) ||
      !LiveGuardAllows(prepared.tab, true)) {
    SendError(id, kErrorNativeDocumentChanged,
              "native scroll reference expired");
    return;
  }
  if (host_->IsPagePaymentBlocked(prepared.tab)) {
    SendError(id, kErrorMethodNotAllowed, "page payment is pending");
    return;
  }
  if (registry.GetControl(prepared.tab) == Control::kUser) {
    SendNativeInputError(id,
                         AutomationHost::NativeInputError::kUnderUserControl);
    return;
  }
  auto tape_action = BeginNativeTapeAction(prepared.tab, "scroll");
  if (tape_action) {
    host_->NoteTapeNativeScroll(*tape_action);
  }
  const uint64_t generation = ++native_scroll_generation_;
  native_scroll_timeout_.Start(
      FROM_HERE, base::Seconds(2),
      base::BindOnce(&AutomationSession::OnNativeScrollTimeout,
                     weak_factory_.GetWeakPtr(), id, generation));
  std::move(prepared.run)
      .Run(*dx, *dy,
           base::BindOnce(&AutomationSession::OnNativeScroll,
                          weak_factory_.GetWeakPtr(), id, generation,
                          std::move(tape_action)));
}

void AutomationSession::OnNativeScroll(
    int id,
    uint64_t generation,
    std::optional<LaneCommand> tape_action,
    AutomationHost::NativeInputResult result) {
  if (!native_scroll_timeout_.IsRunning() ||
      generation != native_scroll_generation_) {
    return;
  }
  native_scroll_timeout_.Stop();
  if (!closing_ && LaneAuthorityHolds()) {
    CompleteNativeTapeAction(tape_action, result);
    SendNativeInputResult(id, std::move(result));
  }
}

void AutomationSession::OnNativeScrollTimeout(int id, uint64_t generation) {
  if (generation == native_scroll_generation_ && !closing_ &&
      LaneAuthorityHolds()) {
    SendNativeInputResult(id,
                          AutomationHost::NativeInputCompletion::kUnconfirmed);
  }
}

void AutomationSession::PrepareNativeControl(int id,
                                             const base::DictValue& params) {
  if (!lane_ || client_ != kClientAgentBrowser || !host_->HasNativeControls()) {
    SendError(id, kErrorMethodNotAllowed, "native control unavailable");
    return;
  }
  const auto* target_id = params.FindString("targetId");
  const auto* selector = params.FindString("selector");
  const auto action = ParseNativeControlAction(params.FindString("action"));
  if (params.size() != 4 ||
      params.FindInt("version") != kNativeAssistantVersion || !target_id ||
      target_id->empty() || target_id->size() > 128 || !selector ||
      !IsNativeControlSelector(*selector) || !action) {
    SendError(id, kErrorInvalidParams,
              "invalid native control selector request");
    return;
  }
  const auto target = host_->FindTarget(*target_id);
  auto& registry = host_->registry();
  if (!target || !registry.RunIsOpen(*lane_) ||
      !registry.IsOwned(*lane_, target->tab)) {
    SendError(id, kErrorMethodNotAllowed, "native control unavailable");
    return;
  }
  if (host_->IsPagePaymentBlocked(target->tab)) {
    SendError(id, kErrorMethodNotAllowed, "page payment is pending");
    return;
  }
  if (native_control_timeout_.IsRunning()) {
    SendError(id, kErrorNativeReadBusy, "native control busy");
    return;
  }
  if (registry.GetControl(target->tab) == Control::kUser) {
    SendNativeInputError(id,
                         AutomationHost::NativeInputError::kUnderUserControl);
    return;
  }
  prepared_control_.reset();
  BeginNativeControlRequest(id, /*dispatch=*/false);
  host_->PrepareNativeControl(
      *lane_, target->tab, *selector, *action,
      base::BindOnce(&AutomationSession::OnNativeControlPrepared,
                     weak_factory_.GetWeakPtr(), id, native_control_generation_,
                     target->tab, *action));
}

void AutomationSession::ControlNative(int id, const base::DictValue& params) {
  if (!lane_ || client_ != kClientAgentBrowser || !host_->HasNativeControls()) {
    SendError(id, kErrorMethodNotAllowed, "native control unavailable");
    return;
  }
  const auto* ref = params.FindString("controlRef");
  if (params.FindInt("version") != kNativeAssistantVersion || !ref ||
      ref->size() != 36) {
    SendError(id, kErrorInvalidParams,
              "invalid native control dispatch request");
    return;
  }
  if (!prepared_control_ || *ref != prepared_control_->ref) {
    SendNativeInputError(id, AutomationHost::NativeInputError::kTargetChanged);
    return;
  }
  const bool edit =
      prepared_control_->action == AutomationHost::NativeControlAction::kEdit;
  const auto* value = params.FindString("text");
  if (params.size() != (edit ? 3u : 2u) ||
      (edit && (!value || value->size() > kMaxNativeEditBytes ||
                value->find('\0') != std::string::npos))) {
    SendError(id, kErrorInvalidParams, "invalid native control payload");
    return;
  }
  if (native_control_timeout_.IsRunning()) {
    SendError(id, kErrorNativeReadBusy, "native control busy");
    return;
  }
  auto prepared = std::move(*prepared_control_);
  prepared_control_.reset();
  auto& registry = host_->registry();
  if (base::TimeTicks::Now() >= prepared.expiry ||
      !registry.RunIsOpen(*lane_) || !registry.IsOwned(*lane_, prepared.tab) ||
      !LiveGuardAllows(prepared.tab, true)) {
    SendNativeInputError(id, AutomationHost::NativeInputError::kTargetChanged);
    return;
  }
  if (host_->IsPagePaymentBlocked(prepared.tab)) {
    SendError(id, kErrorMethodNotAllowed, "page payment is pending");
    return;
  }
  if (registry.GetControl(prepared.tab) == Control::kUser) {
    SendNativeInputError(id,
                         AutomationHost::NativeInputError::kUnderUserControl);
    return;
  }
  using Action = AutomationHost::NativeControlAction;
  const std::string_view work_action =
      edit ? "type" : prepared.action == Action::kActivate ? "pointer_release" : "";
  auto tape_action = BeginNativeTapeAction(prepared.tab, work_action);
  const auto deadline = BeginNativeControlRequest(id, /*dispatch=*/true);
  const std::optional<int64_t> tape_receipt =
      tape_action ? std::optional(tape_action->command_id) : std::nullopt;
  std::move(prepared.run)
      .Run(edit ? *value : std::string(), std::min(deadline, prepared.expiry),
           tape_receipt,
           base::BindOnce(&AutomationSession::OnNativeControlDispatched,
                          weak_factory_.GetWeakPtr(), id,
                          native_control_generation_, std::move(tape_action)));
}

base::TimeTicks AutomationSession::BeginNativeControlRequest(int id,
                                                             bool dispatch) {
  const auto deadline =
      base::TimeTicks::Now() + AutomationHost::kNativeControlTimeout;
  const uint64_t generation = ++native_control_generation_;
  native_control_timeout_.Start(
      FROM_HERE, AutomationHost::kNativeControlTimeout,
      base::BindOnce(
          [](base::WeakPtr<AutomationSession> session, int id,
             uint64_t generation, bool dispatch) {
            if (!session || session->native_control_generation_ != generation ||
                session->closing_ || !session->LaneAuthorityHolds()) {
              return;
            }
            if (dispatch) {
              session->SendNativeInputResult(
                  id, AutomationHost::NativeInputCompletion::kUnconfirmed);
            } else {
              session->SendError(id, kErrorGeneric,
                                 "native control prepare timed out");
            }
          },
          weak_factory_.GetWeakPtr(), id, generation, dispatch));
  return deadline;
}

bool AutomationSession::FinishNativeControlRequest(uint64_t generation) {
  if (!native_control_timeout_.IsRunning() ||
      generation != native_control_generation_) {
    return false;
  }
  native_control_timeout_.Stop();
  return !closing_ && LaneAuthorityHolds();
}

void AutomationSession::OnNativeControlPrepared(
    int id,
    uint64_t generation,
    TabKey tab,
    AutomationHost::NativeControlAction action,
    base::expected<AutomationHost::NativeControl,
                   AutomationHost::NativeInputError> result) {
  if (!FinishNativeControlRequest(generation)) {
    return;
  }
  const auto& registry = host_->registry();
  if (!registry.RunIsOpen(*lane_) || !registry.IsOwned(*lane_, tab)) {
    SendNativeInputError(id, AutomationHost::NativeInputError::kTargetChanged);
    return;
  }
  if (registry.GetControl(tab) == Control::kUser) {
    SendNativeInputError(id,
                         AutomationHost::NativeInputError::kUnderUserControl);
    return;
  }
  if (!result.has_value()) {
    SendNativeInputError(id, result.error());
    return;
  }
  prepared_control_.emplace(
      PreparedControl{base::Uuid::GenerateRandomV4().AsLowercaseString(), tab,
                      action, base::TimeTicks::Now() + kNativeInputRefLifetime,
                      std::move(result).value()});
  SendResult(id, base::DictValue()
                     .Set("version", kNativeAssistantVersion)
                     .Set("controlRef", prepared_control_->ref));
}

void AutomationSession::OnNativeControlDispatched(
    int id,
    uint64_t generation,
    std::optional<LaneCommand> tape_action,
    AutomationHost::NativeInputResult result) {
  if (FinishNativeControlRequest(generation)) {
    CompleteNativeTapeAction(tape_action, result);
    SendNativeInputResult(id, std::move(result));
  }
}

std::optional<LaneCommand> AutomationSession::BeginNativeTapeAction(
    TabKey tab,
    std::string_view action) {
  if (!lane_) {
    return std::nullopt;
  }
  auto& registry = host_->registry();
  registry.InvalidateTapeWorkAction(*lane_);
  if (action.empty() || fill_ || viewer_root_) {
    return std::nullopt;
  }
  LaneCommand command;
  command.work_receipt_epoch = registry.WorkActionReceiptEpoch(*lane_);
  if (command.work_receipt_epoch.empty()) {
    return std::nullopt;
  }
  const auto target = host_->TargetIdFor(tab);
  if (!target) {
    return std::nullopt;
  }
  command.lane = *lane_;
  command.tab = tab;
  command.work_action = action;
  command.command_id = registry.observers().NextCommandId();
  if (!registry.BeginTapeWorkAction(command, *target)) {
    return std::nullopt;
  }
  return command;
}

void AutomationSession::CompleteNativeTapeAction(
    const std::optional<LaneCommand>& command,
    const AutomationHost::NativeInputResult& result) {
  if (command && result.has_value() &&
      *result == AutomationHost::NativeInputCompletion::kDispatched) {
    host_->registry().SendWorkActionReceipt(*command);
  }
}

void AutomationSession::SendNativeInputResult(
    int id,
    AutomationHost::NativeInputResult result) {
  if (!result.has_value()) {
    SendNativeInputError(id, result.error());
    return;
  }
  using Completion = AutomationHost::NativeInputCompletion;
  if (*result == Completion::kUnconfirmed) {
    SendResult(id, base::DictValue().Set("dispatchUnconfirmed", true));
    return;
  }
  auto reply = base::DictValue().Set("dispatched", true);
  if (*result == Completion::kDispatchedDocumentChanged) {
    reply.Set("documentChanged", true);
  }
  SendResult(id, std::move(reply));
}

void AutomationSession::SendNativeInputError(
    int id,
    AutomationHost::NativeInputError error) {
  using Error = AutomationHost::NativeInputError;
  switch (error) {
    case Error::kUnderUserControl:
      SendError(id, kErrorUnderUserControl, "tab under user control");
      return;
    case Error::kWheelHeld:
      SendError(id, kErrorWheelHeld,
                "native control is not currently admitted");
      return;
    case Error::kTargetChanged:
      SendError(id, kErrorNativeDocumentChanged,
                "native control target changed");
      return;
    case Error::kUnavailable:
      SendError(id, kErrorNativeControlUnavailable,
                "native control unavailable");
      return;
  }
}

void AutomationSession::HandleNativeRead(int id,
                                         const base::DictValue& params) {
  const auto* read = params.FindString("read");
  const auto* target_id = params.FindString("targetId");
  if (params.size() != 3 ||
      params.FindInt("version") != kNativeAssistantVersion || !read ||
      !target_id) {
    SendError(id, kErrorGeneric,
              "native read requires version 1, read and targetId");
    return;
  }
  if (*read == "structure") {
    ReadSnapshotStructure(id, target_id);
    return;
  }
  SendError(id, kErrorMethodNotAllowed, "native read is not registered");
}

void AutomationSession::ReadSnapshotStructure(int id,
                                              const std::string* target_id) {
  if (!lane_ || client_ != kClientAgentBrowser) {
    SendError(id, kErrorMethodNotAllowed, "native snapshot unavailable");
    return;
  }
  if (!target_id || target_id->empty() || target_id->size() > 128) {
    SendError(id, kErrorGeneric, "snapshot requires a targetId");
    return;
  }
  const auto target = host_->FindTarget(*target_id);
  if (!target || !MayReadSnapshotStructure(target->tab)) {
    SendError(id, kErrorMethodNotAllowed, "native snapshot unavailable");
    return;
  }
  if (snapshot_pending_) {
    SendError(id, kErrorNativeReadBusy, "native snapshot busy");
    return;
  }
  snapshot_pending_ = true;
  const uint64_t generation = ++snapshot_generation_;
  snapshot_timeout_.Start(
      FROM_HERE, base::Seconds(2),
      base::BindOnce(&AutomationSession::OnSnapshotTimeout,
                     weak_factory_.GetWeakPtr(), id, generation));
  auto reply =
      base::BindOnce(&AutomationSession::OnSnapshotStructure,
                     weak_factory_.GetWeakPtr(), id, target->tab, generation);
  // Post only the drop path. A normal reply releases the result in the same
  // task in which the browser host validates the pinned document.
  auto on_drop = base::BindPostTaskToCurrentDefault(
      base::BindOnce([](AutomationHost::SnapshotReply dropped_reply) {
        std::move(dropped_reply)
            .Run(base::unexpected(AutomationHost::SnapshotError::kUnavailable));
      }));
  host_->ReadSnapshotStructure(
      target->tab, mojo::WrapCallbackWithDefaultInvokeCallbackIfNotRun(
                       std::move(reply), std::move(on_drop)));
}

void AutomationSession::PreparePagePayment(int id,
                                           const base::DictValue& params) {
  if (!control_only_ || edge_control_ || observe_only_ ||
      client_ != kClientMagician || !peer_.verified) {
    SendError(id, kErrorMethodNotAllowed, "page payment unavailable");
    return;
  }
  const std::string* lane = params.FindString("lane");
  const std::string* execution = params.FindString("executionId");
  const std::string* selector = params.FindString("selector");
  if (params.size() != 4 ||
      params.FindInt("version") != kNativeAssistantVersion || !lane ||
      lane->empty() || lane->size() > 128 || IsEdgeLane(*lane) || !execution ||
      !ValidWorkActionExecutionId(*execution) || !selector ||
      !IsNativeControlSelector(*selector)) {
    SendError(id, kErrorInvalidParams, "invalid page payment preparation");
    return;
  }
  if (!host_->registry().RunIsOpen(*lane)) {
    SendError(id, kErrorMethodNotAllowed, "page payment unavailable");
    return;
  }
  if (prepared_page_payment_ &&
      base::TimeTicks::Now() >= prepared_page_payment_->expiry) {
    host_->RetirePagePayment(prepared_page_payment_->ref);
    prepared_page_payment_.reset();
  }
  if (prepared_page_payment_ || pending_control_replies_.contains(id)) {
    SendError(id, kErrorInvalidRequest,
              "a page payment request is already pending");
    return;
  }
  pending_control_replies_.insert(id);

  const std::string payment_ref =
      base::Uuid::GenerateRandomV4().AsLowercaseString();
  host_->PreparePagePayment(
      *lane, *execution, payment_ref, *selector,
      base::BindOnce(
          [](base::WeakPtr<AutomationSession> session, int id, std::string lane,
             std::string execution, std::string payment_ref,
             base::expected<base::DictValue, AutomationHost::NativeInputError>
                 result) {
            if (!session || session->closing_) {
              return;
            }
            if (!result) {
              session->ReplyControl(
                  id,
                  base::unexpected(std::string("page payment unavailable")));
              return;
            }
            base::DictValue response = std::move(result).value();
            const std::string* document_revision =
                response.FindString("documentRevision");
            const std::string* action_revision =
                response.FindString("actionRevision");
            if (!document_revision || document_revision->empty() ||
                document_revision->size() > 128 || !action_revision ||
                action_revision->empty() || action_revision->size() > 128) {
              session->ReplyControl(id, base::unexpected(std::string(
                                            "page payment terms unavailable")));
              return;
            }
            session->prepared_page_payment_ = PreparedPagePayment{
                .lane = lane,
                .execution_id = execution,
                .ref = payment_ref,
                .document_revision = *document_revision,
                .action_revision = *action_revision,
                .expiry = base::TimeTicks::Now() + base::Minutes(5),
            };
            response.Set("version", kNativeAssistantVersion);
            response.Set("paymentRef", std::move(payment_ref));
            session->ReplyControl(id, std::move(response));
          },
          weak_factory_.GetWeakPtr(), id, *lane, *execution, payment_ref));
}

void AutomationSession::CommitPagePayment(int id,
                                          const base::DictValue& params) {
  if (!control_only_ || edge_control_ || observe_only_ ||
      client_ != kClientMagician || !peer_.verified) {
    SendError(id, kErrorMethodNotAllowed, "page payment unavailable");
    return;
  }
  const std::string* lane = params.FindString("lane");
  const std::string* execution = params.FindString("executionId");
  const std::string* payment_ref = params.FindString("paymentRef");
  const std::string* document_revision = params.FindString("documentRevision");
  const std::string* action_revision = params.FindString("actionRevision");
  const std::optional<double> permit_expiry_ms =
      params.FindDouble("permitExpiresAtMs");
  if (params.size() != 7 ||
      params.FindInt("version") != kNativeAssistantVersion || !lane ||
      lane->empty() || lane->size() > 128 || IsEdgeLane(*lane) || !execution ||
      !ValidWorkActionExecutionId(*execution) || !payment_ref ||
      !base::Uuid::ParseCaseInsensitive(*payment_ref).is_valid() ||
      !document_revision || document_revision->empty() ||
      document_revision->size() > 128 || !action_revision ||
      action_revision->empty() || action_revision->size() > 128 ||
      !permit_expiry_ms || !std::isfinite(*permit_expiry_ms) ||
      std::trunc(*permit_expiry_ms) != *permit_expiry_ms ||
      *permit_expiry_ms <= 0 || *permit_expiry_ms > 9007199254740991.0) {
    SendError(id, kErrorInvalidParams, "invalid page payment commit");
    return;
  }
  if (!prepared_page_payment_ || prepared_page_payment_->lane != *lane ||
      prepared_page_payment_->execution_id != *execution ||
      prepared_page_payment_->ref != *payment_ref ||
      prepared_page_payment_->document_revision != *document_revision ||
      prepared_page_payment_->action_revision != *action_revision ||
      base::TimeTicks::Now() >= prepared_page_payment_->expiry ||
      !host_->registry().RunIsOpen(*lane)) {
    prepared_page_payment_.reset();
    SendResult(id, base::DictValue().Set("outcome", "changed"));
    return;
  }
  if (pending_control_replies_.contains(id)) {
    SendError(id, kErrorInvalidRequest,
              "a page payment request is already pending");
    return;
  }
  pending_control_replies_.insert(id);
  auto prepared = std::move(*prepared_page_payment_);
  prepared_page_payment_.reset();
  host_->CommitPagePayment(
      prepared.lane, prepared.execution_id, prepared.ref,
      prepared.document_revision, prepared.action_revision,
      static_cast<int64_t>(*permit_expiry_ms),
      base::BindOnce(
          [](base::WeakPtr<AutomationSession> session, int id,
             std::string payment_ref,
             base::expected<std::string, AutomationHost::NativeInputError>
                 result) {
            if (!session || session->closing_) {
              return;
            }
            if (!result) {
              session->ReplyControl(
                  id,
                  base::unexpected(std::string("page payment unavailable")));
              return;
            }
            const auto& outcome = result.value();
            auto reply = base::DictValue().Set("outcome", outcome);
            // A terminal claim is issued only by the one-use result reader.
            // The engine checks this evidence against its original attempt.
            if (outcome == "page_reported_paid" ||
                outcome == "page_reported_declined") {
              reply.Set("resultRead", base::DictValue()
                                          .Set("version", 1)
                                          .Set("paymentRef", payment_ref));
            }
            session->ReplyControl(id, std::move(reply));
          },
          weak_factory_.GetWeakPtr(), id, prepared.ref));
}

void AutomationSession::OnSnapshotTimeout(int id, uint64_t generation) {
  if (!snapshot_pending_ || generation != snapshot_generation_) {
    return;
  }
  snapshot_pending_ = false;
  SendError(id, kErrorGeneric, "native snapshot timed out");
}

void AutomationSession::OnSnapshotStructure(
    int id,
    TabKey tab,
    uint64_t generation,
    AutomationHost::SnapshotResult result) {
  if (!snapshot_pending_ || generation != snapshot_generation_) {
    return;
  }
  snapshot_timeout_.Stop();
  snapshot_pending_ = false;
  if (!MayReadSnapshotStructure(tab)) {
    SendError(id, kErrorMethodNotAllowed, "native snapshot unavailable");
    return;
  }
  if (!result) {
    if (result.error() == AutomationHost::SnapshotError::kDocumentChanged) {
      SendError(id, kErrorNativeDocumentChanged,
                "document changed during native snapshot");
    } else {
      SendError(id, kErrorMethodNotAllowed, "native snapshot unavailable");
    }
    return;
  }
  SendResult(id, std::move(result).value());
}

void AutomationSession::HandleProbeContextualAssist(int id) {
  // The control connection only: a Magician connection admitted with a lane
  // is a scoped client and gets nothing more than its lane.
  if (client_ != kClientMagician || !control_only_ ||
      !host_->ContextualAssistAvailable()) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Magican.probeContextualAssist");
    return;
  }
  pending_control_replies_.insert(id);
  host_->ProbeContextualAssist(base::BindOnce(
      &AutomationSession::ReplyPrivacySensitiveControl,
      weak_factory_.GetWeakPtr(), id, host_->GetSnapshotOutputCancellation()));
}

void AutomationSession::HandleCaptureTapeFrame(int id,
                                               const base::DictValue& params) {
  if (client_ != kClientMagician || !control_only_ || !peer_.verified) {
    SendError(id, kErrorMethodNotAllowed, "tape capture requires control");
    return;
  }
  const auto* lane = params.FindString("lane");
  const auto* execution = params.FindString("executionId");
  const auto* target_value = params.Find("targetId");
  const auto* target_id = params.FindString("targetId");
  const auto* receipt_value = params.Find("tapeReceiptId");
  const auto* receipt = params.FindString("tapeReceiptId");
  int64_t receipt_id = 0;
  const size_t expected_fields = 2u + (target_value ? 1u : 0u) +
                                 (receipt_value ? 1u : 0u);
  if (params.size() != expected_fields || !lane || lane->empty() ||
      lane->size() > 128 || !execution || execution->empty() ||
      execution->size() > 256 ||
      (target_value &&
       (!target_id || target_id->empty() || target_id->size() > 128)) ||
      (receipt_value &&
       (!target_id || !receipt || !base::StringToInt64(*receipt, &receipt_id) ||
        receipt_id <= 0))) {
    SendError(id, kErrorInvalidParams, "invalid tape capture identity");
    return;
  }
  if (pending_control_replies_.contains(id)) {
    SendError(id, kErrorInvalidRequest,
              "a control request already uses that id");
    return;
  }
  pending_control_replies_.insert(id);
  host_->CaptureTapeFrame(
      *lane, *execution, target_id ? std::optional(*target_id) : std::nullopt,
      receipt_value ? std::optional(receipt_id) : std::nullopt,
      base::BindOnce(&AutomationSession::ReplyPrivacySensitiveControl,
                     weak_factory_.GetWeakPtr(), id,
                     host_->GetSnapshotOutputCancellation()));
}

void AutomationSession::HandleCaptureContextualAssistTab(
    int id,
    const base::DictValue& params) {
  if (client_ != kClientMagician || !control_only_ ||
      !host_->ContextualAssistAvailable()) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Magican.captureContextualAssistTab");
    return;
  }
  const base::Value* tab_id = params.Find("tabId");
  const bool has_identity = params.Find("documentId") ||
                            params.Find("documentOrigin") ||
                            params.Find("browser");
  std::optional<ContextualAssistCaptureTarget> target;
  if ((tab_id && !tab_id->is_none()) || has_identity) {
    const auto* document_id = params.FindString("documentId");
    const auto* document_origin = params.FindString("documentOrigin");
    const auto* browser = params.FindString("browser");
    const auto valid_field = [](const std::string* field) {
      return field && !field->empty() && field->size() <= 256;
    };
    if (!tab_id || !tab_id->is_int() || tab_id->GetInt() <= 0 ||
        !valid_field(document_id) || !valid_field(document_origin) ||
        !valid_field(browser)) {
      SendError(id, kErrorInvalidParams, "invalid capture identity");
      return;
    }
    target = ContextualAssistCaptureTarget{tab_id->GetInt(), *document_id,
                                           *document_origin, *browser};
  }
  pending_control_replies_.insert(id);
  host_->CaptureContextualAssistTab(
      std::move(target),
      base::BindOnce(&AutomationSession::ReplyPrivacySensitiveControl,
                     weak_factory_.GetWeakPtr(), id,
                     host_->GetSnapshotOutputCancellation()));
}

void AutomationSession::HandleSetWhatsAppRing(int id,
                                              const base::DictValue& params) {
  // The control connection only, as the other Magician-only methods.
  if (client_ != kClientMagician || !control_only_) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Magican.setWhatsAppRing");
    return;
  }
  // {phase, callId?, reason?, surface?, profile?}: the fields the
  // extension's ring poll kept (whatsapp_call_ring.mjs:114-119), the call
  // the view is about, and why a `refused` push refused. `phase`, `callId`
  // and `reason` drive the browser; a push without a callId is answered and
  // changes nothing there.
  const std::string* phase = params.FindString("phase");
  const base::Value* call_id = FindOptional(params, "callId");
  const base::Value* reason = FindOptional(params, "reason");
  const base::Value* surface = FindOptional(params, "surface");
  const base::Value* profile = FindOptional(params, "profile");
  if (!phase || (call_id && !call_id->is_string()) ||
      (reason && !reason->is_string()) ||
      (surface && !surface->is_string()) ||
      (profile && !profile->is_string())) {
    // Fixed text: error messages never echo params (contract v1 §2).
    SendError(id, kErrorInvalidParams,
              "phase is required; callId, reason, surface and profile must "
              "be strings");
    return;
  }
  const std::string_view call =
      call_id ? std::string_view(call_id->GetString()) : std::string_view();
  const std::string_view why =
      reason ? std::string_view(reason->GetString()) : std::string_view();
  if (!host_->SetWhatsAppRing(*phase, call, why)) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Magican.setWhatsAppRing");
    return;
  }
  SendResult(id, base::DictValue());
}

void AutomationSession::HandleSetSyncEndpoint(int id,
                                              const base::DictValue& params) {
  // The signed Magician control connection only: the token is a credential
  // for the engine's sync hub, so the developer escape for unverified peers
  // does not apply.
  if (client_ != kClientMagician || !control_only_ || !peer_.verified) {
    SendError(id, kErrorMethodNotAllowed,
              "method not allowed: Magican.setSyncEndpoint");
    return;
  }
  // {origin, token}: both strings, or both null (local sync off).
  const base::Value* origin = params.Find("origin");
  const base::Value* token = params.Find("token");
  const bool off = origin && origin->is_none() && token && token->is_none();
  const bool on = origin && origin->is_string() && token && token->is_string();
  if (!off && !on) {
    // Fixed text: error messages never echo params (contract v1 §2), least
    // of all this one's.
    SendError(id, kErrorInvalidParams,
              "origin and token must both be strings or both be null");
    return;
  }
  const std::string_view origin_text =
      on ? std::string_view(origin->GetString()) : std::string_view();
  const std::string_view token_text =
      on ? std::string_view(token->GetString()) : std::string_view();
  if ((on && (origin_text.empty() || token_text.empty())) ||
      !host_->SetSyncEndpoint(origin_text, token_text)) {
    SendError(id, kErrorInvalidParams,
              "the sync endpoint is not a loopback origin and token");
    return;
  }
  SendResult(id, base::DictValue());
}

bool AutomationSession::CanContinueTapeBranch() const {
  return CanRunOriginalLessonStep() && control_only_ &&
         !peer_.supervisor_channel &&
         peer_.internal_role == InternalRole::kNone;
}

std::string AutomationSession::MintTapeBranchGrant(
    base::DictValue source,
    base::RepeatingCallback<bool()> still_current) {
  if (!CanContinueTapeBranch() || !still_current) {
    return {};
  }
  const auto now = base::TimeTicks::Now();
  std::erase_if(tape_branch_grants_, [now](const TapeBranchGrant& grant) {
    return grant.expires <= now;
  });
  if (tape_branch_grants_.size() >= kMaxTapeBranchGrants) {
    return {};
  }
  std::string ticket;
  base::RemoveChars(base::Uuid::GenerateRandomV4().AsLowercaseString(), "-",
                    &ticket);
  source.Set("ticket", ticket);
  tape_branch_grants_.push_back({std::move(source),
                                 now + kTapeBranchGrantLifetime,
                                 std::move(still_current)});
  return ticket;
}

void AutomationSession::CheckOrBindTapeBranch(int id,
                                              const base::DictValue& params,
                                              bool bind) {
  if (!CanContinueTapeBranch()) {
    SendError(id, kErrorMethodNotAllowed, "Tape continuation unavailable");
    return;
  }
  base::DictValue source = params.Clone();
  if (bind) {
    source.Remove("lane");
    source.Remove("successorExecutionId");
  }
  const auto window_id = source.FindInt("windowId");
  const auto tab_id = source.FindInt("tabId");
  if (!window_id || *window_id <= 0 || !tab_id || *tab_id <= 0) {
    SendError(id, kErrorInvalidParams, "invalid Tape continuation");
    return;
  }
  const auto now = base::TimeTicks::Now();
  auto grant =
      std::ranges::find_if(tape_branch_grants_, [&](const auto& entry) {
        return entry.expires > now && entry.source == source;
      });
  if (grant == tape_branch_grants_.end()) {
    SendResult(id, base::DictValue().Set("admitted", false));
    return;
  }
  if (!grant->still_current.Run()) {
    tape_branch_grants_.erase(grant);
    SendResult(id, base::DictValue().Set("admitted", false));
    return;
  }
  if (!bind) {
    SendResult(id, base::DictValue().Set("admitted", true));
    return;
  }
  const auto* lane = params.FindString("lane");
  const auto* successor = params.FindString("successorExecutionId");
  const auto* prior = source.FindString("sourceExecutionId");
  auto& registry = host_->registry();
  if (!lane || lane->empty() || lane->size() > 256 || !successor ||
      !ValidWorkActionExecutionId(*successor) || !prior ||
      *prior == *successor || !registry.IsGranted(*lane) ||
      !registry.WorkActionExecutionMatches(*lane, *successor) ||
      !registry.OwnedTabs(*lane).empty() || host_->IsTablessLane(*lane) ||
      host_->IsIsolatedLane(*lane)) {
    SendError(id, kErrorInvalidParams, "Tape successor lane is unavailable");
    return;
  }
  // Even a lost bind reply must not grant a second browser continuation.
  tape_branch_grants_.erase(grant);
  const auto target = host_->BindTapeBranchSource(*lane, *window_id, *tab_id);
  if (!target) {
    SendError(id, kErrorInvalidParams, "Tape source window is unavailable");
    return;
  }
  SendResult(id, base::DictValue().Set("targetId", target->target_id));
}

bool AutomationSession::IsVerifiedMainControl() const {
  return control_registered_ && client_ == kClientMagician && peer_.verified &&
         !edge_control_ && !observe_only_ && !observed_lane_ && !client_gone_ &&
         !closing_ && !destroying_ && !transport_refused_;
}

bool AutomationSession::CanRunOriginalLessonStep() const {
  return IsVerifiedMainControl();
}

bool AutomationSession::RequestAppTapePermit(base::DictValue params) {
  return IsVerifiedMainControl() &&
         SendEvent("Magican.appTapePlaybackPermitRequested", std::move(params));
}

std::string AutomationSession::MintOriginalLessonGrant(
    base::DictValue expected,
    OriginalLessonDispatch dispatch) {
  if (!CanRunOriginalLessonStep() || !dispatch) {
    return {};
  }
  std::string grant = base::Uuid::GenerateRandomV4().AsLowercaseString();
  expected.Set("documentGrant", grant);
  original_lesson_grant_.emplace(
      OriginalLessonGrant{std::move(expected),
                          base::TimeTicks::Now() + kOriginalLessonGrantLifetime,
                          std::move(dispatch)});
  return grant;
}

void AutomationSession::ReadOriginalLessonExecution(
    int id,
    const base::DictValue& params) {
  if (!control_only_ || peer_.supervisor_channel ||
      !CanRunOriginalLessonStep()) {
    SendError(id, kErrorMethodNotAllowed,
              "original lesson execution unavailable");
    return;
  }
  const auto* stage = params.FindString("stageId");
  const auto* lesson = params.FindString("lessonId");
  const auto* revision = params.FindString("tabRevision");
  const auto* scope = params.FindString("scopeKey");
  const auto valid_id = [](const std::string* value) {
    return value && !value->empty() && value->size() <= 256;
  };
  if (params.size() != 4 || !valid_id(stage) || !valid_id(lesson) ||
      !valid_id(revision) || !scope || scope->size() != 64 ||
      !base::ContainsOnlyChars(*scope, "0123456789abcdef")) {
    SendError(id, kErrorInvalidParams, "invalid original lesson selector");
    return;
  }
  const auto execution =
      host_->ReadOriginalLessonExecution(*stage, *lesson, *revision, *scope);
  if (!execution) {
    SendResult(id, base::DictValue());
    return;
  }
  SendResult(id, base::DictValue()
                     .Set("executionId", execution->execution_id)
                     .Set("lane", execution->lane));
}

void AutomationSession::RunOriginalLessonStep(int id,
                                              const base::DictValue& params) {
  if (!CanRunOriginalLessonStep()) {
    SendError(id, kErrorMethodNotAllowed, "original lesson step unavailable");
    return;
  }
  if (pending_control_replies_.contains(id)) {
    SendError(id, kErrorInvalidRequest,
              "a control request already uses that id");
    return;
  }
  std::optional<OriginalLessonExecution> execution;
  if (const auto* supplied = params.Find("lessonExecution")) {
    const auto* identity = supplied->GetIfDict();
    const auto* id_value =
        identity ? identity->FindString("executionId") : nullptr;
    const auto* lane = identity ? identity->FindString("lane") : nullptr;
    if (!identity || identity->size() != 2 || !id_value || id_value->empty() ||
        id_value->size() > 256 || !lane || lane->empty() ||
        lane->size() > 128) {
      SendResult(id, base::DictValue().Set("performed", false));
      return;
    }
    execution.emplace(*id_value, *lane);
  }
  if (!original_lesson_grant_ ||
      base::TimeTicks::Now() >= original_lesson_grant_->expires ||
      original_lesson_grant_->expected != params) {
    SendResult(id, base::DictValue().Set("performed", false));
    return;
  }

  // Consume before entering the document callback or acknowledging the wire.
  auto dispatch = std::move(original_lesson_grant_->dispatch);
  original_lesson_grant_.reset();
  pending_control_replies_.insert(id);
  std::move(dispatch).Run(std::move(execution),
                          mojo::WrapCallbackWithDefaultInvokeIfNotRun(
                              base::BindOnce(
                                  [](base::WeakPtr<AutomationSession> session,
                                     int request, bool performed) {
                                    if (session) {
                                      base::DictValue result;
                                      result.Set("performed", performed);
                                      session->ReplyControl(request,
                                                            std::move(result));
                                    }
                                  },
                                  weak_factory_.GetWeakPtr(), id),
                              false));
}

void AutomationSession::ReplyPrivacySensitiveControl(
    int id,
    scoped_refptr<TabOutputCancellation> cancellation,
    base::expected<base::DictValue, std::string> result) {
  if (cancellation && cancellation->data.IsSet()) {
    if (result.has_value()) {
      result =
          base::unexpected(std::string("Tab context is no longer current"));
    }
    cancellation.reset();
  }
  base::AutoReset output_scope(&output_cancellation_, std::move(cancellation));
  ReplyControl(id, std::move(result));
}

void AutomationSession::ReplyControl(
    int id,
    base::expected<base::DictValue, std::string> result) {
  // Only a request still pending: one settled when the connection became an
  // observer gets nothing more (contract v1 §4.8).
  auto pending = pending_control_replies_.find(id);
  if (pending == pending_control_replies_.end()) {
    return;
  }
  pending_control_replies_.erase(pending);
  if (closing_ || destroying_ || observed_lane_) {
    return;
  }
  if (!result.has_value()) {
    SendError(id, kErrorGeneric, result.error());
    return;
  }
  SendResult(id, std::move(result).value());
}

void AutomationSession::OnClientReadEnded() {
  client_gone_ = true;
  LeaveControlSessions();
  // Everything the Edge worker sent before its EOF is handled by now, so
  // lanes still held were not ended in order.
  EndEdgeLanes();
}

void AutomationSession::OnConnectionLost() {
  EndEdgeLanes();
}

void AutomationSession::EndEdgeLanes() {
  if (!edge_control_ || edge_lanes_.empty()) {
    return;
  }
  // The client is gone; what CloseLane and RevokeLane answer goes nowhere.
  send_ = base::BindRepeating([](std::string) { return true; });
  const std::set<std::string> lanes = std::move(edge_lanes_);
  edge_lanes_.clear();
  for (const std::string& lane : lanes) {
    base::DictValue close;
    close.Set("lane", lane);
    close.Set("keepTabs", false);
    CloseLane(next_internal_id_--, close);
    base::DictValue revoke;
    revoke.Set("lane", lane);
    RevokeLane(next_internal_id_--, revoke);
  }
}

bool AutomationSession::SendControlEvent(
    std::string_view method,
    const base::DictValue& params,
    scoped_refptr<TabOutputCancellation> cancellation) {
  if (closing_ || destroying_ || client_gone_ || transport_refused_ ||
      !hello_done_ || !control_only_ || edge_control_ || observe_only_) {
    return false;
  }
  base::AutoReset output_scope(&output_cancellation_, std::move(cancellation));
  if (!SendEvent(method, params.Clone())) {
    return false;
  }
  if (peer_.verified && client_ == kClientMagician &&
      method == kSaveSelectionToNotesEvent &&
      params.FindBool("receipt_requested").value_or(false)) {
    if (const auto* capture_id = params.FindString("capture_id")) {
      constexpr size_t kMaxPendingSaveReceipts = 16;
      if (pending_selection_save_receipts_.size() >= kMaxPendingSaveReceipts) {
        pending_selection_save_receipts_.pop_front();
      }
      pending_selection_save_receipts_.push_back(*capture_id);
    }
  }
  return true;
}

bool AutomationSession::LaneAuthorityHolds() const {
  if (!lane_) {
    // Control connections need no lane.
    return true;
  }
  // A fill or viewer is bound to the grant that admitted it. Revoke moves
  // that generation, so a later grant does not revive it.
  if (fill_ || viewer_root_) {
    return host_->registry().IsGranted(*lane_) &&
           host_->registry().GrantGeneration(*lane_) == delegated_generation_;
  }
  return host_->registry().AdmitLane(*lane_,
                                     lane_token_ ? &*lane_token_ : nullptr) !=
         LaneAdmission::kRefused;
}

void AutomationSession::OnTabMessage(TabChannel* channel,
                                     std::string_view message) {
  // A scoped close or a revoke already marked this fill or viewer closed.
  // The grant may still look current (a scoped close does not move the
  // generation), and nothing from the tab may still go out.
  if (destroying_ || closing_) {
    return;
  }
  Attachment* attachment = FindAttachmentByChannel(channel);
  if (!attachment) {
    return;
  }
  base::AutoReset output_scope(
      &output_cancellation_,
      host_->GetTabOutputCancellation(attachment->target.tab));
  if (!LaneAuthorityHolds()) {
    // The lane was revoked: nothing more reaches this connection. Closing
    // is asynchronous, so this is safe inside the agent host's dispatch.
    if (!closing_) {
      RequestClose();
    }
    return;
  }
  if (!LaneStillOwns(*attachment)) {
    // Nothing from a tab the lane no longer owns reaches the client. The
    // detach is posted: this runs inside the agent host's dispatch, which
    // must not lose its client mid-call.
    const std::string main_id = attachment->main_session_id;
    if (pending_detaches_.insert(main_id).second) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE, base::BindOnce(
                         [](base::WeakPtr<AutomationSession> session,
                            const std::string& main_id) {
                           if (session) {
                             session->pending_detaches_.erase(main_id);
                             session->DetachAndNotify(main_id);
                           }
                         },
                         weak_factory_.GetWeakPtr(), main_id));
    }
    return;
  }
  std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(
      message, base::JSON_REPLACE_INVALID_CHARACTERS);
  if (!parsed) {
    return;
  }
  const std::string* child_session = parsed->FindString("sessionId");
  const std::string session_id =
      child_session ? *child_session : attachment->main_session_id;
  // A child this client detached, or never saw attach, stays silent.
  if (child_session &&
      !attachment->child_session_ids.contains(*child_session)) {
    return;
  }

  if (std::optional<int> id = parsed->FindInt("id")) {
    ReportCompletion(*attachment, session_id, *id, *parsed);
    if (attachment->trace_bodies.contains({session_id, *id})) {
      FinishTraceBody(session_id, *id, &*parsed);
      return;
    }
    // A command that went out under an internal id: do its reply's work
    // and hand the reply back under the client's id.
    if (auto pending = attachment->pending_replies.find(*id);
        pending != attachment->pending_replies.end() &&
        pending->second.session_id == session_id) {
      const int client_id = pending->second.client_id;
      const Attachment::ReplyWork work = pending->second.work;
      attachment->pending_replies.erase(pending);
      std::vector<std::string> dropped_sites;
      if (auto dropped = attachment->dropped_sites.find(*id);
          dropped != attachment->dropped_sites.end()) {
        dropped_sites = std::move(dropped->second);
        attachment->dropped_sites.erase(dropped);
      }
      if (base::DictValue* result = parsed->FindDict("result")) {
        switch (work) {
          case Attachment::ReplyWork::kFilterCookies:
            // Cookie scope B2: as the lane's sites stand when the reply
            // arrives.
            if (lane_) {
              FilterCookies(*result, host_->registry().SitesOf(*lane_));
            }
            break;
          case Attachment::ReplyWork::kAllowIsolatedWorld:
            attachment->world_guard.OnIsolatedWorldCreated(session_id, *result);
            break;
          case Attachment::ReplyWork::kListDroppedSites: {
            base::ListValue list;
            for (std::string& site : dropped_sites) {
              list.Append(std::move(site));
            }
            result->Set("magicanDroppedDomains", std::move(list));
            break;
          }
        }
      }
      parsed->Set("id", client_id);
      parsed->Set("sessionId", session_id);
      SendToClient(std::move(*parsed));
      return;
    }
    // Replies to the session's own commands are not the client's.
    if (*id <= kFirstInternalId && *id > next_internal_id_) {
      return;
    }
    // DM8: an evaluate that threw becomes an error, as the extension did.
    if (attachment->pending_evaluates.erase({session_id, *id}) > 0) {
      const base::DictValue* result = parsed->FindDict("result");
      const base::DictValue* details =
          result ? result->FindDict("exceptionDetails") : nullptr;
      if (details) {
        SendError(*id, kErrorGeneric, ExceptionMessage(*details), &session_id);
        return;
      }
    }
    parsed->Set("sessionId", session_id);
    SendToClient(std::move(*parsed));
    return;
  }

  const std::string* method = parsed->FindString("method");
  if (!method || IsFloodProneEvent(*method)) {
    return;
  }
  base::DictValue* params = parsed->FindDict("params");
  // Extension content-script worlds stay invisible to scoped clients.
  if (lane_ && params &&
      !attachment->world_guard.OnEvent(session_id, *method, *params)) {
    return;
  }
  if (lane_ && params && *method == "Fetch.requestPaused") {
    const std::string* request_id = params->FindString("requestId");
    const std::string* url = params->FindStringByDottedPath("request.url");
    if (request_id && url) {
      constexpr size_t kMaxPausedRequests = 1024;
      if (attachment->paused_request_urls.size() >= kMaxPausedRequests) {
        attachment->paused_request_urls.erase(
            attachment->paused_request_urls.begin());
      }
      attachment->paused_request_urls.insert_or_assign(*request_id, *url);
    }
  }
  if (lane_ && params && *method == "Fetch.authRequired") {
    const std::string* request_id = params->FindString("requestId");
    const std::string* url = params->FindStringByDottedPath("request.url");
    const std::string* source =
        params->FindStringByDottedPath("authChallenge.source");
    if (request_id && url) {
      constexpr size_t kMaxAuthChallenges = 256;
      if (attachment->auth_challenges.size() >= kMaxAuthChallenges) {
        attachment->auth_challenges.erase(attachment->auth_challenges.begin());
      }
      attachment->auth_challenges.insert_or_assign(
          *request_id, AuthChallenge{*url, source && *source == "Proxy"});
    }
  }
  // Cookie scope B2: other sites' cookies do not ride out on Network events.
  if (lane_ && params &&
      !ScrubCookieEvent(*method, *params, host_->registry().SitesOf(*lane_))) {
    return;
  }
  if (*method == "Target.attachedToTarget" && params) {
    // F4: only iframe children are registered; the auto-attach filter keeps
    // workers out.
    const base::DictValue* info = params->FindDict("targetInfo");
    const std::string* type = info ? info->FindString("type") : nullptr;
    const std::string* child = params->FindString("sessionId");
    if (type && *type == "iframe" && child) {
      attachment->child_session_ids.insert(*child);
      child_to_main_[*child] = attachment->main_session_id;
      if (lane_) {
        // The child's contexts must be reported for WorldGuard to allow
        // them. Posted: this runs inside the agent host's dispatch.
        base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
            FROM_HERE, base::BindOnce(&AutomationSession::EnableRuntimeOnChild,
                                      weak_factory_.GetWeakPtr(),
                                      attachment->main_session_id, *child));
      }
    }
  } else if (*method == "Target.detachedFromTarget" && params) {
    if (const std::string* child = params->FindString("sessionId")) {
      attachment->child_session_ids.erase(*child);
      child_to_main_.erase(*child);
      std::erase_if(attachment->trace_requests, [&child](const auto& request) {
        return request.first.first == *child;
      });
    }
  }
  if (lane_ && params && host_->registry().observers().IsObserved(*lane_)) {
    const bool network_event = *method == "Network.requestWillBeSent" ||
                               *method == "Network.responseReceived" ||
                               *method == "Network.loadingFinished" ||
                               *method == "Network.loadingFailed";
    if (network_event) {
      const auto key = TraceRequestKey(session_id, *params);
      auto request = attachment->trace_requests.find(key);
      if (*method == "Network.requestWillBeSent") {
        const std::string* type = params->FindString("type");
        if (type && IsTraceableResource(*type) && !key.second.empty()) {
          constexpr size_t kMaxTraceRequestsPerTab = 512;
          if (attachment->trace_requests.size() >= kMaxTraceRequestsPerTab) {
            attachment->trace_requests.erase(
                attachment->trace_requests.begin());
            EmitTraceGap(1);
          }
          attachment->trace_requests.insert_or_assign(
              key,
              Attachment::TraceRequest{
                  .trace_epoch =
                      host_->registry().observers().CurrentTraceEpoch(*lane_),
                  .body_eligible = *type == "XHR" || *type == "Fetch"});
          EmitTraceEvent(*attachment, session_id, *method, *params);
        }
      } else if (request != attachment->trace_requests.end()) {
        if (*method == "Network.responseReceived") {
          const std::string* mime_type =
              params->FindStringByDottedPath("response.mimeType");
          request->second.text_response = request->second.body_eligible &&
                                          mime_type &&
                                          IsTextMimeType(*mime_type);
          if (request->second.trace_epoch ==
              host_->registry().observers().CurrentTraceEpoch(*lane_)) {
            EmitTraceEvent(*attachment, session_id, *method, *params);
          }
        } else if (*method == "Network.loadingFinished" &&
                   request->second.text_response &&
                   request->second.trace_epoch ==
                       host_->registry().observers().CurrentTraceEpoch(
                           *lane_)) {
          const std::string request_id = key.second;
          attachment->trace_requests.erase(request);
          RequestTraceBody(*attachment, session_id, request_id, *method,
                           *params);
        } else {
          if (request->second.trace_epoch ==
              host_->registry().observers().CurrentTraceEpoch(*lane_)) {
            EmitTraceEvent(*attachment, session_id, *method, *params);
          }
          attachment->trace_requests.erase(request);
        }
      }
    } else if (*method == "Page.loadEventFired" ||
               *method == "Page.frameNavigated" ||
               *method == "DOM.documentUpdated") {
      base::DictValue frame;
      frame.Set("lane", *lane_);
      frame.Set("tabId", attachment->target.tab);
      frame.Set("targetId", attachment->target.target_id);
      if (child_session) {
        frame.Set("sessionId", session_id);
      }
      frame.Set("method", *method);
      if (*method == "Page.frameNavigated") {
        if (const std::string* url =
                params->FindStringByDottedPath("frame.url")) {
          frame.Set("url", *url);
        }
      }
      host_->registry().observers().SendTraceFrame(
          *lane_, "Magican.traceLifecycle", std::move(frame));
    }
  }

  // Contract v1 §9.2: what the lane's client is about to receive.
  if (lane_ && params) {
    LaneObservers& observers = host_->registry().observers();
    if (observers.HasCommandObservers()) {
      std::optional<std::string> child;
      if (child_session) {
        child = *child_session;
      }
      observers.NotifyEvent(*lane_, attachment->target.tab,
                            attachment->generation, child, *method, *params);
    }
  }

  // F5: a tab's own events go out under its main session, a child's under
  // the child's own id.
  parsed->Set("sessionId", session_id);
  SendToClient(std::move(*parsed));
}

void AutomationSession::OnTabClosed(TabChannel* channel) {
  if (destroying_) {
    return;
  }
  Attachment* attachment = FindAttachmentByChannel(channel);
  if (!attachment) {
    return;
  }
  DetachAndNotify(attachment->main_session_id);
}

void AutomationSession::DetachAndNotify(std::string main_session_id) {
  auto it = attachments_.find(main_session_id);
  if (it == attachments_.end()) {
    return;
  }
  const std::string target_id = it->second->target.target_id;
  DetachMainSession(main_session_id);
  base::DictValue params;
  params.Set("sessionId", main_session_id);
  params.Set("targetId", target_id);
  SendEvent("Target.detachedFromTarget", std::move(params));
}

void AutomationSession::ReportCommand(Attachment& attachment,
                                      const std::string& session_id,
                                      int wire_id,
                                      const std::string& method,
                                      const base::DictValue& params) {
  if (!lane_) {
    return;
  }
  LaneRegistry& registry = host_->registry();
  LaneObservers& observers = registry.observers();
  const bool observe =
      observers.HasCommandObservers() || observers.IsObserved(*lane_);
  const std::string_view work_action =
      fill_ || viewer_root_ ? std::string_view() : WorkActionName(method, params);
  std::string work_epoch = work_action.empty()
                               ? std::string()
                               : registry.WorkActionReceiptEpoch(*lane_);
  registry.InvalidateTapeWorkAction(*lane_);
  if (!observe && work_epoch.empty()) {
    return;
  }
  LaneCommand command;
  command.lane = *lane_;
  command.work_receipt_epoch = std::move(work_epoch);
  command.work_action = work_action;
  command.tab = attachment.target.tab;
  command.generation = attachment.generation;
  if (session_id != attachment.main_session_id) {
    command.child_session = session_id;
  }
  command.command_id = observers.NextCommandId();
  if (!command.work_receipt_epoch.empty() && !command.child_session) {
    registry.BeginTapeWorkAction(command, attachment.target.target_id);
  }
  if (!command.work_receipt_epoch.empty() && !command.child_session) {
    if (work_action == "navigate") {
      const auto* url = params.FindString("url");
      host_->PrepareTapeNavigation(command, url ? GURL(*url) : GURL());
    } else if (work_action == "capture") {
      host_->PrepareTapeDocumentWitness(command);
    }
  }
  command.trace_epoch = observers.CurrentTraceEpoch(*lane_);
  command.method = method;
  if (observe) {
    FillCommandDetails(params, command);
  }

  constexpr size_t kMaxObservedCommands = 512;
  if (attachment.observed_commands.size() >= kMaxObservedCommands) {
    auto dropped = attachment.observed_commands.begin();
    if (dropped->second.trace_epoch != 0 &&
        dropped->second.trace_epoch == command.trace_epoch) {
      EmitTraceGap(1);
    }
    attachment.observed_commands.erase(dropped);
  }
  attachment.observed_commands.insert_or_assign({session_id, wire_id}, command);
  observers.NotifyCommandWillDispatch(command);
}

void AutomationSession::ReportCompletion(Attachment& attachment,
                                         const std::string& session_id,
                                         int wire_id,
                                         const base::DictValue& reply) {
  auto it = attachment.observed_commands.find({session_id, wire_id});
  if (it == attachment.observed_commands.end()) {
    return;
  }
  LaneCommand command = std::move(it->second);
  attachment.observed_commands.erase(it);
  std::optional<std::string> error;
  std::optional<std::string_view> trace_error;
  if (const base::DictValue* error_object = reply.FindDict("error")) {
    const std::string* message = error_object->FindString("message");
    error = message ? *message : std::string("error");
    constexpr size_t kMaxTraceErrorBytes = 256;
    // An oversized message is withheld as a whole to avoid retaining a
    // credential prefix that Magician's delivered-value scrub cannot match.
    trace_error = message && message->size() <= kMaxTraceErrorBytes
                      ? std::string_view(*message)
                      : "cdp_error";
  } else if (const base::DictValue* result = reply.FindDict("result");
             result && command.method == "Runtime.evaluate") {
    // An evaluate that threw is an error to the client too (DM8); other
    // Runtime methods return their exception as a result.
    if (const base::DictValue* details = result->FindDict("exceptionDetails")) {
      error = ExceptionMessage(*details);
      trace_error = "exception";
    }
  }
  if (!command.work_receipt_epoch.empty()) {
    const base::DictValue* result = reply.FindDict("result");
    const std::string* navigation_error =
        result ? result->FindString("errorText") : nullptr;
    if (!error && result &&
        (!navigation_error || navigation_error->empty())) {
      if (command.work_action == "capture") {
        host_->ConfirmTapeDocumentWitness(command);
      } else if (command.work_action == "navigate" &&
                 command.method == "Page.navigate") {
        std::optional<base::UnguessableToken> loader_id;
        if (const auto* loader = result->FindString("loaderId")) {
          loader_id = base::UnguessableToken::DeserializeFromString(*loader);
        }
        host_->ConfirmTapeNavigation(command, loader_id, true);
      } else if (command.work_action == "navigate") {
        // Reload/history replies do not identify the committed loader.
        host_->CancelTapeNavigation(command);
      }
      host_->registry().SendWorkActionReceipt(command);
    } else {
      host_->CancelTapeNavigation(command);
    }
  }

  host_->registry().observers().NotifyCommandCompleted(command, error);
  if (command.lane.empty() || command.trace_epoch == 0 ||
      !host_->registry().observers().IsObserved(command.lane)) {
    return;
  }
  base::DictValue frame;
  frame.Set("lane", command.lane);
  frame.Set("tabId", command.tab);
  frame.Set("targetId", attachment.target.target_id);
  frame.Set("generation", command.generation);
  if (command.child_session) {
    frame.Set("sessionId", *command.child_session);
  }
  frame.Set("method", command.method);
  if (command.navigate_url) {
    frame.Set("url", *command.navigate_url);
  }
  if (trace_error) {
    frame.Set("error", *trace_error);
  }
  host_->registry().observers().SendTraceFrameForEpoch(
      command.lane, command.trace_epoch, "Magican.traceCommand",
      std::move(frame));
}

void AutomationSession::ClearTraceState(const std::string& lane) {
  if (lane_ != lane) {
    return;
  }
  const bool observe_commands =
      host_->registry().observers().HasCommandObservers();
  for (auto& entry : attachments_) {
    Attachment& attachment = *entry.second;
    attachment.trace_requests.clear();
    attachment.trace_bodies.clear();
    std::erase_if(attachment.observed_commands,
                  [observe_commands](const auto& entry) {
                    return !observe_commands &&
                           entry.second.work_receipt_epoch.empty();
                  });
    for (auto& command : attachment.observed_commands) {
      command.second.trace_epoch = 0;
    }
  }
}

void AutomationSession::EmitTraceEvent(const Attachment& attachment,
                                       const std::string& session_id,
                                       std::string_view method,
                                       const base::DictValue& params) {
  if (!lane_) {
    return;
  }
  base::DictValue frame;
  frame.Set("lane", *lane_);
  frame.Set("tabId", attachment.target.tab);
  frame.Set("targetId", attachment.target.target_id);
  frame.Set("generation", attachment.generation);
  if (session_id != attachment.main_session_id) {
    frame.Set("sessionId", session_id);
  }
  frame.Set("method", method);
  frame.Set("params", params.Clone());
  host_->registry().observers().SendTraceFrame(*lane_, "Magican.traceEvent",
                                               std::move(frame));
}

void AutomationSession::EmitTraceGap(size_t dropped) {
  if (!lane_ || dropped == 0) {
    return;
  }
  base::DictValue params;
  params.Set("lane", *lane_);
  params.Set("dropped", static_cast<int>(dropped));
  host_->registry().observers().SendTraceFrame(*lane_, "Magican.traceGap",
                                               std::move(params));
}

void AutomationSession::RequestTraceBody(Attachment& attachment,
                                         const std::string& session_id,
                                         const std::string& request_id,
                                         std::string_view method,
                                         const base::DictValue& params) {
  if (!lane_) {
    return;
  }
  if (attachment.trace_bodies.size() >= 512) {
    EmitTraceGap(1);
    EmitTraceEvent(attachment, session_id, method, params);
    return;
  }
  const uint64_t trace_epoch =
      host_->registry().observers().BeginTraceBody(*lane_);
  if (trace_epoch == 0) {
    EmitTraceEvent(attachment, session_id, method, params);
    return;
  }
  const int internal_id = next_internal_id_--;
  Attachment::PendingTraceBody pending;
  pending.trace_epoch = trace_epoch;
  pending.method = std::string(method);
  pending.params = params.Clone();
  pending.generation = attachment.generation;
  pending.target_id = attachment.target.target_id;
  pending.tab = attachment.target.tab;
  if (session_id != attachment.main_session_id) {
    pending.child_session = session_id;
  }
  attachment.trace_bodies.insert_or_assign({session_id, internal_id},
                                           std::move(pending));

  base::DictValue request_params;
  request_params.Set("requestId", request_id);
  base::DictValue request;
  request.Set("id", internal_id);
  request.Set("method", "Network.getResponseBody");
  request.Set("params", std::move(request_params));
  if (session_id != attachment.main_session_id) {
    request.Set("sessionId", session_id);
  }
  if (std::optional<std::string> json = ToJson(request)) {
    attachment.channel->Send(std::move(*json));
  } else {
    FinishTraceBody(session_id, internal_id, nullptr);
    return;
  }
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE,
      base::BindOnce(&AutomationSession::FinishTraceBody,
                     weak_factory_.GetWeakPtr(), session_id, internal_id,
                     /*reply=*/nullptr),
      base::Milliseconds(500));
}

void AutomationSession::FinishTraceBody(const std::string& session_id,
                                        int internal_id,
                                        const base::DictValue* reply) {
  Attachment* attachment = nullptr;
  for (auto& [main_id, candidate] : attachments_) {
    if (candidate->trace_bodies.contains({session_id, internal_id})) {
      attachment = candidate.get();
      break;
    }
  }
  if (!attachment) {
    return;
  }
  auto pending_it = attachment->trace_bodies.find({session_id, internal_id});
  Attachment::PendingTraceBody pending = std::move(pending_it->second);
  attachment->trace_bodies.erase(pending_it);
  base::DictValue params = std::move(pending.params);
  if (reply && !reply->FindDict("error")) {
    const base::DictValue* result = reply->FindDict("result");
    const std::string* body = result ? result->FindString("body") : nullptr;
    const bool encoded =
        result && result->FindBool("base64Encoded").value_or(false);
    if (body && !encoded) {
      constexpr size_t kMaxTraceResponseBodyBytes = 256 * 1024;
      if (body->size() <= kMaxTraceResponseBodyBytes) {
        params.Set("magicutorResponseBody", *body);
      } else {
        params.Set(
            "magicutorResponseBody",
            base::TruncateUTF8ToByteSize(*body, kMaxTraceResponseBodyBytes));
        params.Set("magicutorResponseBodyTruncated", true);
      }
    }
  }
  if (!lane_ || !host_->registry().observers().IsObserved(*lane_)) {
    if (lane_) {
      host_->registry().observers().CompleteTraceBody(*lane_,
                                                      pending.trace_epoch);
    }
    return;
  }
  base::DictValue frame;
  frame.Set("lane", *lane_);
  frame.Set("tabId", pending.tab);
  frame.Set("targetId", pending.target_id);
  frame.Set("generation", pending.generation);
  if (pending.child_session) {
    frame.Set("sessionId", *pending.child_session);
  }
  frame.Set("method", pending.method);
  frame.Set("params", std::move(params));
  host_->registry().observers().SendTraceFrameForEpoch(
      *lane_, pending.trace_epoch, "Magican.traceEvent", std::move(frame));
  host_->registry().observers().CompleteTraceBody(*lane_, pending.trace_epoch);
}

bool AutomationSession::LaneStillOwns(const Attachment& attachment) const {
  if (!MaySeeTab(attachment.target.tab)) {
    return false;
  }
  return !lane_ || host_->registry().IsOwned(*lane_, attachment.target.tab);
}

bool AutomationSession::MaySeeTab(TabKey tab) const {
  if (host_->IsTabPrivate(tab)) {
    return false;
  }
  if (!viewer_root_) {
    return true;
  }
  // The granted DevTools id, not the tab handle. A contents swap keeps the
  // handle and replaces the id, and this viewer must not follow it.
  const std::optional<std::string> root_id =
      host_->TargetIdFor(*viewer_root_);
  if (!root_id || *root_id != viewer_target_id_) {
    return false;
  }
  if (tab == *viewer_root_) {
    return true;
  }
  // Each hop carries the popup's id and the opener's id from the opening.
  // An intermediate whose contents were replaced keeps its old id, so a
  // popup that replacement opens is not this viewer's.
  constexpr int kMaxPopupEdges = 8;
  TabKey current = tab;
  const LaneRegistry& registry = host_->registry();
  for (int hop = 0; hop < kMaxPopupEdges; ++hop) {
    const std::optional<TabKey> opener = registry.PopupOpener(current);
    const std::optional<uint64_t> sequence =
        registry.PopupClaimSequence(current);
    if (!opener || !sequence || *sequence <= viewer_after_) {
      return false;
    }
    const std::optional<std::string> seen = host_->TargetIdFor(current);
    const std::optional<std::string> opener_seen =
        host_->TargetIdFor(*opener);
    if (!seen || !opener_seen ||
        !registry.PopupTargetMatches(current, *seen) ||
        !registry.PopupOpenerMatches(current, *opener_seen)) {
      return false;
    }
    if (*opener != *viewer_root_) {
      if (!registry.PopupTargetMatches(*opener, *opener_seen)) {
        return false;
      }
      current = *opener;
      continue;
    }
    if (*opener_seen != viewer_target_id_) {
      return false;
    }
    return true;
  }
  return false;
}

AutomationSession::Attachment* AutomationSession::FindAttachmentByChannel(
    TabChannel* channel) {
  for (auto& [session_id, attachment] : attachments_) {
    if (attachment->channel.get() == channel) {
      return attachment.get();
    }
  }
  return nullptr;
}

AutomationSession::Attachment* AutomationSession::FindAttachmentBySession(
    const std::string& session_id) {
  auto it = attachments_.find(session_id);
  if (it != attachments_.end()) {
    return it->second.get();
  }
  auto child = child_to_main_.find(session_id);
  if (child == child_to_main_.end()) {
    return nullptr;
  }
  it = attachments_.find(child->second);
  return it == attachments_.end() ? nullptr : it->second.get();
}

base::DictValue AutomationSession::TargetInfo(
    const TabTarget& target,
    bool attached,
    bool attachable,
    const std::string* opener_id) const {
  // F1, cdp_proxy.rs:2782-2801. windowId and automationSessionId stay
  // internal. openerId is the viewer's admitted opener, and only then.
  base::DictValue info;
  info.Set("targetId", target.target_id);
  info.Set("type", "page");
  info.Set("title", target.title);
  info.Set("url", target.url.empty() ? "about:blank" : target.url);
  info.Set("attached", attached);
  info.Set("attachable", attachable);
  info.Set("canAccessOpener", false);
  if (opener_id && !opener_id->empty()) {
    info.Set("openerId", *opener_id);
  }
  info.Set("browserContextId", "default");
  return info;
}

void AutomationSession::SendResult(int id,
                                   base::DictValue result,
                                   const std::string* session_id) {
  base::DictValue response;
  response.Set("id", id);
  response.Set("result", std::move(result));
  if (session_id) {
    response.Set("sessionId", *session_id);
  }
  SendToClient(std::move(response));
}

void AutomationSession::SendError(int id,
                                  int code,
                                  std::string_view message,
                                  const std::string* session_id) {
  base::DictValue error;
  error.Set("code", code);
  error.Set("message", message);
  base::DictValue response;
  response.Set("id", id);
  response.Set("error", std::move(error));
  if (session_id) {
    response.Set("sessionId", *session_id);
  }
  SendToClient(std::move(response));
}

bool AutomationSession::SendEvent(std::string_view method,
                                  base::DictValue params,
                                  const std::string* session_id) {
  base::DictValue event;
  event.Set("method", method);
  event.Set("params", std::move(params));
  if (session_id) {
    event.Set("sessionId", *session_id);
  }
  return SendToClient(std::move(event));
}

bool AutomationSession::SendToClient(base::DictValue message) {
  if (output_cancellation_ && output_cancellation_->data.IsSet()) {
    return false;
  }
  std::optional<std::string> json = ToJson(message);
  if (!json) {
    return false;
  }
  if (json->size() > kMaxOutboundMessageBytes) {
    // Spec §4.4: an oversize reply becomes an error; an oversize event is
    // dropped.
    std::optional<int> id = message.FindInt("id");
    if (!id) {
      LOG(WARNING) << "magican automation: method=outbound code=oversize_event";
      return false;
    }
    const std::string* session_id = message.FindString("sessionId");
    std::optional<std::string> session_copy =
        session_id ? std::optional<std::string>(*session_id) : std::nullopt;
    SendError(*id, kErrorResponseTooLarge, "response too large",
              session_copy ? &*session_copy : nullptr);
    // The reply went out as an error, not as itself.
    return false;
  }
  const bool sent =
      output_cancellation_ && send_cancellable_
          ? send_cancellable_.Run(std::move(*json), output_cancellation_)
          : send_.Run(std::move(*json));
  if (sent) {
    return true;
  }
  // The transport refused the frame: the connection is over its outbound cap
  // and already closing (automation_server.cc). It stops being a control
  // recipient now rather than when it is destroyed (swap-X3-C2-followups-r2).
  transport_refused_ = true;
  LeaveControlSessions();
  return false;
}

void AutomationSession::CloseFromLaneEnd() {
  // The host is cutting this lane's other scoped connections. `close_`
  // posts the real destroy (CloseAfterPendingWrites). Destroying here
  // would run this destructor inside the sweep.
  RequestClose();
}

void AutomationSession::RequestClose() {
  closing_ = true;
  // A closing connection gets no more control events, so it must not count
  // as an open one (HasControlConnection, RequestExecutionControl).
  LeaveControlSessions();
  if (close_) {
    std::move(close_).Run();
  }
}

void AutomationSession::LeaveControlSessions() {
  original_lesson_grant_.reset();
  if (control_registered_) {
    control_registered_ = false;
    host_->OnControlSessionClosed(this);
  }
}

}  // namespace magican::automation
