// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_PURPOSES_PURPOSE_STRIP_H_
#define CHROME_BROWSER_MAGICAN_PURPOSES_PURPOSE_STRIP_H_

#include <stdint.h>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/containers/span.h"
#include "base/sequence_checker.h"
#include "base/time/time.h"
#include "chrome/browser/magican/wheel/wheel_state.h"
#include "components/saved_tab_groups/public/saved_tab_group.h"
#include "url/gurl.h"

class BrowserWindowInterface;

namespace content {
class RenderFrameHost;
class WebContents;
}  // namespace content

namespace magican::purposes {

// One tab the strip and the overview can both name. `session_id` is the
// session-restore id. Collapse and discard keep it. Ids that are not positive
// are ignored.
struct PurposeTab {
  int32_t session_id = 0;
  tab_groups::TabGroupPurposeKind purpose = tab_groups::TabGroupPurposeKind::kLoose;
  // Stable across tabs of one purpose. Loose tabs share "loose". Two groups
  // of the same kind keep different ids, so the overview does not merge them.
  std::string purpose_id;
  std::string purpose_label;
  std::string title;
  bool pinned = false;
  bool discarded = false;
  bool active = false;
  // Display only. Neither field authorizes work on this tab.
  std::optional<wheel::WheelDriver> driver;
  bool live_media_capture = false;
};

// Whether "File the matches" can run. `reason` is shown when it cannot.
// Leave stays a separate action. Dispatch still checks CanClusterLooseTabs.
struct LooseFilingOffer {
  bool available = false;
  std::string reason;
};

// The clean committed HTTP(S) address sent as an Ask-across group reference
// (AU1.shell.SC15): strips query and fragment, and refuses non-web schemes
// or embedded credentials. Returns an empty GURL when not admissible.
GURL CleanAskAcrossMemberUrl(const GURL& url);

enum class PurposeChipKind {
  kThread,
  kTask,
  kLesson,
  kLoose,
  kResting,
};

struct PurposeChip {
  PurposeChipKind kind = PurposeChipKind::kLoose;
  int count = 0;
};

// One named purpose in the tabs rail, in strip order. Discarded tabs are
// counted only in the Resting group, which is last. `id` is the saved purpose
// id, or "resting". A row is that id together with `kind`: the same stored id
// can name two kinds. `label` is that record's label, or "Resting".
struct PurposeGroup {
  std::string id;
  std::string label;
  PurposeChipKind kind = PurposeChipKind::kLoose;
  int count = 0;
  bool current = false;
  std::vector<int32_t> session_ids;
};

// One group-wide Ask grant embedded in the overview snapshot (AU1.shell.SC15;
// the web half consumes it in ui/unified-ui tabOverview model.ts). `ticket`
// is native-minted, single use, and bound to the minting window, its profile
// and the exact live membership; the web UI only echoes it back as
// #ask-across:<ticket>. Only thread, task and lesson groups are askable.
struct AskAcrossGrant {
  tab_groups::TabGroupPurposeKind kind =
      tab_groups::TabGroupPurposeKind::kLoose;
  std::string purpose_id;
  std::vector<int32_t> session_ids;
  std::string ticket;
};

// The purpose kind a rail chip names, when the chip's group can be asked
// across. Loose and Resting groups never grant Ask.
std::optional<tab_groups::TabGroupPurposeKind> AskablePurposeKind(
    PurposeChipKind kind);

// One member of an askable group recorded at mint time: the tab's session id
// and the navigation that committed the document it showed.
struct AskAcrossMember {
  int32_t session_id = 0;
  int64_t navigation_id = 0;
};

// What a consumed ticket hands back: the group's identity and the recorded
// membership the caller must revalidate against the live window.
struct AskAcrossTicketEntry {
  tab_groups::TabGroupPurposeKind kind =
      tab_groups::TabGroupPurposeKind::kLoose;
  std::string purpose_id;
  std::vector<AskAcrossMember> members;
  std::string ticket;
};

// SC15 consume revalidation, kept pure so it is unit-testable: true only
// when the live strip still holds the recorded group — same askable kind,
// same purpose id, and exactly the same set of member session ids. A
// same-document purpose reassignment (the tab never navigates, so the
// recorded navigation ids stay valid) and a member added or moved out since
// minting both return false.
bool AskAcrossMembershipCurrent(const AskAcrossTicketEntry& entry,
                                base::span<const PurposeTab> current_tabs);

// Live model-backed membership check for the Composer's Send-time fence
// (AU1.shell.SC15), matching the rail's group identity rules.
std::vector<PurposeTab> CollectPurposeTabs(TabStripModel& model);
bool AskAcrossMembershipCurrentInModel(const AskAcrossTicketEntry& entry,
                                       TabStripModel& model);

// One-time tickets for the group-wide Ask, mirroring BindTicketStore's
// discipline (swap-X3-C2-bindticket-r1). The rail overview mints one ticket
// per askable group at every snapshot publication (review r2 follow-up:
// the action is live again, and it opens the Composer floor with the exact
// admitted group attached). A ticket is 128 random bits as 32 lowercase hex
// characters, single use, valid for kLifetime, and bound to one window, one
// profile and the exact recorded membership: Consume hands the entry back
// only once, after which it cannot be retried whatever the revalidation
// outcome. Never logged. UI thread.
class AskAcrossTicketStore {
 public:
  static constexpr base::TimeDelta kLifetime = base::Minutes(10);
  // At most this many unexpired tickets are outstanding. A ticket already
  // handed out is never evicted for a new one: Mint refuses instead.
  static constexpr size_t kMaxOutstanding = 32;
  static constexpr size_t kTicketLength = 32;
  // At most this many members one ticket may record; a larger group mints
  // no ticket, so the action stays hidden for it.
  static constexpr size_t kMaxMembers = 16;

