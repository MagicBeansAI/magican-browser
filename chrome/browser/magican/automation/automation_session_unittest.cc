// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/automation_session.h"

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/raw_ptr.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/automation/cookie_scope.h"
#include "chrome/browser/magican/automation/lane_registry.h"
#include "chrome/browser/magican/automation/method_policy.h"
#include "chrome/browser/magican/automation/url_policy.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican::automation {
namespace {

// What a fake channel saw. Outlives the channel so tests can check detach.
struct ChannelRecord {
  TabKey tab = 0;
  std::vector<base::DictValue> sent;
  bool detached = false;
  raw_ptr<TabChannelClient> client = nullptr;
  raw_ptr<TabChannel> channel = nullptr;
};

class FakeChannel : public TabChannel {
 public:
  explicit FakeChannel(ChannelRecord* record) : record_(record) {
    record_->channel = this;
  }
  ~FakeChannel() override {
    // Like content, report an auto-attached iframe as detached to the client
    // while the client is detaching (DevToolsSession::Dispose ->
    // TargetHandler::Disable -> Session::Detach).
    if (record_->client) {
      record_->client->OnTabMessage(
          this,
          R"({"method":"Target.detachedFromTarget",)"
          R"("params":{"sessionId":"CHILD","targetId":"F1"}})");
    }
    record_->detached = true;
    record_->channel = nullptr;
    // The record outlives the session; a raw_ptr to the freed session would
    // trip the dangling-pointer check.
    record_->client = nullptr;
  }
  void Send(std::string message) override {
    std::optional<base::DictValue> parsed =
        base::JSONReader::ReadDict(message, base::JSON_PARSE_RFC);
    ASSERT_TRUE(parsed) << message;
    record_->sent.push_back(std::move(*parsed));
  }

 private:
  raw_ptr<ChannelRecord> record_;
};

class FakeHost : public AutomationHost {
 public:
  FakeHost() = default;
  explicit FakeHost(Driver driver) : AutomationHost(driver) {}
  LaneRegistry& registry() override { return registry_; }
  std::optional<uint64_t> WheelMutationRevision(TabKey tab) const override {
    auto it = wheel_revisions.find(tab);
    return it == wheel_revisions.end() ? std::optional<uint64_t>(0)
                                       : it->second;
  }
  std::optional<TabKey> LiveTarget(std::string_view target_id) const override {
    for (const auto& [key, target] : tabs_) {
      if (target.target_id == target_id) {
        return key;
      }
    }
    return std::nullopt;
  }
  std::optional<std::string> LiveRevision(const std::string& lane,
                                          TabKey tab) override {
    ++revision_reads;
    return std::string(32, 'A');
  }
  std::string LiveDocument(TabKey tab) const override { return "document"; }
  int revision_reads = 0;
  bool KeepWheelHeldTab(TabKey tab) const override {
    return wheel_holds.contains(tab);
  }
  bool IsTabVisible(TabKey tab) const override {
    return visible_tabs.contains(tab);
  }
  int ComposerBottomInset(TabKey tab) const override {
    return tab == 1 ? composer_bottom_inset : 0;
  }
  int composer_bottom_inset = 0;
  std::string BrowserProduct() override { return "Magican/1.0"; }
  std::vector<TabTarget> ListTabs() override {
    std::vector<TabTarget> tabs;
    for (const auto& [key, target] : tabs_) {
      tabs.push_back(target);
    }
    return tabs;
  }
  std::vector<TabTarget> ListUnattachableOwned(
      const std::string& lane) override {
    std::vector<TabTarget> hidden;
    for (const TabTarget& target : unattachable_owned) {
      if (registry_.IsOwned(lane, target.tab)) {
        hidden.push_back(target);
      }
    }
    return hidden;
  }
  ClosedTabLog& closed_tab_log() override { return closed_tab_log_; }
  TabKey private_tab = 0;
  bool IsTabPrivate(TabKey tab) const override { return tab == private_tab; }
  std::optional<TabTarget> FindTarget(std::string_view target_id) override {
    for (const auto& [key, target] : tabs_) {
      if (target.target_id == target_id) {
        return target;
      }
    }
    return std::nullopt;
  }
  void ReadSnapshotStructure(TabKey tab, SnapshotReply reply) override {
    snapshot_reply = std::move(reply);
  }

  SnapshotReply snapshot_reply;

  bool HasNativeScroll() const override { return native_scroll_enabled; }

  PreparedNativeScroll PrepareNativeScroll(const std::string&,
                                           TabKey) override {
    return base::BindOnce(
        [](FakeHost* host, int delta_x, int delta_y, NativeInputReply reply) {
          host->scroll_calls.emplace_back(delta_x, delta_y);
          std::move(reply).Run(host->scroll_result);
        },
        base::Unretained(this));
  }

  bool HasNativeControls() const override { return native_controls_enabled; }
  void PrepareNativeControl(const std::string&,
                            TabKey,
                            const std::string&,
                            NativeControlAction,
                            PrepareNativeControlReply reply) override {
    std::move(reply).Run(base::BindOnce(
        [](FakeHost* host, std::string text, base::TimeTicks deadline,
           std::optional<int64_t>, NativeInputReply reply) {
          host->control_edits.push_back(std::move(text));
          std::move(reply).Run(host->control_result);
        },
        base::Unretained(this)));
  }

  bool native_controls_enabled = false;
  std::vector<std::string> control_edits;
  bool native_scroll_enabled = false;
  NativeInputResult scroll_result = NativeInputCompletion::kDispatched;
  NativeInputResult control_result = NativeInputCompletion::kDispatched;
  std::vector<std::pair<int, int>> scroll_calls;

  std::optional<TabTarget> CreateTab(const std::string& lane,
                                     const std::string& url,
                                     bool background) override {
    created_lanes.push_back(lane);
    created_urls.push_back(url);
    return AddTab(next_tab_++, url);
  }
  void ReleaseLaneSurface(const std::string& lane,
                          const std::vector<TabKey>& tabs) override {
    released.emplace_back(lane, tabs);
  }
  void SetLanePresentation(const std::string& lane,
                           const LanePresentation& presentation) override {
    LanePresentation& stored = presentations[lane];
    if (presentation.label) {
      stored.label = presentation.label;
    }
    if (presentation.surface) {
      stored.surface = presentation.surface;
    }
    if (presentation.focus) {
      stored.focus = presentation.focus;
    }
    if (presentation.teach_stage && !stored.teach_stage) {
      stored.teach_stage = presentation.teach_stage;
    }
  }
  void EndLanePresentation(const std::string& lane) override {
    presentations.erase(lane);
  }
  // Here a tab's session id is its key.
  base::expected<TabTarget, BindRefusal> BindTab(
      const std::string& lane,
      int tab_id,
      std::string_view bind_ticket) override {
    last_bind_ticket = std::string(bind_ticket);
    auto it = tabs_.find(tab_id);
    if (it == tabs_.end()) {
      return base::unexpected(BindRefusal::kNoSuchTab);
    }
    const GURL url(it->second.url);
    if (IsMagicianUiUrl(url)) {
      return base::unexpected(BindRefusal::kMagicianPage);
    }
    if (!url.SchemeIsHTTPOrHTTPS()) {
      return base::unexpected(BindRefusal::kNotHttp);
    }
    if (require_ticket && !registry_.IsOwned(lane, tab_id)) {
      if (bind_ticket.empty() || bind_ticket != valid_ticket) {
        return base::unexpected(BindRefusal::kNoTicket);
      }
      valid_ticket.clear();
    }
    if (!registry_.Bind(lane, tab_id)) {
      return base::unexpected(BindRefusal::kOwnedByAnotherLane);
    }
    if (std::optional<std::string> site = SiteForUrl(url)) {
      registry_.AddSite(tab_id, *site);
    }
    return it->second;
  }
  std::optional<TabTarget> BindTapeBranchSource(const std::string& lane,
                                                int window_id,
                                                int tab_id) override {
    if (window_id != 81) {
      return std::nullopt;
    }
    auto result = BindTab(lane, tab_id, {});
    return result.has_value() ? std::optional(std::move(*result))
                              : std::nullopt;
  }

  void OnSelectionSaveReceipt(const std::string& capture_id) override {
    confirmed_selection_saves.push_back(capture_id);
  }
  std::vector<std::string> confirmed_selection_saves;

  bool PeerGrantReleaseAcknowledged(std::string_view request_id,
                                    const PeerGrant& grant,
                                    std::string_view outcome) override {
    peer_release_acknowledgements.emplace_back(
        std::string(request_id), grant, std::string(outcome));
    return peer_release_ack_accepted;
  }
  bool peer_release_ack_accepted = true;
  std::vector<std::tuple<std::string, PeerGrant, std::string>>
      peer_release_acknowledgements;

  bool TabManagementAvailable() override { return tab_management_available; }
  void HandleTabManagementRequest(AutomationSession* session,
                                  BrowserLevelAction action,
                                  const base::DictValue& params,
                                  ControlReply reply) override {
    tab_management_calls.push_back(action);
    tab_management_replies.push_back(std::move(reply));
  }
  bool tab_management_available = false;
  std::vector<BrowserLevelAction> tab_management_calls;
  std::vector<ControlReply> tab_management_replies;

  bool CloseTab(TabKey tab) override {
    if (unclosable_tabs.contains(tab)) {
      return false;
    }
    closed_tabs.push_back(tab);
    // Like TabInterface::Close: the close is requested; a beforeunload
    // handler may still keep the tab, so it stays listed here.
    return tabs_.contains(tab);
  }
  std::unique_ptr<TabChannel> Attach(const TabTarget& target,
                                     TabChannelClient* client) override {
    auto record = std::make_unique<ChannelRecord>();
    record->tab = target.tab;
    record->client = client;
    auto channel = std::make_unique<FakeChannel>(record.get());
    channels.push_back(std::move(record));
    return channel;
  }

  std::map<TabKey, std::optional<uint64_t>> wheel_revisions;
  std::set<TabKey> wheel_holds;
  std::set<TabKey> visible_tabs;

  bool ContextualAssistAvailable() override { return assist_available; }
  bool SetSyncEndpoint(std::string_view origin,
                       std::string_view token) override {
    if (!sync_available) {
      return false;
    }
    sync_endpoints.emplace_back(std::string(origin), std::string(token));
    return true;
  }
  bool sync_available = false;
  std::vector<std::pair<std::string, std::string>> sync_endpoints;

  bool SetWhatsAppRing(std::string_view phase,
                       std::string_view call_id,
                       std::string_view reason) override {
    if (!ring_available) {
      return false;
    }
    ring_phases.emplace_back(phase);
    ring_call_ids.emplace_back(call_id);
    ring_reasons.emplace_back(reason);
    return true;
  }
  void ProbeContextualAssist(ControlReply reply) override {
    if (defer_assist_replies) {
      deferred_replies.push_back(std::move(reply));
      return;
    }
    base::DictValue result;
    result.Set("ok", true);
    result.Set("eligible", false);
    std::move(reply).Run(std::move(result));
  }
  void CaptureTapeFrame(const std::string& lane,
                        const std::string& execution_id,
                        const std::optional<std::string>& target_id,
                        std::optional<int64_t> tape_receipt_id,
                        ControlReply reply) override {
    tape_capture_targets.push_back(target_id);
    AutomationHost::CaptureTapeFrame(lane, execution_id, target_id,
                                     tape_receipt_id, std::move(reply));
  }
  std::vector<std::optional<std::string>> tape_capture_targets;

  bool IsUserDrivingLane(const std::string& lane,
                         std::string_view execution_id) const override {
    return lane == "t1" && execution_id == "current-execution";
  }

  void CaptureContextualAssistTab(
      std::optional<ContextualAssistCaptureTarget> target,
      ControlReply reply) override {
    capture_targets.push_back(std::move(target));
    base::DictValue result;
    result.Set("ok", true);
    result.Set("captured", false);
    std::move(reply).Run(std::move(result));
  }
  void OnControlSessionOpened(AutomationSession* session) override {
    control_sessions.push_back(session);
  }
  void OnControlSessionClosed(AutomationSession* session) override {
    std::erase(control_sessions, session);
  }
  void NoteLaneEnd(const std::string& lane,
                   bool keep_tabs,
                   const std::vector<TabKey>& to_close) override {
    lane_end_order.push_back("note");
    lane_end_lanes.push_back(lane);
    lane_end_keep_tabs.push_back(keep_tabs);
    lane_end_to_close.push_back(to_close);
    close_counts_at_note.push_back(closed_tabs.size());
    // Recorded on the way out, so a cut nested in this call is visible.
    cuts_at_note = scoped_cuts;
  }
  void CutScopedSessions(const std::string& lane) override {
    lane_end_order.push_back("cut");
    const std::vector<raw_ptr<AutomationSession>> sessions = scoped_sessions;
    for (AutomationSession* session : sessions) {
      if (session->lane() && *session->lane() == lane) {
        ++scoped_cuts;
        session->CloseFromLaneEnd();
      }
    }
  }
  void CutDelegatedSessions(const std::string& lane) override {
    const std::vector<raw_ptr<AutomationSession>> sessions = scoped_sessions;
    for (AutomationSession* session : sessions) {
      if (session->delegated() && session->lane() &&
          *session->lane() == lane) {
        session->CloseFromLaneEnd();
      }
    }
  }
  std::optional<std::string> TargetIdFor(TabKey tab) const override {
    auto it = tabs_.find(tab);
    if (it == tabs_.end()) {
      return std::nullopt;
    }
    return it->second.target_id;
  }
  void SetTargetId(TabKey tab, const std::string& target_id) {
    tabs_.at(tab).target_id = target_id;
  }
  void OnScopedSessionOpened(AutomationSession* session) override {
    scoped_sessions.push_back(session);
  }
  void OnScopedSessionClosed(AutomationSession* session) override {
    std::erase(scoped_sessions, session);
  }
  bool CloseTabUnlessUserKeepsIt(TabKey tab) override {
    sweep_closes.push_back(tab);
    return CloseTab(tab);
  }

  // Contract v1.3: tab-less lanes.
  bool TablessAvailable() const override { return tabless_available; }
  TablessGrant GrantTablessLane(const std::string& lane) override {
    if (tabless_no_capacity && !tabless_lanes.contains(lane)) {
      return TablessGrant::kNoCapacity;
    }
    tabless_lanes.insert(lane);
    return TablessGrant::kOk;
  }
  bool IsTablessLane(const std::string& lane) const override {
    return tabless_lanes.contains(lane);
  }
  void EndTablessLane(const std::string& lane) override {
    tabless_lanes.erase(lane);
    isolated_lanes.erase(lane);
    ended_tabless_lanes.push_back(lane);
  }
  // Contract v1.3.1: isolated visible lanes.
  bool IsolatedVisibleAvailable() const override {
    return tabless_available && !headless;
  }
  bool IsHeadless() const override { return headless; }
  TablessGrant GrantIsolatedLane(const std::string& lane) override {
    if (tabless_no_capacity && !isolated_lanes.contains(lane)) {
      return TablessGrant::kNoCapacity;
    }
    isolated_lanes.insert(lane);
    return TablessGrant::kOk;
  }
  bool IsIsolatedLane(const std::string& lane) const override {
    return isolated_lanes.contains(lane);
  }
  base::expected<TabTarget, TablessCreateError> CreateTablessTarget(
      const std::string& lane,
      const std::string& url,
      gfx::Size size) override {
    if (tabless_target_cap_reached) {
      return base::unexpected(TablessCreateError::kCapacity);
    }
    tabless_sizes.push_back(size);
    created_lanes.push_back(lane);
    created_urls.push_back(url);
    return AddTab(next_tabless_--, url);
  }
  base::expected<TabTarget, std::string> PromoteTarget(
      const std::string& lane,
      std::string_view target_id,
      bool focus) override {
    promotions.emplace_back(lane, std::string(target_id));
    promote_focus.push_back(focus);
    if (!promote_result) {
      return base::unexpected(std::string("not a tab-less target"));
    }
    return *promote_result;
  }
  bool InLanePartition(TabKey tab) const override {
    return lane_partition_tabs.contains(tab);
  }
  base::ListValue ListTablessTargets() override {
    base::ListValue lanes;
    for (const std::string& lane : tabless_lanes) {
      base::DictValue entry;
      entry.Set("lane", lane);
      entry.Set("targets", base::ListValue());
      lanes.Append(std::move(entry));
    }
    return lanes;
  }

  bool tabless_available = false;
  bool tabless_no_capacity = false;
  bool tabless_target_cap_reached = false;
  std::set<std::string> tabless_lanes;
  std::set<std::string> isolated_lanes;
  bool headless = false;
  std::vector<std::string> ended_tabless_lanes;
  std::set<TabKey> lane_partition_tabs;
  std::vector<gfx::Size> tabless_sizes;
  std::vector<std::pair<std::string, std::string>> promotions;
  std::vector<bool> promote_focus;
  std::optional<TabTarget> promote_result;

  TabTarget AddTab(TabKey tab, const std::string& url) {
    TabTarget target;
    target.tab = tab;
    target.target_id = "T" + base::NumberToString(tab);
    target.url = url;
    target.title = "title";
    tabs_[tab] = target;
    return target;
  }

  std::vector<std::string> created_lanes;
  std::map<std::string, LanePresentation> presentations;
  std::vector<std::string> created_urls;
  std::vector<std::pair<std::string, std::vector<TabKey>>> released;
  std::vector<TabKey> closed_tabs;
  std::vector<size_t> close_counts_at_note;
  std::set<TabKey> unclosable_tabs;
  // The host's bind-ticket rule, when on: a first bind needs `valid_ticket`,
  // once.
  bool require_ticket = false;
  std::string valid_ticket;
  std::string last_bind_ticket;
  std::vector<std::unique_ptr<ChannelRecord>> channels;
  bool assist_available = false;
  // Hold contextual-assist replies until a test runs them.
  bool defer_assist_replies = false;
  std::vector<ControlReply> deferred_replies;
  std::vector<std::optional<ContextualAssistCaptureTarget>> capture_targets;
  bool ring_available = false;
  std::vector<std::string> ring_phases;
  std::vector<std::string> ring_call_ids;
  std::vector<std::string> ring_reasons;
  std::vector<raw_ptr<AutomationSession>> control_sessions;
  std::vector<raw_ptr<AutomationSession>> scoped_sessions;
  // "note" then "cut" when a control closeLane took the Gap 4 boundary
  // before it cut the lane's other scoped sessions.
  std::vector<std::string> lane_end_order;
  std::vector<std::string> lane_end_lanes;
  std::vector<bool> lane_end_keep_tabs;
  std::vector<std::vector<TabKey>> lane_end_to_close;
  // How many scoped sessions had been cut when NoteLaneEnd returned.
  int cuts_at_note = -1;
  int scoped_cuts = 0;
  // Tabs the ended-run sweep asked to close.
  std::vector<TabKey> sweep_closes;
  // Owned tabs ListTabs does not return. Scoped getTargets lists them.
  std::vector<TabTarget> unattachable_owned;

 private:
  LaneRegistry registry_;
  ClosedTabLog closed_tab_log_;
  std::map<TabKey, TabTarget> tabs_;
  TabKey next_tab_ = 100;
  TabKey next_tabless_ = -1;
};

class MagicanAutomationSessionTest : public testing::Test {
 protected:
  void SetUp() override { CreateSession(); }

  void CreateSession(PeerIdentity peer = PeerIdentity::Unverified()) {
    session_ = std::make_unique<AutomationSession>(
        &host_, std::move(peer),
        base::BindRepeating(&MagicanAutomationSessionTest::OnSend,
                            base::Unretained(this)),
        base::BindOnce(&MagicanAutomationSessionTest::OnClose,
                       base::Unretained(this)));
  }

  bool OnSend(std::string message) {
    if (transport_full_) {
      // As the server's connection over its outbound cap: not queued.
      return false;
    }
    raw_received_.push_back(message);
    std::optional<base::DictValue> parsed =
        base::JSONReader::ReadDict(message, base::JSON_PARSE_RFC);
    EXPECT_TRUE(parsed) << message;
    if (parsed) {
      received_.push_back(std::move(*parsed));
    }
    return true;
  }
  void OnClose() { closed_ = true; }

  void Send(const std::string& json) { session_->OnClientMessage(json); }

  // Sends and returns the one message it produced.
  base::DictValue Call(const std::string& json) {
    received_.clear();
    Send(json);
    EXPECT_EQ(1u, received_.size()) << json;
    return received_.empty() ? base::DictValue() : received_[0].Clone();
  }

  // A scoped hello needs its lane's token since the token flip (P1 exit
  // G2). When `lane_json` names a lane and no token, the lane is granted
  // and its token presented, as Magician hands it to its clients.
  void Hello(const std::string& client, const std::string& lane_json) {
    std::string params = lane_json;
    if (lane_json.size() > 2 && lane_json.front() == '"' &&
        lane_json.find("token") == std::string::npos) {
      const size_t end = lane_json.find('"', 1);
      ASSERT_NE(std::string::npos, end) << lane_json;
      const std::string token =
          host_.registry().GrantLane(lane_json.substr(1, end - 1));
      params = base::StrCat({lane_json, R"(,"token":")", token, "\""});
    }
    base::DictValue reply =
        Call(R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
             R"("client":")" +
             client + R"(","lane":)" + params + "}}");
    ASSERT_TRUE(reply.FindDict("result")) << reply;
  }

  // Hello with a token the test already holds. Does not grant a lane.
  base::DictValue HelloAttempt(const std::string& client,
                               const std::string& lane,
                               const std::string& token) {
    return Call(base::StrCat(
        {R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)",
         R"("client":")", client, R"(","lane":")", lane, R"(","token":")",
         token, R"("}})"}));
  }

  void HelloToken(const std::string& client,
                  const std::string& lane,
                  const std::string& token) {
    base::DictValue reply = HelloAttempt(client, lane, token);
    ASSERT_TRUE(reply.FindDict("result")) << reply;
  }

  // Attaches to `target_id` and returns the main session id.
  std::string AttachTo(const std::string& target_id) {
    received_.clear();
    Send(R"({"id":50,"method":"Target.attachToTarget","params":{"targetId":")" +
         target_id + R"(","flatten":true}})");
    EXPECT_EQ(2u, received_.size());
    const std::string* session_id =
        received_[0].FindStringByDottedPath("result.sessionId");
    return session_id ? *session_id : std::string();
  }

  static int ErrorCode(const base::DictValue& message) {
    return message.FindIntByDottedPath("error.code").value_or(0);
  }

  base::test::SingleThreadTaskEnvironment task_environment_{
      base::test::TaskEnvironment::TimeSource::MOCK_TIME};
  FakeHost host_;
  std::unique_ptr<AutomationSession> session_;
  std::vector<base::DictValue> received_;
  std::vector<std::string> raw_received_;
  bool closed_ = false;
  bool transport_full_ = false;
};

TEST_F(MagicanAutomationSessionTest, TabManagementRequiresSignedControl) {
  const std::string request = R"({"id":41,"method":"Magican.listTabs",
                                  "params":{"requestId":"turn"}})";
  host_.tab_management_available = true;
  Hello("magician", "null");
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(Call(request)));

  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", R"("thread-1")");
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(Call(request)));

  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  host_.tab_management_available = false;
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(Call(request)));
  EXPECT_TRUE(host_.tab_management_calls.empty());
}

TEST_F(MagicanAutomationSessionTest, TabManagementRejectsDuplicatePendingId) {
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  host_.tab_management_available = true;
  const std::string request = R"({"id":41,"method":"Magican.listTabs",
                                  "params":{"requestId":"turn"}})";
  received_.clear();
  Send(request);
  EXPECT_TRUE(received_.empty());
  EXPECT_NE(0, ErrorCode(Call(request)));
  EXPECT_EQ((std::vector{BrowserLevelAction::kListTabs}),
            host_.tab_management_calls);
  ASSERT_EQ(1u, host_.tab_management_replies.size());
  received_.clear();
  std::move(host_.tab_management_replies.front()).Run(base::DictValue());
  ASSERT_EQ(1u, received_.size());
  EXPECT_TRUE(received_.front().FindDict("result"));
}

TEST_F(MagicanAutomationSessionTest, RegisteredNativeReadChecksLaneAtReply) {
  host_.AddTab(1, "https://fixture.example/");
  host_.AddTab(2, "https://elsewhere.example/");
  host_.registry().Own("thread-1", 1);
  host_.registry().SetControl(1, Control::kAgent);
  Hello("agent-browser", R"("thread-1")");
  ASSERT_EQ(1u, received_.size());
  EXPECT_EQ(1,
            received_[0].FindIntByDottedPath("result.nativeAssistant.version"));
  const auto* reads =
      received_[0].FindListByDottedPath("result.nativeAssistant.reads");
  ASSERT_TRUE(reads);
  ASSERT_EQ(1u, reads->size());
  EXPECT_EQ("structure", (*reads)[0].GetString());

  auto foreign = Call(
      R"({"id":1,"method":"Magican.readNative",
          "params":{"version":1,"read":"structure","targetId":"T2"}})");
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(foreign));
  EXPECT_FALSE(host_.snapshot_reply);

  received_.clear();
  Send(
      R"({"id":2,"method":"Magican.readNative",
          "params":{"version":1,"read":"structure","targetId":"T1"}})");
  ASSERT_TRUE(host_.snapshot_reply);
  EXPECT_TRUE(received_.empty());
  EXPECT_TRUE(host_.channels.empty());

  host_.registry().SetControl(1, Control::kUser);
  std::move(host_.snapshot_reply).Run(base::DictValue().Set("version", 1));
  task_environment_.RunUntilIdle();
  ASSERT_EQ(1u, received_.size());
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(received_.front()));

  received_.clear();
  host_.registry().SetControl(1, Control::kAgent);
  Send(
      R"({"id":3,"method":"Magican.readNative",
          "params":{"version":1,"read":"structure","targetId":"T1"}})");
  ASSERT_TRUE(host_.snapshot_reply);
  auto pending = Call(
      R"({"id":4,"method":"Magican.snapshotStructure","params":{"targetId":"T1"}})");
  EXPECT_EQ(kErrorNativeReadBusy, ErrorCode(pending));

  received_.clear();
  std::move(host_.snapshot_reply).Run(base::DictValue().Set("version", 1));
  task_environment_.RunUntilIdle();
  ASSERT_EQ(1u, received_.size());
  EXPECT_EQ(3, received_.front().FindInt("id"));
  EXPECT_EQ(1, received_.front().FindIntByDottedPath("result.version"));
  EXPECT_TRUE(host_.channels.empty());
}

TEST_F(MagicanAutomationSessionTest, ControlHelloOmitsNativeAssistant) {
  Hello("magician", "null");
  ASSERT_EQ(1u, received_.size());
  EXPECT_FALSE(received_[0].FindByDottedPath("result.nativeAssistant"));
}

TEST_F(MagicanAutomationSessionTest,
       NativeScrollReferenceIsScopedAndSingleUse) {
  host_.native_scroll_enabled = true;
  host_.AddTab(1, "https://fixture.example/");
  host_.AddTab(2, "https://elsewhere.example/");
  ASSERT_TRUE(host_.registry().Own("thread-1", 1));
  Hello("agent-browser", R"("thread-1")");
  ASSERT_TRUE(
      received_[0].FindListByDottedPath("result.nativeAssistant.inputs"));
  const auto foreign = Call(
      R"({"id":1,"method":"Magican.prepareNativeScroll",
          "params":{"version":1,"targetId":"T2"}})");
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(foreign));
  auto prepare = [&]() {
    return Call(R"({"id":2,"method":"Magican.prepareNativeScroll",
                   "params":{"version":1,"targetId":"T1"}})");
  };
  auto scroll = [&](const std::string& ref, int dy) {
    return Call(base::StrCat(
        {R"({"id":3,"method":"Magican.scrollNative","params":{"version":1,
             "deltaX":0,"deltaY":)",
         base::NumberToString(dy), R"(,"scrollRef":")", ref, R"("}})"}));
  };

  auto reply = prepare();
  const auto* ref = reply.FindStringByDottedPath("result.scrollRef");
  ASSERT_TRUE(ref);
  EXPECT_EQ(-32602, ErrorCode(scroll(*ref, 1201)));
  EXPECT_EQ(true, scroll(*ref, 400).FindBoolByDottedPath("result.dispatched"));
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(scroll(*ref, 400)));
  EXPECT_EQ((std::vector<std::pair<int, int>>{{0, 400}}), host_.scroll_calls);

  reply = prepare();
  ref = reply.FindStringByDottedPath("result.scrollRef");
  ASSERT_TRUE(ref);
  task_environment_.FastForwardBy(base::Seconds(10));
  EXPECT_EQ(kErrorNativeDocumentChanged, ErrorCode(scroll(*ref, 400)));

  reply = prepare();
  ref = reply.FindStringByDottedPath("result.scrollRef");
  ASSERT_TRUE(ref);
  host_.scroll_result =
      base::unexpected(AutomationHost::NativeInputError::kWheelHeld);
  EXPECT_EQ(kErrorWheelHeld, ErrorCode(scroll(*ref, 400)));

  reply = prepare();
  ref = reply.FindStringByDottedPath("result.scrollRef");
  ASSERT_TRUE(ref);
  host_.registry().SetControl(1, Control::kUser);
  EXPECT_EQ(kErrorUnderUserControl, ErrorCode(prepare()));
  EXPECT_EQ(kErrorUnderUserControl, ErrorCode(scroll(*ref, 400)));
}

TEST_F(MagicanAutomationSessionTest,
       NativeControlReferenceIsScopedAndSingleUse) {
  host_.native_controls_enabled = true;
  host_.AddTab(1, "https://fixture.example/");
  host_.AddTab(2, "https://elsewhere.example/");
  ASSERT_TRUE(host_.registry().Own("thread-1", 1));
  Hello("agent-browser", R"("thread-1")");
  const auto* inputs =
      received_[0].FindListByDottedPath("result.nativeAssistant.inputs");
  ASSERT_TRUE(inputs);
  EXPECT_EQ(
      *inputs,
      base::ListValue().Append("focus").Append("activate").Append("edit"));

  auto prepare = [&](std::string_view target_id) {
    return Call(
        base::StrCat({R"({"id":1,"method":"Magican.prepareNativeControl",
             "params":{"version":1,"selector":"#field","action":"edit","targetId":")",
                      target_id, R"("}})"}));
  };
  auto dispatch = [&](const std::string& ref, std::string_view params) {
    return Call(base::StrCat({R"({"id":2,"method":"Magican.controlNative",
             "params":{"version":1,"controlRef":")",
                              ref, R"(")", params, "}}"}));
  };

  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(prepare("T2")));
  EXPECT_EQ(-32602, ErrorCode(Call(
                        R"({"id":1,"method":"Magican.prepareNativeControl",
          "params":{"version":1,"targetId":"T1","selector":"#field[value]","action":"edit"}})")));
  auto prepared = prepare("T1");
  const auto* ref = prepared.FindStringByDottedPath("result.controlRef");
  ASSERT_TRUE(ref);
  EXPECT_EQ(-32602, ErrorCode(dispatch(*ref, "")));
  EXPECT_EQ(true, dispatch(*ref, R"(,"text":"plain")")
                      .FindBoolByDottedPath("result.dispatched"));
  EXPECT_EQ(kErrorNativeDocumentChanged,
            ErrorCode(dispatch(*ref, R"(,"text":"again")")));
  EXPECT_EQ((std::vector<std::string>{"plain"}), host_.control_edits);

  prepared = prepare("T1");
  ref = prepared.FindStringByDottedPath("result.controlRef");
  ASSERT_TRUE(ref);
  task_environment_.FastForwardBy(base::Seconds(10));
  EXPECT_EQ(kErrorNativeDocumentChanged,
            ErrorCode(dispatch(*ref, R"(,"text":"late")")));
  EXPECT_EQ(1u, host_.control_edits.size());
}

TEST_F(MagicanAutomationSessionTest,
       NativeControlReportsCompletedAndUnconfirmedDispatch) {
  using Completion = AutomationHost::NativeInputCompletion;
  host_.native_controls_enabled = true;
  host_.AddTab(1, "https://fixture.example/");
  ASSERT_TRUE(host_.registry().Own("thread-1", 1));
  Hello("agent-browser", R"("thread-1")");
  for (const auto result :
       {Completion::kDispatchedDocumentChanged, Completion::kUnconfirmed}) {
    auto prepared = Call(
        R"({"id":1,"method":"Magican.prepareNativeControl",
             "params":{"version":1,"targetId":"T1","selector":"#field","action":"focus"}})");
    const auto* ref = prepared.FindStringByDottedPath("result.controlRef");
    ASSERT_TRUE(ref);
    host_.control_result = result;
    const auto dispatch =
        Call(base::StrCat({R"({"id":2,"method":"Magican.controlNative",
             "params":{"version":1,"controlRef":")",
                           *ref, R"("}})"}));
    EXPECT_FALSE(dispatch.FindDict("error"));
    if (result == Completion::kDispatchedDocumentChanged) {
      EXPECT_EQ(true, dispatch.FindBoolByDottedPath("result.dispatched"));
      EXPECT_EQ(true, dispatch.FindBoolByDottedPath("result.documentChanged"));
    } else {
      EXPECT_EQ(true,
                dispatch.FindBoolByDottedPath("result.dispatchUnconfirmed"));
      EXPECT_FALSE(dispatch.FindByDottedPath("result.dispatched"));
    }
  }
}

TEST_F(MagicanAutomationSessionTest, NativeReadReportsReplacedDocument) {
  host_.AddTab(1, "https://fixture.example/");
  host_.registry().Own("thread-1", 1);
  host_.registry().SetControl(1, Control::kAgent);
  Hello("agent-browser", R"("thread-1")");
  received_.clear();
  Send(
      R"({"id":1,"method":"Magican.readNative",
          "params":{"version":1,"read":"structure","targetId":"T1"}})");
  ASSERT_TRUE(host_.snapshot_reply);
  std::move(host_.snapshot_reply)
      .Run(base::unexpected(AutomationHost::SnapshotError::kDocumentChanged));
  ASSERT_EQ(1u, received_.size());
  EXPECT_EQ(kErrorNativeDocumentChanged, ErrorCode(received_.front()));
}

TEST_F(MagicanAutomationSessionTest, RegisteredNativeReadRejectsUnlistedInput) {
  host_.AddTab(1, "https://fixture.example/");
  host_.registry().Own("thread-1", 1);
  host_.registry().SetControl(1, Control::kAgent);
  Hello("agent-browser", R"("thread-1")");

  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(
                R"({"id":1,"method":"Magican.readNative",
          "params":{"version":1,"read":"title","targetId":"T1"}})")));
  EXPECT_EQ(kErrorGeneric, ErrorCode(Call(
                               R"({"id":2,"method":"Magican.readNative",
          "params":{"version":1,"read":"structure","targetId":"T1",
                    "script":"document.title"}})")));
  EXPECT_EQ(kErrorGeneric, ErrorCode(Call(
                               R"({"id":3,"method":"Magican.readNative",
          "params":{"version":2,"read":"structure","targetId":"T1"}})")));
  EXPECT_EQ(kErrorGeneric, ErrorCode(Call(
                               R"({"id":4,"method":"Magican.readNative",
          "params":{"version":1,"read":"structure","targetId":{"id":"T1"}}})")));
  EXPECT_FALSE(host_.snapshot_reply);
  EXPECT_TRUE(host_.channels.empty());
}

TEST_F(MagicanAutomationSessionTest,
       SnapshotRecoversAfterDroppedAndLateReplies) {
  host_.AddTab(1, "https://fixture.example/");
  host_.registry().Own("thread-1", 1);
  host_.registry().SetControl(1, Control::kAgent);
  Hello("agent-browser", R"("thread-1")");
  received_.clear();

  Send(
      R"({"id":1,"method":"Magican.snapshotStructure","params":{"targetId":"T1"}})");
  ASSERT_TRUE(host_.snapshot_reply);
  host_.snapshot_reply.Reset();
  EXPECT_TRUE(received_.empty());
  task_environment_.RunUntilIdle();
  ASSERT_EQ(1u, received_.size());
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(received_.front()));

  received_.clear();
  Send(
      R"({"id":2,"method":"Magican.snapshotStructure","params":{"targetId":"T1"}})");
  ASSERT_TRUE(host_.snapshot_reply);
  auto late = std::move(host_.snapshot_reply);
  task_environment_.FastForwardBy(base::Seconds(2));
  ASSERT_EQ(1u, received_.size());
  EXPECT_EQ(2, received_.front().FindInt("id"));
  EXPECT_EQ(kErrorGeneric, ErrorCode(received_.front()));

  received_.clear();
  Send(
      R"({"id":3,"method":"Magican.snapshotStructure","params":{"targetId":"T1"}})");
  ASSERT_TRUE(host_.snapshot_reply);
  std::move(late).Run(base::DictValue().Set("version", 1));
  task_environment_.RunUntilIdle();
  EXPECT_TRUE(received_.empty());
  std::move(host_.snapshot_reply).Run(base::DictValue().Set("version", 1));
  task_environment_.RunUntilIdle();
  ASSERT_EQ(1u, received_.size());
  EXPECT_EQ(3, received_.front().FindInt("id"));
  EXPECT_EQ(1, received_.front().FindIntByDottedPath("result.version"));
}

// Contract §Handshake.
TEST_F(MagicanAutomationSessionTest, HelloRequiredFirst) {
  base::DictValue reply = Call(R"({"id":4,"method":"Target.getTargets"})");
  EXPECT_EQ(4, reply.FindInt("id"));
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(reply));
  EXPECT_TRUE(closed_);
  // Nothing more is answered once closing.
  received_.clear();
  Send(R"({"id":0,"method":"Magican.hello","params":{"protocol":0}})");
  EXPECT_TRUE(received_.empty());
}

TEST_F(MagicanAutomationSessionTest, GarbageBeforeHelloCloses) {
  base::DictValue reply = Call("not json");
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(reply));
  EXPECT_TRUE(closed_);
}

