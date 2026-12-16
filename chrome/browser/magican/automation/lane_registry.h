// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_LANE_REGISTRY_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_LANE_REGISTRY_H_

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "base/functional/callback.h"
#include "base/time/time.h"
#include "base/unguessable_token.h"
#include "chrome/browser/magican/automation/lane_observers.h"
#include "url/gurl.h"

namespace magican::automation {

// Who may drive a tab (spec §2.6, G1).
enum class Control {
  kAgent,
  kUser,
};

// Lane authority C (contract v1 draft, out/contract-browser-sock-v1-draft.md):
// whether a hello or a live connection of a lane may act for it.
// Since the token flip (P1 exit G2; C1, 2 Dec 00:10) a lane is admitted
// only on its token: the v0 transition, where an ungranted lane was admitted
// on the hello's word, is over.
enum class LaneAdmission {
  // The lane is granted and the token matches.
  kTokenValid,
  // Anything else: the lane was never granted, its grant was revoked, or the
  // token is missing or wrong.
  kRefused,
};

// One grantFill token (contract v1 §4.3b). A viewer token names a target.
enum class FillRole {
  kFill,
  kViewer,
};

struct FillMatch {
  FillRole role = FillRole::kFill;
  std::string target_id;
};

// Browser-wide lane state, the C++ home of magicutor's THREAD_* statics
// (cdp_proxy.rs:44-153). Lanes are magician thread ids. Several connections
// of one lane share it (spec §4.1). UI thread only.
class LaneRegistry {
 public:
  LaneRegistry();
  LaneRegistry(const LaneRegistry&) = delete;
  LaneRegistry& operator=(const LaneRegistry&) = delete;
  ~LaneRegistry();

  // O1: a tab the lane created. Idempotent. Created tabs start under agent
  // control. Returns false, changing nothing, if another lane owns the tab.
  bool Own(const std::string& lane, TabKey tab);

  // O2: an existing owner tab bound to the lane. It is owned and survives
  // CloseLane. It starts under agent control like a created tab: nothing in
  // the browser can hand control back yet (G1, G2 is a TODO per SD7).
  // Binding is exclusive: returns false, changing nothing, if another lane
  // owns the tab, so two runs never drive one tab (hunt-X1-cdp-policy).
  bool Bind(const std::string& lane, TabKey tab);

  // O3: `popup` was opened by `opener`. If a lane owns the opener, that lane
  // owns the popup too, under the opener's control. `target_id` is the
  // popup's DevTools target id at claim. `opener_target_id` is the opener's
  // DevTools id when the popup was observed. Empty fails a viewer's check.
  // `observed_sequence` is the sequence reserved when the popup was first
  // seen; 0 assigns one now. A deferred claim keeps that earlier sequence,
  // so a popup observed before hello stays before the viewer's watermark.
  // Returns the claiming lane.
  std::optional<std::string> ClaimPopup(
      TabKey opener,
      TabKey popup,
      std::string_view target_id = {},
      std::string_view opener_target_id = {},
      uint64_t observed_sequence = 0);

  // O7: the tab is gone. Ownership ends on destruction, not on detach.
  void DropTab(TabKey tab);

  // Contract v1.3: the tab-less target `from` became the tab `to` (the same
  // WebContents, promoted). Its lane keeps it under `to`: ownership, the
  // bound mark, control and popup edges (as the popup and as the opener)
  // move. Observers hear `from` leave, then `to` join. Returns false,
  // changing nothing, when no lane owns `from`, `to` is already owned, or
  // either key is 0 or they are equal.
  bool Rekey(TabKey from, TabKey to);

  // O5: an empty owned set fails closed.
  bool IsOwned(const std::string& lane, TabKey tab) const;

  // Sorted.
  std::vector<TabKey> OwnedTabs(const std::string& lane) const;
  std::optional<TabKey> BoundTab(const std::string& lane) const;
  std::optional<std::string> LaneOf(TabKey tab) const;

  // Live connections of a lane (cdp_proxy.rs:1115-1129).
  void AddConnection(const std::string& lane);
  // Returns the connections left.
  int RemoveConnection(const std::string& lane);
  int LiveConnections(const std::string& lane) const;

  // G1: std::nullopt for tabs no lane owns. The user-control gate (G3)
  // applies only to owned tabs.
  std::optional<Control> GetControl(TabKey tab) const;
  void SetControl(TabKey tab, Control control);

  // Cookie scope B2: the sites (cookie_scope.h SiteForHost) the lane's tabs
  // committed while it owned them. Fed by the host's navigation observer;
  // ignored for tabs no lane owns. Cleared by CloseLane: the run is over.
  void AddSite(TabKey tab, std::string site);
  std::set<std::string> SitesOf(const std::string& lane) const;