  AskAcrossTicketStore();
  AskAcrossTicketStore(const AskAcrossTicketStore&) = delete;
  AskAcrossTicketStore& operator=(const AskAcrossTicketStore&) = delete;
  ~AskAcrossTicketStore();

  // A new ticket for `members` in the window identified by `window_key` (the
  // BrowserWindowInterface's address; compared, never dereferenced) and the
  // profile identified by `profile_key`. Empty when kMaxOutstanding
  // unexpired tickets are outstanding, when `members` is empty, or when it
  // holds more than kMaxMembers entries.
  std::string Mint(const void* window_key,
                   const void* profile_key,
                   tab_groups::TabGroupPurposeKind kind,
                   std::string purpose_id,
                   std::vector<AskAcrossMember> members,
                   base::TimeTicks now);

  // True at most once per ticket: it was minted for `window_key` and
  // `profile_key`, is unused and unexpired. A presented ticket that matches a
  // stored one is removed whatever the outcome, so it cannot be retried; on
  // success `entry` receives the recorded group and membership.
  bool Consume(std::string_view ticket,
               const void* window_key,
               const void* profile_key,
               base::TimeTicks now,
               AskAcrossTicketEntry& entry);

  // Drops every ticket minted for `window_key`. Publish calls this before
  // minting fresh grants, so a republished snapshot cannot be asked across
  // with a stale membership.
  void RevokeWindow(const void* window_key);

  size_t outstanding_for_testing() const { return entries_.size(); }

 private:
  struct Entry {
    std::string ticket;
    uintptr_t window_key;
    uintptr_t profile_key;
    tab_groups::TabGroupPurposeKind kind;
    std::string purpose_id;
    std::vector<AskAcrossMember> members;
    base::TimeTicks minted;
  };

  void Purge(base::TimeTicks now);
  // Index of the stored entry equal to `ticket` (constant-time compare per
  // entry), or entries_.size().
  size_t Find(std::string_view ticket) const;