TEST_F(MagicanAutomationSessionTest, LiveHostRefusesEvenCurrentScopedGrant) {
  FakeHost isolated(AutomationHost::Driver::kLive);
  const std::string token = isolated.registry().GrantLane("thread-1");
  ASSERT_TRUE(isolated.registry().Own("thread-1", 17));
  AutomationSession other(
      &isolated, PeerIdentity::Unverified(),
      base::BindRepeating([](std::string) { return true; }),
      base::BindLambdaForTesting([&] { closed_ = true; }));
  other.OnClientMessage(base::StrCat(
      {R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)",
       R"("client":"agent-browser","lane":"thread-1","token":")", token,
       R"("}})"}));
  EXPECT_TRUE(closed_);
  EXPECT_FALSE(other.hello_done());
  EXPECT_EQ(0, isolated.registry().LiveConnections("thread-1"));
  EXPECT_TRUE(isolated.registry().IsOwned("thread-1", 17));
}

TEST_F(MagicanAutomationSessionTest, HelloAccepted) {
  const std::string token = host_.registry().GrantLane("thread-1");
  base::DictValue reply = Call(base::StrCat(
      {R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)",
       R"("client":"agent-browser","lane":"thread-1","token":")", token,
       R"("}})"}));
  EXPECT_EQ(0, reply.FindInt("id"));
  EXPECT_EQ(0, reply.FindIntByDottedPath("result.protocol"));
  EXPECT_EQ("Magican/1.0", *reply.FindStringByDottedPath("result.browser"));
  EXPECT_FALSE(closed_);
  EXPECT_TRUE(session_->hello_done());
  EXPECT_EQ(1, host_.registry().LiveConnections("thread-1"));
  session_.reset();
  EXPECT_EQ(0, host_.registry().LiveConnections("thread-1"));
}

// SD1: only MagicVault may connect without a lane.
TEST_F(MagicanAutomationSessionTest, UnscopedAgentBrowserIsRefused) {
  base::DictValue reply = Call(
      R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
      R"("client":"agent-browser","lane":null}})");
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(reply));
  EXPECT_TRUE(closed_);
}

TEST_F(MagicanAutomationSessionTest, WrongProtocolOrClientIsRefused) {
  // Refused for the protocol version, not for the missing unscoped grant
  // (swap-X3-C2-p1exit-r1, Important 4): the version is checked first.
  base::DictValue version_reply =
      Call(R"({"id":0,"method":"Magican.hello","params":)"
           R"({"protocol":1,"client":"magicvault"}})");
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(version_reply));
  EXPECT_EQ("hello refused: unsupported protocol",
            *version_reply.FindStringByDottedPath("error.message"));
  EXPECT_TRUE(closed_);
  CreateSession();
  closed_ = false;
  // Refused as an unknown client, not for the missing token (the client is
  // checked first).
  base::DictValue reply = Call(R"({"id":0,"method":"Magican.hello","params":)"
                               R"({"protocol":0,"client":"curl","lane":"x"}})");
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(reply));
  EXPECT_EQ("hello refused: unknown client",
            *reply.FindStringByDottedPath("error.message"));
  EXPECT_TRUE(closed_);
}

// Lane authority B: a verified peer speaks only for its own clients.
TEST_F(MagicanAutomationSessionTest, VerifiedPeerMayClaimOnlyItsClients) {
  CreateSession(PeerIdentity::Verified("ai.magicbeans.magican.agent-browser"));
  base::DictValue reply =
      Call(R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
           R"("client":"magician","lane":"thread-1"}})");
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(reply));
  EXPECT_EQ("hello refused: client does not match the peer's code signature",
            *reply.FindStringByDottedPath("error.message"));
  EXPECT_TRUE(closed_);
  EXPECT_EQ(0, host_.registry().LiveConnections("thread-1"));

  CreateSession(PeerIdentity::Verified("ai.magicbeans.magican.agent-browser"));
  closed_ = false;
  Hello("agent-browser", R"("thread-1")");
  EXPECT_FALSE(closed_);
}

// X3 r1 C1, Opus r1 A: where the supervisor passed its control channel (the
// Linux headless browser), the control role is reachable only over it. A
// public lane-less magician hello may only become a lane observer.
TEST_F(MagicanAutomationSessionTest, ControlRoleOnlyOverTheSupervisorChannel) {
  host_.registry().SetControlOnlyOverSupervisorChannel();
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  closed_ = false;
  Hello("magician", "null");
  EXPECT_TRUE(host_.control_sessions.empty());
  for (const char* call :
       {R"({"id":1,"method":"Magican.grantLane","params":{"lane":"t-1"}})",
        R"({"id":1,"method":"Magican.listTabs"})",
        R"({"id":1,"method":"Target.getTargets"})"}) {
    EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(Call(call))) << call;
  }
  EXPECT_FALSE(host_.registry().IsGranted("t-1"));
  received_.clear();
  session_->SendControlEvent("Magican.saveSelectionToNotes", base::DictValue());
  EXPECT_TRUE(received_.empty());

  CreateSession(PeerIdentity::SupervisorChannel());
  closed_ = false;
  Hello("magician", "null");
  EXPECT_FALSE(closed_);
  EXPECT_EQ(1u, host_.control_sessions.size());
  base::DictValue reply = Call(
      R"({"id":1,"method":"Magican.grantLane","params":{"lane":"thread-1"}})");
  EXPECT_TRUE(reply.FindStringByDottedPath("result.token")) << reply;
}

// The observer Magician opens on browser.sock still works: it needs the
// lane's token, which only the channel mints.
TEST_F(MagicanAutomationSessionTest, PublicObserverNeedsTheLaneToken) {
  host_.registry().SetControlOnlyOverSupervisorChannel();
  const std::string token = host_.registry().GrantLane("thread-1");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  closed_ = false;
  Hello("magician", "null");
  EXPECT_EQ(kErrorHelloRequired,
            ErrorCode(Call(R"({"id":1,"method":"Magican.observeLane",)"
                           R"("params":{"lane":"thread-1","token":"x"}})")));
  EXPECT_TRUE(closed_);

  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  closed_ = false;
  Hello("magician", "null");
  EXPECT_TRUE(Call(base::StrCat(
                       {R"({"id":1,"method":"Magican.observeLane","params":)",
                        R"({"lane":"thread-1","token":")", token, R"("}})"}))
                  .FindDict("result"));
  EXPECT_FALSE(closed_);
  EXPECT_TRUE(host_.control_sessions.empty());
}

// The supervisor channel speaks only as the lane-less control client.
TEST_F(MagicanAutomationSessionTest, SupervisorChannelIsControlOnly) {
  for (const char* params :
       {R"({"protocol":0,"client":"agent-browser","lane":"thread-1"})",
        R"({"protocol":0,"client":"magicvault","lane":null})",
        R"({"protocol":0,"client":"magician","lane":"thread-1"})"}) {
    CreateSession(PeerIdentity::SupervisorChannel());
    closed_ = false;
    base::DictValue reply = Call(base::StrCat(
        {R"({"id":0,"method":"Magican.hello","params":)", params, "}"}));
    EXPECT_EQ(kErrorHelloRequired, ErrorCode(reply)) << params;
    EXPECT_TRUE(closed_) << params;
  }
}

// Token-bound hellos stay on the public socket: lanes keep their own
// tokens, and the browser's private Edge control endpoint is unaffected.
TEST_F(MagicanAutomationSessionTest, SupervisorChannelLeavesOtherHellosAlone) {
  host_.registry().SetControlOnlyOverSupervisorChannel();
  CreateSession(PeerIdentity::Verified("ai.magicbeans.magican.agent-browser"));
  closed_ = false;
  Hello("agent-browser", R"("thread-1")");
  EXPECT_FALSE(closed_);

  // MagicVault speaks only with a fill token for a lane (P5-5 retired the
  // lane-less hello).
  const std::string fill_token = host_.registry().GrantFill(
      "thread-1", std::nullopt, base::TimeTicks::Now());
  ASSERT_FALSE(fill_token.empty());
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  closed_ = false;
  HelloToken("magicvault", "thread-1", fill_token);
  EXPECT_FALSE(closed_);

  CreateSession(PeerIdentity::Internal(InternalRole::kEdgeControl));
  closed_ = false;
  Hello("magician", "null");
  EXPECT_FALSE(closed_);
}

TEST_F(MagicanAutomationSessionTest, MagicianDaemonMayAlsoSpeakForMagicVault) {
  // The signature admits the client; the hello is then refused because
  // unscoped access is retired (P5-5), not for the signature.
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  base::DictValue vault = Call(R"({"id":0,"method":"Magican.hello","params":)"
                               R"({"protocol":0,"client":"magicvault",)"
                               R"("lane":null}})");
  EXPECT_EQ("hello refused: unscoped access needs a grant from Magician",
            *vault.FindStringByDottedPath("error.message"));
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", R"("thread-1")");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  // Refused on the signature, with a valid token: not for the token.
  base::DictValue reply = Call(base::StrCat(
      {R"({"id":0,"method":"Magican.hello","params":)",
       R"({"protocol":0,"client":"agent-browser","lane":"thread-1",)",
       R"("token":")", host_.registry().GrantLane("thread-1"), R"("}})"}));
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(reply));
  EXPECT_EQ("hello refused: client does not match the peer's code signature",
            *reply.FindStringByDottedPath("error.message"));
}

// Lane authority C (contract v1 draft).
TEST_F(MagicanAutomationSessionTest, GrantedLaneNeedsItsTokenInHello) {
  const std::string token = host_.registry().GrantLane("thread-1");
  base::DictValue reply =
      Call(R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
           R"("client":"agent-browser","lane":"thread-1"}})");
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(reply));
  EXPECT_TRUE(closed_);
  EXPECT_EQ(0, host_.registry().LiveConnections("thread-1"));

  CreateSession();
  closed_ = false;
  reply = Call(R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
               R"("client":"agent-browser","lane":"thread-1","token":")" +
               token + R"("}})");
  EXPECT_TRUE(reply.FindDict("result")) << reply;
  EXPECT_FALSE(closed_);
}

TEST_F(MagicanAutomationSessionTest, TokenMustBeAString) {
  host_.registry().GrantLane("thread-1");
  base::DictValue reply = Call(R"({"id":0,"method":"Magican.hello","params":)"
                               R"({"protocol":0,"client":"agent-browser",)"
                               R"("lane":"thread-1","token":7}})");
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(reply));
  EXPECT_EQ("hello refused: token must be a string",
            *reply.FindStringByDottedPath("error.message"));
  EXPECT_TRUE(closed_);
}

TEST_F(MagicanAutomationSessionTest, RevokingALaneCutsOffItsConnections) {
  const std::string token = host_.registry().GrantLane("thread-1");
  Call(R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
       R"("client":"agent-browser","lane":"thread-1","token":")" +
       token + R"("}})");
  host_.AddTab(1, "https://example.com/");
  host_.registry().Own("thread-1", 1);
  AttachTo("T1");

  host_.registry().RevokeLane("thread-1");
  // Events stop at once and the connection asks to close.
  received_.clear();
  ChannelRecord* record = host_.channels.back().get();
  record->client->OnTabMessage(record->channel,
                               R"({"method":"Page.loadEventFired",)"
                               R"("params":{"timestamp":1}})");
  EXPECT_TRUE(received_.empty());
  EXPECT_TRUE(closed_);
}

TEST_F(MagicanAutomationSessionTest, RevokedLaneRefusesTheNextCommand) {
  const std::string token = host_.registry().GrantLane("thread-1");
  Call(R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
       R"("client":"agent-browser","lane":"thread-1","token":")" +
       token + R"("}})");
  host_.registry().RevokeLane("thread-1");
  base::DictValue reply = Call(R"({"id":3,"method":"Target.getTargets"})");
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(reply));
  EXPECT_TRUE(closed_);
}

// The token flip (P1 exit G2; C1, 2 Dec 00:10): a scoped hello without a
// token is refused, for a lane Magician never granted as for a granted one.
TEST_F(MagicanAutomationSessionTest, AScopedHelloNeedsAToken) {
  EXPECT_EQ(kErrorHelloRequired,
            ErrorCode(Call(R"({"id":0,"method":"Magican.hello","params":)"
                           R"({"protocol":0,"client":"agent-browser",)"
                           R"("lane":"thread-1"}})")));
  EXPECT_TRUE(closed_);
  EXPECT_FALSE(host_.registry().IsGranted("thread-1"));
}

TEST_F(MagicanAutomationSessionTest, MagicianControlConnectionGrantsLanes) {
  Hello("magician", "null");
  base::DictValue reply = Call(
      R"({"id":1,"method":"Magican.grantLane","params":{"lane":"thread-1"}})");
  const std::string* token = reply.FindStringByDottedPath("result.token");
  ASSERT_TRUE(token) << reply;
  const std::string token_copy = *token;
  EXPECT_EQ(LaneAdmission::kTokenValid,
            host_.registry().AdmitLane("thread-1", &token_copy));

  reply = Call(
      R"({"id":2,"method":"Magican.revokeLane","params":{"lane":"thread-1"}})");
  EXPECT_EQ(true, reply.FindBoolByDottedPath("result.revoked"));
  EXPECT_EQ(LaneAdmission::kRefused,
            host_.registry().AdmitLane("thread-1", &token_copy));
}

TEST_F(MagicanAutomationSessionTest, ControlConnectionSeesNoTabs) {
  host_.AddTab(1, "https://example.com/");
  Hello("magician", "null");
  for (const char* method :
       {"Target.getTargets", "Target.attachToTarget", "Target.createTarget",
        "Target.closeTarget", "Target.setDiscoverTargets"}) {
    base::DictValue reply =
        Call(base::StrCat({R"({"id":5,"method":")", method,
                           R"(","params":{"targetId":"T1"}})"}));
    EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(reply)) << method;
  }
  EXPECT_TRUE(host_.channels.empty());
}

TEST_F(MagicanAutomationSessionTest, OriginalLessonGrantRequiresExactOneUse) {
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  constexpr char kMethod[] =
      R"({"id":1,"method":"Magican.runOriginalLessonStep",)";
  int runs = 0;
  const std::string grant = session_->MintOriginalLessonGrant(
      base::DictValue().Set("stageId", "stage"),
      base::BindOnce(
          [](int* runs, std::optional<OriginalLessonExecution> execution,
             base::OnceCallback<void(bool)> performed) {
            EXPECT_FALSE(execution);
            ++*runs;
            std::move(performed).Run(true);
          },
          &runs));
  ASSERT_FALSE(grant.empty());
  const auto run = [&](std::string_view stage) {
    return Call(base::StrCat({kMethod, R"("params":{"stageId":")", stage,
                              R"(","documentGrant":")", grant, R"("}})"}))
        .FindBoolByDottedPath("result.performed");
  };
  EXPECT_EQ(false, run("different-stage"));
  EXPECT_EQ(0, runs);
  EXPECT_EQ(true, run("stage"));
  EXPECT_EQ(false, run("stage"));
  EXPECT_EQ(1, runs);
}

TEST_F(MagicanAutomationSessionTest, OriginalLessonGrantPinsExecutionIdentity) {
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  auto identity =
      base::DictValue().Set("executionId", "run").Set("lane", "lane");
  auto expected = base::DictValue()
                      .Set("stageId", "stage")
                      .Set("lessonExecution", identity.Clone());
  int runs = 0;
  const auto grant = session_->MintOriginalLessonGrant(
      std::move(expected),
      base::BindOnce(
          [](int* runs, std::optional<OriginalLessonExecution> execution,
             base::OnceCallback<void(bool)> performed) {
            ++*runs;
            ASSERT_TRUE(execution);
            EXPECT_EQ("run", execution->execution_id);
            EXPECT_EQ("lane", execution->lane);
            std::move(performed).Run(true);
          },
          &runs));
  ASSERT_FALSE(grant.empty());
  auto request =
      base::DictValue().Set("stageId", "stage").Set("documentGrant", grant);
  const auto run = [&](const base::DictValue& params) {
    const auto json =
        base::WriteJson(base::DictValue()
                            .Set("id", 1)
                            .Set("method", "Magican.runOriginalLessonStep")
                            .Set("params", params.Clone()));
    return Call(json.value()).FindBoolByDottedPath("result.performed");
  };
  EXPECT_EQ(false, run(request));
  request.Set("lessonExecution", identity.Clone().Set("lane", "different"));
  EXPECT_EQ(false, run(request));
  EXPECT_EQ(0, runs);
  request.Set("lessonExecution", std::move(identity));
  EXPECT_EQ(true, run(request));
  EXPECT_EQ(false, run(request));
  EXPECT_EQ(1, runs);
}

// P1-menus: contextual assist on the control connection.
TEST_F(MagicanAutomationSessionTest, ContextualAssistNeedsAHostThatOffersIt) {
  Hello("magician", "null");
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":1,"method":"Magican.probeContextualAssist"})")));
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(
                R"({"id":2,"method":"Magican.captureContextualAssistTab"})")));
}

TEST_F(MagicanAutomationSessionTest, ContextualAssistOnTheControlConnection) {
  host_.assist_available = true;
  Hello("magician", "null");
  base::DictValue reply =
      Call(R"({"id":1,"method":"Magican.probeContextualAssist"})");
  EXPECT_EQ(false, reply.FindBoolByDottedPath("result.eligible")) << reply;
  reply = Call(
      R"({"id":2,"method":"Magican.captureContextualAssistTab",)"
      R"("params":{"tabId":7,"documentId":"doc","documentOrigin":"https://page.test","browser":"instance"}})");
  EXPECT_EQ(false, reply.FindBoolByDottedPath("result.captured")) << reply;
  reply = Call(
      R"({"id":3,"method":"Magican.captureContextualAssistTab",)"
      R"("params":{"tabId":null}})");
  EXPECT_TRUE(reply.FindDict("result")) << reply;
  ASSERT_EQ(2u, host_.capture_targets.size());
  ASSERT_TRUE(host_.capture_targets[0]);
  EXPECT_EQ(7, host_.capture_targets[0]->tab_id);
  EXPECT_EQ("doc", host_.capture_targets[0]->document_id);
  EXPECT_EQ("https://page.test", host_.capture_targets[0]->document_origin);
  EXPECT_EQ("instance", host_.capture_targets[0]->browser);
  EXPECT_FALSE(host_.capture_targets[1]);
  for (std::string_view invalid : {R"({"tabId":"7"})", R"({"tabId":7})",
                                   R"({"tabId":null,"browser":"instance"})"}) {
    const auto request = base::StrCat(
        {R"({"id":4,"method":"Magican.captureContextualAssistTab","params":)",
         invalid, "}"});
    EXPECT_EQ(-32602, ErrorCode(Call(request))) << invalid;
  }
  EXPECT_EQ(2u, host_.capture_targets.size());
}

// Swap r1 (Codex): a Magician connection that said hello with a lane is
// scoped, not the control connection.
TEST_F(MagicanAutomationSessionTest, ContextualAssistIsControlConnectionOnly) {
  host_.assist_available = true;
  Hello("magician", R"("thread-1")");
  for (const char* method : {"Magican.probeContextualAssist",
                             "Magican.captureContextualAssistTab"}) {
    base::DictValue reply =
        Call(base::StrCat({R"({"id":5,"method":")", method, R"("})"}));
    EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(reply)) << method;
  }
  EXPECT_TRUE(host_.capture_targets.empty());
  EXPECT_TRUE(host_.control_sessions.empty());
}

TEST_F(MagicanAutomationSessionTest, ContextualAssistIsMagicianOnly) {
  host_.assist_available = true;
  Hello("agent-browser", R"("thread-1")");
  for (const char* method : {"Magican.probeContextualAssist",
                             "Magican.captureContextualAssistTab"}) {
    base::DictValue reply =
        Call(base::StrCat({R"({"id":5,"method":")", method, R"("})"}));
    EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(reply)) << method;
  }
  EXPECT_TRUE(host_.capture_targets.empty());
}

// P1-signals: Magican.setWhatsAppRing (contract v1.1 §14).
TEST_F(MagicanAutomationSessionTest, WhatsAppRingNeedsAHostThatServesIt) {
  Hello("magician", "null");
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":1,"method":"Magican.setWhatsAppRing",)"
                           R"("params":{"phase":"approved"}})")));
  EXPECT_TRUE(host_.ring_phases.empty());
}

TEST_F(MagicanAutomationSessionTest, WhatsAppRingOnTheControlConnection) {
  host_.ring_available = true;
  Hello("magician", "null");
  base::DictValue reply =
      Call(R"({"id":1,"method":"Magican.setWhatsAppRing",)"
           R"("params":{"phase":"approved","surface":"ringing",)"
           R"("profile":null}})");
  EXPECT_TRUE(reply.FindDict("result")) << reply;
  ASSERT_EQ(1u, host_.ring_phases.size());
  EXPECT_EQ("approved", host_.ring_phases[0]);
  // No callId: the host gets an empty one, which matches no call.
  EXPECT_EQ("", host_.ring_call_ids[0]);
  // The call the view is about reaches the host; null counts as absent.
  reply = Call(R"({"id":5,"method":"Magican.setWhatsAppRing",)"
               R"("params":{"phase":"refused","callId":"c-1",)"
               R"("reason":"use_observe"}})");
  EXPECT_TRUE(reply.FindDict("result")) << reply;
  reply = Call(R"({"id":6,"method":"Magican.setWhatsAppRing",)"
               R"("params":{"phase":"idle","callId":null}})");
  EXPECT_TRUE(reply.FindDict("result")) << reply;
  ASSERT_EQ(3u, host_.ring_call_ids.size());
  EXPECT_EQ("refused", host_.ring_phases[1]);
  EXPECT_EQ("c-1", host_.ring_call_ids[1]);
  // A refusal's reason reaches the host; absent is empty.
  EXPECT_EQ("use_observe", host_.ring_reasons[1]);
  EXPECT_EQ("", host_.ring_reasons[0]);
  EXPECT_EQ("", host_.ring_call_ids[2]);
  // -32602: no phase, or a callId, surface or profile that is not a string.
  EXPECT_EQ(-32602,
            ErrorCode(Call(R"({"id":2,"method":"Magican.setWhatsAppRing",)"
                           R"("params":{}})")));
  EXPECT_EQ(-32602,
            ErrorCode(Call(R"({"id":3,"method":"Magican.setWhatsAppRing",)"
                           R"("params":{"phase":"idle","surface":3}})")));
  EXPECT_EQ(-32602,
            ErrorCode(Call(R"({"id":4,"method":"Magican.setWhatsAppRing",)"
                           R"("params":{"phase":"idle","profile":true}})")));
  EXPECT_EQ(-32602,
            ErrorCode(Call(R"({"id":7,"method":"Magican.setWhatsAppRing",)"
                           R"("params":{"phase":"approved","callId":7}})")));
  EXPECT_EQ(-32602,
            ErrorCode(Call(R"({"id":8,"method":"Magican.setWhatsAppRing",)"
                           R"("params":{"phase":"refused","callId":"c-1",)"
                           R"("reason":1}})")));
  EXPECT_EQ(3u, host_.ring_phases.size());
}

// Profile sync: the local hub's endpoint, on the signed control connection
// only.
TEST_F(MagicanAutomationSessionTest,
       TapeBranchRequiresExactSourceAndSuccessor) {
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  host_.AddTab(42, "https://example.com/");
  auto source = base::DictValue()
                    .Set("windowId", 81)
                    .Set("tabId", 42)
                    .Set("requestId", "f81d4fae-7dec-4c37-a765-fca10396ad19")
                    .Set("sourceExecutionId", "older-run")
                    .Set("observationId", "frame")
                    .Set("principal", "owner")
                    .Set("workspace", "work");
  bool live = true;
  const auto mint = [&] {
    return session_->MintTapeBranchGrant(
        source.Clone(),
        base::BindRepeating([](const bool* live) { return *live; }, &live));
  };
  const auto query = [&](std::string_view method, base::DictValue params) {
    return Call(base::WriteJson(base::DictValue()
                                    .Set("id", 3)
                                    .Set("method", method)
                                    .Set("params", std::move(params)))
                    .value());
  };
  auto retired = source.Clone().Set("ticket", mint());
  live = false;
  EXPECT_EQ(false, query("Magican.checkTapeBranch", retired.Clone())
                       .FindBoolByDottedPath("result.admitted"));
  live = true;
  EXPECT_EQ(false, query("Magican.checkTapeBranch", std::move(retired))
                       .FindBoolByDottedPath("result.admitted"));

  auto approved = source.Clone().Set("ticket", mint());
  EXPECT_EQ(false, query("Magican.checkTapeBranch",
                         approved.Clone().Set("workspace", "another"))
                       .FindBoolByDottedPath("result.admitted"));
  EXPECT_EQ(true, query("Magican.checkTapeBranch", approved.Clone())
                      .FindBoolByDottedPath("result.admitted"));
  ASSERT_TRUE(
      Call(
          R"({"id":2,"method":"Magican.grantLane","params":{"lane":"new-lane","workActionExecutionId":"new-run"}})")
          .FindStringByDottedPath("result.token"));
  auto bind = approved.Clone().Set("lane", "new-lane");
  EXPECT_EQ(
      kErrorInvalidParams,
      ErrorCode(query("Magican.bindTapeBranch",
                      bind.Clone().Set("successorExecutionId", "other-run"))));
  bind.Set("successorExecutionId", "new-run");
  EXPECT_TRUE(query("Magican.bindTapeBranch", bind.Clone())
                  .FindStringByDottedPath("result.targetId"));
  EXPECT_EQ(false, query("Magican.bindTapeBranch", std::move(bind))
                       .FindBoolByDottedPath("result.admitted"));
}

TEST_F(MagicanAutomationSessionTest, TapeBranchRefusesUnverifiedControl) {
  Hello("magician", "null");
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":1,"method":"Magican.checkTapeBranch"})")));
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":2,"method":"Magican.bindTapeBranch"})")));
}

TEST_F(MagicanAutomationSessionTest, SyncEndpointNeedsAVerifiedControlPeer) {
  host_.sync_available = true;
  // The fixture's peer is unverified: refused, whatever the params.
  Hello("magician", "null");
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":1,"method":"Magican.setSyncEndpoint",)"
                           R"("params":{"origin":null,"token":null}})")));
  EXPECT_TRUE(host_.sync_endpoints.empty());
}

TEST_F(MagicanAutomationSessionTest, SyncEndpointOnTheSignedControlConnection) {
  host_.sync_available = true;
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  base::DictValue reply =
      Call(R"({"id":1,"method":"Magican.setSyncEndpoint",)"
           R"("params":{"origin":"http://127.0.0.1:3002","token":"t"}})");
  EXPECT_TRUE(reply.FindDict("result")) << reply;
  reply = Call(R"({"id":2,"method":"Magican.setSyncEndpoint",)"
               R"("params":{"origin":null,"token":null}})");
  EXPECT_TRUE(reply.FindDict("result")) << reply;
  ASSERT_EQ(2u, host_.sync_endpoints.size());
  EXPECT_EQ("http://127.0.0.1:3002", host_.sync_endpoints[0].first);
  EXPECT_EQ("t", host_.sync_endpoints[0].second);
  EXPECT_EQ("", host_.sync_endpoints[1].first);
  // -32602: one null, a missing field, a non-string, or empty strings.
  for (const char* params :
       {R"({"origin":null,"token":"t"})", R"({"origin":"http://x"})",
        R"({"origin":3,"token":"t"})", R"({"origin":"","token":""})"}) {
    EXPECT_EQ(-32602,
              ErrorCode(Call(base::StrCat(
                  {R"({"id":3,"method":"Magican.setSyncEndpoint","params":)",
                   params, "}"}))))
        << params;
  }
  EXPECT_EQ(2u, host_.sync_endpoints.size());
  // A host that refuses the endpoint: -32602 too.
  host_.sync_available = false;
  EXPECT_EQ(-32602,
            ErrorCode(Call(R"({"id":4,"method":"Magican.setSyncEndpoint",)"
                           R"("params":{"origin":null,"token":null}})")));
}

TEST_F(MagicanAutomationSessionTest, SyncEndpointIsControlConnectionOnly) {
  host_.sync_available = true;
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", R"("thread-1")");
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":1,"method":"Magican.setSyncEndpoint",)"
                           R"("params":{"origin":null,"token":null}})")));
  EXPECT_TRUE(host_.sync_endpoints.empty());
}

TEST_F(MagicanAutomationSessionTest, WhatsAppRingIsControlConnectionOnly) {
  host_.ring_available = true;
  Hello("magician", R"("thread-1")");
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":1,"method":"Magican.setWhatsAppRing",)"
                           R"("params":{"phase":"approved"}})")));
  CreateSession();
  Hello("agent-browser", R"("thread-1")");
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":1,"method":"Magican.setWhatsAppRing",)"
                           R"("params":{"phase":"approved"}})")));
  EXPECT_TRUE(host_.ring_phases.empty());
}

TEST_F(MagicanAutomationSessionTest, ControlEventsGoToControlConnections) {
  Hello("magician", "null");
  ASSERT_EQ(1u, host_.control_sessions.size());
  received_.clear();
  base::DictValue params;
  params.Set("text", "keep this");
  host_.control_sessions[0]->SendControlEvent("Magican.saveSelectionToNotes",
                                              params);
  ASSERT_EQ(1u, received_.size());
  EXPECT_EQ("Magican.saveSelectionToNotes",
            *received_[0].FindString("method"));
  EXPECT_EQ("keep this", *received_[0].FindStringByDottedPath("params.text"));
  EXPECT_FALSE(received_[0].Find("id"));
  session_.reset();
  EXPECT_TRUE(host_.control_sessions.empty());
}

TEST_F(MagicanAutomationSessionTest,
       SelectionSaveReceiptMatchesAnOptedInCaptureOnceOnTheSameConnection) {
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  constexpr char kCaptureId[] = "6f4f930e-3fd1-451b-b2eb-1f39545d8150";
  constexpr char kReceipt[] =
      R"({"method":"Magican.selectionSavedToNotes",)"
      R"("params":{"capture_id":"6f4f930e-3fd1-451b-b2eb-1f39545d8150"}})";
  session_->OnClientMessage(kReceipt);
  EXPECT_TRUE(host_.confirmed_selection_saves.empty());

  const auto params =
      base::DictValue().Set("capture_id", kCaptureId).Set("receipt_requested", true);
  ASSERT_TRUE(session_->SendControlEvent("Magican.saveSelectionToNotes", params));
  session_->OnClientMessage(kReceipt);
  session_->OnClientMessage(kReceipt);
  EXPECT_EQ(host_.confirmed_selection_saves, std::vector<std::string>{kCaptureId});

  ASSERT_TRUE(session_->SendControlEvent("Magican.saveSelectionToNotes", params));
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  session_->OnClientMessage(kReceipt);
  EXPECT_EQ(host_.confirmed_selection_saves, std::vector<std::string>{kCaptureId});
}