  struct CloseResult {
    CloseResult();
    CloseResult(const CloseResult&);
    CloseResult& operator=(const CloseResult&);
    ~CloseResult();

    std::optional<TabKey> bound_tab;
    // Tabs the caller should close: owned tabs except the bound one and any
    // the user holds, or none when keep_tabs is set (cdp_proxy.rs:745-817).
    std::vector<TabKey> to_close;
    // Every tab the lane owned, including the bound one.
    std::vector<TabKey> owned;
  };

  // O10: releases the lane's tabs and returns what to close. Handed-off,
  // bound and user-held tabs leave the lane at once; tabs to close stay
  // owned until the caller drops them (DropTab once their close went out),
  // so a close that could not be requested can be retried. The lane's
  // live-connection count is kept: a connection may still be open.
  // `may_close` is a synchronous additional restriction for scoped callers.
  CloseResult CloseLane(const std::string& lane,
                        bool keep_tabs,
                        base::RepeatingCallback<bool(TabKey)> may_close = {});

  // Lane capability tokens (lane authority C). Magician grants a lane before
  // the run's clients connect and hands them the token; a hello for a
  // granted lane must present it.
  //
  // Returns the lane's token, minting one if it has none. A second grant
  // while this one holds keeps the token and the grant generation, so
  // clients of the first grant keep working. A grant after revoke mints a
  // new token and moves the generation. Clears an earlier revocation.
  std::string GrantLane(const std::string& lane);
  // The signed control connection that granted this run owns its receipt
  // stream. A live token can refresh the same execution's sink, but another
  // execution needs a new token so earlier clients cannot inherit its owner.
  std::string BindWorkActionReceipts(
      const std::string& lane,
      const std::string& execution_id,
      bool fresh_grant,
      bool tape_enabled,
      base::RepeatingCallback<void(const base::DictValue&)> send);
  void ClearWorkActionReceipts(const std::string& lane);
  std::string WorkActionReceiptEpoch(const std::string& lane) const;
  bool WorkActionExecutionMatches(const std::string& lane,
                                  std::string_view execution_id) const;
  void SendWorkActionReceipt(const LaneCommand& command);
  bool BeginTapeWorkAction(const LaneCommand& command,
                           const std::string& target_id);
  void InvalidateTapeWorkAction(const std::string& lane);
  void InvalidateTapeWorkActionForTab(TabKey tab);
  bool IsTapeWorkActionCurrent(const std::string& lane,
                               std::string_view execution_id,
                               TabKey tab,
                               std::string_view target_id,
                               int64_t receipt_id) const;
  void NoteTapeButton(const std::string& lane,
                      TabKey tab,
                      int64_t receipt_id,
                      std::optional<std::string> name,
                      base::RepeatingCallback<bool()> document_current);
  // A published button may have no admitted accessible name.
  struct TapeButton {
    std::optional<std::string> name;
    base::RepeatingCallback<bool()> document_current;
  };
  const TapeButton* ReadTapeButton(const std::string& lane,
                                   std::string_view execution_id,
                                   TabKey tab,
                                   std::string_view target_id,
                                   int64_t receipt_id) const;

  bool NoteTapePointerRelease(const LaneCommand& command,
                              base::UnguessableToken token,
                              base::RepeatingCallback<bool()> document_current);
  base::UnguessableToken ReadTapePointerRelease(const std::string& lane,
                                                std::string_view execution_id,
                                                TabKey tab,
                                                std::string_view target_id,
                                                int64_t receipt_id) const;

  struct TapeWitness {
    std::string role;
    std::optional<std::string> name;
    base::RepeatingCallback<bool()> document_current;
  };
  void NoteTapeWitness(const std::string& lane,
                       TabKey tab,
                       int64_t receipt_id,
                       std::string role,
                       std::optional<std::string> name,
                       base::RepeatingCallback<bool()> document_current);
  const TapeWitness* ReadTapeWitness(const std::string& lane,
                                     std::string_view execution_id,
                                     TabKey tab,
                                     std::string_view target_id,
                                     int64_t receipt_id) const;
  std::string_view ReadTapeWorkActionKind(const std::string& lane,
                                          std::string_view execution_id,
                                          TabKey tab,
                                          std::string_view target_id,
                                          int64_t receipt_id) const;
  void NoteTapeAdmissionPin(
      const LaneCommand& command,
      base::RepeatingCallback<bool()> document_current);
  void ConfirmTapeAdmissionWitness(const LaneCommand& command);
  void NoteTapeNavigation(const LaneCommand& command,
                          const GURL& expected_url,
                          int64_t prior_navigation_id);
  void NoteTapeNavigationStarted(TabKey tab,
                                 int64_t navigation_id,
                                 const base::UnguessableToken& loader_id);
  void NoteTapeNavigationCommitted(
      TabKey tab,
      int64_t navigation_id,
      const GURL& url,
      bool succeeded,
      const base::UnguessableToken& loader_id,
      base::RepeatingCallback<bool()> committed_document_current);
  bool HasTapeNavigationCommitted(const LaneCommand& command) const;
  bool ConfirmTapeNavigation(
      const LaneCommand& command,
      const std::optional<base::UnguessableToken>& loader_id,
      bool require_loader_id = false);
  void CancelTapeNavigation(const LaneCommand& command);

