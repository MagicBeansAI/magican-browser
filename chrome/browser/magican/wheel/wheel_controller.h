// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_CONTROLLER_H_
#define CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_CONTROLLER_H_

#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/raw_ref.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/unguessable_token.h"
#include "chrome/browser/magican/automation/lane_observers.h"
#include "chrome/browser/magican/wheel/wheel_state.h"
#include "content/public/browser/weak_document_ptr.h"

namespace magican::automation {
class LaneRegistry;
}

namespace magican::wheel {

// The active Tutor lesson on the page. Owner clicks on a tab owned by the
// matching execution are recorded as redacted Tape rows (no coordinates,
// page text, or screenshots).
struct LessonTapeScope {
  automation::TabKey tab = 0;
  std::string execution_id;
  std::string lesson_id;
  std::string tab_revision;
  uint64_t document_generation = 0;
  base::TimeTicks lease_deadline;

  bool operator==(const LessonTapeScope&) const = default;
};

// The native automation host's UI-sequence publisher. The registry owns
// tab and run admission. The host reports the lifetime of the admitted tab
// handle and its current primary document. A notification can run inside a
// registry or tab-model update; callbacks can read and observe synchronously.
class WheelController final : public WheelStateProvider,
                              private automation::LaneStatusObserver {
 public:
  using SendControl =
      base::RepeatingCallback<bool(std::string_view lane,
                                   std::string_view execution_id,
                                   automation::ExecutionControlAction action,
                                   std::string_view request_id)>;
  using FindHandoffTab =
      base::RepeatingCallback<std::optional<automation::TabKey>(
          std::string_view target_id)>;
  using SendPeerGrantRelease = base::RepeatingCallback<bool(
      std::string_view request_id, const automation::PeerGrant& grant)>;

  explicit WheelController(automation::LaneRegistry& registry,
                           SendControl send_control = {},
                           FindHandoffTab find_handoff_tab = {},
                           SendPeerGrantRelease send_peer_grant_release = {});
  ~WheelController() override;

  WheelController(const WheelController&) = delete;
  WheelController& operator=(const WheelController&) = delete;

  void TabAvailable(automation::TabKey tab);
  void TabDocumentChanged(automation::TabKey tab,
                          bool replaced_contents = false);
  void TabClosed(automation::TabKey tab);
  void ClearTabs();

  // Called synchronously for a genuine activating input on the current tab.
  // The local hold lasts for the owned run, including across page changes.
  bool TakeWheelOnUserInput(automation::TabKey tab,
                            bool lesson_click_follows = false);
  bool CanRequestResume(automation::TabKey tab,
                        std::string_view lane,
                        std::string_view execution_id) const;
  bool RequestResume(automation::TabKey tab,
                     std::string_view lane,
                     std::string_view execution_id);
  bool CanRequestPeerTakeover(automation::TabKey tab,
                              std::string_view lane,
                              std::string_view execution_id) const;
  bool RequestPeerTakeover(automation::TabKey tab,
                           std::string_view lane,
                           std::string_view execution_id,
                           content::WeakDocumentPtr document);
  bool OnPeerGrantReleaseAcknowledged(
      std::string_view request_id,
      const automation::PeerGrant& grant,
      std::string_view outcome);
  void OnControlConnectionChanged(bool connected);
  // Drop irrelevant acknowledgments before the overlay and feed see them.
  bool AcceptsStatus(const automation::LaneStatus& status) const;
  // An agent can mutate only while the current owned tab has this revision.
  std::optional<uint64_t> AgentRevision(automation::TabKey tab) const;
  // A recorded frame requires a current agent driver and excludes a lane
  // that ever handed over to the person.
  std::optional<uint64_t> TapeCaptureRevision(
      automation::TabKey tab,
      std::string_view execution_id) const;
  bool HasUserHold(automation::TabKey tab) const;
  bool IsSignInHandoffTab(automation::TabKey tab) const;

  using LessonClickCallback = base::RepeatingCallback<void(
      const LessonTapeScope& scope,
      const std::string& lane,
      const std::string& request_id,
      bool user_input_took_wheel)>;
  void SetLessonTapeScope(std::optional<LessonTapeScope> scope);
  // A typed original-page step only borrows Wheel/Tape after this exact
  // execution has an exclusive bound tab. The caller owns the short lease.
  base::ScopedClosureRunner BindOriginalLessonExecution(
      LessonTapeScope scope,
      const std::string& lane);
  std::optional<std::string> ReadOriginalLessonExecution(
      automation::TabKey tab,
      const std::string& lane) const;
  std::optional<std::string> LaneForExecution(
      std::string_view execution_id) const;
  void SetLessonClickCallback(LessonClickCallback callback);
  // Records one owner click on an owned tab of the scoped lesson execution,
  // coalescing repeat clicks within 250 ms.
  void NotifyLessonUserClick(automation::TabKey tab,
                             base::TimeTicks now,
                             bool user_input_took_wheel = false);
  bool CanRecordLessonClick(const LessonTapeScope& scope,
                            std::string_view lane,
                            base::TimeTicks now,
                            bool user_input_took_wheel) const;

  base::CallbackListSubscription WatchWheel(automation::TabKey tab,
                                            WheelChanged callback) override;

 private:
  struct Entry;
  struct Update {
    scoped_refptr<Entry> entry;
    WheelSnapshot snapshot;
  };
  struct ResumeRequest {
    automation::TabKey tab;
    uint64_t revision;
    std::string id;
    base::TimeTicks deadline;
  };
  struct Run {
    Run();
    ~Run();

    void RetireExecution();
    void RearmPause();

    uint64_t epoch = 0;
    std::optional<std::string> execution_id;
    std::set<std::string> retired_executions;
    std::optional<std::string> pause_request_id;
    bool pause_needed = false;
    bool pause_sent = false;
    std::optional<ResumeRequest> resume;
    base::OneShotTimer resume_timeout;
    std::set<std::string> abandoned_resumes;
    bool repaused_on_running_hint = false;
    bool resume_required = false;
    bool needs_user = false;
    bool handoff = false;
    bool tape_private = false;
    std::optional<automation::TabKey> handoff_tab;
    bool paused = false;
    bool terminal = false;
    // The peer's name while another device or person drives this run
    // (LaneStatus::peer). Empty when this engine drives it.
    std::string peer_name;
    std::optional<automation::PeerGrant> peer_grant;
    std::optional<automation::PeerGrant> released_peer_grant;
    struct PeerTakeover {
      automation::TabKey tab = 0;
      uint64_t document_generation = 0;
      content::WeakDocumentPtr document;
      std::string request_id;
      automation::PeerGrant grant;
      PeerTakeoverState state = PeerTakeoverState::kPending;
      uint8_t retry_count = 0;
    };
    std::optional<PeerTakeover> peer_takeover;
  };

  bool CanRequestPeerTakeoverForEntry(automation::TabKey tab,
                                      const Run& run,
                                      const Entry& entry) const;

  // automation::LaneStatusObserver:
  void OnLaneStatusChanged(const automation::LaneStatus& status) override;
  void OnLaneRevoked(const std::string& lane) override;
  void OnLaneRunOpened(const std::string& lane) override;
  void OnLaneRunEnded(const std::string& lane) override;
  void OnTabControlChanged(automation::TabKey tab) override;
  void OnTabLaneChanged(automation::TabKey tab,
                        const std::optional<std::string>& lane) override;

  scoped_refptr<Entry> GetOrCreateEntry(automation::TabKey tab);
  void PruneTab(automation::TabKey tab);
  void SendPendingPause(const std::string& lane);
  void InvalidateResumeForTab(automation::TabKey tab);
  void InvalidateResume(Run& run);
  void OnResumeTimeout(const std::string& lane);
  void SchedulePause(const std::string& lane);
  bool IsCurrentResume(const std::string& lane,
                       const Run& run,
                       std::string_view id) const;
  void ReleaseHold(const std::string& lane, Run& run);
  void ClearHandoffForTab(automation::TabKey tab);
  void RefreshLane(const std::string& lane, bool invalidate_revision = false);
  void RefreshTab(automation::TabKey tab, bool invalidate_revision = false);
  void NotifyUpdates();
  void UpdateLessonTapeScope(std::optional<LessonTapeScope> scope);
  void ClearLessonTapeScope();
  bool HasOriginalLessonAuthority(automation::TabKey tab,
                                  const std::string& lane,
                                  std::string_view execution_id) const;
  void EndOriginalLessonExecution(base::UnguessableToken token);

  const raw_ref<automation::LaneRegistry> registry_;
  const SendControl send_control_;
  const FindHandoffTab find_handoff_tab_;
  const SendPeerGrantRelease send_peer_grant_release_;
  std::map<std::string, Run> runs_;
  std::map<automation::TabKey, scoped_refptr<Entry>> tabs_;
  std::deque<Update> updates_;
  bool notifying_ = false;
  uint64_t run_epoch_ = 0;
  uint64_t revision_ = 0;
  std::optional<LessonTapeScope> lesson_scope_;
  base::UnguessableToken original_lesson_token_;
  std::string original_lesson_lane_;
  base::OneShotTimer original_lesson_timeout_;
  LessonClickCallback lesson_click_callback_;
  base::TimeTicks last_lesson_click_at_;
  base::WeakPtrFactory<WheelController> weak_factory_{this};
};

}  // namespace magican::wheel

#endif  // CHROME_BROWSER_MAGICAN_WHEEL_WHEEL_CONTROLLER_H_