// Codex fix round 1, I-1: a control client that closed its write side is
// no longer a recipient, even while its replies drain.
TEST_F(MagicanAutomationSessionTest, AControlClientAtEofLeavesAtOnce) {
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_EQ(1u, host_.control_sessions.size());
  session_->OnClientReadEnded();
  EXPECT_TRUE(host_.control_sessions.empty());
  received_.clear();
  EXPECT_FALSE(session_->SendControlEvent("Magican.saveSelectionToNotes",
                                          base::DictValue()));
  EXPECT_TRUE(received_.empty());
  // A message read before the EOF still gets its reply.
  EXPECT_TRUE(
      Call(R"({"id":9,"method":"Browser.getVersion"})").FindDict("result"));
  session_.reset();
  EXPECT_TRUE(host_.control_sessions.empty());
}

// Swap r1 (Codex) I2: a probe still pending when the connection becomes an
// observer is settled first; its late reply is dropped.
TEST_F(MagicanAutomationSessionTest, PendingAssistIsSettledBeforeObserving) {
  host_.assist_available = true;
  host_.defer_assist_replies = true;
  const std::string token = host_.registry().GrantLane("thread-1");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  received_.clear();
  Send(R"({"id":4,"method":"Magican.probeContextualAssist"})");
  EXPECT_TRUE(received_.empty());
  ASSERT_EQ(1u, host_.deferred_replies.size());

  Send(base::StrCat({R"({"id":5,"method":"Magican.observeLane","params":)",
                     R"({"lane":"thread-1","token":")", token, R"("}})"}));
  ASSERT_EQ(2u, received_.size());
  EXPECT_EQ(4, received_[0].FindInt("id"));
  EXPECT_EQ(kErrorGeneric, ErrorCode(received_[0]));
  EXPECT_EQ(5, received_[1].FindInt("id"));
  EXPECT_TRUE(received_[1].FindDict("result"));

  base::DictValue late;
  late.Set("ok", true);
  std::move(host_.deferred_replies[0]).Run(std::move(late));
  EXPECT_EQ(2u, received_.size());
}

// Swap r1 (Codex) I1: a closing control connection leaves the list at once,
// so the host never counts it as open.
TEST_F(MagicanAutomationSessionTest, AClosingControlConnectionLeavesAtOnce) {
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_EQ(1u, host_.control_sessions.size());
  // A refused observeLane closes the connection; the session lives on until
  // the socket drains.
  EXPECT_EQ(kErrorHelloRequired,
            ErrorCode(Call(R"({"id":1,"method":"Magican.observeLane",)"
                           R"("params":{"lane":"thread-1","token":"x"}})")));
  EXPECT_TRUE(closed_);
  EXPECT_TRUE(host_.control_sessions.empty());
  received_.clear();
  EXPECT_FALSE(session_->SendControlEvent("Magican.saveSelectionToNotes",
                                          base::DictValue()));
  EXPECT_TRUE(received_.empty());
  session_.reset();
  EXPECT_TRUE(host_.control_sessions.empty());
}

// swap-codex-P1signals-r2 #5 and swap-X3-C2-followups-r2: an event counts
// as delivered only when the transport took it. A full outbound queue says
// no, and that connection is closing, so it leaves the control list at once
// and takes nothing more.
TEST_F(MagicanAutomationSessionTest, ControlEventReportsWhetherItWasTaken) {
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_EQ(1u, host_.control_sessions.size());
  base::DictValue params;
  params.Set("executionId", "e-1");
  EXPECT_TRUE(
      session_->SendControlEvent("Magican.executionControlRequested", params));

  transport_full_ = true;
  EXPECT_FALSE(
      session_->SendControlEvent("Magican.executionControlRequested", params));
  EXPECT_TRUE(host_.control_sessions.empty());
  transport_full_ = false;
  received_.clear();
  EXPECT_FALSE(
      session_->SendControlEvent("Magican.executionControlRequested", params));
  EXPECT_TRUE(received_.empty());
  session_.reset();
  EXPECT_TRUE(host_.control_sessions.empty());
}

// Contract v1 §4.8, §11: an observer is no longer a control connection.
TEST_F(MagicanAutomationSessionTest, AnObserverLeavesTheControlSessions) {
  const std::string token = host_.registry().GrantLane("thread-1");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_EQ(1u, host_.control_sessions.size());
  ASSERT_TRUE(Call(base::StrCat(
                       {R"({"id":1,"method":"Magican.observeLane","params":)",
                        R"({"lane":"thread-1","token":")", token, R"("}})"}))
                  .FindDict("result"));
  EXPECT_TRUE(host_.control_sessions.empty());
  received_.clear();
  session_->SendControlEvent("Magican.saveSelectionToNotes", base::DictValue());
  EXPECT_TRUE(received_.empty());
  session_.reset();
  EXPECT_TRUE(host_.control_sessions.empty());
}

TEST_F(MagicanAutomationSessionTest, LaneConnectionsGetNoControlEvents) {
  Hello("agent-browser", R"("thread-1")");
  EXPECT_TRUE(host_.control_sessions.empty());
  received_.clear();
  session_->SendControlEvent("Magican.saveSelectionToNotes", base::DictValue());
  EXPECT_TRUE(received_.empty());
}

TEST_F(MagicanAutomationSessionTest, OnlyMagicianGrants) {
  Hello("agent-browser", R"("thread-1")");
  for (const char* method :
       {"Magican.grantLane", "Magican.revokeLane", "Magican.grantFill"}) {
    base::DictValue reply =
        Call(base::StrCat({R"({"id":5,"method":")", method,
                           R"(","params":{"lane":"thread-2"}})"}));
    EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(reply)) << method;
  }
  EXPECT_FALSE(host_.registry().IsGranted("thread-2"));
  EXPECT_TRUE(host_.registry().IsGranted("thread-1"));
}

// Contract v1 §4.1.
TEST_F(MagicanAutomationSessionTest, GrantLaneCarriesThePresentation) {
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(Call(R"({"id":1,"method":"Magican.grantLane","params":)"
                   R"({"lane":"thread-1","label":"  Reddit\t launch  ",)"
                   R"("surface":"own_window","focus":true}})")
                  .FindDict("result"));
  const LanePresentation& first = host_.presentations["thread-1"];
  EXPECT_EQ("Reddit launch", first.label.value_or(""));
  EXPECT_EQ(SurfaceKind::kOwnWindow, first.surface);
  EXPECT_TRUE(first.focus.value_or(false));

  // A repeat grant replaces only what it sets; unknown surfaces are auto.
  ASSERT_TRUE(Call(R"({"id":2,"method":"Magican.grantLane","params":)"
                   R"({"lane":"thread-1","surface":"elsewhere"}})")
                  .FindDict("result"));
  const LanePresentation& second = host_.presentations["thread-1"];
  EXPECT_EQ("Reddit launch", second.label.value_or(""));
  EXPECT_EQ(SurfaceKind::kAuto, second.surface);
  EXPECT_TRUE(second.focus.value_or(false));

  EXPECT_EQ(-32602, ErrorCode(Call(R"({"id":3,"method":"Magican.grantLane",)"
                                   R"("params":{"lane":"thread-1",)"
                                   R"("focus":"yes"}})")));

  // The run ends with Magician's closeLane: the next run starts from the
  // defaults.
  ASSERT_TRUE(Call(R"({"id":4,"method":"Magican.closeLane",)"
                   R"("params":{"lane":"thread-1"}})")
                  .FindDict("result"));
  EXPECT_FALSE(host_.presentations.contains("thread-1"));
}

TEST_F(MagicanAutomationSessionTest, TeachPurposeRequiresASeparateStageWindow) {
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  constexpr std::string_view lane = "stage-00112233445566778899aabbccddeeff";
  constexpr std::string_view scope =
      "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";
  auto grant = [&](std::string_view surface) {
    return Call(base::StrCat(
        {R"({"id":1,"method":"Magican.grantLane","params":{"lane":")", lane,
         R"(","surface":")", surface,
         R"(","teachStage":{"lessonId":"pkg-guide","scopeKey":")", scope,
         R"("}}})"}));
  };
  EXPECT_EQ(-32602, ErrorCode(grant("auto")));
  EXPECT_FALSE(host_.registry().IsGranted(std::string(lane)));
  ASSERT_TRUE(grant("own_window").FindDict("result"));
  const auto& purpose = host_.presentations[std::string(lane)].teach_stage;
  ASSERT_TRUE(purpose);
  EXPECT_EQ("pkg-guide", purpose->lesson_id);
  EXPECT_EQ(scope, purpose->storage_scope);
}

// Contract v1.3: the control hello advertises tab-less lanes only to a
// verified Magician peer of a browser that serves them.
TEST_F(MagicanAutomationSessionTest, ControlHelloAdvertisesTabless) {
  host_.tabless_available = true;
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  base::DictValue reply =
      Call(R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
           R"("client":"magician","lane":null}})");
  const base::DictValue* tabless = reply.FindDictByDottedPath("result.tabless");
  ASSERT_TRUE(tabless) << reply;
  EXPECT_EQ(1, tabless->FindInt("version"));
  EXPECT_EQ(4, tabless->FindInt("maxLanes"));
  EXPECT_EQ(8, tabless->FindInt("maxTargetsPerLane"));

  // The developer escape confers nothing.
  CreateSession();
  reply = Call(R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
               R"("client":"magician","lane":null}})");
  EXPECT_FALSE(reply.FindDictByDottedPath("result.tabless")) << reply;
}

// Compose (P5-headless with contract v1.3): under the supervisor's channel
// the channel is the control connection and learns the capability; a public
// lane-less magician hello is only an observer and does not.
TEST_F(MagicanAutomationSessionTest,
       TablessCapabilityOnlyOnTheSupervisorChannel) {
  host_.tabless_available = true;
  host_.registry().SetControlOnlyOverSupervisorChannel();
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  base::DictValue reply =
      Call(R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
           R"("client":"magician","lane":null}})");
  ASSERT_TRUE(reply.FindDict("result")) << reply;
  EXPECT_FALSE(reply.FindDictByDottedPath("result.tabless")) << reply;

  CreateSession(PeerIdentity::SupervisorChannel());
  reply = Call(R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
               R"("client":"magician","lane":null}})");
  EXPECT_TRUE(reply.FindDictByDottedPath("result.tabless")) << reply;
}

TEST_F(MagicanAutomationSessionTest, ControlHelloOmitsTablessWhenUnserved) {
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  base::DictValue reply =
      Call(R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
           R"("client":"magician","lane":null}})");
  EXPECT_FALSE(reply.FindDictByDottedPath("result.tabless")) << reply;
}

TEST_F(MagicanAutomationSessionTest, TablessGrantNeedsAVerifiedPeer) {
  host_.tabless_available = true;
  Hello("magician", "null");
  EXPECT_EQ(-32602, ErrorCode(Call(R"({"id":1,"method":"Magican.grantLane",)"
                                   R"("params":{"lane":"t1",)"
                                   R"("surface":"tabless"}})")));
  // Refused before the mint: the lane holds no grant.
  EXPECT_FALSE(host_.registry().IsGranted("t1"));
  EXPECT_FALSE(host_.IsTablessLane("t1"));
}

TEST_F(MagicanAutomationSessionTest, TablessGrantReservesThenMints) {
  host_.tabless_available = true;
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(Call(R"({"id":1,"method":"Magican.grantLane","params":)"
                   R"({"lane":"t1","surface":"tabless"}})")
                  .FindDict("result"));
  EXPECT_TRUE(host_.IsTablessLane("t1"));
  EXPECT_TRUE(host_.registry().IsGranted("t1"));
  // The visible surface stays at its default for a later promotion.
  EXPECT_FALSE(host_.presentations["t1"].surface.has_value());

  // A repeat grant without a surface keeps the tab-less run.
  ASSERT_TRUE(Call(R"({"id":2,"method":"Magican.grantLane","params":)"
                   R"({"lane":"t1","label":"Read"}})")
                  .FindDict("result"));
  // A visible surface cannot replace it during the run.
  EXPECT_EQ(-32602, ErrorCode(Call(R"({"id":3,"method":"Magican.grantLane",)"
                                   R"("params":{"lane":"t1",)"
                                   R"("surface":"own_window"}})")));
}

// A visible grant after the tab-less run ended starts a visible run.
TEST_F(MagicanAutomationSessionTest, VisibleGrantAfterATablessRunEndsIt) {
  host_.tabless_available = true;
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(Call(R"({"id":1,"method":"Magican.grantLane","params":)"
                   R"({"lane":"t1","surface":"tabless"}})")
                  .FindDict("result"));
  ASSERT_TRUE(Call(R"({"id":2,"method":"Magican.closeLane",)"
                   R"("params":{"lane":"t1"}})")
                  .FindDict("result"));
  ASSERT_TRUE(Call(R"({"id":3,"method":"Magican.grantLane","params":)"
                   R"({"lane":"t1","surface":"in_window"}})")
                  .FindDict("result"));
  EXPECT_EQ(std::vector<std::string>({"t1"}), host_.ended_tabless_lanes);
  EXPECT_FALSE(host_.IsTablessLane("t1"));
  EXPECT_EQ(SurfaceKind::kInWindow, host_.presentations["t1"].surface);
}

TEST_F(MagicanAutomationSessionTest, TablessGrantAtCapacityIs32009) {
  host_.tabless_available = true;
  host_.tabless_no_capacity = true;
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  base::DictValue reply = Call(R"({"id":1,"method":"Magican.grantLane",)"
                               R"("params":{"lane":"t1",)"
                               R"("surface":"tabless"}})");
  EXPECT_EQ(-32009, ErrorCode(reply));
  EXPECT_FALSE(host_.registry().IsGranted("t1"));
}

TEST_F(MagicanAutomationSessionTest, TablessGrantRefusedForALaneWithTabs) {
  host_.tabless_available = true;
  host_.registry().GrantLane("t1");
  host_.registry().Own("t1", 7);
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  EXPECT_EQ(-32602, ErrorCode(Call(R"({"id":1,"method":"Magican.grantLane",)"
                                   R"("params":{"lane":"t1",)"
                                   R"("surface":"tabless"}})")));
  EXPECT_FALSE(host_.IsTablessLane("t1"));
}

TEST_F(MagicanAutomationSessionTest, TablessLaneCreatesOffscreenTargets) {
  host_.tabless_lanes.insert("t1");
  Hello("agent-browser", R"("t1")");
  base::DictValue reply =
      Call(R"({"id":1,"method":"Target.createTarget","params":)"
           R"({"url":"https://example.com/","width":100,"height":5000}})");
  ASSERT_TRUE(reply.FindDict("result")) << reply;
  EXPECT_EQ("T-1", *reply.FindStringByDottedPath("result.targetId"));
  ASSERT_EQ(1u, host_.tabless_sizes.size());
  EXPECT_EQ(gfx::Size(320, 2160), host_.tabless_sizes[0]);
  EXPECT_TRUE(host_.registry().IsOwned("t1", -1));

  host_.tabless_target_cap_reached = true;
  EXPECT_EQ(-32009,
            ErrorCode(Call(R"({"id":2,"method":"Target.createTarget",)"
                           R"("params":{"url":"https://example.com/"}})")));
}

TEST_F(MagicanAutomationSessionTest, TablessLaneCannotBindATab) {
  host_.tabless_lanes.insert("t1");
  host_.registry().GrantLane("t1");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  EXPECT_EQ(-32602, ErrorCode(Call(R"({"id":1,"method":"Magican.bindTab",)"
                                   R"("params":{"lane":"t1","tabId":3}})")));
}

TEST_F(MagicanAutomationSessionTest, LiveRevisionRequiresCurrentSingleTabGrant) {
  host_.AddTab(1, "https://fixture.example/");
  host_.AddTab(2, "https://second.example/");
  host_.registry().Own("t1", 1);
  host_.registry().SetControl(1, Control::kAgent);
  const auto token = host_.registry().GrantLane("t1");
  auto request = [](const std::string& credential) {
    return base::StrCat(
        {R"({"id":1,"method":"Magican.liveRevision","params":)",
         R"({"lane":"t1","token":")", credential, R"("}})"});
  };
  Hello("agent-browser", R"("t1")");
  EXPECT_EQ(-32601, ErrorCode(Call(request(token))));
  CreateSession();
  Hello("magician", "null");
  EXPECT_EQ(-32601, ErrorCode(Call(request(token))));
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  EXPECT_EQ(-32602, ErrorCode(Call(request(std::string(64, 'z')))));
  host_.private_tab = 1;
  EXPECT_FALSE(Call(request(token)).FindStringByDottedPath("result.revision"));
  host_.private_tab = 0;
  host_.registry().SetControl(1, Control::kUser);
  EXPECT_FALSE(Call(request(token)).FindStringByDottedPath("result.revision"));
  EXPECT_EQ(0, host_.revision_reads);
  host_.registry().SetControl(1, Control::kAgent);
  auto answer = Call(request(token));
  ASSERT_TRUE(answer.FindDict("result"));
  EXPECT_EQ(1u, answer.FindDict("result")->size());
  EXPECT_TRUE(answer.FindStringByDottedPath("result.revision"));
  host_.registry().Own("t1", 2);
  EXPECT_FALSE(Call(request(token)).FindStringByDottedPath("result.revision"));
  auto targeted = [&](const std::string& id) {
    return Call(base::StrCat(
        {R"({"id":2,"method":"Magican.liveRevision","params":)",
         R"({"lane":"t1","token":")", token, R"(","targetId":")", id, R"("}})"}));
  };
  EXPECT_EQ(true, targeted("").FindBoolByDottedPath("result.needsTarget"));
  EXPECT_TRUE(targeted("T1").FindStringByDottedPath("result.revision"));
  host_.AddTab(3, "https://foreign.example/");
  host_.registry().Own("other", 3);
  EXPECT_FALSE(targeted("T3").FindStringByDottedPath("result.revision"));
  host_.private_tab = 2;
  EXPECT_FALSE(targeted("T2").FindStringByDottedPath("result.revision"));
  host_.registry().RevokeLane("t1");
  EXPECT_EQ(-32602, ErrorCode(Call(request(token))));
  EXPECT_EQ(2, host_.revision_reads);
}

TEST_F(MagicanAutomationSessionTest, LiveGuardBindsTheObservedRevision) {
  host_.AddTab(1, "https://fixture.example/");
  host_.registry().Own("t1", 1);
  host_.registry().SetControl(1, Control::kAgent);
  const auto token = host_.registry().GrantLane("t1");
  const std::string guard(32, 'b');
  auto arm = [&](char revision) {
    return Call(base::StrCat({
        R"({"id":1,"method":"Magican.liveRevision","params":)",
        R"({"lane":"t1","token":")", token, R"(","targetId":"T1","arm":")",
        guard, R"(","expected":")", std::string(32, revision), R"("}})"}));
  };
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  EXPECT_EQ(false, arm('C').FindBoolByDottedPath("result.armed"));
  EXPECT_EQ(true, arm('A').FindBoolByDottedPath("result.armed"));
  EXPECT_EQ(false, arm('A').FindBoolByDottedPath("result.armed"));
  auto finish = Call(base::StrCat({
      R"({"id":2,"method":"Magican.liveRevision","params":)",
      R"({"lane":"t1","token":")", token, R"(","finish":")", guard, R"("}})"}));
  EXPECT_EQ(true, finish.FindBoolByDottedPath("result.released"));
}

TEST_F(MagicanAutomationSessionTest, ReadWheelDriverRequiresVerifiedControl) {
  constexpr char kRequest[] =
      R"({"id":1,"method":"Magican.readWheelDriver",)"
      R"("params":{"lane":"t1","executionId":"current-execution"}})";
  Hello("agent-browser", R"("t1")");
  EXPECT_EQ(-32601, ErrorCode(Call(kRequest)));

  CreateSession();
  Hello("magician", "null");
  EXPECT_EQ(-32601, ErrorCode(Call(kRequest)));

  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  auto current = Call(kRequest);
  const auto* driver = current.FindStringByDottedPath("result.driver");
  ASSERT_TRUE(driver);
  EXPECT_EQ(*driver, "you");

  auto stale = Call(
      R"({"id":2,"method":"Magican.readWheelDriver",)"
      R"("params":{"lane":"t1","executionId":"previous-execution"}})");
  ASSERT_TRUE(stale.FindDict("result"));
  EXPECT_FALSE(stale.FindStringByDottedPath("result.driver"));
}

TEST_F(MagicanAutomationSessionTest, TapeCaptureRequiresVerifiedControl) {
  constexpr char kRequest[] =
      R"({"id":1,"method":"Magican.captureTapeFrame",)"
      R"("params":{"lane":"t1","executionId":"execution"}})";
  Hello("agent-browser", R"("t1")");
  EXPECT_EQ(-32601, ErrorCode(Call(kRequest)));

  CreateSession();
  Hello("magician", "null");
  EXPECT_EQ(-32601, ErrorCode(Call(kRequest)));

  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  // The default host has no viewport. The signed caller reaches the host
  // while the same request on either of the other connections is refused.
  EXPECT_EQ(kErrorGeneric, ErrorCode(Call(kRequest)));
}

TEST_F(MagicanAutomationSessionTest, TapeCapturePassesOnlyValidExactTarget) {
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  EXPECT_EQ(
      -32602,
      ErrorCode(Call(
          R"({"id":1,"method":"Magican.captureTapeFrame",)"
          R"("params":{"lane":"t1","executionId":"execution","targetId":null}})")));
  EXPECT_EQ(
      -32602,
      ErrorCode(Call(
          R"({"id":2,"method":"Magican.captureTapeFrame",)"
          R"("params":{"lane":"t1","executionId":"execution","targetId":""}})")));
  EXPECT_TRUE(host_.tape_capture_targets.empty());
  Call(
      R"({"id":3,"method":"Magican.captureTapeFrame",)"
      R"("params":{"lane":"t1","executionId":"execution","targetId":"exact-tab"}})");
  Call(R"({"id":4,"method":"Magican.captureTapeFrame",)"
       R"("params":{"lane":"t1","executionId":"execution"}})");
  ASSERT_EQ(host_.tape_capture_targets.size(), 2u);
  EXPECT_EQ(host_.tape_capture_targets[0],
            std::optional<std::string>("exact-tab"));
  EXPECT_FALSE(host_.tape_capture_targets[1].has_value());
}

TEST_F(MagicanAutomationSessionTest, PromoteTargetIsVerifiedControlOnly) {
  host_.tabless_available = true;
  TabTarget promoted;
  promoted.tab = 42;
  promoted.target_id = "T-1";
  host_.promote_result = promoted;

  // An agent never promotes.
  host_.tabless_lanes.insert("t1");
  Hello("agent-browser", R"("t1")");
  EXPECT_EQ(-32601, ErrorCode(Call(R"({"id":1,"method":"Magican.promoteTarget",)"
                                   R"("params":{"lane":"t1",)"
                                   R"("targetId":"T-1"}})")));
  // Nor does the developer escape.
  CreateSession();
  Hello("magician", "null");
  EXPECT_EQ(-32601, ErrorCode(Call(R"({"id":2,"method":"Magican.promoteTarget",)"
                                   R"("params":{"lane":"t1",)"
                                   R"("targetId":"T-1"}})")));
  EXPECT_TRUE(host_.promotions.empty());

  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  EXPECT_EQ(-32602, ErrorCode(Call(R"({"id":3,"method":"Magican.promoteTarget",)"
                                   R"("params":{"lane":"t1",)"
                                   R"("targetId":"T-1","focus":"yes"}})")));
  base::DictValue reply =
      Call(R"({"id":4,"method":"Magican.promoteTarget","params":)"
           R"({"lane":"t1","targetId":"T-1","focus":true}})");
  EXPECT_EQ("T-1", *reply.FindStringByDottedPath("result.targetId")) << reply;
  ASSERT_EQ(1u, host_.promotions.size());
  EXPECT_TRUE(host_.promote_focus[0]);

  host_.promote_result.reset();
  reply = Call(R"({"id":5,"method":"Magican.promoteTarget","params":)"
               R"({"lane":"t1","targetId":"T-9"}})");
  EXPECT_EQ(-32602, ErrorCode(reply));
  // The refusal is the host's fixed text, never the params.
  EXPECT_EQ(std::string::npos, raw_received_.back().find("T-9"));
}

// Contract v1.3.1: the tab-less capability gains isolatedVisible, only on a
// browser with windows.
TEST_F(MagicanAutomationSessionTest, ControlHelloAdvertisesIsolatedVisible) {
  host_.tabless_available = true;
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  base::DictValue reply =
      Call(R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
           R"("client":"magician","lane":null}})");
  EXPECT_EQ(true, reply.FindBoolByDottedPath("result.tabless.isolatedVisible"))
      << reply;

  // Headless: tab-less lanes, but no window for an isolated one.
  host_.headless = true;
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  reply = Call(R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
               R"("client":"magician","lane":null}})");
  ASSERT_TRUE(reply.FindDictByDottedPath("result.tabless")) << reply;
  EXPECT_FALSE(reply.FindByDottedPath("result.tabless.isolatedVisible"))
      << reply;

  // The developer escape sees no tab-less object at all.
  host_.headless = false;
  CreateSession();
  reply = Call(R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
               R"("client":"magician","lane":null}})");
  EXPECT_FALSE(reply.FindByDottedPath("result.tabless.isolatedVisible"))
      << reply;
}

// Every refusal comes before the mint, with its fixed text.
TEST_F(MagicanAutomationSessionTest, IsolatedGrantRefusals) {
  host_.tabless_available = true;
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  auto message = [](const base::DictValue& reply) {
    const std::string* text = reply.FindStringByDottedPath("error.message");
    return text ? *text : std::string();
  };
  base::DictValue reply = Call(R"({"id":1,"method":"Magican.grantLane",)"
                               R"("params":{"lane":"i1","partition":7}})");
  EXPECT_EQ(-32602, ErrorCode(reply));
  EXPECT_EQ("partition must be a string", message(reply));
  reply = Call(R"({"id":2,"method":"Magican.grantLane","params":)"
               R"({"lane":"i1","surface":"own_window","partition":"x"}})");
  EXPECT_EQ("unknown partition", message(reply));
  reply = Call(R"({"id":3,"method":"Magican.grantLane",)"
               R"("params":{"lane":"i1","partition":"isolated"}})");
  EXPECT_EQ(-32602, ErrorCode(reply));
  EXPECT_EQ("partition isolated needs surface own_window", message(reply));
  reply = Call(R"({"id":4,"method":"Magican.grantLane","params":)"
               R"({"lane":"i1","surface":"tabless","partition":"isolated"}})");
  EXPECT_EQ("partition isolated needs surface own_window", message(reply));
  host_.headless = true;
  reply = Call(R"({"id":5,"method":"Magican.grantLane","params":{"lane":"i1",)"
               R"("surface":"own_window","partition":"isolated"}})");
  EXPECT_EQ(-32602, ErrorCode(reply));
  EXPECT_EQ("no window on a headless browser", message(reply));
  EXPECT_FALSE(host_.registry().IsGranted("i1"));
  EXPECT_FALSE(host_.IsIsolatedLane("i1"));

  // The developer escape (an unverified peer) never gets one.
  host_.headless = false;
  CreateSession();
  Hello("magician", "null");
  reply = Call(R"({"id":6,"method":"Magican.grantLane","params":{"lane":"i1",)"
               R"("surface":"own_window","partition":"isolated"}})");
  EXPECT_EQ(-32602, ErrorCode(reply));
  EXPECT_EQ("isolated lanes are unavailable", message(reply));
  EXPECT_FALSE(host_.registry().IsGranted("i1"));
  EXPECT_FALSE(host_.IsIsolatedLane("i1"));
}

TEST_F(MagicanAutomationSessionTest, IsolatedGrantReservesThenMints) {
  host_.tabless_available = true;
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  base::DictValue reply =
      Call(R"({"id":1,"method":"Magican.grantLane","params":{"lane":"i1",)"
           R"("surface":"own_window","partition":"isolated"}})");
  ASSERT_TRUE(reply.FindStringByDottedPath("result.token")) << reply;
  EXPECT_TRUE(host_.IsIsolatedLane("i1"));
  EXPECT_FALSE(host_.IsTablessLane("i1"));
  EXPECT_TRUE(host_.registry().IsGranted("i1"));
  EXPECT_EQ(SurfaceKind::kOwnWindow, host_.presentations["i1"].surface);

  // A repeat grant naming nothing, or the same pair, keeps the run.
  ASSERT_TRUE(Call(R"({"id":2,"method":"Magican.grantLane","params":)"
                   R"({"lane":"i1","label":"Look"}})")
                  .FindDict("result"));
  ASSERT_TRUE(Call(R"({"id":3,"method":"Magican.grantLane","params":)"
                   R"({"lane":"i1","surface":"own_window",)"
                   R"("partition":"isolated"}})")
                  .FindDict("result"));
  EXPECT_TRUE(host_.IsIsolatedLane("i1"));
  // Another surface during the run is refused, the user's jar included.
  EXPECT_EQ(-32602, ErrorCode(Call(R"({"id":4,"method":"Magican.grantLane",)"
                                   R"("params":{"lane":"i1",)"
                                   R"("surface":"own_window"}})")));
  EXPECT_EQ(-32602, ErrorCode(Call(R"({"id":5,"method":"Magican.grantLane",)"
                                   R"("params":{"lane":"i1",)"
                                   R"("surface":"tabless"}})")));
  EXPECT_TRUE(host_.IsIsolatedLane("i1"));
  EXPECT_FALSE(host_.IsTablessLane("i1"));

  // Only a verified Magician control connection renews the run.
  CreateSession();
  Hello("magician", "null");
  EXPECT_EQ(-32602, ErrorCode(Call(R"({"id":6,"method":"Magican.grantLane",)"
                                   R"("params":{"lane":"i1"}})")));
  EXPECT_TRUE(host_.IsIsolatedLane("i1"));
}

// The same pool as tab-less lanes: none free is -32009.
TEST_F(MagicanAutomationSessionTest, IsolatedGrantAtCapacityIs32009) {
  host_.tabless_available = true;
  host_.tabless_no_capacity = true;
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  base::DictValue reply =
      Call(R"({"id":1,"method":"Magican.grantLane","params":{"lane":"i1",)"
           R"("surface":"own_window","partition":"isolated"}})");
  EXPECT_EQ(-32009, ErrorCode(reply));
  EXPECT_FALSE(host_.registry().IsGranted("i1"));
}

// A visible lane whose tabs are in the user's jar cannot become isolated,
// and a tab-less run cannot either.
TEST_F(MagicanAutomationSessionTest, IsolatedGrantRefusedForALaneWithTabs) {
  host_.tabless_available = true;
  host_.registry().GrantLane("i1");
  host_.registry().Own("i1", 7);
  host_.tabless_lanes.insert("t1");
  host_.registry().GrantLane("t1");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  EXPECT_EQ(-32602,
            ErrorCode(Call(R"({"id":1,"method":"Magican.grantLane","params":)"
                           R"({"lane":"i1","surface":"own_window",)"
                           R"("partition":"isolated"}})")));
  EXPECT_FALSE(host_.IsIsolatedLane("i1"));
  EXPECT_EQ(-32602,
            ErrorCode(Call(R"({"id":2,"method":"Magican.grantLane","params":)"
                           R"({"lane":"t1","surface":"own_window",)"
                           R"("partition":"isolated"}})")));
  EXPECT_FALSE(host_.IsIsolatedLane("t1"));
  EXPECT_TRUE(host_.IsTablessLane("t1"));
}

// Without `partition`, own_window is today's visible lane in the user's jar.
TEST_F(MagicanAutomationSessionTest, OwnWindowWithoutPartitionIsUnchanged) {
  host_.tabless_available = true;
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(Call(R"({"id":1,"method":"Magican.grantLane","params":)"
                   R"({"lane":"v1","surface":"own_window"}})")
                  .FindDict("result"));
  EXPECT_FALSE(host_.IsIsolatedLane("v1"));
  EXPECT_FALSE(host_.IsTablessLane("v1"));
  EXPECT_EQ(SurfaceKind::kOwnWindow, host_.presentations["v1"].surface);
}

// A new run after the isolated one ended starts in the user's jar.
TEST_F(MagicanAutomationSessionTest, VisibleGrantAfterAnIsolatedRunEndsIt) {
  host_.tabless_available = true;
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(Call(R"({"id":1,"method":"Magican.grantLane","params":)"
                   R"({"lane":"i1","surface":"own_window",)"
                   R"("partition":"isolated"}})")
                  .FindDict("result"));
  ASSERT_TRUE(Call(R"({"id":2,"method":"Magican.closeLane",)"
                   R"("params":{"lane":"i1"}})")
                  .FindDict("result"));
  ASSERT_TRUE(Call(R"({"id":3,"method":"Magican.grantLane","params":)"
                   R"({"lane":"i1","surface":"own_window"}})")
                  .FindDict("result"));
  EXPECT_EQ(std::vector<std::string>({"i1"}), host_.ended_tabless_lanes);
  EXPECT_FALSE(host_.IsIsolatedLane("i1"));
}

// Its targets are tabs in its window (the host's CreateTab), never
// offscreen ones, and the user's tab never joins it.
TEST_F(MagicanAutomationSessionTest, IsolatedLaneOpensTabsAndBindsNone) {
  host_.isolated_lanes.insert("i1");
  Hello("agent-browser", R"("i1")");
  base::DictValue reply =
      Call(R"({"id":1,"method":"Target.createTarget","params":)"
           R"({"url":"https://example.com/"}})");
  ASSERT_TRUE(reply.FindDict("result")) << reply;
  EXPECT_EQ(std::vector<std::string>({"i1"}), host_.created_lanes);
  EXPECT_TRUE(host_.tabless_sizes.empty());

  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  reply = Call(R"({"id":2,"method":"Magican.bindTab",)"
               R"("params":{"lane":"i1","tabId":3}})");
  EXPECT_EQ(-32602, ErrorCode(reply));
  EXPECT_EQ("an isolated lane cannot bind a tab",
            *reply.FindStringByDottedPath("error.message"));
}

TEST_F(MagicanAutomationSessionTest, ListTablessTargetsIsVerifiedControlOnly) {
  host_.tabless_lanes.insert("t1");
  Hello("magician", "null");
  EXPECT_EQ(-32601,
            ErrorCode(Call(R"({"id":1,"method":"Magican.listTablessTargets",)"
                           R"("params":{}})")));
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  base::DictValue reply =
      Call(R"({"id":2,"method":"Magican.listTablessTargets","params":{}})");
  const base::ListValue* lanes = reply.FindListByDottedPath("result.lanes");
  ASSERT_TRUE(lanes) << reply;
  EXPECT_EQ(1u, lanes->size());
}

// Contract v1 §4.5.
TEST_F(MagicanAutomationSessionTest, SetLaneStatusStoresAGrantedLanesState) {
  host_.registry().GrantLane("thread-1");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  base::DictValue reply = Call(
      R"({"id":7,"method":"Magican.setLaneStatus","params":{"lane":"thread-1",)"
      R"("executionId":"e1","status":"waiting_user",)"
      R"("escalation":"loop_detected","inputType":"External_Action"}})");
  ASSERT_TRUE(reply.FindDict("result")) << reply;
  const LaneStatus* status = host_.registry().observers().GetStatus("thread-1");
  ASSERT_TRUE(status);
  EXPECT_EQ("e1", status->execution_id);
  EXPECT_EQ(LaneRunStatus::kWaitingUser, status->status);
  EXPECT_EQ("loop_detected", status->escalation.value_or(""));
  EXPECT_EQ("external_action", status->input_type.value_or(""));
}

TEST_F(MagicanAutomationSessionTest,
       SetLaneStatusParsesEnginePeerGrantPayloadWithNumericTabId) {
  host_.registry().GrantLane("thread-1");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(Call(
                  R"({"id":7,"method":"Magican.setLaneStatus","params":{"lane":"thread-1","executionId":"e1","status":"running","peer":"Remote","peerGrant":{"workspaceId":"workspace-1","tabId":42,"lane":"thread-1","executionId":"e1","generation":"123e4567-e89b-42d3-a456-426614174000"}}})")
                  .FindDict("result"));
  const LaneStatus* status = host_.registry().observers().GetStatus("thread-1");
  ASSERT_TRUE(status);
  ASSERT_TRUE(status->peer_grant);
  EXPECT_EQ(42, status->peer_grant->tab_id);
  EXPECT_EQ("workspace-1", status->peer_grant->workspace_id);
  EXPECT_EQ("123e4567-e89b-42d3-a456-426614174000",
            status->peer_grant->generation);
}

TEST_F(MagicanAutomationSessionTest,
       RetiredPeerPointerIsDeniedOnVerifiedControl) {
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  EXPECT_EQ(
      kErrorMethodNotAllowed,
      ErrorCode(Call(R"({"id":1,"method":"Magican.peerPointer","params":)"
                     R"({"lane":"thread-1","executionId":"e1","targetId":"T1",)"
                     R"("peer":"Remote"}})")));
}

TEST_F(MagicanAutomationSessionTest,
       PeerGrantReleaseAcknowledgementIsAcceptedAsVerifiedControlEvent) {
  Hello("magician", "null");
  Send(R"({"method":"Magican.peerGrantReleaseAcknowledged","params":{"requestId":"123e4567-e89b-42d3-a456-426614174001","peerGrant":{"workspaceId":"workspace-1","tabId":42,"lane":"thread-1","executionId":"e1","generation":"123e4567-e89b-42d3-a456-426614174000"},"outcome":"released"}})");
  EXPECT_TRUE(host_.peer_release_acknowledgements.empty());

  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  received_.clear();
  Send(R"({"method":"Magican.peerGrantReleaseAcknowledged","params":{"requestId":"123e4567-e89b-42d3-a456-426614174001","peerGrant":{"workspaceId":"workspace-1","tabId":42,"lane":"thread-1","executionId":"e1","generation":"123e4567-e89b-42d3-a456-426614174000"},"outcome":"released"}})");
  EXPECT_TRUE(received_.empty());
  ASSERT_EQ(1u, host_.peer_release_acknowledgements.size());
  const auto& [request_id, grant, outcome] =
      host_.peer_release_acknowledgements.front();
  EXPECT_EQ("123e4567-e89b-42d3-a456-426614174001", request_id);
  EXPECT_EQ(42, grant.tab_id);
  EXPECT_EQ("released", outcome);
}

TEST_F(MagicanAutomationSessionTest, ParsesWheelStatusMetadata) {
  host_.registry().GrantLane("thread-1");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(Call(R"({"id":7,"method":"Magican.setLaneStatus","params":)"
                   R"({"lane":"thread-1","executionId":"e1","status":"paused",)"
                   R"("controlRequestId":"pause-id","handoffTargetId":"tab"}})")
                  .FindDict("result"));
  const LaneStatus* status = host_.registry().observers().GetStatus("thread-1");
  ASSERT_TRUE(status);
  EXPECT_EQ(status->control_request_id, "pause-id");
  EXPECT_EQ(status->handoff_target_id, "tab");
  EXPECT_TRUE(Call(R"({"id":8,"method":"Magican.setLaneStatus","params":)"
                   R"({"lane":"thread-1","executionId":"e1","status":"paused",)"
                   R"("controlRequestId":5}})")
                  .FindDict("error"));
}

// Contract v1 §4: null counts as absent for optional params.
TEST_F(MagicanAutomationSessionTest, NullOptionalParamsAreAbsent) {
  host_.registry().GrantLane("thread-1");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(Call(R"({"id":7,"method":"Magican.setLaneStatus","params":)"
                   R"({"lane":"thread-1","executionId":"e1",)"
                   R"("status":"running","escalation":null,)"
                   R"("inputType":null}})")
                  .FindDict("result"));
  const LaneStatus* status = host_.registry().observers().GetStatus("thread-1");
  ASSERT_TRUE(status);
  EXPECT_FALSE(status->escalation);
  EXPECT_FALSE(status->input_type);
  ASSERT_TRUE(Call(R"({"id":8,"method":"Magican.grantLane","params":)"
                   R"({"lane":"thread-2","label":null,"surface":null,)"
                   R"("focus":null}})")
                  .FindDict("result"));
  EXPECT_FALSE(host_.presentations["thread-2"].label);
}

TEST_F(MagicanAutomationSessionTest, SetLaneStatusIgnoresAnUngrantedLane) {
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  base::DictValue reply = Call(
      R"({"id":7,"method":"Magican.setLaneStatus","params":{"lane":"thread-1",)"
      R"("executionId":"e1","status":"running"}})");
  ASSERT_TRUE(reply.FindDict("result")) << reply;
  EXPECT_FALSE(host_.registry().observers().GetStatus("thread-1"));
}

TEST_F(MagicanAutomationSessionTest, SetLaneStatusChecksItsParams) {
  host_.registry().GrantLane("thread-1");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  for (const char* params :
       {R"({"lane":"thread-1","status":"running"})",
        R"({"lane":"thread-1","executionId":"e1","status":"cancelled"})",
        R"({"lane":"thread-1","executionId":"e1","status":"paused",)"
        R"("inputType":3})"}) {
    base::DictValue reply =
        Call(base::StrCat({R"({"id":7,"method":"Magican.setLaneStatus",)",
                           R"("params":)", params, "}"}));
    EXPECT_EQ(-32602, ErrorCode(reply)) << params;
    // Fixed messages: params are never echoed.
    const std::string* message = reply.FindStringByDottedPath("error.message");
    EXPECT_TRUE(message && message->find("cancelled") == std::string::npos);
  }
  EXPECT_FALSE(host_.registry().observers().GetStatus("thread-1"));
}

TEST_F(MagicanAutomationSessionTest, SetLaneStatusStoresASubmissionRequestId) {
  host_.registry().GrantLane("thread-1");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(
      Call(R"({"id":7,"method":"Magican.setLaneStatus","params":)"
           R"({"lane":"thread-1","executionId":"e1","status":"running",)"
           R"("submissionRequestId":"sub-1"}})")
          .FindDict("result"));
  const LaneStatus* stored = host_.registry().observers().GetStatus("thread-1");
  ASSERT_TRUE(stored);
  EXPECT_EQ(stored->submission_request_id, "sub-1");

  ASSERT_TRUE(Call(R"({"id":8,"method":"Magican.setLaneStatus","params":)"
                   R"({"lane":"thread-1","executionId":"e1",)"
                   R"("status":"waiting_user"}})")
                  .FindDict("result"));
  stored = host_.registry().observers().GetStatus("thread-1");
  ASSERT_TRUE(stored);
  EXPECT_FALSE(stored->submission_request_id);

  ASSERT_TRUE(
      Call(R"({"id":9,"method":"Magican.setLaneStatus","params":)"
           R"({"lane":"thread-1","executionId":"e1","status":"paused",)"
           R"("inputType":"browser_handoff",)"
           R"("submissionRequestId":""}})")
          .FindDict("result"));
  stored = host_.registry().observers().GetStatus("thread-1");
  ASSERT_TRUE(stored);
  EXPECT_EQ(stored->input_type, "browser_handoff");
  EXPECT_FALSE(stored->submission_request_id);

  EXPECT_TRUE(
      Call(R"({"id":10,"method":"Magican.setLaneStatus","params":)"
           R"({"lane":"thread-1","executionId":"e1","status":"running",)"
           R"("submissionRequestId":3}})")
          .FindDict("error"));
}

TEST_F(MagicanAutomationSessionTest, SetLaneStatusStoresAPendingItemId) {
  host_.registry().GrantLane("thread-1");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(
      Call(R"({"id":7,"method":"Magican.setLaneStatus","params":)"
           R"({"lane":"thread-1","executionId":"e1","status":"waiting_user",)"
           R"("pendingItemId":"approval_9f-2:a.b"}})")
          .FindDict("result"));
  const LaneStatus* stored = host_.registry().observers().GetStatus("thread-1");
  ASSERT_TRUE(stored);
  EXPECT_EQ(stored->pending_item_id, "approval_9f-2:a.b");

  // The snake_case spelling X2 named reads the same.
  ASSERT_TRUE(
      Call(R"({"id":8,"method":"Magican.setLaneStatus","params":)"
           R"({"lane":"thread-1","executionId":"e1","status":"waiting_user",)"
           R"("pending_item_id":"hitl-3"}})")
          .FindDict("result"));
  EXPECT_EQ(host_.registry().observers().GetStatus("thread-1")->pending_item_id,
            "hitl-3");

  // A status without it carries no link, and an empty, unsafe or oversized id
  // is no link rather than an error.
  for (const char* bad : {R"("")", R"("a b")", R"("../x")",
                          R"("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa")"}) {
    ASSERT_TRUE(
        Call(base::StrCat(
                 {R"({"id":9,"method":"Magican.setLaneStatus","params":)",
                  R"({"lane":"thread-1","executionId":"e1",)",
                  R"("status":"waiting_user","pendingItemId":)", bad, "}}"}))
            .FindDict("result"));
    EXPECT_FALSE(
        host_.registry().observers().GetStatus("thread-1")->pending_item_id);
  }

  EXPECT_TRUE(
      Call(R"({"id":10,"method":"Magican.setLaneStatus","params":)"
           R"({"lane":"thread-1","executionId":"e1","status":"running",)"
           R"("pendingItemId":3}})")
          .FindDict("error"));
}

TEST_F(MagicanAutomationSessionTest, OnlyTheControlConnectionSetsStatus) {
  host_.registry().GrantLane("thread-1");
  const std::string token = host_.registry().GrantLane("thread-1");
  Hello("agent-browser",
        base::StrCat({R"("thread-1","token":")", token, R"(")"}));
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":7,"method":"Magican.setLaneStatus",)"
                           R"("params":{"lane":"thread-1",)"
                           R"("executionId":"e1","status":"running"}})")));
  EXPECT_FALSE(host_.registry().observers().GetStatus("thread-1"));
}

// Contract v1 §7.1 (C1 decision on state load): a batch write keeps the
// lane's sites' cookies, and the reply lists what was dropped.
TEST_F(MagicanAutomationSessionTest, BatchCookieWritesDropOtherSites) {
  host_.AddTab(1, "https://www.example.com/");
  host_.registry().Own("thread-1", 1);
  host_.registry().AddSite(1, "example.com");
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  record.sent.clear();

  Send(R"({"id":9,"sessionId":")" + session_id +
       R"(","method":"Network.setCookies","params":{"cookies":[)"
       R"({"name":"a","value":"1","domain":"example.com"},)"
       R"({"name":"b","value":"1","domain":"bank.com"}]}})");
  ASSERT_EQ(1u, record.sent.size());
  const base::ListValue* sent =
      record.sent[0].FindListByDottedPath("params.cookies");
  ASSERT_TRUE(sent);
  ASSERT_EQ(1u, sent->size());
  EXPECT_EQ("a", *(*sent)[0].GetDict().FindString("name"));
  const int wire_id = *record.sent[0].FindInt("id");
  EXPECT_NE(9, wire_id);

  received_.clear();
  record.client->OnTabMessage(
      record.channel,
      R"({"id":)" + base::NumberToString(wire_id) + R"(,"result":{}})");
  ASSERT_EQ(1u, received_.size());
  EXPECT_EQ(9, received_[0].FindInt("id"));
  const base::ListValue* dropped =
      received_[0].FindListByDottedPath("result.magicanDroppedDomains");
  ASSERT_TRUE(dropped);
  ASSERT_EQ(1u, dropped->size());
  EXPECT_EQ("bank.com", (*dropped)[0].GetString());
}

// A batch entirely of the lane's sites goes out under the client's id.
TEST_F(MagicanAutomationSessionTest, BatchCookieWritesInTheLaneAreUntouched) {
  host_.AddTab(1, "https://www.example.com/");
  host_.registry().Own("thread-1", 1);
  host_.registry().AddSite(1, "example.com");
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  record.sent.clear();
  Send(R"({"id":9,"sessionId":")" + session_id +
       R"(","method":"Network.setCookies","params":{"cookies":[)"
       R"({"name":"a","value":"1","domain":"example.com"}]}})");
  ASSERT_EQ(1u, record.sent.size());
  EXPECT_EQ(9, record.sent[0].FindInt("id"));
}

// Contract v1 §4.6.
TEST_F(MagicanAutomationSessionTest, BindTabBindsAndJoinsTheTabsSites) {
  host_.AddTab(5, "https://www.bank.com/account");
  host_.registry().GrantLane("thread-1");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  base::DictValue reply = Call(R"({"id":8,"method":"Magican.bindTab",)"
                               R"("params":{"lane":"thread-1","tabId":5}})");
  EXPECT_EQ("T5", *reply.FindStringByDottedPath("result.targetId")) << reply;
  EXPECT_TRUE(host_.registry().IsOwned("thread-1", 5));
  EXPECT_EQ(5, host_.registry().BoundTab("thread-1"));
  // Amendment 5b: the bound tab's site joins the lane.
  EXPECT_TRUE(host_.registry().SitesOf("thread-1").contains("bank.com"));
}

TEST_F(MagicanAutomationSessionTest, BindTabRefusals) {
  host_.AddTab(5, "https://a.example/");
  host_.AddTab(6, "http://127.0.0.1:3002/side-panel");
  host_.AddTab(7, "chrome://settings/");
  host_.AddTab(8, "https://b.example/");
  host_.registry().Own("thread-2", 8);
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  // Not granted yet.
  EXPECT_EQ(-32602, ErrorCode(Call(R"({"id":8,"method":"Magican.bindTab",)"
                                   R"("params":{"lane":"thread-1",)"
                                   R"("tabId":5}})")));
  host_.registry().GrantLane("thread-1");
  for (const char* tab : {"99", "0", "-5", "6", "7", "8", "\"5\""}) {
    base::DictValue reply = Call(
        base::StrCat({R"({"id":8,"method":"Magican.bindTab",)",
                      R"("params":{"lane":"thread-1","tabId":)", tab, "}}"}));
    EXPECT_EQ(-32602, ErrorCode(reply)) << tab;
  }
  EXPECT_FALSE(host_.registry().IsOwned("thread-1", 6));
  EXPECT_FALSE(host_.registry().IsOwned("thread-1", 7));
  EXPECT_TRUE(host_.registry().IsOwned("thread-2", 8));
}

// Contract v1 §4.6, amendment 7: bindTab carries the panel's one-time ticket;
// a first bind without it is refused, a re-bind of an owned tab is not.
TEST_F(MagicanAutomationSessionTest, BindTabNeedsTheTicketOnce) {
  host_.AddTab(5, "https://a.example/");
  host_.require_ticket = true;
  host_.valid_ticket = "0123456789abcdef0123456789abcdef";
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  host_.registry().GrantLane("thread-1");

  base::DictValue reply = Call(R"({"id":8,"method":"Magican.bindTab",)"
                               R"("params":{"lane":"thread-1","tabId":5}})");
  EXPECT_EQ(-32602, ErrorCode(reply));
  const std::string* message = reply.FindStringByDottedPath("error.message");
  ASSERT_TRUE(message);
  EXPECT_EQ("a valid bind ticket is required", *message);
  EXPECT_FALSE(host_.registry().IsOwned("thread-1", 5));

  reply = Call(R"({"id":9,"method":"Magican.bindTab","params":)"
               R"({"lane":"thread-1","tabId":5,)"
               R"("bindTicket":"0123456789abcdef0123456789abcdef"}})");
  EXPECT_TRUE(reply.FindDict("result"));
  EXPECT_EQ("0123456789abcdef0123456789abcdef", host_.last_bind_ticket);
  EXPECT_TRUE(host_.registry().IsOwned("thread-1", 5));

  // Reconnect, resume or recovery re-sends the bind without a ticket.
  reply = Call(R"({"id":10,"method":"Magican.bindTab",)"
               R"("params":{"lane":"thread-1","tabId":5}})");
  EXPECT_TRUE(reply.FindDict("result"));
}

TEST_F(MagicanAutomationSessionTest, OnlyTheControlConnectionBindsTabs) {
  host_.AddTab(5, "https://a.example/");
  const std::string token = host_.registry().GrantLane("thread-1");
  Hello("agent-browser",
        base::StrCat({R"("thread-1","token":")", token, R"(")"}));
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":8,"method":"Magican.bindTab",)"
                           R"("params":{"lane":"thread-1","tabId":5}})")));
  EXPECT_FALSE(host_.registry().IsOwned("thread-1", 5));
}