  // Drops the lane's token and moves the grant generation. Until the lane
  // is granted again, no hello for it is admitted. A fill or viewer of this
  // grant never regains authority. Returns whether the lane had a token. A
  // second revoke does not move the generation again.
  bool RevokeLane(const std::string& lane);
  // Whether Magician holds a current grant for the lane (granted, not
  // revoked since).
  bool IsGranted(const std::string& lane) const {
    return lane_tokens_.contains(lane);
  }
  // 0 until the first grant. Moves when a token is minted and when a token
  // is dropped. A second grant of a live token does not move it. Kept beside
  // the token, so closing an empty lane does not reset it.
  uint64_t GrantGeneration(const std::string& lane) const;

  // Installed only by verified Magician control. Never infer a new target
  // from a driver's active session during a reference operation.
  struct LiveGuard {
    TabKey tab;
    std::string id;
    std::string revision;
    std::string document;
    uint64_t wheel;
    bool started = false;
    // Expiration blocks subsequent sends. Only release or grant rotation
    // can remove the fence, so a delayed command cannot become unguarded.
    base::TimeTicks expires = base::TimeTicks::Now() + base::Seconds(65);
  };
  bool ArmLiveGuard(const std::string& lane, LiveGuard guard);
  bool FinishLiveGuard(const std::string& lane, const std::string& id);
  LiveGuard* GetLiveGuard(const std::string& lane);
  // Magician's closeLane ended the lane's run: pushed status is ignored
  // until the next GrantLane opens a new one (contract v1 §4.5).
  // The first closeLane's keepTabs stays. A retried control closeLane does
  // not replace it, so a later revoke sweeps with that first disposition.
  void EndRun(const std::string& lane, bool keep_tabs);
  // The keepTabs stored by EndRun, or nullopt when the run has not ended.
  std::optional<bool> EndedRunKeepTabs(const std::string& lane) const {
    auto it = ended_runs_.find(lane);
    if (it == ended_runs_.end()) {
      return std::nullopt;
    }
    return it->second;
  }
  // Granted, and its run not ended.
  bool RunIsOpen(const std::string& lane) const {
    return IsGranted(lane) && !ended_runs_.contains(lane);
  }
  // `token` may be null (none presented). Compared in constant time.
  LaneAdmission AdmitLane(const std::string& lane,
                          const std::string* token) const;

  // Set when the supervisor passed its control channel (kControlFdSwitch;
  // P5-headless, Opus r1 mitigation A and X3 r1 C1). The lane-less
  // `magician` control role is then reachable only over that channel: the
  // public socket's peer check can't tell Magician from a same-uid process
  // that execs Magician's binary after connecting. Set once, before the
  // socket listens.
  void SetControlOnlyOverSupervisorChannel() {
    control_only_over_supervisor_channel_ = true;
  }
  bool ControlOnlyOverSupervisorChannel() const {
    return control_only_over_supervisor_channel_;
  }

  // A single-use fill or viewer token.
  // Empty when `lane` is not granted, and a refusal adds nothing.
  static constexpr base::TimeDelta kFillGrantLifetime = base::Seconds(60);
  static constexpr size_t kMaxFillGrants = 16;
  std::string GrantFill(const std::string& lane,
                        const std::optional<std::string>& target_id,
                        base::TimeTicks now);
  // Does not spend the token. Another lane, or an expired token, is a miss.
  std::optional<FillMatch> PeekFill(const std::string& lane,
                                    std::string_view token,
                                    base::TimeTicks now) const;
  bool ConsumeFill(const std::string& lane,
                   std::string_view token,
                   base::TimeTicks now);
  void DropFillGrants(const std::string& lane);
  // The newest opener sequence. A claim or a reservation advances it. A
  // viewer hello keeps it, so a popup seen before hello stays before it.
  uint64_t PopupSequence() const { return popup_seq_; }
  // Burns a sequence when a popup is seen before it has a tab. ClaimPopup
  // then passes that sequence instead of taking a new one.
  uint64_t ReservePopupSequence();
  // The contents behind `opener` were replaced. Edges under it are gone.
  // `opener`'s own edge stays, with the target id it was claimed under.
  void DropPopupEdgesBeneath(TabKey opener);
  // `tab` is `root`, or a popup reached from it by at most 8 edges, each
  // claimed strictly after `after`. Anything else is not visible. This walk
  // is by handle and sequence. A viewer also checks the target ids.
  bool OpenedFrom(TabKey root, TabKey tab, uint64_t after) const;
  // The DevTools id ClaimPopup stored for `tab`. An empty stored id, or a
  // different id, does not match: a contents swap must not stay visible.
  bool PopupTargetMatches(TabKey tab, std::string_view target_id) const;
  // The opener handle ClaimPopup stored, if `tab` is a claimed popup.
  std::optional<TabKey> PopupOpener(TabKey tab) const;
  // The sequence ClaimPopup stored. Empty when `tab` has no edge.
  std::optional<uint64_t> PopupClaimSequence(TabKey tab) const;
  // The opener DevTools id stored for `tab`. Empty does not match.
  bool PopupOpenerMatches(TabKey tab,
                          std::string_view opener_target_id) const;