  std::vector<Entry> entries_;
  SEQUENCE_CHECKER(sequence_checker_);
};

// The browser's one store. UI thread.
AskAcrossTicketStore& GetAskAcrossTicketStore();

struct PurposeStripLayout {
  tab_groups::TabGroupPurposeKind expanded =
      tab_groups::TabGroupPurposeKind::kLoose;
  // The active tab's purpose id. "loose" when no active tab has an id.
  std::string expanded_purpose_id;
  // Both the kind and the saved id. The same stored id can name two kinds.
  bool IsExpanded(tab_groups::TabGroupPurposeKind kind,
                  std::string_view purpose_id) const;
  // "resting" when the active tab is discarded. Otherwise the purpose id.
  // The discarded flag decides. A saved id may use the same word.
  std::string current_group_id;
  // Pinned tabs, plus the current working set. That set is the expanded
  // purpose's live tabs, or the discarded tabs when Resting is current.
  std::vector<int32_t> visible_session_ids;
  // Live tabs outside that working set, rolled up by kind, then Resting.
  std::vector<PurposeChip> chips;
  // Every named group, including the current one, Loose, and Resting.
  std::vector<PurposeGroup> groups;
};

// The active tab's purpose stays expanded. With no active id, Loose does.
PurposeStripLayout LayoutPurposeStrip(base::span<const PurposeTab> tabs);

// Resting is discard. A pinned tab, an unknown id, and a tab that is already
// discarded are refused. A successful rest keeps `session_id`.
bool CanRestTab(const PurposeTab& tab);
bool MarkRested(PurposeTab& tab);

// Kind-level check. Two groups of one kind are not one purpose. The rail folds
// with BackgroundPurposeCollapsed. Ungrouped Loose tabs have no group to
// collapse; the strip does not hide their views.
bool BackgroundGroupCollapsed(tab_groups::TabGroupPurposeKind expanded,
                              tab_groups::TabGroupPurposeKind group);
bool BackgroundPurposeCollapsed(std::string_view expanded_purpose_id,
                                std::string_view group_purpose_id);

enum class OverviewRequestKind {
  // The document opened, or the fragment is only a snapshot. Not a confirm.
  kOpen,
  kConfirmLoose,
  kLeaveLoose,
  kRest,
  kFocus,
  // #ask-across:<ticket>: the group-wide Ask grant echoed from the snapshot.
  kAskAcross,
  kClose,
  kIgnore,
};

struct OverviewRequest {
  OverviewRequestKind kind = OverviewRequestKind::kIgnore;
  int32_t session_id = 0;
  // kAskAcross only: the grant ticket echoed from the snapshot.
  std::string ticket;
};

// `chrome-untrusted://magican-app/tab-overview#snapshot=` plus the tab list.
// `expanded` in that JSON is the active tab's purpose id, not the kind.
// Opening this URL is `kOpen` and does not confirm Loose. `grants` carries
// the snapshot's askAcross entries, one per askable group minted with its
// exact live membership (groups above AskAcrossTicketStore::kMaxMembers
// publish none); empty on hosts and platforms that do not stage the
// group-wide Ask, which keeps the action hidden there.
GURL OverviewDocumentUrl(
    base::span<const PurposeTab> tabs,
    const LooseFilingOffer& filing,
    base::span<const AskAcrossGrant> grants = {});

// The native sheet owns its WebContents independently of the tab strip.
void RegisterOverviewHost(content::WebContents& contents,
                          BrowserWindowInterface& window);
bool IsOwnedOverviewDocument(content::RenderFrameHost& frame);

OverviewRequest ParseOverviewFragment(std::string_view fragment);

// The JSON object carried in a snapshot fragment. Empty when the fragment is
// an action or is not a snapshot.
std::optional<std::string> OverviewSnapshotJson(std::string_view fragment);

}  // namespace magican::purposes

#endif  // CHROME_BROWSER_MAGICAN_PURPOSES_PURPOSE_STRIP_H_