// Contract v1 §4.8: a second connection beside the fixture's session.
class OtherConnection {
 public:
  OtherConnection(AutomationHost* host, PeerIdentity peer)
      : session_(host,
                 std::move(peer),
                 base::BindLambdaForTesting([this](std::string message) {
                   std::optional<base::DictValue> parsed =
                       base::JSONReader::ReadDict(message, base::JSON_PARSE_RFC);
                   if (!parsed) {
                     ADD_FAILURE() << message;
                     return false;
                   }
                   received.push_back(std::move(*parsed));
                   return true;
                 }),
                 base::BindLambdaForTesting([this] { closed = true; })) {}

  void Send(const std::string& json) { session_.OnClientMessage(json); }

  void ObserveLane(const std::string& token) {
    Send(R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
         R"("client":"magician","lane":null}})");
    Send(base::StrCat({R"({"id":1,"method":"Magican.observeLane","params":)",
                       R"({"lane":"thread-1","token":")", token, R"("}})"}));
    ASSERT_EQ(2u, received.size());
    ASSERT_TRUE(received.back().FindDict("result"));
    received.clear();
  }

  std::vector<base::DictValue> received;
  bool closed = false;

 private:
  AutomationSession session_;
};

TEST_F(MagicanAutomationSessionTest,
       WorkActionReceiptsUseTheGrantOwnerAndSuccessfulReply) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  OtherConnection owner(&host_, PeerIdentity::Verified("com.magicbeans.magician"));
  OtherConnection other(&host_, PeerIdentity::Verified("com.magicbeans.magician"));
  constexpr char kHello[] =
      R"({"id":0,"method":"Magican.hello","params":{"protocol":0,"client":"magician","lane":null}})";
  owner.Send(kHello);
  other.Send(kHello);
  owner.Send(
      R"({"id":1,"method":"Magican.grantLane","params":{"lane":"thread-1","workActionExecutionId":"exec_a"}})");
  ASSERT_EQ(2u, owner.received.size());
  const auto* token = owner.received.back().FindStringByDottedPath("result.token");
  const auto* epoch =
      owner.received.back().FindStringByDottedPath("result.workActionEpoch");
  ASSERT_TRUE(token);
  ASSERT_TRUE(epoch);
  const std::string initial_epoch = *epoch;
  Send(base::StrCat(
      {R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)",
       R"("client":"agent-browser","lane":"thread-1","token":")", *token,
       R"("}})"}));
  const std::string session_id = AttachTo("T1");
  ASSERT_FALSE(session_id.empty());
  ChannelRecord& record = *host_.channels[0];
  owner.received.clear();
  other.received.clear();

  const auto navigate = [&](int command_id) {
    Send(base::StrCat({R"({"id":)", base::NumberToString(command_id),
                       R"(,"sessionId":")", session_id,
                       R"(","method":"Page.navigate","params":{"url":"https://a.example/private"}})"}));
  };
  navigate(31);
  EXPECT_TRUE(owner.received.empty());
  record.client->OnTabMessage(
      record.channel, R"({"id":31,"result":{"frameId":"private-frame"}})");
  ASSERT_EQ(1u, owner.received.size());
  const auto& event = owner.received.front();
  ASSERT_TRUE(event.FindString("method"));
  EXPECT_EQ("Magican.workActionReceipt", *event.FindString("method"));
  const auto* params = event.FindDict("params");
  ASSERT_TRUE(params);
  EXPECT_EQ(5u, params->size());
  EXPECT_EQ("thread-1", *params->FindString("lane"));
  EXPECT_EQ("exec_a", *params->FindString("executionId"));
  EXPECT_EQ(initial_epoch, *params->FindString("epoch"));
  EXPECT_TRUE(params->FindString("receiptId"));
  EXPECT_EQ("navigate", *params->FindString("action"));
  EXPECT_TRUE(other.received.empty());

  navigate(32);
  record.client->OnTabMessage(
      record.channel, R"({"id":32,"result":{"errorText":"net::ERR_ABORTED"}})");
  record.client->OnTabMessage(record.channel, R"({"id":31,"result":{}})");
  EXPECT_EQ(1u, owner.received.size());

  // A pending command cannot complete into a same-execution refresh epoch.
  navigate(33);
  owner.Send(
      R"({"id":2,"method":"Magican.grantLane","params":{"lane":"thread-1","workActionExecutionId":"exec_a"}})");
  ASSERT_EQ(2u, owner.received.size());
  const auto* refreshed_epoch =
      owner.received.back().FindStringByDottedPath("result.workActionEpoch");
  ASSERT_TRUE(refreshed_epoch);
  EXPECT_NE(initial_epoch, *refreshed_epoch);
  record.client->OnTabMessage(record.channel, R"({"id":33,"result":{}})");
  EXPECT_EQ(2u, owner.received.size());

  // Two executions claiming the same live token suppress its receipts, so
  // neither side can inherit an action from the other on that capability.
  other.Send(
      R"({"id":3,"method":"Magican.grantLane","params":{"lane":"thread-1","workActionExecutionId":"exec_b"}})");
  ASSERT_EQ(1u, other.received.size());
  EXPECT_FALSE(other.received.back().FindStringByDottedPath(
      "result.workActionEpoch"));
  navigate(34);
  record.client->OnTabMessage(record.channel, R"({"id":34,"result":{}})");
  EXPECT_EQ(2u, owner.received.size());
  EXPECT_EQ(1u, other.received.size());

  // The same capability cannot opt back into attribution.
  owner.Send(
      R"({"id":4,"method":"Magican.grantLane","params":{"lane":"thread-1","workActionExecutionId":"exec_a"}})");
  ASSERT_EQ(3u, owner.received.size());
  EXPECT_FALSE(owner.received.back().FindStringByDottedPath(
      "result.workActionEpoch"));
}

TEST_F(MagicanAutomationSessionTest, TapeWorkReceiptPinsOnlyTheCompletedTarget) {
  auto& registry = host_.registry();
  const std::string lane = "thread-1";
  registry.GrantLane(lane);
  registry.Own(lane, 1);
  std::vector<base::DictValue> received;
  LaneCommand command;
  command.lane = lane;
  command.tab = 1;
  command.command_id = 19;
  command.work_action = "scroll";
  command.work_receipt_epoch = registry.BindWorkActionReceipts(
      lane, "exec_a", /*fresh_grant=*/true, /*tape_enabled=*/true,
      base::BindRepeating(
          [](std::vector<base::DictValue>* out, const base::DictValue& value) {
            out->push_back(value.Clone());
          },
          base::Unretained(&received)));
  ASSERT_TRUE(registry.BeginTapeWorkAction(command, "T1"));
  EXPECT_FALSE(registry.IsTapeWorkActionCurrent(lane, "exec_a", 1, "T1", 19));
  registry.SendWorkActionReceipt(command);
  ASSERT_EQ(1u, received.size());
  const auto* target = received.front().FindString("tapeTargetId");
  ASSERT_TRUE(target);
  EXPECT_EQ("T1", *target);
  EXPECT_TRUE(registry.IsTapeWorkActionCurrent(lane, "exec_a", 1, "T1", 19));
  EXPECT_FALSE(registry.IsTapeWorkActionCurrent(lane, "exec_a", 2, "T2", 19));
  EXPECT_FALSE(registry.IsTapeWorkActionCurrent(lane, "exec_a", 1, "T2", 19));
  EXPECT_FALSE(registry.IsTapeWorkActionCurrent(lane, "exec_a", 1, "T1", 18));
  EXPECT_FALSE(registry.IsTapeWorkActionCurrent(lane, "exec_b", 1, "T1", 19));

  registry.InvalidateTapeWorkAction(lane);
  EXPECT_FALSE(registry.IsTapeWorkActionCurrent(lane, "exec_a", 1, "T1", 19));
  registry.SendWorkActionReceipt(command);
  ASSERT_EQ(2u, received.size());
  EXPECT_FALSE(received.back().FindString("tapeTargetId"));
  registry.ClearWorkActionReceipts(lane);
}

TEST_F(MagicanAutomationSessionTest, WorkActionReceiptsRequireVerifiedControl) {
  Hello("magician", "null");
  const auto reply = Call(
      R"({"id":1,"method":"Magican.grantLane","params":{"lane":"thread-1","workActionExecutionId":"exec_a"}})");
  EXPECT_NE(0, ErrorCode(reply));
  EXPECT_FALSE(host_.registry().IsGranted("thread-1"));
}

TEST_F(MagicanAutomationSessionTest, TabManagementIsUnavailableOnObserver) {
  host_.tab_management_available = true;
  const std::string token = host_.registry().GrantLane("thread-1");
  OtherConnection observer(&host_,
                           PeerIdentity::Verified("com.magicbeans.magician"));
  ASSERT_NO_FATAL_FAILURE(observer.ObserveLane(token));
  observer.Send(R"({"id":41,"method":"Magican.listTabs",
                   "params":{"requestId":"turn"}})");
  EXPECT_TRUE(host_.tab_management_calls.empty());
}

TEST_F(MagicanAutomationSessionTest, ObserveLaneNeedsAVerifiedPeerAndToken) {
  const std::string token = host_.registry().GrantLane("thread-1");
  // The developer escape confers no observe authority.
  Hello("magician", "null");
  EXPECT_EQ(kErrorHelloRequired,
            ErrorCode(Call(base::StrCat(
                {R"({"id":1,"method":"Magican.observeLane","params":)",
                 R"({"lane":"thread-1","token":")", token, R"("}})"}))));
  EXPECT_TRUE(closed_);

  closed_ = false;
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  EXPECT_EQ(kErrorHelloRequired,
            ErrorCode(Call(R"({"id":1,"method":"Magican.observeLane",)"
                           R"("params":{"lane":"thread-1","token":"x"}})")));
  EXPECT_TRUE(closed_);

  // An ungranted lane confers nothing either.
  closed_ = false;
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  EXPECT_EQ(kErrorHelloRequired,
            ErrorCode(Call(R"({"id":1,"method":"Magican.observeLane",)"
                           R"("params":{"lane":"thread-9","token":"x"}})")));
  EXPECT_FALSE(host_.registry().observers().IsObserved("thread-9"));
}

TEST_F(MagicanAutomationSessionTest, ObserverGetsFramesAndTraceEnd) {
  const std::string token = host_.registry().GrantLane("thread-1");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(
      Call(base::StrCat({R"({"id":1,"method":"Magican.observeLane","params":)",
                         R"({"lane":"thread-1","token":")", token, R"("}})"}))
          .FindDict("result"));
  EXPECT_TRUE(host_.registry().observers().IsObserved("thread-1"));
  // Not a live lane connection.
  EXPECT_EQ(0, host_.registry().LiveConnections("thread-1"));
  // An observer only receives.
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":2,"method":"Browser.getVersion"})")));

  received_.clear();
  base::DictValue frame;
  frame.Set("lane", "thread-1");
  host_.registry().observers().SendTraceFrame("thread-1", "Magican.traceGap",
                                              std::move(frame));
  ASSERT_EQ(1u, received_.size());
  EXPECT_EQ("Magican.traceGap", *received_[0].FindString("method"));

  // A lane closing its own tabs does not end the trace (amendment 2).
  OtherConnection lane_client(&host_, PeerIdentity::Unverified());
  lane_client.Send(base::StrCat(
      {R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)",
       R"("client":"agent-browser","lane":"thread-1","token":")", token,
       R"("}})"}));
  lane_client.Send(R"({"id":1,"method":"Magican.closeLane",)"
                   R"("params":{"lane":"thread-1"}})");
  EXPECT_FALSE(closed_);
  EXPECT_TRUE(host_.registry().observers().IsObserved("thread-1"));

  // Magician's closeLane does: traceEnd, then the connection closes.
  OtherConnection control(&host_,
                          PeerIdentity::Verified("com.magicbeans.magician"));
  control.Send(R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
               R"("client":"magician","lane":null}})");
  received_.clear();
  control.Send(R"({"id":1,"method":"Magican.closeLane",)"
               R"("params":{"lane":"thread-1"}})");
  ASSERT_EQ(1u, received_.size());
  EXPECT_EQ("Magican.traceEnd", *received_[0].FindString("method"));
  EXPECT_EQ("thread-1", *received_[0].FindStringByDottedPath("params.lane"));
  EXPECT_TRUE(closed_);
  EXPECT_FALSE(host_.registry().observers().IsObserved("thread-1"));
}

TEST_F(MagicanAutomationSessionTest, TraceCommandBoundsErrorDetails) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  const std::string token = host_.registry().GrantLane("thread-1");
  Send(base::StrCat(
      {R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)",
       R"("client":"agent-browser","lane":"thread-1","token":")", token,
       R"("}})"}));
  OtherConnection observer(&host_,
                           PeerIdentity::Verified("com.magicbeans.magician"));
  ASSERT_NO_FATAL_FAILURE(observer.ObserveLane(token));
  const std::string session_id = AttachTo("T1");
  ASSERT_FALSE(session_id.empty());
  ChannelRecord& record = *host_.channels[0];
  Send(R"({"id":11,"sessionId":")" + session_id +
       R"(","method":"Runtime.evaluate","params":{"expression":"1"}})");
  record.client->OnTabMessage(
      record.channel, R"({"id":11,"result":{"exceptionDetails":{"exception":)"
                      R"({"value":"synthetic exception detail"}}}})");
  ASSERT_EQ(1u, observer.received.size());
  const auto* error =
      observer.received.back().FindStringByDottedPath("params.error");
  ASSERT_TRUE(error);
  EXPECT_EQ("exception", *error);

  Send(R"({"id":12,"sessionId":")" + session_id +
       R"(","method":"Runtime.evaluate","params":{"expression":"1"}})");
  record.client->OnTabMessage(record.channel,
                              R"({"id":12,"error":{"code":-32000,"message":")" +
                                  std::string(257, 'x') + R"("}})");
  ASSERT_EQ(2u, observer.received.size());
  error = observer.received.back().FindStringByDottedPath("params.error");
  ASSERT_TRUE(error);
  EXPECT_EQ("cdp_error", *error);
}

TEST_F(MagicanAutomationSessionTest, TraceBodyIsCappedAndSentBeforeClose) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  const std::string token = host_.registry().GrantLane("thread-1");
  Send(base::StrCat(
      {R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)",
       R"("client":"agent-browser","lane":"thread-1","token":")", token,
       R"("}})"}));
  OtherConnection observer(&host_,
                           PeerIdentity::Verified("com.magicbeans.magician"));
  ASSERT_NO_FATAL_FAILURE(observer.ObserveLane(token));
  ASSERT_FALSE(AttachTo("T1").empty());
  ChannelRecord& record = *host_.channels[0];
  record.client->OnTabMessage(
      record.channel,
      R"({"method":"Network.requestWillBeSent","params":{"requestId":"1",)"
      R"("type":"Fetch","request":{"url":"https://a.example/data"}}})");
  record.client->OnTabMessage(
      record.channel,
      R"({"method":"Network.responseReceived","params":{"requestId":"1",)"
      R"("response":{"mimeType":"text/plain"}}})");
  record.client->OnTabMessage(
      record.channel,
      R"({"method":"Network.loadingFinished","params":{"requestId":"1"}})");
  ASSERT_EQ(2u, observer.received.size());
  ASSERT_TRUE(record.sent.back().FindString("method"));
  EXPECT_EQ("Network.getResponseBody",
            *record.sent.back().FindString("method"));
  const std::optional<int> body_id = record.sent.back().FindInt("id");
  ASSERT_TRUE(body_id);

  host_.registry().observers().EndTrace("thread-1", /*end_marker=*/true);
  EXPECT_FALSE(observer.closed);
  constexpr size_t kBodyCap = 256 * 1024;
  const std::string body = std::string(kBodyCap - 1, 'x') + "\xc3\xa9";
  record.client->OnTabMessage(
      record.channel, base::StrCat({R"({"id":)", base::NumberToString(*body_id),
                                    R"(,"result":{"body":")", body, R"("}})"}));
  ASSERT_EQ(4u, observer.received.size());
  const base::DictValue& finish = observer.received[2];
  const auto* capped =
      finish.FindStringByDottedPath("params.params.magicutorResponseBody");
  ASSERT_TRUE(capped);
  EXPECT_EQ(kBodyCap - 1, capped->size());
  EXPECT_EQ(true, finish.FindBoolByDottedPath(
                      "params.params.magicutorResponseBodyTruncated"));
  ASSERT_TRUE(observer.received.back().FindString("method"));
  EXPECT_EQ("Magican.traceEnd", *observer.received.back().FindString("method"));
  EXPECT_TRUE(observer.closed);
}