  // Contract v1 §9: told of ownership and connection changes here, and of
  // commands, events and pushed status by the session.
  LaneObservers& observers() { return observers_; }

 private:
  struct Lane {
    Lane();
    Lane(const Lane&);
    Lane& operator=(const Lane&);
    ~Lane();

    std::set<TabKey> owned;
    std::optional<TabKey> bound;
    // Every tab bound in this run, the current one included: the user's own
    // tabs, which closeLane never closes (contract v1 §4.4).
    std::set<TabKey> bound_ever;
    int live_connections = 0;
    std::set<std::string> sites;
  };

  bool OwnWithControl(const std::string& lane, TabKey tab, Control control);
  Lane* FindLane(const std::string& lane);
  const Lane* FindLane(const std::string& lane) const;
  void AdvanceGrantGeneration(const std::string& lane);

  struct FillGrant {
    std::string token;
    std::string lane;
    std::optional<std::string> target_id;
    base::TimeTicks expires;
  };

  struct PopupEdge {
    TabKey opener = 0;
    uint64_t sequence = 0;
    // The DevTools target id at claim. Empty fails a viewer's id check.
    std::string target_id;
    // The opener's DevTools id when this popup was observed.
    std::string opener_target_id;
  };

  std::map<std::string, Lane> lanes_;
  std::map<TabKey, Control> control_;
  // Kept apart from lanes_: a grant outlives the lane's tabs and
  // connections, and a revocation must outlive the grant.
  std::map<std::string, std::string> lane_tokens_;
  struct TapePointerRelease {
    base::UnguessableToken token;
    base::RepeatingCallback<bool()> document_current;
  };
  struct TapePendingNavigation {
    GURL expected_url;
    int64_t prior_navigation_id;
    std::optional<int64_t> attempted_navigation_id;
    std::optional<int64_t> committed_navigation_id;
    base::UnguessableToken attempted_loader_id;
    base::UnguessableToken committed_loader_id;
    GURL committed_url;
    bool commit_succeeded = false;
    base::RepeatingCallback<bool()> committed_document_current;
  };
  struct TapeWorkAction {
    int64_t receipt_id;
    TabKey tab;
    std::string target_id;
    std::string work_action;
    bool completed = false;
    std::optional<TapeButton> button;
    std::optional<TapePointerRelease> pointer_release;
    std::optional<TapeWitness> witness;
    std::optional<TapePendingNavigation> pending_navigation;
    base::RepeatingCallback<bool()> admission_pin;
  };
  struct WorkActionReceiptSink {
    std::string execution_id;
    std::string epoch;
    base::RepeatingCallback<void(const base::DictValue&)> send;
    bool tape_enabled;
    std::optional<TapeWorkAction> tape_action;
  };
  std::map<std::string, WorkActionReceiptSink> work_action_receipt_sinks_;
  // Beside the token. CloseLane erases an empty lane and must not reset
  // this, or a later grant could revive a fill of the previous one.
  std::map<std::string, uint64_t> grant_generation_;
  std::map<std::string, LiveGuard> live_guards_;
  std::set<std::string> revoked_lanes_;
  // Granted lanes whose run Magician closed, mapped to the first
  // closeLane's keepTabs. Cleared by GrantLane and RevokeLane.
  std::map<std::string, bool> ended_runs_;
  std::vector<FillGrant> fill_grants_;
  bool control_only_over_supervisor_channel_ = false;
  // popup -> the opener ClaimPopup saw, and the sequence of that claim.
  std::map<TabKey, PopupEdge> popup_openers_;
  uint64_t popup_seq_ = 0;
  LaneObservers observers_;
};

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_LANE_REGISTRY_H_