TEST_F(MagicanAutomationSessionTest, TraceCommandEvictionReportsGap) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  const std::string token = host_.registry().GrantLane("thread-1");
  Send(base::StrCat(
      {R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)",
       R"("client":"agent-browser","lane":"thread-1","token":")", token,
       R"("}})"}));
  OtherConnection observer(&host_,
                           PeerIdentity::Verified("com.magicbeans.magician"));
  ASSERT_NO_FATAL_FAILURE(observer.ObserveLane(token));
  const std::string session_id = AttachTo("T1");
  ASSERT_FALSE(session_id.empty());
  for (int id = 1000; id < 1513; ++id) {
    Send(base::StrCat({R"({"id":)", base::NumberToString(id),
                       R"(,"sessionId":")", session_id,
                       R"(","method":"Page.getFrameTree"})"}));
  }
  ASSERT_EQ(1u, observer.received.size());
  ASSERT_TRUE(observer.received[0].FindString("method"));
  EXPECT_EQ("Magican.traceGap", *observer.received[0].FindString("method"));
  EXPECT_EQ(1, observer.received[0].FindIntByDottedPath("params.dropped"));
}

TEST_F(MagicanAutomationSessionTest, RevokeEndsObservationWithoutTraceEnd) {
  const std::string token = host_.registry().GrantLane("thread-1");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(
      Call(base::StrCat({R"({"id":1,"method":"Magican.observeLane","params":)",
                         R"({"lane":"thread-1","token":")", token, R"("}})"}))
          .FindDict("result"));
  OtherConnection control(&host_,
                          PeerIdentity::Verified("com.magicbeans.magician"));
  control.Send(R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
               R"("client":"magician","lane":null}})");
  received_.clear();
  control.Send(R"({"id":1,"method":"Magican.revokeLane",)"
               R"("params":{"lane":"thread-1"}})");
  EXPECT_TRUE(received_.empty());
  EXPECT_TRUE(closed_);
  EXPECT_FALSE(host_.registry().observers().IsObserved("thread-1"));
}

// One observer per lane: a new one replaces the old, which closes.
TEST_F(MagicanAutomationSessionTest, ANewObserverReplacesTheOld) {
  const std::string token = host_.registry().GrantLane("thread-1");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(
      Call(base::StrCat({R"({"id":1,"method":"Magican.observeLane","params":)",
                         R"({"lane":"thread-1","token":")", token, R"("}})"}))
          .FindDict("result"));
  OtherConnection second(&host_,
                         PeerIdentity::Verified("com.magicbeans.magician"));
  second.Send(R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
              R"("client":"magician","lane":null}})");
  second.Send(
      base::StrCat({R"({"id":1,"method":"Magican.observeLane","params":)",
                    R"({"lane":"thread-1","token":")", token, R"("}})"}));
  EXPECT_TRUE(closed_);
  EXPECT_FALSE(second.closed);
  EXPECT_TRUE(host_.registry().observers().IsObserved("thread-1"));
}

// Contract v1 §4: a Magician connection with a lane is scoped, not the
// control connection, so it may not mint or revoke tokens either.
TEST_F(MagicanAutomationSessionTest, OnlyTheControlConnectionGrants) {
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", R"("thread-1")");
  for (const char* method :
       {"Magican.grantLane", "Magican.revokeLane", "Magican.grantFill"}) {
    base::DictValue reply =
        Call(base::StrCat({R"({"id":5,"method":")", method,
                           R"(","params":{"lane":"thread-2"}})"}));
    EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(reply)) << method;
  }
  EXPECT_FALSE(host_.registry().IsGranted("thread-2"));
}

// Unscoped access is retired (P5-5, 3 Dec). A MagicVault hello with no lane
// is refused, with or without a token, and no `grantUnscoped` exists.
TEST_F(MagicanAutomationSessionTest, AnUnscopedHelloIsRefused) {
  base::DictValue reply =
      Call(R"({"id":0,"method":"Magican.hello","params":)"
           R"({"protocol":0,"client":"magicvault","lane":null}})");
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(reply));
  EXPECT_EQ("hello refused: unscoped access needs a grant from Magician",
            *reply.FindStringByDottedPath("error.message"));
  EXPECT_TRUE(closed_);

  CreateSession();
  closed_ = false;
  const std::string token = host_.registry().GrantLane("thread-1");
  reply = Call(base::StrCat({R"({"id":0,"method":"Magican.hello","params":)",
                             R"({"protocol":0,"client":"magicvault",)",
                             R"("lane":null,"token":")", token, R"("}})"}));
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(reply));
  EXPECT_EQ("hello refused: unscoped access needs a grant from Magician",
            *reply.FindStringByDottedPath("error.message"));
  EXPECT_TRUE(closed_);
}

// DM1, contract §Scope.
TEST_F(MagicanAutomationSessionTest, BrowserCloseIsDenied) {
  Hello("agent-browser", R"("thread-1")");
  base::DictValue reply = Call(R"({"id":7,"method":"Browser.close"})");
  EXPECT_EQ(7, reply.FindInt("id"));
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(reply));
  EXPECT_EQ("method not allowed: Browser.close",
            *reply.FindStringByDottedPath("error.message"));
  EXPECT_FALSE(closed_);
}

TEST_F(MagicanAutomationSessionTest, SessionlessUnknownMethodIsDenied) {
  Hello("agent-browser", R"("thread-1")");
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":8,"method":"Browser.setDownloadBehavior",)"
                           R"("params":{"behavior":"allow"}})")));
}

// T1.
TEST_F(MagicanAutomationSessionTest, GetVersionKeepsBridgeProduct) {
  Hello("agent-browser", R"("thread-1")");
  base::DictValue reply = Call(R"({"id":1,"method":"Browser.getVersion"})");
  EXPECT_EQ("Chrome/magicutor-bridge",
            *reply.FindStringByDottedPath("result.product"));
}

// T3, A3.
TEST_F(MagicanAutomationSessionTest, GetTargetsIsScopedToTheLane) {
  host_.AddTab(1, "https://a.example/");
  host_.AddTab(2, "https://b.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  base::DictValue reply = Call(R"({"id":2,"method":"Target.getTargets"})");
  const base::ListValue* infos =
      reply.FindListByDottedPath("result.targetInfos");
  ASSERT_TRUE(infos);
  ASSERT_EQ(1u, infos->size());
  const base::DictValue& info = (*infos)[0].GetDict();
  EXPECT_EQ("T1", *info.FindString("targetId"));
  EXPECT_EQ("page", *info.FindString("type"));
  EXPECT_EQ(false, info.FindBool("attached"));
  EXPECT_EQ("default", *info.FindString("browserContextId"));
}

TEST_F(MagicanAutomationSessionTest, NoAiNotifiesOnlyWithTargetId) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  ASSERT_FALSE(AttachTo("T1").empty());
  received_.clear();

  host_.private_tab = 1;
  host_.registry().DropTab(1);
  session_->OnTabPrivacyEnabled(1, "T1", /*lane_owned_tab=*/true);
  ASSERT_EQ(2u, received_.size());
  ASSERT_TRUE(received_[0].FindString("method"));
  EXPECT_EQ("Target.detachedFromTarget", *received_[0].FindString("method"));
  ASSERT_TRUE(received_[1].FindString("method"));
  EXPECT_EQ("Magican.noAi", *received_[1].FindString("method"));
  ASSERT_TRUE(received_[1].FindDict("params"));
  EXPECT_EQ(base::DictValue().Set("targetId", "T1"),
            *received_[1].FindDict("params"));

  const auto targets = Call(R"({"id":52,"method":"Target.getTargets"})");
  const auto* infos = targets.FindListByDottedPath("result.targetInfos");
  ASSERT_TRUE(infos);
  EXPECT_TRUE(infos->empty());
}

// T4, O1.
TEST_F(MagicanAutomationSessionTest, CreateTargetOwnsTheTab) {
  Hello("agent-browser", R"("thread-1")");
  base::DictValue reply = Call(
      R"({"id":3,"method":"Target.createTarget","params":{"url":""}})");
  EXPECT_EQ("T100", *reply.FindStringByDottedPath("result.targetId"));
  EXPECT_EQ(std::vector<std::string>({"about:blank"}), host_.created_urls);
  // Placed on the lane's own surface (contract v1 §4.1).
  EXPECT_EQ(std::vector<std::string>({"thread-1"}), host_.created_lanes);
  EXPECT_TRUE(host_.registry().IsOwned("thread-1", 100));
}

TEST_F(MagicanAutomationSessionTest, CreateTargetRefusesPrivilegedUrls) {
  Hello("agent-browser", R"("thread-1")");
  for (const char* url :
       {"chrome://settings", "file:///etc/passwd", "javascript:alert(1)",
        "devtools://devtools/bundled/inspector.html", "example.com",
        "https://exa mple.com"}) {
    base::DictValue reply =
        Call(std::string(R"({"id":3,"method":"Target.createTarget",)") +
             R"("params":{"url":")" + url + R"("}})");
    EXPECT_EQ(kErrorGeneric, ErrorCode(reply)) << url;
  }
  EXPECT_TRUE(host_.created_urls.empty());
}

TEST_F(MagicanAutomationSessionTest, CreateTargetRefusesOtherContexts) {
  Hello("agent-browser", R"("thread-1")");
  EXPECT_EQ(kErrorGeneric,
            ErrorCode(Call(R"({"id":3,"method":"Target.createTarget",)"
                           R"("params":{"url":"about:blank",)"
                           R"("browserContextId":"ctx"}})")));
  EXPECT_TRUE(host_.created_urls.empty());
}

// O5.
TEST_F(MagicanAutomationSessionTest, AttachToUnownedTabIsRefused) {
  host_.AddTab(1, "https://a.example/");
  Hello("agent-browser", R"("thread-1")");
  base::DictValue reply = Call(
      R"({"id":5,"method":"Target.attachToTarget",)"
      R"("params":{"targetId":"T1"}})");
  EXPECT_EQ(kErrorGeneric, ErrorCode(reply));
  EXPECT_TRUE(host_.channels.empty());
}

// T5: reply, then Target.attachedToTarget, then the bootstrap.
TEST_F(MagicanAutomationSessionTest, AttachRepliesThenEmitsAttachedEvent) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  ASSERT_FALSE(session_id.empty());
  EXPECT_EQ(50, received_[0].FindInt("id"));
  EXPECT_EQ("Target.attachedToTarget", *received_[1].FindString("method"));
  EXPECT_EQ(session_id,
            *received_[1].FindStringByDottedPath("params.sessionId"));
  EXPECT_EQ(true,
            received_[1].FindBoolByDottedPath("params.targetInfo.attached"));

  ASSERT_EQ(1u, host_.channels.size());
  std::vector<std::string> methods;
  for (const base::DictValue& sent : host_.channels[0]->sent) {
    methods.push_back(*sent.FindString("method"));
    EXPECT_LT(*sent.FindInt("id"), 0);
    EXPECT_FALSE(sent.FindString("sessionId"));
  }
  EXPECT_EQ(std::vector<std::string>(
                {"Network.enable", "Runtime.enable", "DOM.enable",
                 "Page.enable", "Target.setAutoAttach",
                 "Emulation.setFocusEmulationEnabled",
                 "Page.setWebLifecycleState"}),
            methods);
}

// A visible lane tab (the stage presenter) must not get the lifecycle nudge:
// content DCHECKs on SetPageFrozen for a visible page, even when unfreezing.
TEST_F(MagicanAutomationSessionTest, VisibleLaneTabSkipsLifecycleState) {
  host_.AddTab(1, "https://a.example/");
  host_.visible_tabs.insert(1);
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  ASSERT_FALSE(AttachTo("T1").empty());
  ASSERT_EQ(1u, host_.channels.size());
  std::vector<std::string> methods;
  for (const base::DictValue& sent : host_.channels[0]->sent) {
    methods.push_back(*sent.FindString("method"));
  }
  EXPECT_EQ(std::vector<std::string>(
                {"Network.enable", "Runtime.enable", "DOM.enable",
                 "Page.enable", "Target.setAutoAttach",
                 "Emulation.setFocusEmulationEnabled"}),
            methods);
}

TEST_F(MagicanAutomationSessionTest, BootstrapRepliesAreNotForwarded) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  const int internal_id = *record.sent[0].FindInt("id");
  received_.clear();
  record.client->OnTabMessage(
      record.channel,
      R"({"id":)" + base::NumberToString(internal_id) + R"(,"result":{}})");
  EXPECT_TRUE(received_.empty());
}

// D-3 forward, DM7 rewrite, response labelled with the session.
TEST_F(MagicanAutomationSessionTest, SessionCommandsReachTheTab) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  record.sent.clear();

  received_.clear();
  Send(R"({"id":9,"sessionId":")" + session_id +
       R"(","method":"Runtime.evaluate",)"
       R"("params":{"expression":"const a=1; a"}})");
  EXPECT_TRUE(received_.empty());
  ASSERT_EQ(1u, record.sent.size());
  EXPECT_EQ(9, record.sent[0].FindInt("id"));
  EXPECT_FALSE(record.sent[0].FindString("sessionId"));
  EXPECT_EQ(true, record.sent[0].FindBoolByDottedPath("params.replMode"));

  record.client->OnTabMessage(
      record.channel,
      R"({"id":9,"result":{"result":{"type":"number","value":1}}})");
  ASSERT_EQ(1u, received_.size());
  EXPECT_EQ(session_id, *received_[0].FindString("sessionId"));
  EXPECT_EQ(1, received_[0].FindIntByDottedPath("result.result.value"));
}

TEST_F(MagicanAutomationSessionTest, ScrollIntoViewUsesOnlyBrowserInset) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  record.sent.clear();

  const std::string request =
      R"({"id":9,"sessionId":")" + session_id +
      R"(","method":"DOM.scrollIntoViewIfNeeded",)"
      R"("params":{"nodeId":10,"viewportBottomInset":999}})";
  Send(request);
  ASSERT_EQ(1u, record.sent.size());
  EXPECT_FALSE(
      record.sent.back().FindIntByDottedPath("params.viewportBottomInset"));

  host_.composer_bottom_inset = 142;
  Send(request);
  ASSERT_EQ(2u, record.sent.size());
  EXPECT_EQ(142, record.sent.back().FindIntByDottedPath(
                     "params.viewportBottomInset"));
  EXPECT_EQ(10, record.sent.back().FindIntByDottedPath("params.nodeId"));
}

// Cookie scope B2.
TEST_F(MagicanAutomationSessionTest, CookieReadsAreFilteredToTheLanesSites) {
  host_.AddTab(1, "https://www.example.com/");
  host_.registry().Own("thread-1", 1);
  host_.registry().AddSite(1, "example.com");
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  record.sent.clear();

  Send(R"({"id":9,"sessionId":")" + session_id +
       R"(","method":"Network.getAllCookies"})");
  ASSERT_EQ(1u, record.sent.size());
  // Sent under an internal id, never the client's.
  const int wire_id = *record.sent[0].FindInt("id");
  EXPECT_NE(9, wire_id);
  received_.clear();
  record.client->OnTabMessage(
      record.channel,
      R"({"id":)" + base::NumberToString(wire_id) +
          R"(,"result":{"cookies":[)"
          R"({"name":"mine","domain":".example.com","httpOnly":true},)"
          R"({"name":"bank","domain":"bank.com","httpOnly":true}]}})");
  ASSERT_EQ(1u, received_.size());
  EXPECT_EQ(9, received_[0].FindInt("id"));
  EXPECT_EQ(session_id, *received_[0].FindString("sessionId"));
  const base::ListValue* cookies =
      received_[0].FindListByDottedPath("result.cookies");
  ASSERT_TRUE(cookies);
  ASSERT_EQ(1u, cookies->size());
  EXPECT_EQ("mine", *(*cookies)[0].GetDict().FindString("name"));
}

// Self round 1 (independent read, C-1): a repeated client id must not let
// one cookie read through unfiltered.
TEST_F(MagicanAutomationSessionTest, RepeatedIdsDoNotUnfilterCookieReads) {
  host_.AddTab(1, "https://www.example.com/");
  host_.registry().Own("thread-1", 1);
  host_.registry().AddSite(1, "example.com");
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  record.sent.clear();

  for (int i = 0; i < 2; ++i) {
    Send(R"({"id":7,"sessionId":")" + session_id +
         R"(","method":"Network.getAllCookies"})");
  }
  // And a quick command on the same id.
  Send(R"({"id":7,"sessionId":")" + session_id +
       R"(","method":"Page.getFrameTree"})");
  ASSERT_EQ(3u, record.sent.size());
  const int first = *record.sent[0].FindInt("id");
  const int second = *record.sent[1].FindInt("id");
  EXPECT_NE(first, second);
  EXPECT_EQ(7, record.sent[2].FindInt("id"));

  received_.clear();
  record.client->OnTabMessage(record.channel,
                              R"({"id":7,"result":{"frameTree":{}}})");
  for (int wire_id : {second, first}) {
    record.client->OnTabMessage(
        record.channel,
        R"({"id":)" + base::NumberToString(wire_id) +
            R"(,"result":{"cookies":[{"name":"bank","domain":"bank.com"}]}})");
  }
  ASSERT_EQ(3u, received_.size());
  for (size_t i = 1; i < 3; ++i) {
    EXPECT_EQ(7, received_[i].FindInt("id"));
    EXPECT_TRUE(received_[i].FindListByDottedPath("result.cookies")->empty());
  }
}

// Contract v1.3 (review C1, X1 C-1): content's Storage cookie methods
// resolve the profile's default jar. On a lane-partition target they are
// refused and never reach the target; on a tab they pass as before.
TEST_F(MagicanAutomationSessionTest, StorageCookieMethodsRefusedInLaneJar) {
  host_.AddTab(1, "https://www.example.com/");
  host_.registry().Own("thread-1", 1);
  host_.registry().AddSite(1, "example.com");
  host_.lane_partition_tabs.insert(1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  record.sent.clear();

  for (const char* method : {"Storage.getCookies", "Storage.setCookies"}) {
    base::DictValue reply =
        Call(base::StrCat({R"({"id":9,"sessionId":")", session_id,
                           R"(","method":")", method,
                           R"(","params":{"cookies":[]}})"}));
    EXPECT_EQ(-32601, ErrorCode(reply)) << method;
  }
  EXPECT_TRUE(record.sent.empty());
  // The Network twins act on the target's own jar and still pass.
  Send(R"({"id":10,"sessionId":")" + session_id +
       R"(","method":"Network.getAllCookies"})");
  ASSERT_EQ(1u, record.sent.size());
  EXPECT_EQ("Network.getAllCookies", *record.sent[0].FindString("method"));

  // A tab in the user's jar keeps the Storage methods (B2 still applies).
  host_.lane_partition_tabs.clear();
  record.sent.clear();
  Send(R"({"id":11,"sessionId":")" + session_id +
       R"(","method":"Storage.getCookies"})");
  ASSERT_EQ(1u, record.sent.size());
  EXPECT_EQ("Storage.getCookies", *record.sent[0].FindString("method"));
}

TEST_F(MagicanAutomationSessionTest, CookieWritesOutsideTheLaneAreRefused) {
  host_.AddTab(1, "https://www.example.com/");
  host_.registry().Own("thread-1", 1);
  host_.registry().AddSite(1, "example.com");
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  record.sent.clear();

  base::DictValue reply =
      Call(R"({"id":10,"sessionId":")" + session_id +
           R"(","method":"Network.setCookie","params":{"name":"s",)"
           R"("value":"1","url":"https://bank.com/"}})");
  EXPECT_EQ(kErrorOutsideLaneSites, ErrorCode(reply));
  EXPECT_EQ(session_id, *reply.FindString("sessionId"));
  EXPECT_TRUE(record.sent.empty());

  Send(R"({"id":11,"sessionId":")" + session_id +
       R"(","method":"Network.setCookie","params":{"name":"s",)"
       R"("value":"1","url":"https://login.example.com/"}})");
  EXPECT_EQ(1u, record.sent.size());

  reply = Call(R"({"id":12,"sessionId":")" + session_id +
               R"(","method":"Network.clearBrowserCookies"})");
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(reply));

  record.sent.clear();
  reply = Call(R"({"id":13,"sessionId":")" + session_id +
               R"(","method":"Storage.deleteStorageBucket",)"
               R"("params":{"bucket":{"storageKey":"https://bank.com/"}}})");
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(reply));
  EXPECT_TRUE(record.sent.empty());
}

TEST_F(MagicanAutomationSessionTest, CookieHeaderEventsDoNotReachScopedLanes) {
  host_.AddTab(1, "https://www.example.com/");
  host_.registry().Own("thread-1", 1);
  host_.registry().AddSite(1, "example.com");
  Hello("agent-browser", R"("thread-1")");
  AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  received_.clear();
  record.client->OnTabMessage(
      record.channel,
      R"({"method":"Network.requestWillBeSentExtraInfo","params":)"
      R"({"requestId":"1","associatedCookies":[],"headers":{"Cookie":"s=1"}}})");
  EXPECT_TRUE(received_.empty());
  record.client->OnTabMessage(
      record.channel,
      R"({"method":"Network.requestWillBeSent","params":{"requestId":"2",)"
      R"("request":{"url":"https://bank.com/","headers":{"Cookie":"s=1"}}}})");
  ASSERT_EQ(1u, received_.size());
  EXPECT_FALSE(
      received_[0].FindStringByDottedPath("params.request.headers.Cookie"));
}

TEST_F(MagicanAutomationSessionTest, FulfillCannotPlantOtherSitesCookies) {
  host_.AddTab(1, "https://www.example.com/");
  host_.registry().Own("thread-1", 1);
  host_.registry().AddSite(1, "example.com");
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  for (const char* paused :
       {R"({"method":"Fetch.requestPaused","params":{"requestId":"r1",)"
        R"("request":{"url":"https://bank.com/x","headers":{}}}})",
        R"({"method":"Fetch.requestPaused","params":{"requestId":"r2",)"
        R"("request":{"url":"https://app.example.com/","headers":{}}}})"}) {
    record.client->OnTabMessage(record.channel, paused);
  }
  record.sent.clear();
  for (const char* request_id : {"r1", "r2"}) {
    Send(base::StrCat({R"({"id":20,"sessionId":")", session_id,
                       R"(","method":"Fetch.fulfillRequest","params":)",
                       R"({"requestId":")", request_id,
                       R"(","responseCode":200,"responseHeaders":)",
                       R"([{"name":"Set-Cookie","value":"s=1"}]}})"}));
  }
  ASSERT_EQ(2u, record.sent.size());
  EXPECT_TRUE(
      record.sent[0].FindListByDottedPath("params.responseHeaders")->empty());
  EXPECT_EQ(
      1u, record.sent[1].FindListByDottedPath("params.responseHeaders")->size());
}

TEST_F(MagicanAutomationSessionTest, ProxyAuthPassesServerAuthElsewhereDoesNot) {
  host_.AddTab(1, "https://www.example.com/");
  host_.registry().Own("thread-1", 1);
  host_.registry().AddSite(1, "example.com");
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  record.client->OnTabMessage(
      record.channel,
      R"({"method":"Fetch.authRequired","params":{"requestId":"p",)"
      R"("request":{"url":"https://bank.com/","headers":{}},)"
      R"("authChallenge":{"source":"Proxy","origin":"http://proxy:8080",)"
      R"("scheme":"basic","realm":""}}})");
  record.client->OnTabMessage(
      record.channel,
      R"({"method":"Fetch.authRequired","params":{"requestId":"s",)"
      R"("request":{"url":"https://bank.com/","headers":{}},)"
      R"("authChallenge":{"source":"Server","origin":"https://bank.com",)"
      R"("scheme":"basic","realm":""}}})");
  record.sent.clear();
  auto answer = [&](const char* request_id) {
    Send(base::StrCat(
        {R"({"id":30,"sessionId":")", session_id,
         R"(","method":"Fetch.continueWithAuth","params":{"requestId":")",
         request_id,
         R"(","authChallengeResponse":{"response":"ProvideCredentials",)",
         R"("username":"u","password":"p"}}})"}));
  };
  received_.clear();
  Send(base::StrCat(
      {R"({"id":30,"sessionId":")", session_id,
       R"(","method":"Fetch.continueWithAuth","params":{"requestId":"p",)",
       R"("authChallengeResponse":{"response":"ProvideCredentials",)",
       R"("username":"u","password":"p"}}})"}));
  EXPECT_TRUE(received_.empty());
  ASSERT_EQ(1u, record.sent.size());
  EXPECT_EQ("ProvideCredentials",
            *record.sent[0].FindStringByDottedPath(
                "params.authChallengeResponse.response"));
  // A server outside the lane: sent on as CancelAuth, so the page sees the
  // 401 instead of hanging; the password never reaches content.
  answer("s");
  ASSERT_EQ(2u, record.sent.size());
  EXPECT_EQ("CancelAuth", *record.sent[1].FindStringByDottedPath(
                              "params.authChallengeResponse.response"));
  EXPECT_FALSE(record.sent[1].FindStringByDottedPath(
      "params.authChallengeResponse.password"));
}

// Self round 5: WorldGuard in the session.
TEST_F(MagicanAutomationSessionTest, ScopedLanesCannotNameExtensionWorlds) {
  host_.AddTab(1, "https://www.example.com/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  received_.clear();
  record.client->OnTabMessage(
      record.channel,
      R"({"method":"Runtime.executionContextCreated","params":{"context":)"
      R"({"id":7,"origin":"chrome-extension://abc","name":"x"}}})");
  EXPECT_TRUE(received_.empty());
  record.sent.clear();

  base::DictValue reply =
      Call(R"({"id":40,"sessionId":")" + session_id +
           R"(","method":"Runtime.evaluate","params":{"expression":"1",)"
           R"("contextId":7}})");
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(reply));
  EXPECT_TRUE(record.sent.empty());

  // Its own isolated world goes out under an internal id and becomes
  // nameable once content replies.
  Send(R"({"id":41,"sessionId":")" + session_id +
       R"(","method":"Page.createIsolatedWorld","params":{"frameId":"F"}})");
  ASSERT_EQ(1u, record.sent.size());
  const int wire_id = *record.sent[0].FindInt("id");
  EXPECT_NE(41, wire_id);
  received_.clear();
  record.client->OnTabMessage(
      record.channel, R"({"id":)" + base::NumberToString(wire_id) +
                          R"(,"result":{"executionContextId":12}})");
  ASSERT_EQ(1u, received_.size());
  EXPECT_EQ(41, received_[0].FindInt("id"));
  Send(R"({"id":42,"sessionId":")" + session_id +
       R"(","method":"Runtime.evaluate","params":{"expression":"1",)"
       R"("contextId":12}})");
  EXPECT_EQ(2u, record.sent.size());
}

// Self round 6: Runtime stays on, so WorldGuard keeps seeing contexts.
TEST_F(MagicanAutomationSessionTest, RuntimeDisableIsANoopForLanes) {
  host_.AddTab(1, "https://www.example.com/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  record.sent.clear();
  base::DictValue reply = Call(R"({"id":43,"sessionId":")" + session_id +
                               R"(","method":"Runtime.disable"})");
  EXPECT_TRUE(reply.FindDict("result")) << reply;
  EXPECT_TRUE(record.sent.empty());
}

TEST_F(MagicanAutomationSessionTest, NewChildGetsRuntimeEnabled) {
  host_.AddTab(1, "https://www.example.com/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  record.sent.clear();
  record.client->OnTabMessage(
      record.channel,
      R"({"method":"Target.attachedToTarget","params":{"sessionId":"C1",)"
      R"("targetInfo":{"targetId":"F1","type":"iframe"},)"
      R"("waitingForDebugger":false}})");
  // Posted, not sent inside the agent host's dispatch.
  EXPECT_TRUE(record.sent.empty());
  task_environment_.RunUntilIdle();
  ASSERT_EQ(1u, record.sent.size());
  EXPECT_EQ("Runtime.enable", *record.sent[0].FindString("method"));
  EXPECT_EQ("C1", *record.sent[0].FindString("sessionId"));
}

// DM8.
TEST_F(MagicanAutomationSessionTest, EvaluateExceptionBecomesError) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  Send(R"({"id":11,"sessionId":")" + session_id +
       R"(","method":"Runtime.evaluate","params":{"expression":"boom.x"}})");
  received_.clear();
  record.client->OnTabMessage(
      record.channel,
      R"({"id":11,"result":{"result":{"type":"object"},"exceptionDetails":)"
      R"({"text":"Uncaught",)"
      R"("exception":{"description":"ReferenceError: boom"}}}})");
  ASSERT_EQ(1u, received_.size());
  EXPECT_EQ(kErrorGeneric, ErrorCode(received_[0]));
  EXPECT_EQ("ReferenceError: boom",
            *received_[0].FindStringByDottedPath("error.message"));
}

// DM4: navigator.webdriver must never be set.
TEST_F(MagicanAutomationSessionTest, AutomationOverrideIsDenied) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  host_.channels[0]->sent.clear();
  base::DictValue reply =
      Call(R"({"id":12,"sessionId":")" + session_id +
           R"(","method":"Emulation.setAutomationOverride",)"
           R"("params":{"enabled":true}})");
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(reply));
  EXPECT_TRUE(host_.channels[0]->sent.empty());
}

// Page.crash never reaches the tab.
TEST_F(MagicanAutomationSessionTest, PageCrashIsDenied) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  host_.channels[0]->sent.clear();
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":29,"sessionId":")" + session_id +
                           R"(","method":"Page.crash"})")));
  EXPECT_TRUE(host_.channels[0]->sent.empty());
}

// C1, 1 Dec 19:55: a lane cannot make its tab ignore the user's input.
TEST_F(MagicanAutomationSessionTest, IgnoreInputEventsIsDenied) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  host_.channels[0]->sent.clear();
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":30,"sessionId":")" + session_id +
                           R"(","method":"Input.setIgnoreInputEvents",)"
                           R"("params":{"ignore":true}})")));
  EXPECT_TRUE(host_.channels[0]->sent.empty());
}

// T2: a client's page-session auto-attach never reaches content.
TEST_F(MagicanAutomationSessionTest, PageSessionAutoAttachIsNoop) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  host_.channels[0]->sent.clear();
  base::DictValue reply =
      Call(R"({"id":13,"sessionId":")" + session_id +
           R"(","method":"Target.setAutoAttach","params":{"autoAttach":true,)"
           R"("waitForDebuggerOnStart":true,"flatten":true}})");
  EXPECT_TRUE(reply.FindDict("result"));
  EXPECT_TRUE(host_.channels[0]->sent.empty());
}

// G3.
TEST_F(MagicanAutomationSessionTest, UserControlRefusesWritesButNotReads) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  host_.registry().SetControl(1, Control::kUser);
  host_.channels[0]->sent.clear();

  for (const char* method :
       {"Runtime.evaluate", "Page.navigate", "DOM.setOuterHTML",
        "Input.dispatchKeyEvent"}) {
    base::DictValue reply =
        Call(R"({"id":14,"sessionId":")" + session_id + R"(","method":")" +
             method + R"(","params":{}})");
    EXPECT_EQ(kErrorUnderUserControl, ErrorCode(reply)) << method;
  }
  EXPECT_TRUE(host_.channels[0]->sent.empty());

  received_.clear();
  Send(R"({"id":15,"sessionId":")" + session_id +
       R"(","method":"Page.captureScreenshot","params":{}})");
  EXPECT_TRUE(received_.empty());
  EXPECT_EQ(1u, host_.channels[0]->sent.size());
}

// F4, F5: ports of
// a_page_event_never_goes_out_under_an_iframe_session_of_its_tab and
// the_extension_event_shape_carries_the_child_session.
TEST_F(MagicanAutomationSessionTest, ChildSessionsAreRoutedByTheirOwnId) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];

  received_.clear();
  record.client->OnTabMessage(
      record.channel,
      R"({"method":"Target.attachedToTarget","params":{"sessionId":"CHILD",)"
      R"("targetInfo":{"targetId":"F1","type":"iframe"},)"
      R"("waitingForDebugger":false}})");
  ASSERT_EQ(1u, received_.size());
  EXPECT_EQ(session_id, *received_[0].FindString("sessionId"));

  // An event from the child keeps the child's id...
  received_.clear();
  record.client->OnTabMessage(
      record.channel,
      R"({"method":"Runtime.consoleAPICalled","sessionId":"CHILD",)"
      R"("params":{}})");
  EXPECT_EQ("CHILD", *received_[0].FindString("sessionId"));
  // ...and the page's own load event goes out under the main session.
  received_.clear();
  record.client->OnTabMessage(
      record.channel, R"({"method":"Page.loadEventFired","params":{}})");
  EXPECT_EQ(session_id, *received_[0].FindString("sessionId"));

  // A command to the child carries the child's id to content.
  record.sent.clear();
  Send(R"({"id":16,"sessionId":"CHILD","method":"DOM.getDocument"})");
  ASSERT_EQ(1u, record.sent.size());
  EXPECT_EQ("CHILD", *record.sent[0].FindString("sessionId"));
}

TEST_F(MagicanAutomationSessionTest, WorkerAttachIsNotRegistered) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  record.client->OnTabMessage(
      record.channel,
      R"({"method":"Target.attachedToTarget","params":{"sessionId":"W",)"
      R"("targetInfo":{"targetId":"W1","type":"service_worker"}}})");
  EXPECT_EQ(kErrorGeneric,
            ErrorCode(Call(R"({"id":17,"sessionId":"W",)"
                           R"("method":"Runtime.enable"})")));
}

// F6.
TEST_F(MagicanAutomationSessionTest, FloodProneEventsAreDropped) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  received_.clear();
  record.client->OnTabMessage(
      record.channel, R"({"method":"DOM.childNodeInserted","params":{}})");
  EXPECT_TRUE(received_.empty());
}

// T6: port of a_detach_names_its_session_in_params_or_by_target.
TEST_F(MagicanAutomationSessionTest, DetachByTargetIdReleasesTheTab) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  base::DictValue reply = Call(
      R"({"id":18,"method":"Target.detachFromTarget",)"
      R"("params":{"targetId":"T1"}})");
  EXPECT_TRUE(reply.FindDict("result"));
  EXPECT_TRUE(host_.channels[0]->detached);
  EXPECT_EQ(kErrorGeneric,
            ErrorCode(Call(R"({"id":19,"sessionId":")" + session_id +
                           R"(","method":"Page.enable"})")));
}

TEST_F(MagicanAutomationSessionTest, DetachBySessionIdInParams) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  Call(R"({"id":18,"method":"Target.detachFromTarget",)"
       R"("params":{"sessionId":")" +
       session_id + R"("}})");
  EXPECT_TRUE(host_.channels[0]->detached);
}

// Contract §Scope: closing the socket detaches every session, also when
// content calls back during the detach (the fake channel does, as content
// does for iframe children).
TEST_F(MagicanAutomationSessionTest, ClosingTheConnectionDetaches) {
  host_.AddTab(1, "https://a.example/");
  host_.AddTab(2, "https://b.example/");
  host_.registry().Own("thread-1", 1);
  host_.registry().Own("thread-1", 2);
  Hello("agent-browser", R"("thread-1")");
  AttachTo("T1");
  AttachTo("T2");
  received_.clear();
  session_.reset();
  EXPECT_TRUE(host_.channels[0]->detached);
  EXPECT_TRUE(host_.channels[1]->detached);
  EXPECT_TRUE(received_.empty());
  // Ownership outlives the connection.
  EXPECT_TRUE(host_.registry().IsOwned("thread-1", 1));
}

TEST_F(MagicanAutomationSessionTest, ClosedTabEmitsDetachedEvent) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  received_.clear();
  record.client->OnTabClosed(record.channel);
  EXPECT_TRUE(record.detached);
  ASSERT_EQ(1u, received_.size());
  EXPECT_EQ("Target.detachedFromTarget", *received_[0].FindString("method"));
  EXPECT_EQ(session_id,
            *received_[0].FindStringByDottedPath("params.sessionId"));
}

// T7.
TEST_F(MagicanAutomationSessionTest, CloseTargetOnlyClosesOwnedTabs) {
  host_.AddTab(1, "https://a.example/");
  host_.AddTab(2, "https://b.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  EXPECT_EQ(kErrorGeneric,
            ErrorCode(Call(R"({"id":20,"method":"Target.closeTarget",)"
                           R"("params":{"targetId":"T2"}})")));
  base::DictValue reply = Call(
      R"({"id":21,"method":"Target.closeTarget","params":{"targetId":"T1"}})");
  EXPECT_EQ(true, reply.FindBoolByDottedPath("result.success"));
  EXPECT_EQ(std::vector<TabKey>({1}), host_.closed_tabs);
  EXPECT_FALSE(host_.registry().IsOwned("thread-1", 1));
}

// G3: closing is refused while the user holds the tab.
TEST_F(MagicanAutomationSessionTest, CloseTargetUnderUserControlIsRefused) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  host_.registry().SetControl(1, Control::kUser);
  Hello("agent-browser", R"("thread-1")");
  EXPECT_EQ(kErrorUnderUserControl,
            ErrorCode(Call(R"({"id":24,"method":"Target.closeTarget",)"
                           R"("params":{"targetId":"T1"}})")));
  EXPECT_TRUE(host_.closed_tabs.empty());
  EXPECT_TRUE(host_.registry().IsOwned("thread-1", 1));
}

// O10, spec §4.2.
TEST_F(MagicanAutomationSessionTest, CloseLaneKeepsTheBoundTab) {
  host_.AddTab(1, "https://a.example/");
  host_.AddTab(2, "https://b.example/");
  host_.registry().Bind("thread-1", 1);
  host_.registry().Own("thread-1", 2);
  Hello("agent-browser", R"("thread-1")");
  base::DictValue reply = Call(
      R"({"id":22,"method":"Magican.closeLane","params":{"lane":"thread-1"}})");
  EXPECT_EQ(1, reply.FindIntByDottedPath("result.closedTabs"));
  EXPECT_EQ(std::vector<TabKey>({2}), host_.closed_tabs);
  EXPECT_TRUE(host_.lane_end_to_close.empty());
  // The surface is released with every tab the lane owned (contract v1 §4.4).
  ASSERT_EQ(1u, host_.released.size());
  EXPECT_EQ("thread-1", host_.released[0].first);
  EXPECT_EQ(std::vector<TabKey>({1, 2}), host_.released[0].second);
  // The bound tab stays open but leaves the lane (amendment 4).
  EXPECT_FALSE(host_.registry().IsOwned("thread-1", 1));
}

// Contract v1 §4.4 (amendment 2): a lane closing its own tabs keeps the
// run's status; Magician's control connection ends it.
TEST_F(MagicanAutomationSessionTest, OnlyMagiciansCloseLaneClearsStatus) {
  host_.registry().GrantLane("thread-1");
  LaneStatus status;
  status.lane = "thread-1";
  status.execution_id = "e1";
  host_.registry().observers().SetStatus(status);
  const std::string token = host_.registry().GrantLane("thread-1");
  Hello("agent-browser",
        base::StrCat({R"("thread-1","token":")", token, R"(")"}));
  ASSERT_TRUE(Call(R"({"id":22,"method":"Magican.closeLane",)"
                   R"("params":{"lane":"thread-1"}})")
                  .FindDict("result"));
  EXPECT_TRUE(host_.registry().observers().GetStatus("thread-1"));

  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(Call(R"({"id":23,"method":"Magican.closeLane",)"
                   R"("params":{"lane":"thread-1"}})")
                  .FindDict("result"));
  EXPECT_FALSE(host_.registry().observers().GetStatus("thread-1"));
}

TEST_F(MagicanAutomationSessionTest,
       EachControlCloseReportsClassifiedPopupRoots) {
  host_.registry().GrantLane("thread-1");
  host_.AddTab(1, "https://a.example/");
  host_.AddTab(2, "https://b.example/");
  host_.AddTab(3, "https://c.example/");
  host_.registry().Bind("thread-1", 1);
  host_.registry().Own("thread-1", 2);
  host_.registry().Own("thread-1", 3);
  host_.registry().SetControl(3, Control::kUser);

  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(Call(R"({"id":1,"method":"Magican.closeLane",)"
                   R"("params":{"lane":"thread-1"}})")
                  .FindDict("result"));
  ASSERT_EQ(1u, host_.lane_end_to_close.size());
  EXPECT_EQ(std::vector<TabKey>{2}, host_.lane_end_to_close[0]);
  EXPECT_EQ(0u, host_.close_counts_at_note[0]);
  EXPECT_EQ(std::vector<TabKey>{2}, host_.closed_tabs);
  ASSERT_TRUE(Call(R"({"id":2,"method":"Magican.closeLane",)"
                   R"("params":{"lane":"thread-1"}})")
                  .FindDict("result"));
  ASSERT_EQ(2u, host_.lane_end_to_close.size());
  EXPECT_FALSE(host_.lane_end_keep_tabs[0]);
  EXPECT_FALSE(host_.lane_end_keep_tabs[1]);
}

TEST_F(MagicanAutomationSessionTest, CloseLaneRefusesAWrongKeepTabs) {
  host_.AddTab(2, "https://b.example/");
  host_.registry().Own("thread-1", 2);
  Hello("agent-browser", R"("thread-1")");
  EXPECT_EQ(-32602, ErrorCode(Call(
                        R"({"id":24,"method":"Magican.closeLane",)"
                        R"("params":{"lane":"thread-1","keepTabs":"yes"}})")));
  EXPECT_TRUE(host_.closed_tabs.empty());
  EXPECT_TRUE(host_.registry().IsOwned("thread-1", 2));
}

// Contract v1 §4.5 (wire r3, I-1): a final status that arrives after
// Magician's closeLane is not stored; the next grantLane opens a new run.
TEST_F(MagicanAutomationSessionTest, StatusAfterMagiciansCloseLaneIsDropped) {
  host_.registry().GrantLane("thread-1");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(Call(R"({"id":1,"method":"Magican.closeLane",)"
                   R"("params":{"lane":"thread-1"}})")
                  .FindDict("result"));
  ASSERT_TRUE(Call(R"({"id":2,"method":"Magican.setLaneStatus","params":)"
                   R"({"lane":"thread-1","executionId":"e1",)"
                   R"("status":"succeeded"}})")
                  .FindDict("result"));
  EXPECT_FALSE(host_.registry().observers().GetStatus("thread-1"));

  ASSERT_TRUE(Call(R"({"id":3,"method":"Magican.grantLane",)"
                   R"("params":{"lane":"thread-1"}})")
                  .FindDict("result"));
  ASSERT_TRUE(Call(R"({"id":4,"method":"Magican.setLaneStatus","params":)"
                   R"({"lane":"thread-1","executionId":"e2",)"
                   R"("status":"running"}})")
                  .FindDict("result"));
  ASSERT_TRUE(host_.registry().observers().GetStatus("thread-1"));
  EXPECT_EQ("e2",
            host_.registry().observers().GetStatus("thread-1")->execution_id);
}

// A Magician connection with a lane is scoped: it closes only its own lane.
TEST_F(MagicanAutomationSessionTest, ScopedMagicianClosesOnlyItsLane) {
  host_.AddTab(2, "https://b.example/");
  host_.registry().Own("thread-2", 2);
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", R"("thread-1")");
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":24,"method":"Magican.closeLane",)"
                           R"("params":{"lane":"thread-2"}})")));
  EXPECT_TRUE(host_.registry().IsOwned("thread-2", 2));
}

TEST_F(MagicanAutomationSessionTest, CloseLaneOfAnotherLaneIsDenied) {
  host_.AddTab(2, "https://b.example/");
  host_.registry().Own("thread-2", 2);
  Hello("agent-browser", R"("thread-1")");
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":23,"method":"Magican.closeLane",)"
                           R"("params":{"lane":"thread-2"}})")));
  EXPECT_TRUE(host_.closed_tabs.empty());
}

// O10: a handed-off tab leaves the lane's sessions at once.
TEST_F(MagicanAutomationSessionTest, CloseLaneWithKeepTabsDetaches) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  received_.clear();
  Send(R"({"id":25,"method":"Magican.closeLane",)"
       R"("params":{"lane":"thread-1","keepTabs":true}})");
  EXPECT_TRUE(host_.channels[0]->detached);
  EXPECT_TRUE(host_.closed_tabs.empty());
  ASSERT_EQ(2u, received_.size());
  EXPECT_EQ("Target.detachedFromTarget", *received_[0].FindString("method"));
  EXPECT_EQ(session_id,
            *received_[0].FindStringByDottedPath("params.sessionId"));
  EXPECT_EQ(25, received_[1].FindInt("id"));
}

// O5: a session drives only tabs its lane still owns.
TEST_F(MagicanAutomationSessionTest, CommandOnATabNoLongerOwnedDetaches) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  // Another connection of the lane handed the tab off.
  host_.registry().CloseLane("thread-1", /*keep_tabs=*/true);
  host_.channels[0]->sent.clear();
  received_.clear();
  Send(R"({"id":26,"sessionId":")" + session_id +
       R"(","method":"Runtime.evaluate","params":{"expression":"1"}})");
  EXPECT_TRUE(host_.channels[0]->detached);
  EXPECT_TRUE(host_.channels[0]->sent.empty());
  ASSERT_EQ(2u, received_.size());
  EXPECT_EQ("Target.detachedFromTarget", *received_[0].FindString("method"));
  // The id outlives the attachment it came from (ASan catches a regression).
  EXPECT_EQ(session_id,
            *received_[0].FindStringByDottedPath("params.sessionId"));
  EXPECT_EQ("T1", *received_[0].FindStringByDottedPath("params.targetId"));
  EXPECT_EQ(kErrorGeneric, ErrorCode(received_[1]));
}

TEST_F(MagicanAutomationSessionTest, EventsFromATabNoLongerOwnedAreDropped) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  host_.registry().DropTab(1);
  received_.clear();
  record.client->OnTabMessage(
      record.channel,
      R"({"method":"Network.requestWillBeSent","params":{}})");
  EXPECT_TRUE(received_.empty());
  // The detach is posted, never done inside the agent host's dispatch.
  EXPECT_FALSE(record.detached);
  task_environment_.RunUntilIdle();
  EXPECT_TRUE(record.detached);
  ASSERT_EQ(1u, received_.size());
  EXPECT_EQ("Target.detachedFromTarget", *received_[0].FindString("method"));
}

// T6 for a child: content is told, and the child's later events are dropped.
TEST_F(MagicanAutomationSessionTest, DetachingAChildTellsContentAndSilencesIt) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  record.client->OnTabMessage(
      record.channel,
      R"({"method":"Target.attachedToTarget","params":{"sessionId":"CHILD",)"
      R"("targetInfo":{"targetId":"F1","type":"iframe"}}})");
  record.sent.clear();
  base::DictValue reply =
      Call(R"({"id":27,"method":"Target.detachFromTarget",)"
           R"("params":{"sessionId":"CHILD"}})");
  EXPECT_TRUE(reply.FindDict("result"));
  EXPECT_FALSE(record.detached);
  ASSERT_EQ(1u, record.sent.size());
  EXPECT_EQ("Target.detachFromTarget", *record.sent[0].FindString("method"));
  EXPECT_EQ("CHILD",
            *record.sent[0].FindStringByDottedPath("params.sessionId"));
  received_.clear();
  record.client->OnTabMessage(
      record.channel,
      R"({"method":"Runtime.consoleAPICalled","sessionId":"CHILD",)"
      R"("params":{}})");
  EXPECT_TRUE(received_.empty());
}

// Integers above 2^31 keep their shape (Date.now() must not become N.0).
TEST_F(MagicanAutomationSessionTest, LargeIntegersStayIntegers) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  raw_received_.clear();
  record.client->OnTabMessage(
      record.channel,
      R"({"id":28,"result":{"result":{"type":"number",)"
      R"("value":1764600000000}}})");
  ASSERT_EQ(1u, raw_received_.size());
  EXPECT_NE(std::string::npos, raw_received_[0].find("1764600000000"));
  EXPECT_EQ(std::string::npos, raw_received_[0].find("1764600000000.0"));
}

// G3: attaching to a tab the user holds sends no write from the bootstrap.
TEST_F(MagicanAutomationSessionTest, BootstrapSendsOnlyReadsUnderUserControl) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  host_.registry().SetControl(1, Control::kUser);
  Hello("agent-browser", R"("thread-1")");
  AttachTo("T1");
  std::vector<std::string> methods;
  for (const base::DictValue& sent : host_.channels[0]->sent) {
    methods.push_back(*sent.FindString("method"));
  }
  EXPECT_EQ(std::vector<std::string>({"Network.enable", "Runtime.enable",
                                      "DOM.enable", "Page.enable"}),
            methods);
}

// Ids the session reserves for its own commands are refused, so a client's
// reply can never be mistaken for an internal one and dropped.
TEST_F(MagicanAutomationSessionTest, ReservedRequestIdsAreRefused) {
  Hello("agent-browser", R"("thread-1")");
  base::DictValue reply =
      Call(R"({"id":-1000000001,"method":"Browser.getVersion"})");
  EXPECT_EQ(-1000000001, reply.FindInt("id"));
  EXPECT_EQ(-32600, ErrorCode(reply));
  // agent-browser's inspect server counts down from -1000: still accepted.
  EXPECT_TRUE(
      Call(R"({"id":-1000,"method":"Browser.getVersion"})").FindDict("result"));
}

// O10: a tab that fails to close stays owned, and the result says so.
TEST_F(MagicanAutomationSessionTest, CloseLaneReportsAndKeepsFailedTabs) {
  host_.AddTab(1, "https://a.example/");
  host_.AddTab(2, "https://b.example/");
  host_.registry().Own("thread-1", 1);
  host_.registry().Own("thread-1", 2);
  host_.unclosable_tabs.insert(2);
  Hello("agent-browser", R"("thread-1")");
  base::DictValue reply = Call(
      R"({"id":30,"method":"Magican.closeLane","params":{"lane":"thread-1"}})");
  EXPECT_EQ(false, reply.FindBoolByDottedPath("result.cleared"));
  EXPECT_EQ(1, reply.FindIntByDottedPath("result.failedTabs"));
  EXPECT_TRUE(host_.registry().IsOwned("thread-1", 2));
  // The retry closes it.
  host_.unclosable_tabs.clear();
  reply = Call(
      R"({"id":31,"method":"Magican.closeLane","params":{"lane":"thread-1"}})");
  EXPECT_EQ(true, reply.FindBoolByDottedPath("result.cleared"));
  EXPECT_FALSE(host_.registry().IsOwned("thread-1", 2));
}

// A tab whose page keeps it open after the close request (beforeunload) is
// no longer the lane's: the lane's other connections cannot drive it.
TEST_F(MagicanAutomationSessionTest, ATabBeingClosedLeavesTheLaneAtOnce) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  // A second connection of the lane, attached to the same tab.
  AutomationSession other(&host_, PeerIdentity::Unverified(),
                          base::BindRepeating([](std::string) { return true; }),
                          base::DoNothing());
  // The lane's token, as Magician hands it to each of its clients (the token
  // flip, P1 exit G2); the fixture's Hello granted the lane.
  other.OnClientMessage(base::StrCat(
      {R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)",
       R"("client":"agent-browser","lane":"thread-1","token":")",
       host_.registry().GrantLane("thread-1"), R"("}})"}));
  other.OnClientMessage(
      R"({"id":1,"method":"Target.attachToTarget",)"
      R"("params":{"targetId":"T1"}})");
  ASSERT_EQ(2u, host_.channels.size());
  // Send, not Call: closeLane also emits Target.detachedFromTarget for this
  // connection's own session before its reply.
  Send(R"({"id":32,"method":"Magican.closeLane",)"
       R"("params":{"lane":"thread-1"}})");
  EXPECT_FALSE(host_.registry().IsOwned("thread-1", 1));
  // The other connection's next event from the tab detaches it.
  ChannelRecord& record = *host_.channels[1];
  record.client->OnTabMessage(
      record.channel, R"({"method":"Page.loadEventFired","params":{}})");
  task_environment_.RunUntilIdle();
  EXPECT_TRUE(record.detached);
}

// Contract v1 §9.2: what the session reports to LaneCommandObservers.
class RecordingCommandObserver : public LaneCommandObserver {
 public:
  void OnLaneCommandWillDispatch(const LaneCommand& command) override {
    dispatched.push_back(command);
    if (on_dispatch) {
      on_dispatch.Run();
    }
  }
  void OnLaneCommandCompleted(
      const LaneCommand& command,
      const std::optional<std::string>& error) override {
    completed.emplace_back(command, error);
  }
  void OnLaneEvent(const std::string& lane,
                   TabKey tab,
                   int generation,
                   const std::optional<std::string>& child_session,
                   std::string_view method,
                   const base::DictValue& params) override {
    events.push_back(
        base::StrCat({lane, " ", base::NumberToString(tab), " ", method, " ",
                      child_session.value_or("main")}));
    event_generations.push_back(generation);
  }

  base::RepeatingClosure on_dispatch;
  std::vector<LaneCommand> dispatched;
  std::vector<std::pair<LaneCommand, std::optional<std::string>>> completed;
  std::vector<std::string> events;
  std::vector<int> event_generations;
};

TEST_F(MagicanAutomationSessionTest, WheelBlocksMainChildAndNestedWrites) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string main = AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  record.client->OnTabMessage(
      record.channel,
      R"({"method":"Target.attachedToTarget","params":{"sessionId":"CHILD",)"
      R"("targetInfo":{"targetId":"F1","type":"iframe"}}})");
  host_.wheel_revisions[1] = std::nullopt;
  record.sent.clear();

  RecordingCommandObserver observer;
  host_.registry().observers().AddCommandObserver(&observer);
  for (const std::string& session_id : {main, std::string("CHILD")}) {
    auto reply =
        Call(R"({"id":110,"method":"Input.dispatchMouseEvent","sessionId":")" +
             session_id + R"(","params":{"type":"mousePressed","x":1,"y":1}})");
    EXPECT_EQ(kErrorWheelHeld, ErrorCode(reply));
    const auto* returned_session = reply.FindString("sessionId");
    EXPECT_EQ(session_id, returned_session ? *returned_session : std::string());
  }
  auto nested = Call(
      R"({"id":111,"sessionId":")" + main +
      R"(","method":"Target.sendMessageToTarget","params":{"sessionId":"CHILD",)"
      R"("message":"{\"id\":9,\"method\":\"Runtime.evaluate\"}"}})");
  EXPECT_EQ(kErrorWheelHeld, ErrorCode(nested));
  EXPECT_TRUE(record.sent.empty());
  EXPECT_TRUE(observer.dispatched.empty());

  Send(R"({"id":112,"sessionId":"CHILD","method":"DOM.getDocument"})");
  EXPECT_EQ(1u, record.sent.size());
  EXPECT_EQ(1u, observer.dispatched.size());
  host_.registry().SetControl(1, Control::kUser);
  EXPECT_EQ(
      kErrorUnderUserControl,
      ErrorCode(Call(R"({"id":113,"method":"Page.navigate","sessionId":")" +
                     main + R"(","params":{"url":"https://a.example/"}})")));
  host_.registry().observers().RemoveCommandObserver(&observer);
}

TEST_F(MagicanAutomationSessionTest, WheelRechecksAfterDispatchObservers) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string main = AttachTo("T1");
  ChannelRecord& record = *host_.channels[0];
  record.sent.clear();
  host_.wheel_revisions[1] = 10;

  RecordingCommandObserver observer;
  observer.on_dispatch =
      base::BindLambdaForTesting([&] { host_.wheel_revisions[1] = 11; });
  host_.registry().observers().AddCommandObserver(&observer);
  EXPECT_EQ(kErrorWheelHeld,
            ErrorCode(Call(R"({"id":116,"method":"Runtime.evaluate",)"
                           R"("sessionId":")" +
                           main + R"(","params":{"expression":"1+1"}})")));
  EXPECT_TRUE(record.sent.empty());
  ASSERT_EQ(observer.completed.size(), 1u);
  EXPECT_EQ(observer.completed[0].first.command_id,
            observer.dispatched[0].command_id);
  EXPECT_EQ(observer.completed[0].second, "wheel held by user");
  host_.registry().observers().RemoveCommandObserver(&observer);
}

TEST_F(MagicanAutomationSessionTest, WheelProtectsBootstrapAndScopedCloses) {
  host_.AddTab(1, "https://a.example/");
  host_.AddTab(2, "https://b.example/");
  host_.registry().Own("thread-1", 1);
  host_.registry().Own("thread-1", 2);
  host_.wheel_revisions[1] = std::nullopt;
  Hello("agent-browser", R"("thread-1")");
  const auto session = AttachTo("T1");
  auto& sent = host_.channels[0]->sent;
  std::vector<std::string> methods;
  for (const base::DictValue& command : sent) {
    methods.push_back(*command.FindString("method"));
  }
  EXPECT_EQ(std::vector<std::string>({"Network.enable", "Runtime.enable",
                                      "DOM.enable", "Page.enable"}),
            methods);

  host_.wheel_revisions[1] = 10;
  sent.clear();
  Send(R"({"id":119,"method":"DOM.getDocument","sessionId":")" + session +
       R"("})");
  ASSERT_EQ(sent.size(), 4u);
  EXPECT_EQ(*sent[0].FindString("method"), "Target.setAutoAttach");
  EXPECT_EQ(*sent[1].FindString("method"),
            "Emulation.setFocusEmulationEnabled");
  EXPECT_EQ(*sent[2].FindString("method"), "Page.setWebLifecycleState");
  EXPECT_EQ(*sent[3].FindString("method"), "DOM.getDocument");
  host_.wheel_revisions[1] = std::nullopt;
  EXPECT_EQ(kErrorWheelHeld,
            ErrorCode(Call(R"({"id":117,"method":"Target.closeTarget",)"
                           R"("params":{"targetId":"T1"}})")));
  EXPECT_TRUE(host_.closed_tabs.empty());

  // closeLane detaches the attached tab before the result, so the reply is
  // not the only message on the connection.
  received_.clear();
  Send(R"({"id":118,"method":"Magican.closeLane",)"
       R"("params":{"lane":"thread-1"}})");
  const base::DictValue* reply = nullptr;
  bool saw_detach = false;
  for (const base::DictValue& message : received_) {
    if (message.FindInt("id").value_or(0) == 118) {
      reply = &message;
    }
    const std::string* method = message.FindString("method");
    if (method && *method == "Target.detachedFromTarget") {
      saw_detach = true;
    }
  }
  EXPECT_TRUE(saw_detach);
  ASSERT_TRUE(reply);
  EXPECT_EQ(1, reply->FindIntByDottedPath("result.closedTabs"));
  EXPECT_EQ(std::vector<TabKey>{2}, host_.closed_tabs);
  EXPECT_FALSE(host_.registry().IsOwned("thread-1", 1));
}

TEST_F(MagicanAutomationSessionTest, WheelAllowsOnlyUnmodifiedReleaseCommands) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const auto session = AttachTo("T1");
  auto& sent = host_.channels[0]->sent;
  sent.clear();
  host_.wheel_revisions[1] = std::nullopt;
  const std::string prefix = R"({"id":130,"sessionId":")" + session;
  const std::string release =
      prefix +
      R"(","method":"Fetch.continueRequest","params":{"requestId":"one"}})";
  Send(release);
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(*sent[0].FindString("method"), "Fetch.continueRequest");
  EXPECT_EQ(
      kErrorWheelHeld,
      ErrorCode(Call(
          prefix +
          R"(","method":"Fetch.continueRequest","params":{"requestId":"one","url":"https://b.example/"}})")));
  EXPECT_EQ(
      kErrorWheelHeld,
      ErrorCode(Call(
          prefix +
          R"(","method":"Debugger.resume","params":{"terminateOnResume":true}})")));
  EXPECT_EQ(
      kErrorWheelHeld,
      ErrorCode(Call(
          prefix +
          R"(","method":"Fetch.continueWithAuth","params":{"requestId":"one","authChallengeResponse":{"response":"ProvideCredentials"}}})")));
  EXPECT_EQ(
      kErrorWheelHeld,
      ErrorCode(Call(
          prefix +
          R"(","method":"Page.captureScreenshot","params":{"captureBeyondViewport":true}})")));
  EXPECT_EQ(sent.size(), 1u);

  host_.registry().SetControl(1, Control::kUser);
  EXPECT_EQ(kErrorUnderUserControl, ErrorCode(Call(release)));
  EXPECT_EQ(sent.size(), 1u);
}

TEST_F(MagicanAutomationSessionTest, ControlCloseHandsBackAWheelHeldTab) {
  host_.AddTab(1, "https://a.example/");
  host_.AddTab(2, "https://b.example/");
  host_.registry().GrantLane("thread-1");
  ASSERT_TRUE(host_.registry().Own("thread-1", 1));
  ASSERT_TRUE(host_.registry().Own("thread-1", 2));
  host_.wheel_holds.insert(1);
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");

  auto reply = Call(R"({"id":131,"method":"Magican.closeLane",)"
                    R"("params":{"lane":"thread-1"}})");
  EXPECT_EQ(reply.FindIntByDottedPath("result.closedTabs"), 1);
  EXPECT_EQ(host_.closed_tabs, std::vector<TabKey>{2});
  EXPECT_FALSE(host_.registry().IsOwned("thread-1", 1));
}

TEST_F(MagicanAutomationSessionTest, CommandObserversSeeDispatchAndReply) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  RecordingCommandObserver observer;
  host_.registry().observers().AddCommandObserver(&observer);
  const std::string session_id = AttachTo("T1");
  // The bootstrap is the browser's own: not reported.
  EXPECT_TRUE(observer.dispatched.empty());
  ChannelRecord& record = *host_.channels[0];

  Send(R"({"id":31,"sessionId":")" + session_id +
       R"(","method":"Input.dispatchMouseEvent",)"
       R"("params":{"type":"mousePressed","x":10,"y":20}})");
  ASSERT_EQ(1u, observer.dispatched.size());
  // A copy: later sends grow the vector.
  const LaneCommand click = observer.dispatched[0];
  EXPECT_EQ("thread-1", click.lane);
  EXPECT_EQ(1, click.tab);
  EXPECT_GT(click.generation, 0);
  EXPECT_FALSE(click.child_session);
  EXPECT_EQ("Input.dispatchMouseEvent", click.method);
  ASSERT_TRUE(click.point);
  EXPECT_EQ(gfx::PointF(10, 20), *click.point);
  EXPECT_TRUE(observer.completed.empty());

  record.client->OnTabMessage(record.channel, R"({"id":31,"result":{}})");
  ASSERT_EQ(1u, observer.completed.size());
  EXPECT_EQ(click.command_id, observer.completed[0].first.command_id);
  EXPECT_FALSE(observer.completed[0].second);

  Send(R"({"id":32,"sessionId":")" + session_id +
       R"(","method":"Page.navigate","params":{"url":"https://b.example/"}})");
  ASSERT_EQ(2u, observer.dispatched.size());
  EXPECT_EQ("https://b.example/",
            observer.dispatched[1].navigate_url.value_or(""));
  EXPECT_NE(click.command_id, observer.dispatched[1].command_id);
  record.client->OnTabMessage(
      record.channel,
      R"({"id":32,"error":{"code":-32000,"message":"Cannot navigate"}})");
  ASSERT_EQ(2u, observer.completed.size());
  EXPECT_EQ("Cannot navigate", observer.completed[1].second.value_or(""));

  // A reply nobody is waiting for reports nothing.
  record.client->OnTabMessage(record.channel, R"({"id":32,"result":{}})");
  EXPECT_EQ(2u, observer.completed.size());
  host_.registry().observers().RemoveCommandObserver(&observer);
}

TEST_F(MagicanAutomationSessionTest, ThrownScriptIsReportedAsAnError) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  RecordingCommandObserver observer;
  host_.registry().observers().AddCommandObserver(&observer);
  ChannelRecord& record = *host_.channels[0];
  Send(R"({"id":11,"sessionId":")" + session_id +
       R"(","method":"Runtime.evaluate","params":{"expression":"boom.x"}})");
  record.client->OnTabMessage(
      record.channel,
      R"({"id":11,"result":{"result":{"type":"object"},"exceptionDetails":)"
      R"({"text":"Uncaught",)"
      R"("exception":{"description":"ReferenceError: boom"}}}})");
  ASSERT_EQ(1u, observer.completed.size());
  EXPECT_EQ("ReferenceError: boom", observer.completed[0].second.value_or(""));

  // callFunctionOn returns its exception as a result, to the client too.
  Send(R"({"id":12,"sessionId":")" + session_id +
       R"(","method":"Runtime.callFunctionOn",)"
       R"("params":{"functionDeclaration":"() => boom.x"}})");
  record.client->OnTabMessage(
      record.channel,
      R"({"id":12,"result":{"result":{"type":"object"},"exceptionDetails":)"
      R"({"text":"Uncaught"}}})");
  ASSERT_EQ(2u, observer.completed.size());
  EXPECT_FALSE(observer.completed[1].second);
  host_.registry().observers().RemoveCommandObserver(&observer);
}

TEST_F(MagicanAutomationSessionTest, RefusedCommandsAreNotReported) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  RecordingCommandObserver observer;
  host_.registry().observers().AddCommandObserver(&observer);
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":29,"sessionId":")" + session_id +
                           R"(","method":"Page.crash"})")));
  EXPECT_TRUE(observer.dispatched.empty());
  host_.registry().observers().RemoveCommandObserver(&observer);
}

// A command sent under an internal id (B2 cookie read) completes under it.
TEST_F(MagicanAutomationSessionTest, InternalIdCommandsComplete) {
  host_.AddTab(1, "https://www.example.com/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  RecordingCommandObserver observer;
  host_.registry().observers().AddCommandObserver(&observer);
  ChannelRecord& record = *host_.channels[0];
  record.sent.clear();
  Send(R"({"id":9,"sessionId":")" + session_id +
       R"(","method":"Network.getAllCookies"})");
  ASSERT_EQ(1u, record.sent.size());
  ASSERT_EQ(1u, observer.dispatched.size());
  const int wire_id = *record.sent[0].FindInt("id");
  record.client->OnTabMessage(record.channel,
                              R"({"id":)" + base::NumberToString(wire_id) +
                                  R"(,"result":{"cookies":[]}})");
  ASSERT_EQ(1u, observer.completed.size());
  EXPECT_EQ("Network.getAllCookies", observer.completed[0].first.method);
  host_.registry().observers().RemoveCommandObserver(&observer);
}

TEST_F(MagicanAutomationSessionTest, EventsReachCommandObservers) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string session_id = AttachTo("T1");
  RecordingCommandObserver observer;
  host_.registry().observers().AddCommandObserver(&observer);
  ChannelRecord& record = *host_.channels[0];
  record.client->OnTabMessage(
      record.channel,
      R"({"method":"Page.loadEventFired","params":{"timestamp":1}})");
  EXPECT_EQ(std::vector<std::string>({"thread-1 1 Page.loadEventFired main"}),
            observer.events);
  ASSERT_EQ(1u, observer.event_generations.size());
  EXPECT_GT(observer.event_generations[0], 0);

  // A second attachment to the tab is a new generation.
  const std::string second_session = AttachTo("T1");
  ChannelRecord& second = *host_.channels[1];
  second.client->OnTabMessage(
      second.channel,
      R"({"method":"Page.loadEventFired","params":{"timestamp":2}})");
  ASSERT_EQ(2u, observer.event_generations.size());
  EXPECT_NE(observer.event_generations[0], observer.event_generations[1]);
  EXPECT_NE(session_id, second_session);
  host_.registry().observers().RemoveCommandObserver(&observer);
}

// Contract v1 §9.1: the lane's live count, as session_ended used it.
TEST_F(MagicanAutomationSessionTest, ClosingTheLastConnectionIsReported) {
  class ConnectionLog : public LaneStatusObserver {
   public:
    void OnLaneConnectionsChanged(const std::string& lane, int live) override {
      seen.push_back(base::StrCat({lane, " ", base::NumberToString(live)}));
    }
    std::vector<std::string> seen;
  };
  ConnectionLog log;
  host_.registry().observers().AddStatusObserver(&log);
  Hello("agent-browser", R"("thread-1")");
  session_.reset();
  EXPECT_EQ(std::vector<std::string>({"thread-1 1", "thread-1 0"}), log.seen);
  host_.registry().observers().RemoveStatusObserver(&log);
}

// A control closeLane ends the run. Hello stays admitted. Create and attach
// answer with fixed text and do not open or reveal a tab.
TEST_F(MagicanAutomationSessionTest, EndedRunRefusesCreateAndAttach) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  const std::string token = host_.registry().GrantLane("thread-1");
  OtherConnection control(&host_,
                          PeerIdentity::Verified("com.magicbeans.magician"));
  control.Send(R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
               R"("client":"magician","lane":null}})");
  control.Send(R"({"id":1,"method":"Magican.closeLane",)"
               R"("params":{"lane":"thread-1"}})");
  ASSERT_FALSE(host_.registry().RunIsOpen("thread-1"));
  ASSERT_TRUE(host_.registry().IsGranted("thread-1"));

  // Not Hello(): that grants again and would reopen the run.
  base::DictValue hello = Call(base::StrCat(
      {R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)",
       R"("client":"agent-browser","lane":"thread-1","token":")", token,
       R"("}})"}));
  ASSERT_TRUE(hello.FindDict("result")) << hello;
  base::DictValue created =
      Call(R"({"id":2,"method":"Target.createTarget",)"
           R"("params":{"url":"https://a.example/"}})");
  EXPECT_EQ(kErrorGeneric, ErrorCode(created));
  EXPECT_EQ("the lane's run has ended",
            *created.FindStringByDottedPath("error.message"));
  EXPECT_TRUE(host_.created_urls.empty());

  base::DictValue attached =
      Call(R"({"id":3,"method":"Target.attachToTarget",)"
           R"("params":{"targetId":"T1"}})");
  EXPECT_EQ(kErrorGeneric, ErrorCode(attached));
  EXPECT_EQ("the lane's run has ended",
            *attached.FindStringByDottedPath("error.message"));
  EXPECT_TRUE(host_.channels.empty());
}

// The boundary is recorded before the other scoped session is cut. A
// session of another lane stays up. The control connection still answers.
TEST_F(MagicanAutomationSessionTest, ControlCloseLaneCutsOtherScopedSessions) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string other_token = host_.registry().GrantLane("thread-2");
  OtherConnection other_lane(&host_, PeerIdentity::Unverified());
  other_lane.Send(base::StrCat(
      {R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)",
       R"("client":"agent-browser","lane":"thread-2","token":")", other_token,
       R"("}})"}));

  OtherConnection control(&host_,
                          PeerIdentity::Verified("com.magicbeans.magician"));
  control.Send(R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
               R"("client":"magician","lane":null}})");
  control.received.clear();
  control.Send(R"({"id":1,"method":"Magican.closeLane",)"
               R"("params":{"lane":"thread-1"}})");

  EXPECT_TRUE(closed_);
  EXPECT_FALSE(other_lane.closed);
  EXPECT_FALSE(control.closed);
  EXPECT_EQ((std::vector<std::string>{"note", "cut"}), host_.lane_end_order);
  EXPECT_EQ(0, host_.cuts_at_note);
  EXPECT_EQ(1, host_.scoped_cuts);
  ASSERT_EQ(1u, host_.lane_end_keep_tabs.size());
  EXPECT_FALSE(host_.lane_end_keep_tabs[0]);
  ASSERT_EQ(1u, host_.lane_end_to_close.size());
  EXPECT_EQ(std::vector<TabKey>({1}), host_.lane_end_to_close[0]);
  ASSERT_FALSE(control.received.empty());
  EXPECT_TRUE(control.received.back().FindDict("result"));
  ASSERT_TRUE(host_.registry().EndedRunKeepTabs("thread-1").has_value());
  EXPECT_FALSE(*host_.registry().EndedRunKeepTabs("thread-1"));
}

// A scoped closeLane closes tabs and leaves the run, the boundary and the
// lane's other connection alone.
TEST_F(MagicanAutomationSessionTest, ScopedCloseLaneLeavesTheOtherSession) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  Hello("agent-browser", R"("thread-1")");
  const std::string token = host_.registry().GrantLane("thread-1");
  OtherConnection other(&host_, PeerIdentity::Unverified());
  other.Send(base::StrCat(
      {R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)",
       R"("client":"agent-browser","lane":"thread-1","token":")", token,
       R"("}})"}));
  Send(R"({"id":22,"method":"Magican.closeLane",)"
       R"("params":{"lane":"thread-1"}})");
  EXPECT_FALSE(other.closed);
  EXPECT_FALSE(closed_);
  EXPECT_TRUE(host_.lane_end_order.empty());
  EXPECT_EQ(0, host_.scoped_cuts);
  EXPECT_TRUE(host_.registry().RunIsOpen("thread-1"));
  EXPECT_FALSE(host_.registry().EndedRunKeepTabs("thread-1").has_value());
  EXPECT_EQ(std::vector<TabKey>({1}), host_.closed_tabs);
  EXPECT_TRUE(host_.sweep_closes.empty());
}

// A tab closeLane could not close is still owned. Revoke of that ended run
// closes it, and does not take the late-popup boundary again.
TEST_F(MagicanAutomationSessionTest, RevokeOfAnEndedRunClosesATabStillOwned) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  host_.unclosable_tabs.insert(1);
  host_.registry().GrantLane("thread-1");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  base::DictValue closed_lane =
      Call(R"({"id":1,"method":"Magican.closeLane",)"
           R"("params":{"lane":"thread-1"}})");
  EXPECT_EQ(false, closed_lane.FindBoolByDottedPath("result.cleared"));
  EXPECT_TRUE(host_.registry().IsOwned("thread-1", 1));
  EXPECT_TRUE(host_.closed_tabs.empty());
  EXPECT_TRUE(host_.sweep_closes.empty());
  EXPECT_EQ((std::vector<std::string>{"note", "cut"}), host_.lane_end_order);

  host_.unclosable_tabs.clear();
  base::DictValue revoked =
      Call(R"({"id":2,"method":"Magican.revokeLane",)"
           R"("params":{"lane":"thread-1"}})");
  EXPECT_EQ(true, revoked.FindBoolByDottedPath("result.revoked"));
  EXPECT_EQ(std::vector<TabKey>({1}), host_.sweep_closes);
  EXPECT_EQ(std::vector<TabKey>({1}), host_.closed_tabs);
  EXPECT_FALSE(host_.registry().IsOwned("thread-1", 1));
  EXPECT_FALSE(host_.registry().EndedRunKeepTabs("thread-1").has_value());
  EXPECT_EQ((std::vector<std::string>{"note", "cut"}), host_.lane_end_order);
}

// Token rotation: a revoke while the run is open leaves the tab and does
// not take the late-popup boundary.
TEST_F(MagicanAutomationSessionTest, RevokeOfAnOpenRunLeavesTheTab) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  host_.registry().GrantLane("thread-1");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  base::DictValue revoked =
      Call(R"({"id":2,"method":"Magican.revokeLane",)"
           R"("params":{"lane":"thread-1"}})");
  EXPECT_EQ(true, revoked.FindBoolByDottedPath("result.revoked"));
  EXPECT_TRUE(host_.closed_tabs.empty());
  EXPECT_TRUE(host_.sweep_closes.empty());
  EXPECT_TRUE(host_.registry().IsOwned("thread-1", 1));
  EXPECT_TRUE(host_.lane_end_order.empty());
}

// keepTabs is stored. A tab that joins after that close is released, not
// closed, when the ended run is revoked. The other scoped session is cut
// at the close, after the boundary.
TEST_F(MagicanAutomationSessionTest, RevokeOfAKeptRunReleasesATabStillOwned) {
  const std::string token = host_.registry().GrantLane("thread-1");
  OtherConnection scoped(&host_, PeerIdentity::Unverified());
  scoped.Send(base::StrCat(
      {R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)",
       R"("client":"agent-browser","lane":"thread-1","token":")", token,
       R"("}})"}));
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(Call(R"({"id":1,"method":"Magican.closeLane","params":)"
                   R"({"lane":"thread-1","keepTabs":true}})")
                  .FindDict("result"));
  EXPECT_TRUE(scoped.closed);
  EXPECT_FALSE(closed_);
  EXPECT_EQ((std::vector<std::string>{"note", "cut"}), host_.lane_end_order);
  EXPECT_EQ(0, host_.cuts_at_note);
  ASSERT_EQ(1u, host_.lane_end_keep_tabs.size());
  EXPECT_TRUE(host_.lane_end_keep_tabs[0]);
  ASSERT_EQ(1u, host_.lane_end_to_close.size());
  EXPECT_TRUE(host_.lane_end_to_close[0].empty());

  host_.AddTab(7, "https://a.example/");
  host_.registry().Own("thread-1", 7);
  ASSERT_TRUE(Call(R"({"id":2,"method":"Magican.revokeLane",)"
                   R"("params":{"lane":"thread-1"}})")
                  .FindDict("result"));
  EXPECT_TRUE(host_.closed_tabs.empty());
  EXPECT_TRUE(host_.sweep_closes.empty());
  EXPECT_FALSE(host_.registry().IsOwned("thread-1", 7));
  ASSERT_FALSE(host_.released.empty());
  EXPECT_EQ(std::vector<TabKey>({7}), host_.released.back().second);
  EXPECT_EQ((std::vector<std::string>{"note", "cut"}), host_.lane_end_order);
}

// A retried control closeLane keeps the first keepTabs. Revoke of that
// ended run still releases a tab the lane came to own afterwards.
TEST_F(MagicanAutomationSessionTest, RetriedCloseLaneKeepsTheFirstKeepTabs) {
  host_.registry().GrantLane("thread-1");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(Call(R"({"id":1,"method":"Magican.closeLane","params":)"
                   R"({"lane":"thread-1","keepTabs":true}})")
                  .FindDict("result"));
  ASSERT_TRUE(Call(R"({"id":2,"method":"Magican.closeLane","params":)"
                   R"({"lane":"thread-1","keepTabs":false}})")
                  .FindDict("result"));
  ASSERT_TRUE(host_.registry().EndedRunKeepTabs("thread-1").has_value());
  EXPECT_TRUE(*host_.registry().EndedRunKeepTabs("thread-1"));
  ASSERT_EQ(2u, host_.lane_end_keep_tabs.size());
  EXPECT_TRUE(host_.lane_end_keep_tabs[0]);
  EXPECT_FALSE(host_.lane_end_keep_tabs[1]);
  EXPECT_EQ((std::vector<std::string>{"note", "cut", "note", "cut"}),
             host_.lane_end_order);

  host_.AddTab(7, "https://a.example/");
  host_.registry().Own("thread-1", 7);
  ASSERT_TRUE(Call(R"({"id":3,"method":"Magican.revokeLane",)"
                   R"("params":{"lane":"thread-1"}})")
                  .FindDict("result"));
  EXPECT_TRUE(host_.closed_tabs.empty());
  EXPECT_TRUE(host_.sweep_closes.empty());
  EXPECT_FALSE(host_.registry().IsOwned("thread-1", 7));
  ASSERT_FALSE(host_.released.empty());
  EXPECT_EQ(std::vector<TabKey>({7}), host_.released.back().second);
  // The retry noted again. Revoke does not take the boundary.
  EXPECT_EQ((std::vector<std::string>{"note", "cut", "note", "cut"}),
             host_.lane_end_order);
}

// A scoped list names an owned chrome:// tab with attachable false.
// Today's rows stay attachable.
TEST_F(MagicanAutomationSessionTest, ScopedGetTargetsListsAnOwnedChromeTab) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  TabTarget hidden;
  hidden.tab = 2;
  hidden.target_id = "Tchrome";
  hidden.url = "chrome://settings/";
  hidden.title = "Settings";
  host_.unattachable_owned.push_back(hidden);
  host_.registry().Own("thread-1", 2);
  Hello("agent-browser", R"("thread-1")");
  const base::DictValue reply =
      Call(R"({"id":2,"method":"Target.getTargets"})");
  const base::ListValue* infos =
      reply.FindListByDottedPath("result.targetInfos");
  ASSERT_TRUE(infos);
  ASSERT_EQ(2u, infos->size());
  bool saw_web = false;
  bool saw_chrome = false;
  for (const base::Value& value : *infos) {
    const base::DictValue& info = value.GetDict();
    const std::string* target_id = info.FindString("targetId");
    ASSERT_TRUE(target_id);
    if (*target_id == "T1") {
      saw_web = true;
      EXPECT_EQ(true, info.FindBool("attachable"));
    } else if (*target_id == "Tchrome") {
      saw_chrome = true;
      EXPECT_EQ(false, info.FindBool("attachable"));
      EXPECT_EQ("page", *info.FindString("type"));
      // A hidden row is the id and the refusal. No path, no title.
      EXPECT_EQ(nullptr, info.FindString("url"));
      EXPECT_EQ(nullptr, info.FindString("title"));
      EXPECT_FALSE(info.FindBool("attached").has_value());
      EXPECT_FALSE(info.FindBool("canAccessOpener").has_value());
      EXPECT_EQ(nullptr, info.FindString("browserContextId"));
    }
  }
  EXPECT_TRUE(saw_web);
  EXPECT_TRUE(saw_chrome);
}

// closedTabs is the recorded ids. A pin of an id the log never tracked is
// refused. Another lane is refused.
TEST_F(MagicanAutomationSessionTest, ClosedTabsReportsARecordedClose) {
  ClosedTabLog::Clock clock;
  clock.run_is_open = true;
  const base::TimeTicks now = base::TimeTicks::Now();
  host_.closed_tab_log().NoteTracked(
      "thread-1", 1, "T1", now,
      [&](const std::string&) { return clock; });
  host_.closed_tab_log().NoteHandleClosed(1, now);
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  base::DictValue listed =
      Call(R"({"id":1,"method":"Magican.closedTabs",)"
           R"("params":{"lane":"thread-1"}})");
  const base::ListValue* tabs = listed.FindListByDottedPath("result.tabs");
  ASSERT_TRUE(tabs);
  ASSERT_EQ(1u, tabs->size());
  EXPECT_EQ("T1", (*tabs)[0].GetString());
  // Control is allowed, so a missing lane is still a param error.
  base::DictValue control_omits =
      Call(R"({"id":13,"method":"Magican.closedTabs","params":{}})");
  EXPECT_EQ(-32602, ErrorCode(control_omits));

  base::DictValue untracked =
      Call(R"({"id":2,"method":"Magican.pinClosedTab",)"
           R"("params":{"lane":"thread-1","targetId":"nope"}})");
  EXPECT_EQ(false, untracked.FindBoolByDottedPath("result.pinned"));
  EXPECT_EQ("untracked",
            *untracked.FindStringByDottedPath("result.reason"));

  base::DictValue pinned =
      Call(R"({"id":3,"method":"Magican.pinClosedTab",)"
           R"("params":{"lane":"thread-1","targetId":"T1"}})");
  ASSERT_EQ(true, pinned.FindBoolByDottedPath("result.pinned"));
  const std::optional<int> generation =
      pinned.FindIntByDottedPath("result.generation");
  ASSERT_TRUE(generation.has_value());
  base::DictValue wrong = Call(base::StrCat(
      {R"({"id":4,"method":"Magican.unpinClosedTab","params":{"lane":)",
       R"("thread-1","targetId":"T1","generation":)",
       base::NumberToString(*generation + 1), "}}"}));
  EXPECT_EQ(false, wrong.FindBoolByDottedPath("result.unpinned"));
  EXPECT_EQ("generation", *wrong.FindStringByDottedPath("result.reason"));
  base::DictValue again =
      Call(R"({"id":5,"method":"Magican.pinClosedTab",)"
           R"("params":{"lane":"thread-1","targetId":"T1"}})");
  const std::optional<int> again_generation =
      again.FindIntByDottedPath("result.generation");
  ASSERT_TRUE(again_generation.has_value());
  EXPECT_NE(*generation, *again_generation);
  base::DictValue first_pin = Call(base::StrCat(
      {R"({"id":11,"method":"Magican.unpinClosedTab","params":{"lane":)",
       R"("thread-1","targetId":"T1","generation":)",
       base::NumberToString(*generation), "}}"}));
  EXPECT_EQ(true, first_pin.FindBoolByDottedPath("result.unpinned"));
  base::DictValue second_pin = Call(base::StrCat(
      {R"({"id":12,"method":"Magican.unpinClosedTab","params":{"lane":)",
       R"("thread-1","targetId":"T1","generation":)",
       base::NumberToString(*again_generation), "}}"}));
  EXPECT_EQ(true, second_pin.FindBoolByDottedPath("result.unpinned"));

  CreateSession();
  Hello("agent-browser", R"("thread-1")");
  base::DictValue other = Call(R"({"id":6,"method":"Magican.closedTabs",)"
                               R"("params":{"lane":"thread-2"}})");
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(other));
  EXPECT_EQ("method not allowed: Magican.closedTabs for another lane",
            *other.FindStringByDottedPath("error.message"));
  // A foreign lane is refused before targetId or generation are read.
  base::DictValue foreign_pin =
      Call(R"({"id":14,"method":"Magican.pinClosedTab",)"
           R"("params":{"lane":"thread-2"}})");
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(foreign_pin));
  EXPECT_EQ("method not allowed: Magican.pinClosedTab for another lane",
            *foreign_pin.FindStringByDottedPath("error.message"));
  base::DictValue foreign_unpin =
      Call(R"({"id":15,"method":"Magican.unpinClosedTab",)"
           R"("params":{"lane":"thread-2","targetId":"T1"}})");
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(foreign_unpin));
  EXPECT_EQ("method not allowed: Magican.unpinClosedTab for another lane",
            *foreign_unpin.FindStringByDottedPath("error.message"));
  // This caller may name its own lane, so an omitted lane is still -32602.
  base::DictValue omitted_pin =
      Call(R"({"id":16,"method":"Magican.pinClosedTab","params":{}})");
  EXPECT_EQ(-32602, ErrorCode(omitted_pin));
  EXPECT_EQ("lane is required",
            *omitted_pin.FindStringByDottedPath("error.message"));
}

// A grantFill token is 64 lowercase hex characters. The check does not
// print the token.
bool IsFillToken(const std::string& token) {
  if (token.size() != 64) {
    return false;
  }
  for (char c : token) {
    const bool digit = c >= '0' && c <= '9';
    const bool lower = c >= 'a' && c <= 'f';
    if (!digit && !lower) {
      return false;
    }
  }
  return true;
}

std::string CopiedToken(const base::DictValue& reply) {
  const std::string* token = reply.FindStringByDottedPath("result.token");
  EXPECT_TRUE(token != nullptr);
  return token ? *token : std::string();
}

std::set<std::string> ListedTargetIds(const base::DictValue& reply) {
  std::set<std::string> ids;
  const base::ListValue* infos =
      reply.FindListByDottedPath("result.targetInfos");
  if (!infos) {
    return ids;
  }
  for (const base::Value& value : *infos) {
    const std::string* id = value.GetDict().FindString("targetId");
    if (id) {
      ids.insert(*id);
    }
  }
  return ids;
}

const std::string* ListedOpenerId(const base::DictValue& reply,
                                  std::string_view target_id) {
  const base::ListValue* infos =
      reply.FindListByDottedPath("result.targetInfos");
  if (!infos) {
    return nullptr;
  }
  for (const base::Value& value : *infos) {
    const base::DictValue& info = value.GetDict();
    const std::string* id = info.FindString("targetId");
    if (id && *id == target_id) {
      return info.FindString("openerId");
    }
  }
  return nullptr;
}

void SendHello(OtherConnection& connection,
               const std::string& client,
               const std::string& token) {
  connection.Send(base::StrCat(
      {R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)",
       R"("client":")", client, R"(","lane":"thread-1","token":")", token,
       R"("}})"}));
}

constexpr char kFillRefused[] =
    "hello refused: fill token missing, wrong or used";
constexpr char kLaneRefused[] =
    "hello refused: lane token missing, wrong or revoked";
constexpr char kCloseLaneRefused[] =
    "method not allowed: Magican.closeLane for another lane";

// Contract v1 §4.3b. A scoped caller is refused before params are read.
// A control caller is refused with a fixed sentence that does not echo
// the lane or the target id.
TEST_F(MagicanAutomationSessionTest,
       GrantFillRefusesBeforeParamsAndDoesNotEcho) {
  Hello("agent-browser", R"("thread-1")");
  base::DictValue scoped =
      Call(R"({"id":1,"method":"Magican.grantFill","params":{}})");
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(scoped));
  EXPECT_EQ("method not allowed: Magican.grantFill",
            *scoped.FindStringByDottedPath("error.message"));
  EXPECT_FALSE(closed_);

  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  base::DictValue missing =
      Call(R"({"id":2,"method":"Magican.grantFill","params":{}})");
  EXPECT_EQ(-32602, ErrorCode(missing));
  EXPECT_EQ("lane is required",
            *missing.FindStringByDottedPath("error.message"));

  base::DictValue ungranted =
      Call(R"({"id":3,"method":"Magican.grantFill",)"
           R"("params":{"lane":"thread-secret"}})");
  EXPECT_EQ(-32602, ErrorCode(ungranted));
  EXPECT_EQ("lane not granted",
            *ungranted.FindStringByDottedPath("error.message"));

  host_.AddTab(1, "https://a.example/");
  host_.AddTab(2, "https://b.example/");
  host_.registry().GrantLane("thread-2");
  host_.registry().Own("thread-2", 2);
  for (const char* field :
       {R"("targetId":"")", R"("targetId":"has space")", R"("targetId":3)",
        R"("targetId":"T1")", R"("targetId":"T2")",
        R"("targetId":"T-missing")"}) {
    base::DictValue reply = Call(base::StrCat(
        {R"({"id":4,"method":"Magican.grantFill","params":{"lane":"thread-1",)",
         field, "}}"}));
    EXPECT_EQ(-32602, ErrorCode(reply)) << field;
    EXPECT_EQ("targetId is invalid",
              *reply.FindStringByDottedPath("error.message"))
        << field;
  }
  const std::string long_target(257, 'a');
  base::DictValue long_id = Call(base::StrCat(
      {R"({"id":5,"method":"Magican.grantFill","params":{"lane":"thread-1",)",
       R"("targetId":")", long_target, R"("}})" }));
  EXPECT_EQ(-32602, ErrorCode(long_id));
  EXPECT_EQ("targetId is invalid",
            *long_id.FindStringByDottedPath("error.message"));

  // null is absent, so this is a fill token, not a viewer token.
  base::DictValue fill =
      Call(R"({"id":6,"method":"Magican.grantFill",)"
           R"("params":{"lane":"thread-1","targetId":null}})");
  const std::string fill_token = CopiedToken(fill);
  EXPECT_TRUE(IsFillToken(fill_token));
  const std::optional<int> expires =
      fill.FindIntByDottedPath("result.expiresInMs");
  ASSERT_TRUE(expires.has_value());
  EXPECT_EQ(60000, *expires);
  EXPECT_EQ(LaneAdmission::kRefused,
            host_.registry().AdmitLane("thread-1", &fill_token));
  const base::TimeTicks now = base::TimeTicks::Now();
  const std::optional<FillMatch> fill_match =
      host_.registry().PeekFill("thread-1", fill_token, now);
  ASSERT_TRUE(fill_match);
  EXPECT_EQ(FillRole::kFill, fill_match->role);

  host_.registry().Own("thread-1", 1);
  host_.private_tab = 1;
  const auto refused_private_target =
      Call(R"({"id":17,"method":"Magican.grantFill",)"
           R"("params":{"lane":"thread-1","targetId":"T1"}})");
  EXPECT_EQ(-32602, ErrorCode(refused_private_target));
  ASSERT_TRUE(refused_private_target.FindStringByDottedPath("error.message"));
  EXPECT_EQ("targetId is invalid",
            *refused_private_target.FindStringByDottedPath("error.message"));
  host_.private_tab = 0;

  base::DictValue viewer = Call(
      R"({"id":7,"method":"Magican.grantFill",)"
      R"("params":{"lane":"thread-1","targetId":"T1"}})");
  const std::string viewer_token = CopiedToken(viewer);
  EXPECT_TRUE(IsFillToken(viewer_token));
  const std::optional<int> viewer_expires =
      viewer.FindIntByDottedPath("result.expiresInMs");
  ASSERT_TRUE(viewer_expires.has_value());
  EXPECT_EQ(60000, *viewer_expires);
  const std::optional<FillMatch> viewer_match =
      host_.registry().PeekFill("thread-1", viewer_token, now);
  ASSERT_TRUE(viewer_match);
  EXPECT_EQ(FillRole::kViewer, viewer_match->role);
  EXPECT_EQ("T1", viewer_match->target_id);

  // The target leaves the lane before hello. The token is not spent.
  host_.registry().DropTab(1);
  OtherConnection gone(&host_, PeerIdentity::Unverified());
  SendHello(gone, "magician", viewer_token);
  ASSERT_EQ(1u, gone.received.size());
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(gone.received[0]));
  EXPECT_EQ(kFillRefused,
            *gone.received[0].FindStringByDottedPath("error.message"));
  EXPECT_TRUE(gone.closed);
  EXPECT_TRUE(host_.registry().PeekFill("thread-1", viewer_token, now));
}

// Only magicvault, and only a fill token, is admitted. Every other hello
// leaves the token in the pool.
TEST_F(MagicanAutomationSessionTest, FillHelloConsumesOnlyAFillToken) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  TabTarget hidden;
  hidden.tab = 2;
  hidden.target_id = "Tchrome";
  hidden.url = "chrome://settings/";
  hidden.title = "Settings";
  host_.unattachable_owned.push_back(hidden);
  host_.registry().Own("thread-1", 2);

  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  const std::string lane_token = CopiedToken(
      Call(R"({"id":1,"method":"Magican.grantLane",)"
           R"("params":{"lane":"thread-1"}})" ));
  const std::string fill_token = CopiedToken(
      Call(R"({"id":2,"method":"Magican.grantFill",)"
           R"("params":{"lane":"thread-1"}})" ));
  const base::TimeTicks now = base::TimeTicks::Now();

  OtherConnection agent(&host_, PeerIdentity::Unverified());
  SendHello(agent, "agent-browser", fill_token);
  ASSERT_EQ(1u, agent.received.size());
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(agent.received[0]));
  EXPECT_EQ(kLaneRefused,
            *agent.received[0].FindStringByDottedPath("error.message"));
  EXPECT_TRUE(agent.closed);
  EXPECT_TRUE(host_.registry().PeekFill("thread-1", fill_token, now));

  OtherConnection as_magician(&host_, PeerIdentity::Unverified());
  SendHello(as_magician, "magician", fill_token);
  ASSERT_EQ(1u, as_magician.received.size());
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(as_magician.received[0]));
  EXPECT_EQ(kLaneRefused,
            *as_magician.received[0].FindStringByDottedPath("error.message"));
  EXPECT_TRUE(as_magician.closed);
  EXPECT_TRUE(host_.registry().PeekFill("thread-1", fill_token, now));

  OtherConnection vault_lane(&host_, PeerIdentity::Unverified());
  SendHello(vault_lane, "magicvault", lane_token);
  ASSERT_EQ(1u, vault_lane.received.size());
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(vault_lane.received[0]));
  EXPECT_EQ(kFillRefused,
            *vault_lane.received[0].FindStringByDottedPath("error.message"));
  EXPECT_TRUE(vault_lane.closed);
  EXPECT_EQ(LaneAdmission::kTokenValid,
            host_.registry().AdmitLane("thread-1", &lane_token));
  EXPECT_TRUE(host_.registry().PeekFill("thread-1", fill_token, now));

  CreateSession();
  HelloToken("magicvault", "thread-1", fill_token);
  EXPECT_FALSE(host_.registry().PeekFill("thread-1", fill_token, now));
  base::DictValue listed = Call(R"({"id":3,"method":"Target.getTargets"})");
  EXPECT_EQ((std::set<std::string>{"T1", "Tchrome"}), ListedTargetIds(listed));

  // A fill may not open a tab. It may not close the lane, even its own,
  // and even when the params are missing. It may still name its own lane
  // on the closed-tab methods.
  base::DictValue opened =
      Call(R"({"id":4,"method":"Target.createTarget",)"
           R"("params":{"url":"about:blank"}})");
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(opened));
  EXPECT_EQ("method not allowed: Target.createTarget",
            *opened.FindStringByDottedPath("error.message"));
  EXPECT_TRUE(host_.created_urls.empty());

  base::DictValue own_lane =
      Call(R"({"id":5,"method":"Magican.closeLane",)"
           R"("params":{"lane":"thread-1"}})");
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(own_lane));
  EXPECT_EQ(kCloseLaneRefused,
            *own_lane.FindStringByDottedPath("error.message"));
  base::DictValue omitted =
      Call(R"({"id":6,"method":"Magican.closeLane","params":{}})");
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(omitted));
  EXPECT_EQ(kCloseLaneRefused,
            *omitted.FindStringByDottedPath("error.message"));
  EXPECT_FALSE(closed_);
  EXPECT_TRUE(host_.registry().IsGranted("thread-1"));

  base::DictValue closed_tabs =
      Call(R"({"id":7,"method":"Magican.closedTabs",)"
           R"("params":{"lane":"thread-1"}})");
  EXPECT_TRUE(closed_tabs.FindListByDottedPath("result.tabs"));
  base::DictValue pin =
      Call(R"({"id":8,"method":"Magican.pinClosedTab",)"
           R"("params":{"lane":"thread-1","targetId":"T1"}})");
  EXPECT_TRUE(pin.FindDict("result"));

  OtherConnection again(&host_, PeerIdentity::Unverified());
  SendHello(again, "magicvault", fill_token);
  ASSERT_EQ(1u, again.received.size());
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(again.received[0]));
  EXPECT_EQ(kFillRefused,
            *again.received[0].FindStringByDottedPath("error.message"));
  EXPECT_TRUE(again.closed);
}

// A viewer lists its target and a popup that target opens after hello.
// A popup that already existed, that popup's child, a sibling, and a
// sibling's popup stay out of the list.
TEST_F(MagicanAutomationSessionTest,
       ViewerSeesItsTargetAndPopupsOpenedWhileUp) {
  host_.AddTab(1, "https://a.example/");
  host_.AddTab(2, "https://b.example/");
  host_.AddTab(3, "https://c.example/");
  host_.registry().Own("thread-1", 1);
  host_.registry().Own("thread-1", 2);
  EXPECT_EQ("thread-1", host_.registry().ClaimPopup(1, 3, "T3"));
  TabTarget hidden;
  hidden.tab = 8;
  hidden.target_id = "Tchrome";
  hidden.url = "chrome://settings/";
  hidden.title = "Settings";
  host_.unattachable_owned.push_back(hidden);
  host_.registry().Own("thread-1", 8);

  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  const std::string lane_token = CopiedToken(
      Call(R"({"id":1,"method":"Magican.grantLane",)"
           R"("params":{"lane":"thread-1"}})" ));
  const std::string viewer_token = CopiedToken(Call(
      R"({"id":2,"method":"Magican.grantFill",)"
      R"("params":{"lane":"thread-1","targetId":"T1"}})" ));
  const base::TimeTicks now = base::TimeTicks::Now();

  OtherConnection vault(&host_, PeerIdentity::Unverified());
  SendHello(vault, "magicvault", viewer_token);
  ASSERT_EQ(1u, vault.received.size());
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(vault.received[0]));
  EXPECT_EQ(kFillRefused,
            *vault.received[0].FindStringByDottedPath("error.message"));
  EXPECT_TRUE(vault.closed);
  EXPECT_TRUE(host_.registry().PeekFill("thread-1", viewer_token, now));

  OtherConnection agent(&host_, PeerIdentity::Unverified());
  SendHello(agent, "agent-browser", viewer_token);
  ASSERT_EQ(1u, agent.received.size());
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(agent.received[0]));
  EXPECT_EQ(kLaneRefused,
            *agent.received[0].FindStringByDottedPath("error.message"));
  EXPECT_TRUE(agent.closed);
  EXPECT_TRUE(host_.registry().PeekFill("thread-1", viewer_token, now));

  CreateSession();
  HelloToken("magician", "thread-1", viewer_token);
  EXPECT_FALSE(host_.registry().PeekFill("thread-1", viewer_token, now));
  // The lane token is unused by the viewer hello.
  EXPECT_EQ(LaneAdmission::kTokenValid,
            host_.registry().AdmitLane("thread-1", &lane_token));
  base::DictValue first = Call(R"({"id":3,"method":"Target.getTargets"})");
  EXPECT_EQ((std::set<std::string>{"T1"}), ListedTargetIds(first));

  host_.AddTab(4, "https://d.example/");
  EXPECT_EQ("thread-1", host_.registry().ClaimPopup(1, 4, "T4", "T1"));
  host_.AddTab(5, "https://e.example/");
  EXPECT_EQ("thread-1", host_.registry().ClaimPopup(3, 5, "T5"));
  host_.AddTab(6, "https://f.example/");
  EXPECT_EQ("thread-1", host_.registry().ClaimPopup(2, 6, "T6"));
  base::DictValue second = Call(R"({"id":4,"method":"Target.getTargets"})");
  EXPECT_EQ((std::set<std::string>{"T1", "T4"}), ListedTargetIds(second));

  base::DictValue created =
      Call(R"({"id":5,"method":"Target.createTarget",)"
           R"("params":{"url":"about:blank"}})");
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(created));
  EXPECT_EQ("method not allowed: Target.createTarget",
            *created.FindStringByDottedPath("error.message"));
  EXPECT_TRUE(host_.created_urls.empty());

  base::DictValue own_lane =
      Call(R"({"id":6,"method":"Magican.closeLane",)"
           R"("params":{"lane":"thread-1"}})");
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(own_lane));
  EXPECT_EQ(kCloseLaneRefused,
            *own_lane.FindStringByDottedPath("error.message"));
  base::DictValue omitted =
      Call(R"({"id":7,"method":"Magican.closeLane","params":{}})");
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(omitted));
  EXPECT_EQ(kCloseLaneRefused,
            *omitted.FindStringByDottedPath("error.message"));
  EXPECT_FALSE(closed_);

  const char kNotOwnedAttach[] =
      "the tab is not owned by this execution; attach is only "
      "allowed on task-created tabs, the bound owner tab, and their "
      "popups";
  const char kNotOwnedClose[] =
      "the tab is not owned by this execution; close is only "
      "allowed on task-created tabs, the bound owner tab, and their "
      "popups";
  base::DictValue attach_sibling =
      Call(R"({"id":8,"method":"Target.attachToTarget",)"
           R"("params":{"targetId":"T2","flatten":true}})");
  EXPECT_EQ(kErrorGeneric, ErrorCode(attach_sibling));
  EXPECT_EQ(kNotOwnedAttach,
            *attach_sibling.FindStringByDottedPath("error.message"));
  EXPECT_TRUE(host_.channels.empty());

  EXPECT_FALSE(AttachTo("T1").empty());
  EXPECT_FALSE(AttachTo("T4").empty());

  base::DictValue close_sibling =
      Call(R"({"id":9,"method":"Target.closeTarget",)"
           R"("params":{"targetId":"T2"}})");
  EXPECT_EQ(kErrorGeneric, ErrorCode(close_sibling));
  EXPECT_EQ(kNotOwnedClose,
            *close_sibling.FindStringByDottedPath("error.message"));
  EXPECT_TRUE(host_.registry().IsOwned("thread-1", 2));

  base::DictValue close_popup =
      Call(R"({"id":10,"method":"Target.closeTarget",)"
           R"("params":{"targetId":"T4"}})");
  EXPECT_EQ(true, close_popup.FindBoolByDottedPath("result.success"));
  EXPECT_FALSE(host_.registry().IsOwned("thread-1", 4));

  base::DictValue close_root =
      Call(R"({"id":11,"method":"Target.closeTarget",)"
           R"("params":{"targetId":"T1"}})");
  EXPECT_EQ(true, close_root.FindBoolByDottedPath("result.success"));
  EXPECT_FALSE(host_.registry().IsOwned("thread-1", 1));
}

// A scoped closeLane drops unused fill tokens and closes a live fill and
// viewer. The lane's agent stays. Control closeLane cuts that agent too.
TEST_F(MagicanAutomationSessionTest,
       CloseLaneDropsUnusedFillTokensAndCutsALiveFill) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  const std::string lane_token = CopiedToken(
      Call(R"({"id":1,"method":"Magican.grantLane",)"
           R"("params":{"lane":"thread-1"}})" ));
  const std::string live = CopiedToken(
      Call(R"({"id":2,"method":"Magican.grantFill",)"
           R"("params":{"lane":"thread-1"}})" ));
  const std::string unused = CopiedToken(
      Call(R"({"id":3,"method":"Magican.grantFill",)"
           R"("params":{"lane":"thread-1"}})" ));
  const std::string viewer_token = CopiedToken(Call(
      R"({"id":4,"method":"Magican.grantFill",)"
      R"("params":{"lane":"thread-1","targetId":"T1"}})" ));
  const base::TimeTicks now = base::TimeTicks::Now();

  OtherConnection fill(&host_, PeerIdentity::Unverified());
  SendHello(fill, "magicvault", live);
  ASSERT_EQ(1u, fill.received.size());
  ASSERT_TRUE(fill.received[0].FindDict("result"));
  fill.received.clear();

  OtherConnection viewer(&host_, PeerIdentity::Unverified());
  SendHello(viewer, "magician", viewer_token);
  ASSERT_EQ(1u, viewer.received.size());
  ASSERT_TRUE(viewer.received[0].FindDict("result"));
  viewer.received.clear();

  OtherConnection agent(&host_, PeerIdentity::Unverified());
  SendHello(agent, "agent-browser", lane_token);
  ASSERT_EQ(1u, agent.received.size());
  ASSERT_TRUE(agent.received[0].FindDict("result"));
  agent.received.clear();

  agent.Send(R"({"id":1,"method":"Magican.closeLane",)"
             R"("params":{"lane":"thread-2"}})");
  ASSERT_EQ(1u, agent.received.size());
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(agent.received[0]));
  EXPECT_EQ(kCloseLaneRefused,
            *agent.received[0].FindStringByDottedPath("error.message"));
  EXPECT_TRUE(host_.registry().PeekFill("thread-1", unused, now));
  EXPECT_FALSE(fill.closed);
  EXPECT_FALSE(viewer.closed);
  EXPECT_FALSE(agent.closed);
  agent.received.clear();

  agent.Send(R"({"id":2,"method":"Magican.closeLane",)"
             R"("params":{"lane":"thread-1","keepTabs":"yes"}})");
  ASSERT_EQ(1u, agent.received.size());
  EXPECT_EQ(-32602, ErrorCode(agent.received[0]));
  EXPECT_EQ("keepTabs must be a boolean",
            *agent.received[0].FindStringByDottedPath("error.message"));
  EXPECT_TRUE(host_.registry().PeekFill("thread-1", unused, now));
  EXPECT_FALSE(fill.closed);
  agent.received.clear();

  fill.Send(R"({"id":8,"method":"Target.attachToTarget",)"
            R"("params":{"targetId":"T1","flatten":true}})");
  ASSERT_EQ(2u, fill.received.size());
  fill.received.clear();

  agent.Send(R"({"id":3,"method":"Magican.closeLane",)"
             R"("params":{"lane":"thread-1","keepTabs":true}})");
  ASSERT_EQ(1u, agent.received.size());
  EXPECT_TRUE(agent.received[0].FindDict("result"));
  EXPECT_FALSE(agent.closed);
  EXPECT_TRUE(fill.closed);
  EXPECT_TRUE(viewer.closed);
  EXPECT_TRUE(host_.lane_end_order.empty());
  EXPECT_FALSE(host_.registry().PeekFill("thread-1", unused, now));

  ASSERT_FALSE(host_.channels.empty());
  ChannelRecord* record = host_.channels.back().get();
  record->client->OnTabMessage(
      record->channel,
      R"({"method":"Page.loadEventFired","params":{"timestamp":1}})");
  EXPECT_TRUE(fill.received.empty());

  fill.Send(R"({"id":2,"method":"Target.getTargets"})");
  EXPECT_TRUE(fill.received.empty());

  OtherConnection late(&host_, PeerIdentity::Unverified());
  SendHello(late, "magicvault", unused);
  ASSERT_EQ(1u, late.received.size());
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(late.received[0]));
  EXPECT_EQ(kFillRefused,
            *late.received[0].FindStringByDottedPath("error.message"));
  EXPECT_TRUE(late.closed);

  ASSERT_TRUE(Call(R"({"id":5,"method":"Magican.closeLane",)"
                   R"("params":{"lane":"thread-1","keepTabs":true}})")
                  .FindDict("result"));
  EXPECT_TRUE(fill.closed);
  EXPECT_TRUE(viewer.closed);
  EXPECT_TRUE(agent.closed);
  EXPECT_FALSE(closed_);
  EXPECT_EQ((std::vector<std::string>{"note", "cut"}), host_.lane_end_order);
}

// revokeLane drops unused fill tokens and closes a live fill and viewer
// immediately. A later grant does not bring the token, or those
// connections, back.
TEST_F(MagicanAutomationSessionTest, RevokeLaneDropsFillTokens) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(Call(R"({"id":1,"method":"Magican.grantLane",)"
                   R"("params":{"lane":"thread-1"}})")
                  .FindDict("result"));
  const std::string live = CopiedToken(
      Call(R"({"id":2,"method":"Magican.grantFill",)"
           R"("params":{"lane":"thread-1"}})" ));
  const std::string unused = CopiedToken(
      Call(R"({"id":3,"method":"Magican.grantFill",)"
           R"("params":{"lane":"thread-1"}})" ));
  const std::string viewer_token = CopiedToken(Call(
      R"({"id":4,"method":"Magican.grantFill",)"
      R"("params":{"lane":"thread-1","targetId":"T1"}})" ));
  const base::TimeTicks now = base::TimeTicks::Now();

  OtherConnection fill(&host_, PeerIdentity::Unverified());
  SendHello(fill, "magicvault", live);
  ASSERT_EQ(1u, fill.received.size());
  ASSERT_TRUE(fill.received[0].FindDict("result"));
  fill.received.clear();

  OtherConnection viewer(&host_, PeerIdentity::Unverified());
  SendHello(viewer, "magician", viewer_token);
  ASSERT_EQ(1u, viewer.received.size());
  ASSERT_TRUE(viewer.received[0].FindDict("result"));
  viewer.received.clear();

  ASSERT_TRUE(Call(R"({"id":5,"method":"Magican.revokeLane",)"
                   R"("params":{"lane":"thread-1"}})")
                  .FindDict("result"));
  EXPECT_FALSE(host_.registry().PeekFill("thread-1", unused, now));
  EXPECT_TRUE(fill.closed);
  EXPECT_TRUE(viewer.closed);
  fill.Send(R"({"id":2,"method":"Target.getTargets"})");
  EXPECT_TRUE(fill.received.empty());
  viewer.Send(R"({"id":2,"method":"Target.getTargets"})");
  EXPECT_TRUE(viewer.received.empty());

  ASSERT_TRUE(Call(R"({"id":6,"method":"Magican.grantLane",)"
                   R"("params":{"lane":"thread-1"}})")
                  .FindDict("result"));
  fill.Send(R"({"id":3,"method":"Target.getTargets"})");
  EXPECT_TRUE(fill.received.empty());
  viewer.Send(R"({"id":3,"method":"Target.getTargets"})");
  EXPECT_TRUE(viewer.received.empty());

  OtherConnection late(&host_, PeerIdentity::Unverified());
  SendHello(late, "magicvault", unused);
  ASSERT_EQ(1u, late.received.size());
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(late.received[0]));
  EXPECT_EQ(kFillRefused,
            *late.received[0].FindStringByDottedPath("error.message"));
  EXPECT_TRUE(late.closed);
}

// A registry revoke, then a new grant, before the fill or viewer sends
// anything. The generation fence still kills both. A refresh grant, with
// no revoke, does not.
TEST_F(MagicanAutomationSessionTest, IdleFillAndViewerDieAcrossRegrant) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(Call(R"({"id":1,"method":"Magican.grantLane",)"
                   R"("params":{"lane":"thread-1"}})")
                  .FindDict("result"));
  const std::string live = CopiedToken(
      Call(R"({"id":2,"method":"Magican.grantFill",)"
           R"("params":{"lane":"thread-1"}})" ));
  const std::string viewer_token = CopiedToken(Call(
      R"({"id":3,"method":"Magican.grantFill",)"
      R"("params":{"lane":"thread-1","targetId":"T1"}})" ));

  OtherConnection fill(&host_, PeerIdentity::Unverified());
  SendHello(fill, "magicvault", live);
  ASSERT_TRUE(fill.received[0].FindDict("result"));
  fill.received.clear();
  OtherConnection viewer(&host_, PeerIdentity::Unverified());
  SendHello(viewer, "magician", viewer_token);
  ASSERT_TRUE(viewer.received[0].FindDict("result"));
  viewer.received.clear();

  ASSERT_TRUE(Call(R"({"id":4,"method":"Magican.grantLane",)"
                   R"("params":{"lane":"thread-1"}})")
                  .FindDict("result"));
  fill.Send(R"({"id":1,"method":"Target.getTargets"})");
  ASSERT_EQ(1u, fill.received.size());
  EXPECT_TRUE(fill.received[0].FindDict("result"));
  EXPECT_FALSE(fill.closed);
  fill.received.clear();
  viewer.Send(R"({"id":1,"method":"Target.getTargets"})");
  ASSERT_EQ(1u, viewer.received.size());
  EXPECT_TRUE(viewer.received[0].FindDict("result"));
  EXPECT_FALSE(viewer.closed);
  viewer.received.clear();

  EXPECT_TRUE(host_.registry().RevokeLane("thread-1"));
  EXPECT_FALSE(fill.closed);
  EXPECT_FALSE(viewer.closed);
  host_.registry().GrantLane("thread-1");
  EXPECT_FALSE(fill.closed);
  EXPECT_FALSE(viewer.closed);

  fill.Send(R"({"id":2,"method":"Target.getTargets"})");
  ASSERT_EQ(1u, fill.received.size());
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(fill.received[0]));
  EXPECT_EQ("lane authority revoked",
            *fill.received[0].FindStringByDottedPath("error.message"));
  EXPECT_TRUE(fill.closed);
  viewer.Send(R"({"id":2,"method":"Target.getTargets"})");
  ASSERT_EQ(1u, viewer.received.size());
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(viewer.received[0]));
  EXPECT_EQ("lane authority revoked",
            *viewer.received[0].FindStringByDottedPath("error.message"));
  EXPECT_TRUE(viewer.closed);

  const std::string fresh = CopiedToken(
      Call(R"({"id":5,"method":"Magican.grantFill",)"
           R"("params":{"lane":"thread-1"}})" ));
  OtherConnection again(&host_, PeerIdentity::Unverified());
  SendHello(again, "magicvault", fresh);
  ASSERT_EQ(1u, again.received.size());
  EXPECT_TRUE(again.received[0].FindDict("result"));
  EXPECT_FALSE(again.closed);
}

// The granted DevTools id, not the tab handle. The same id stays visible.
// A contents swap of that id hides the tab and a popup claimed from it.
TEST_F(MagicanAutomationSessionTest, ViewerStaysOnTheGrantedTargetId) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(Call(R"({"id":1,"method":"Magican.grantLane",)"
                   R"("params":{"lane":"thread-1"}})")
                  .FindDict("result"));
  const std::string viewer_token = CopiedToken(Call(
      R"({"id":2,"method":"Magican.grantFill",)"
      R"("params":{"lane":"thread-1","targetId":"T1"}})" ));

  CreateSession();
  HelloToken("magician", "thread-1", viewer_token);
  EXPECT_EQ((std::set<std::string>{"T1"}),
            ListedTargetIds(Call(R"({"id":3,"method":"Target.getTargets"})")));
  // Ordinary navigation keeps the target id, and the tab stays visible.
  EXPECT_EQ((std::set<std::string>{"T1"}),
            ListedTargetIds(Call(R"({"id":4,"method":"Target.getTargets"})")));

  host_.AddTab(4, "https://d.example/");
  EXPECT_EQ("thread-1", host_.registry().ClaimPopup(1, 4, "T4", "T1"));
  host_.AddTab(7, "https://g.example/");
  EXPECT_EQ("thread-1", host_.registry().ClaimPopup(1, 7));
  EXPECT_EQ((std::set<std::string>{"T1", "T4"}),
            ListedTargetIds(Call(R"({"id":5,"method":"Target.getTargets"})")));

  host_.SetTargetId(4, "T4b");
  EXPECT_EQ((std::set<std::string>{"T1"}),
            ListedTargetIds(Call(R"({"id":6,"method":"Target.getTargets"})")));
  host_.SetTargetId(4, "T4");
  EXPECT_EQ((std::set<std::string>{"T1", "T4"}),
            ListedTargetIds(Call(R"({"id":7,"method":"Target.getTargets"})")));

  host_.SetTargetId(1, "T1b");
  const std::set<std::string> after_swap =
      ListedTargetIds(Call(R"({"id":8,"method":"Target.getTargets"})"));
  EXPECT_TRUE(after_swap.empty());

  const char kNotOwned[] =
      "the tab is not owned by this execution; attach is only "
      "allowed on task-created tabs, the bound owner tab, and their "
      "popups";
  base::DictValue attach =
      Call(R"({"id":9,"method":"Target.attachToTarget",)"
           R"("params":{"targetId":"T1b","flatten":true}})");
  EXPECT_EQ(kErrorGeneric, ErrorCode(attach));
  EXPECT_EQ(kNotOwned, *attach.FindStringByDottedPath("error.message"));
  EXPECT_TRUE(host_.channels.empty());
}

// A replaced intermediate opener loses the popups under it, including one
// the replacement opens afterwards. A popup of the granted target stays,
// and the list names that target as its opener. A popup observed before
// hello does not become visible when its claim waits until after hello.
TEST_F(MagicanAutomationSessionTest, ViewerDropsAReplacedOpenersPopups) {
  host_.AddTab(1, "https://a.example/");
  host_.registry().Own("thread-1", 1);
  const uint64_t early = host_.registry().ReservePopupSequence();
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(Call(R"({"id":1,"method":"Magican.grantLane",)"
                   R"("params":{"lane":"thread-1"}})")
                  .FindDict("result"));
  const std::string viewer_token = CopiedToken(Call(
      R"({"id":2,"method":"Magican.grantFill",)"
      R"("params":{"lane":"thread-1","targetId":"T1"}})" ));

  CreateSession();
  HelloToken("magician", "thread-1", viewer_token);

  host_.AddTab(3, "https://c.example/");
  EXPECT_EQ("thread-1",
            host_.registry().ClaimPopup(1, 3, "T3", "T1", early));
  host_.AddTab(4, "https://d.example/");
  EXPECT_EQ("thread-1", host_.registry().ClaimPopup(1, 4, "T4", "T1"));
  host_.AddTab(5, "https://e.example/");
  EXPECT_EQ("thread-1", host_.registry().ClaimPopup(4, 5, "T5", "T4"));
  base::DictValue before =
      Call(R"({"id":3,"method":"Target.getTargets"})");
  EXPECT_EQ((std::set<std::string>{"T1", "T4", "T5"}),
            ListedTargetIds(before));
  EXPECT_EQ(nullptr, ListedOpenerId(before, "T1"));
  const std::string* popup_opener = ListedOpenerId(before, "T4");
  ASSERT_TRUE(popup_opener);
  EXPECT_EQ("T1", *popup_opener);
  const std::string* child_opener = ListedOpenerId(before, "T5");
  ASSERT_TRUE(child_opener);
  EXPECT_EQ("T4", *child_opener);

  host_.SetTargetId(4, "T4b");
  // CheckTabAfterContentsDestroyed does this when the handle survives.
  host_.registry().DropPopupEdgesBeneath(4);
  EXPECT_EQ((std::set<std::string>{"T1"}),
            ListedTargetIds(Call(R"({"id":4,"method":"Target.getTargets"})")));
  const char kNotOwnedAttach[] =
      "the tab is not owned by this execution; attach is only "
      "allowed on task-created tabs, the bound owner tab, and their "
      "popups";
  const char kNotOwnedClose[] =
      "the tab is not owned by this execution; close is only "
      "allowed on task-created tabs, the bound owner tab, and their "
      "popups";
  base::DictValue attach_old =
      Call(R"({"id":7,"method":"Target.attachToTarget",)"
           R"("params":{"targetId":"T5","flatten":true}})");
  EXPECT_EQ(kErrorGeneric, ErrorCode(attach_old));
  EXPECT_EQ(kNotOwnedAttach,
            *attach_old.FindStringByDottedPath("error.message"));
  EXPECT_TRUE(host_.channels.empty());
  host_.AddTab(9, "https://i.example/");
  EXPECT_EQ("thread-1", host_.registry().ClaimPopup(4, 9, "T9", "T4b"));
  EXPECT_EQ((std::set<std::string>{"T1"}),
            ListedTargetIds(Call(R"({"id":5,"method":"Target.getTargets"})")));
  base::DictValue attach_new =
      Call(R"({"id":8,"method":"Target.attachToTarget",)"
           R"("params":{"targetId":"T9","flatten":true}})");
  EXPECT_EQ(kErrorGeneric, ErrorCode(attach_new));
  EXPECT_EQ(kNotOwnedAttach,
            *attach_new.FindStringByDottedPath("error.message"));
  base::DictValue close_new =
      Call(R"({"id":9,"method":"Target.closeTarget",)"
           R"("params":{"targetId":"T9"}})");
  EXPECT_EQ(kErrorGeneric, ErrorCode(close_new));
  EXPECT_EQ(kNotOwnedClose,
            *close_new.FindStringByDottedPath("error.message"));
  EXPECT_TRUE(host_.channels.empty());
  EXPECT_TRUE(host_.closed_tabs.empty());

  const uint64_t later = host_.registry().ReservePopupSequence();
  host_.AddTab(8, "https://h.example/");
  EXPECT_EQ("thread-1",
            host_.registry().ClaimPopup(1, 8, "T8", "T1", later));
  base::DictValue admitted =
      Call(R"({"id":6,"method":"Target.getTargets"})");
  EXPECT_EQ((std::set<std::string>{"T1", "T8"}), ListedTargetIds(admitted));
  const std::string* admitted_opener = ListedOpenerId(admitted, "T8");
  ASSERT_TRUE(admitted_opener);
  EXPECT_EQ("T1", *admitted_opener);
  EXPECT_EQ(nullptr, ListedOpenerId(admitted, "T1"));
  EXPECT_FALSE(AttachTo("T8").empty());
}

// A viewer does not get the lane's cookie methods or its closed-tab log.
// A foreign lane is still the lane refusal, before the other fields.
TEST_F(MagicanAutomationSessionTest,
       ViewerRefusesCookieAndClosedTabMethods) {
  host_.AddTab(1, "https://www.example.com/");
  host_.AddTab(2, "https://bank.com/");
  host_.registry().Own("thread-1", 1);
  host_.registry().Own("thread-1", 2);
  host_.registry().AddSite(1, "example.com");
  host_.registry().AddSite(2, "bank.com");
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(Call(R"({"id":1,"method":"Magican.grantLane",)"
                   R"("params":{"lane":"thread-1"}})")
                  .FindDict("result"));
  const std::string viewer_token = CopiedToken(Call(
      R"({"id":2,"method":"Magican.grantFill",)"
      R"("params":{"lane":"thread-1","targetId":"T1"}})" ));
  const std::string fill_token = CopiedToken(
      Call(R"({"id":3,"method":"Magican.grantFill",)"
           R"("params":{"lane":"thread-1"}})" ));

  OtherConnection viewer(&host_, PeerIdentity::Unverified());
  SendHello(viewer, "magician", viewer_token);
  ASSERT_TRUE(viewer.received[0].FindDict("result"));
  viewer.received.clear();
  viewer.Send(R"({"id":1,"method":"Target.attachToTarget",)"
              R"("params":{"targetId":"T1","flatten":true}})");
  ASSERT_EQ(2u, viewer.received.size());
  const std::string* session_id =
      viewer.received[0].FindStringByDottedPath("result.sessionId");
  ASSERT_TRUE(session_id);
  const std::string attached = *session_id;
  viewer.received.clear();
  ASSERT_FALSE(host_.channels.empty());
  ChannelRecord& record = *host_.channels.back();
  record.sent.clear();

  viewer.Send(R"({"id":2,"sessionId":")" + attached +
              R"(","method":"Network.getAllCookies"})");
  ASSERT_EQ(1u, viewer.received.size());
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(viewer.received[0]));
  EXPECT_EQ("method not allowed: Network.getAllCookies",
            *viewer.received[0].FindStringByDottedPath("error.message"));
  EXPECT_EQ(attached, *viewer.received[0].FindString("sessionId"));
  EXPECT_TRUE(record.sent.empty());
  viewer.received.clear();

  viewer.Send(R"({"id":3,"method":"Magican.closedTabs",)"
              R"("params":{"lane":"thread-1"}})");
  ASSERT_EQ(1u, viewer.received.size());
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(viewer.received[0]));
  EXPECT_EQ("method not allowed: Magican.closedTabs",
            *viewer.received[0].FindStringByDottedPath("error.message"));
  viewer.received.clear();

  viewer.Send(R"({"id":4,"method":"Magican.pinClosedTab",)"
              R"("params":{"lane":"thread-1","targetId":"T1"}})");
  ASSERT_EQ(1u, viewer.received.size());
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(viewer.received[0]));
  EXPECT_EQ("method not allowed: Magican.pinClosedTab",
            *viewer.received[0].FindStringByDottedPath("error.message"));
  viewer.received.clear();

  viewer.Send(R"({"id":5,"method":"Magican.unpinClosedTab",)"
              R"("params":{"lane":"thread-1","targetId":"T1",)"
              R"("generation":1}})");
  ASSERT_EQ(1u, viewer.received.size());
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(viewer.received[0]));
  EXPECT_EQ("method not allowed: Magican.unpinClosedTab",
            *viewer.received[0].FindStringByDottedPath("error.message"));
  viewer.received.clear();

  viewer.Send(R"({"id":6,"method":"Magican.pinClosedTab",)"
              R"("params":{"lane":"thread-2"}})");
  ASSERT_EQ(1u, viewer.received.size());
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(viewer.received[0]));
  EXPECT_EQ("method not allowed: Magican.pinClosedTab for another lane",
            *viewer.received[0].FindStringByDottedPath("error.message"));
  viewer.received.clear();

  viewer.Send(R"({"id":7,"method":"Magican.unpinClosedTab",)"
              R"("params":{"lane":"thread-2","targetId":"T1"}})");
  ASSERT_EQ(1u, viewer.received.size());
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(viewer.received[0]));
  EXPECT_EQ("method not allowed: Magican.unpinClosedTab for another lane",
            *viewer.received[0].FindStringByDottedPath("error.message"));
  viewer.received.clear();

  OtherConnection fill(&host_, PeerIdentity::Unverified());
  SendHello(fill, "magicvault", fill_token);
  ASSERT_TRUE(fill.received[0].FindDict("result"));
  fill.received.clear();
  fill.Send(R"({"id":1,"method":"Magican.closedTabs",)"
            R"("params":{"lane":"thread-1"}})");
  ASSERT_EQ(1u, fill.received.size());
  EXPECT_TRUE(fill.received[0].FindListByDottedPath("result.tabs"));
  fill.received.clear();
  fill.Send(R"({"id":2,"method":"Magican.pinClosedTab",)"
            R"("params":{"lane":"thread-1","targetId":"T1"}})");
  ASSERT_EQ(1u, fill.received.size());
  EXPECT_TRUE(fill.received[0].FindDict("result"));
  EXPECT_FALSE(fill.closed);
}

// Gap 5: the Edge worker's private control connection grants, closes and
// revokes only the Edge lanes it granted itself, and nothing else.
TEST_F(MagicanAutomationSessionTest, EdgeControlManagesOnlyItsOwnEdgeLanes) {
  CreateSession(PeerIdentity::Internal(InternalRole::kEdgeControl));
  Hello("magician", "null");
  EXPECT_TRUE(host_.control_sessions.empty());

  base::DictValue local = Call(
      R"({"id":1,"method":"Magican.grantLane","params":{"lane":"thread-1"}})");
  EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(local));
  EXPECT_FALSE(host_.registry().IsGranted("thread-1"));

  base::DictValue granted =
      Call(R"({"id":2,"method":"Magican.grantLane",)"
           R"("params":{"lane":"magican-edge:a","label":"Remote"}})");
  ASSERT_TRUE(granted.FindStringByDottedPath("result.token")) << granted;
  EXPECT_TRUE(host_.registry().IsGranted("magican-edge:a"));

  // An Edge lane someone else holds a grant for is not its own.
  host_.registry().GrantLane("magican-edge:b");
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":3,"method":"Magican.grantLane",)"
                           R"("params":{"lane":"magican-edge:b"}})")));
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":4,"method":"Magican.revokeLane",)"
                           R"("params":{"lane":"magican-edge:b"}})")));
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":5,"method":"Magican.closeLane",)"
                           R"("params":{"lane":"magican-edge:b"}})")));
  EXPECT_TRUE(host_.registry().IsGranted("magican-edge:b"));

  // No other control method, even for its own lane.
  for (const char* method :
       {R"({"id":6,"method":"Magican.setLaneStatus","params":{"lane":)"
        R"("magican-edge:a","executionId":"e","status":"running"}})",
        R"({"id":7,"method":"Magican.bindTab","params":{"lane":)"
        R"("magican-edge:a","tabId":1}})",
        R"({"id":8,"method":"Magican.observeLane","params":{"lane":)"
        R"("magican-edge:a","token":"x"}})",
        R"({"id":10,"method":"Magican.probeContextualAssist"})",
        R"({"id":11,"method":"Target.getTargets"})"}) {
    EXPECT_EQ(kErrorMethodNotAllowed, ErrorCode(Call(method))) << method;
  }
  EXPECT_FALSE(closed_);

  base::DictValue closed =
      Call(R"({"id":12,"method":"Magican.closeLane",)"
           R"("params":{"lane":"magican-edge:a"}})");
  EXPECT_EQ(true, closed.FindBoolByDottedPath("result.cleared")) << closed;
  base::DictValue revoked =
      Call(R"({"id":13,"method":"Magican.revokeLane",)"
           R"("params":{"lane":"magican-edge:a"}})");
  EXPECT_EQ(true, revoked.FindBoolByDottedPath("result.revoked")) << revoked;
  EXPECT_FALSE(host_.registry().IsGranted("magican-edge:a"));
  // Revoked, it is no longer one of its lanes.
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":14,"method":"Magican.closeLane",)"
                           R"("params":{"lane":"magican-edge:a"}})")));
}

// Gap 5: when the Edge worker's control connection goes away, the lanes it
// still held lose their authority with it.
TEST_F(MagicanAutomationSessionTest, EdgeControlRevokesItsLanesWhenItCloses) {
  CreateSession(PeerIdentity::Internal(InternalRole::kEdgeControl));
  Hello("magician", "null");
  ASSERT_TRUE(Call(R"({"id":1,"method":"Magican.grantLane",)"
                   R"("params":{"lane":"magican-edge:a"}})")
                  .FindStringByDottedPath("result.token"));
  host_.registry().GrantLane("thread-1");
  session_.reset();
  EXPECT_FALSE(host_.registry().IsGranted("magican-edge:a"));
  EXPECT_TRUE(host_.registry().IsGranted("thread-1"));
}

// Gap 5 (X3 r1 I5): losing the Edge worker's control connection while the
// browser runs ends its lanes as an orderly teardown would: the tabs they
// opened close, the run ends, and the grant goes. Nothing is answered.
TEST_F(MagicanAutomationSessionTest, EdgeControlLossClosesAndRevokesItsLanes) {
  for (const bool eof : {false, true}) {
    CreateSession(PeerIdentity::Internal(InternalRole::kEdgeControl));
    Hello("magician", "null");
    const std::string lane = eof ? "magican-edge:eof" : "magican-edge:lost";
    ASSERT_TRUE(Call(base::StrCat({R"({"id":1,"method":"Magican.grantLane",)",
                                   R"("params":{"lane":")", lane, R"("}})"}))
                    .FindStringByDottedPath("result.token"));
    const TabKey tab = eof ? 8 : 7;
    host_.AddTab(tab, "https://example.com/");
    ASSERT_TRUE(host_.registry().Own(lane, tab));
    host_.closed_tabs.clear();
    received_.clear();
    if (eof) {
      session_->OnClientReadEnded();
    } else {
      session_->OnConnectionLost();
    }
    EXPECT_EQ(std::vector<TabKey>{tab}, host_.closed_tabs);
    EXPECT_FALSE(host_.registry().IsGranted(lane));
    EXPECT_FALSE(host_.registry().RunIsOpen(lane));
    EXPECT_TRUE(received_.empty());
    // Once only.
    session_->OnConnectionLost();
    EXPECT_EQ(1u, host_.closed_tabs.size());
  }
}

// A public control connection's loss changes nothing for lanes.
TEST_F(MagicanAutomationSessionTest, MagicianControlLossLeavesLanes) {
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  ASSERT_TRUE(Call(R"({"id":1,"method":"Magican.grantLane",)"
                   R"("params":{"lane":"thread-1"}})")
                  .FindStringByDottedPath("result.token"));
  session_->OnConnectionLost();
  EXPECT_TRUE(host_.registry().IsGranted("thread-1"));
}

// Gap 5: Magician's own control connection never reaches an Edge lane, so
// an Edge lane's token never leaves the browser.
TEST_F(MagicanAutomationSessionTest, MagicianControlNeverReachesEdgeLanes) {
  CreateSession(PeerIdentity::Verified("com.magicbeans.magician"));
  Hello("magician", "null");
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":1,"method":"Magican.grantLane",)"
                           R"("params":{"lane":"magican-edge:a"}})")));
  EXPECT_FALSE(host_.registry().IsGranted("magican-edge:a"));
  host_.registry().GrantLane("magican-edge:a");
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":2,"method":"Magican.revokeLane",)"
                           R"("params":{"lane":"magican-edge:a"}})")));
  EXPECT_EQ(kErrorMethodNotAllowed,
            ErrorCode(Call(R"({"id":3,"method":"Magican.closeLane",)"
                           R"("params":{"lane":"magican-edge:a"}})")));
  EXPECT_TRUE(host_.registry().IsGranted("magican-edge:a"));
  // Its own lanes are unchanged.
  EXPECT_TRUE(Call(R"({"id":4,"method":"Magican.grantLane",)"
                   R"("params":{"lane":"thread-1"}})")
                  .FindStringByDottedPath("result.token"));
}

// Gap 5: the private scoped endpoint speaks only for an Edge lane, and only
// as agent-browser; a public peer cannot say hello on an Edge lane even
// with its token.
TEST_F(MagicanAutomationSessionTest, OnlyTheEdgeWorkerSpeaksForEdgeLanes) {
  CreateSession(PeerIdentity::Internal(InternalRole::kEdgeWorker));
  base::DictValue local = Call(base::StrCat(
      {R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)",
       R"("client":"agent-browser","lane":"thread-1","token":")",
       host_.registry().GrantLane("thread-1"), R"("}})"}));
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(local));
  EXPECT_TRUE(closed_);

  CreateSession(PeerIdentity::Internal(InternalRole::kEdgeWorker));
  closed_ = false;
  base::DictValue as_magician =
      Call(R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)"
           R"("client":"magician","lane":null}})");
  EXPECT_EQ("hello refused: client does not match the peer's code signature",
            *as_magician.FindStringByDottedPath("error.message"));

  const std::string token = host_.registry().GrantLane("magican-edge:a");
  CreateSession(PeerIdentity::Unverified());
  closed_ = false;
  base::DictValue public_peer = Call(base::StrCat(
      {R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)",
       R"("client":"agent-browser","lane":"magican-edge:a","token":")", token,
       R"("}})"}));
  EXPECT_EQ("hello refused: lane token missing, wrong or revoked",
            *public_peer.FindStringByDottedPath("error.message"));
  EXPECT_EQ(0, host_.registry().LiveConnections("magican-edge:a"));

  CreateSession(PeerIdentity::Internal(InternalRole::kEdgeWorker));
  closed_ = false;
  Hello("agent-browser",
        base::StrCat({R"("magican-edge:a","token":")", token, "\""}));
  EXPECT_FALSE(closed_);
  EXPECT_EQ(1, host_.registry().LiveConnections("magican-edge:a"));
  // The private control endpoint is lane-less.
  CreateSession(PeerIdentity::Internal(InternalRole::kEdgeControl));
  closed_ = false;
  base::DictValue control_with_lane = Call(base::StrCat(
      {R"({"id":0,"method":"Magican.hello","params":{"protocol":0,)",
       R"("client":"magician","lane":"magican-edge:a","token":")", token,
       R"("}})"}));
  EXPECT_EQ(kErrorHelloRequired, ErrorCode(control_with_lane));
  EXPECT_TRUE(closed_);
}

}  // namespace
}  // namespace magican::automation
