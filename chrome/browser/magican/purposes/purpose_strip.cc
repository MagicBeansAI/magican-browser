// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/purposes/purpose_strip.h"

#include <array>
#include <set>
#include <utility>

#include "base/containers/span.h"
#include "base/json/json_writer.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/notreached.h"
#include "base/strings/escape.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "chrome/browser/magican/purposes/tab_purposes.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/magican_ui_origin.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_user_data.h"
#include "crypto/random.h"
#include "crypto/secure_util.h"
#include "url/origin.h"

namespace magican::purposes {
namespace {

constexpr std::string_view kSnapshotPrefix = "snapshot=";

class OverviewHostTag final
    : public content::WebContentsUserData<OverviewHostTag> {
 public:
  BrowserWindowInterface* window() const { return window_.get(); }

 private:
  friend class content::WebContentsUserData<OverviewHostTag>;
  OverviewHostTag(content::WebContents* contents,
                  BrowserWindowInterface& window)
      : WebContentsUserData(*contents), window_(window.GetWeakPtr()) {}

  const base::WeakPtr<BrowserWindowInterface> window_;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(OverviewHostTag);

std::string_view KindToken(tab_groups::TabGroupPurposeKind kind) {
  switch (kind) {
    case tab_groups::TabGroupPurposeKind::kThread:
      return "thread";
    case tab_groups::TabGroupPurposeKind::kTask:
      return "task";
    case tab_groups::TabGroupPurposeKind::kLesson:
      return "lesson";
    case tab_groups::TabGroupPurposeKind::kLoose:
      return "loose";
  }
  return "loose";
}

std::string_view ChipToken(PurposeChipKind kind) {
  switch (kind) {
    case PurposeChipKind::kThread:
      return "thread";
    case PurposeChipKind::kTask:
      return "task";
    case PurposeChipKind::kLesson:
      return "lesson";
    case PurposeChipKind::kLoose:
      return "loose";
    case PurposeChipKind::kResting:
      return "resting";
  }
  return "loose";
}

PurposeChipKind ChipKindFor(tab_groups::TabGroupPurposeKind kind) {
  switch (kind) {
    case tab_groups::TabGroupPurposeKind::kThread:
      return PurposeChipKind::kThread;
    case tab_groups::TabGroupPurposeKind::kTask:
      return PurposeChipKind::kTask;
    case tab_groups::TabGroupPurposeKind::kLesson:
      return PurposeChipKind::kLesson;
    case tab_groups::TabGroupPurposeKind::kLoose:
      return PurposeChipKind::kLoose;
  }
  return PurposeChipKind::kLoose;
}

int KindIndex(tab_groups::TabGroupPurposeKind kind) {
  switch (kind) {
    case tab_groups::TabGroupPurposeKind::kThread:
      return 0;
    case tab_groups::TabGroupPurposeKind::kTask:
      return 1;
    case tab_groups::TabGroupPurposeKind::kLesson:
      return 2;
    case tab_groups::TabGroupPurposeKind::kLoose:
      return 3;
  }
  return 3;
}

tab_groups::TabGroupPurposeKind ExpandedPurpose(
    base::span<const PurposeTab> tabs) {
  for (const PurposeTab& tab : tabs) {
    if (tab.active && tab.session_id > 0) {
      return tab.purpose;
    }
  }
  return tab_groups::TabGroupPurposeKind::kLoose;
}

std::string KindLabel(tab_groups::TabGroupPurposeKind kind) {
  switch (kind) {
    case tab_groups::TabGroupPurposeKind::kThread:
      return "Thread";
    case tab_groups::TabGroupPurposeKind::kTask:
      return "Task";
    case tab_groups::TabGroupPurposeKind::kLesson:
      return "Lesson";
    case tab_groups::TabGroupPurposeKind::kLoose:
      return "Loose";
  }
  return "Loose";
}

std::string PurposeIdOf(const PurposeTab& tab) {
  if (!tab.purpose_id.empty()) {
    return tab.purpose_id;
  }
  if (tab.purpose == tab_groups::TabGroupPurposeKind::kLoose) {
    return "loose";
  }
  return std::string(KindToken(tab.purpose)) + ":" +
         base::NumberToString(tab.session_id);
}

std::string PurposeLabelOf(const PurposeTab& tab) {
  if (!tab.purpose_label.empty()) {
    return tab.purpose_label;
  }
  return KindLabel(tab.purpose);
}

// The active tab's purpose id. Kind is not enough when two threads are open.
std::string ExpandedPurposeId(base::span<const PurposeTab> tabs) {
  for (const PurposeTab& tab : tabs) {
    if (tab.active && tab.session_id > 0) {
      return PurposeIdOf(tab);
    }
  }
  return "loose";
}

std::string_view DriverToken(wheel::WheelDriver driver) {
  switch (driver) {
    case wheel::WheelDriver::kYou:
      return "you";
    case wheel::WheelDriver::kMagican:
      return "magican";
    case wheel::WheelDriver::kNeedsYou:
      return "needs_you";
  }
  NOTREACHED();
}

bool IsWellFormedTicket(std::string_view ticket) {
  if (ticket.size() != AskAcrossTicketStore::kTicketLength) {
    return false;
  }
  for (char c : ticket) {
    if (!base::IsAsciiDigit(c) && !(c >= 'a' && c <= 'f')) {
      return false;
    }
  }
  return true;
}

std::string SnapshotJson(base::span<const PurposeTab> tabs,
                         const LooseFilingOffer& filing,
                         base::span<const AskAcrossGrant> ask_grants) {
  base::DictValue root;
  root.Set("expanded", ExpandedPurposeId(tabs));
  root.Set("fileLoose", filing.available);
  root.Set("fileLooseReason", filing.reason);
  base::ListValue list;
  for (const PurposeTab& tab : tabs) {
    if (tab.session_id <= 0) {
      continue;
    }
    base::DictValue item;
    item.Set("id", static_cast<int>(tab.session_id));
    item.Set("purpose", KindToken(tab.purpose));
    item.Set("purposeId", PurposeIdOf(tab));
    item.Set("purposeLabel", PurposeLabelOf(tab));
    item.Set("title", tab.title);
    item.Set("pinned", tab.pinned);
    item.Set("discarded", tab.discarded);
    if (tab.driver) {
      item.Set("driver", DriverToken(*tab.driver));
    }
    item.Set("liveMediaCapture", tab.live_media_capture);
    list.Append(std::move(item));
  }
  root.Set("tabs", std::move(list));
  // Named groups for the rail.
  const PurposeStripLayout layout = LayoutPurposeStrip(tabs);
  base::ListValue groups;
  for (const PurposeGroup& group : layout.groups) {
    base::DictValue item;
    item.Set("id", group.id);
    item.Set("label", group.label);
    item.Set("kind", ChipToken(group.kind));
    base::ListValue ids;
    for (int32_t id : group.session_ids) {
      ids.Append(static_cast<int>(id));
    }
    item.Set("tabIds", std::move(ids));
    item.Set("current", group.current);
    groups.Append(std::move(item));
  }
  root.Set("groups", std::move(groups));
  // Group-wide Ask grants (AU1.shell.SC15). Each entry carries a fresh
  // native-minted one-time ticket bound to this window and the exact live
  // membership; the web UI echoes it back as #ask-across:<ticket>.
  base::ListValue grants;
  for (const AskAcrossGrant& grant : ask_grants) {
    base::DictValue item;
    item.Set("kind", KindToken(grant.kind));
    item.Set("purposeId", grant.purpose_id);
    base::ListValue ids;
    for (int32_t id : grant.session_ids) {
      ids.Append(static_cast<int>(id));
    }
    item.Set("tabIds", std::move(ids));
    item.Set("ticket", grant.ticket);
    grants.Append(std::move(item));
  }
  if (!grants.empty()) {
    root.Set("askAcross", std::move(grants));
  }
  return base::WriteJson(root).value_or("{}");
}

bool ParseSessionId(std::string_view text, int32_t* id) {
  int parsed = 0;
  if (!base::StringToInt(text, &parsed) || parsed <= 0) {
    return false;
  }
  *id = parsed;
  return true;
}

}  // namespace

void RegisterOverviewHost(content::WebContents& contents,
                          BrowserWindowInterface& window) {
  OverviewHostTag::CreateForWebContents(&contents, window);
}

bool IsOwnedOverviewDocument(content::RenderFrameHost& frame) {
  auto* contents = content::WebContents::FromRenderFrameHost(&frame);
  const auto* tag =
      contents ? OverviewHostTag::FromWebContents(contents) : nullptr;
  auto* window = tag ? tag->window() : nullptr;
  if (!window || window->IsDeleteScheduled() ||
      contents->GetPrimaryMainFrame() != &frame) {
    return false;
  }
  const GURL& url = frame.GetLastCommittedURL();
  return chrome::IsPackagedMagicanUiUrl(url) && url.path() == "/tab-overview" &&
         !url.has_query() &&
         frame.GetLastCommittedOrigin().IsSameOriginWith(url);
}

bool PurposeStripLayout::IsExpanded(tab_groups::TabGroupPurposeKind kind,
                                    std::string_view purpose_id) const {
  return kind == expanded && purpose_id == expanded_purpose_id;
}

PurposeStripLayout LayoutPurposeStrip(base::span<const PurposeTab> tabs) {
  PurposeStripLayout layout;
  layout.expanded = ExpandedPurpose(tabs);
  layout.expanded_purpose_id = ExpandedPurposeId(tabs);
  // Resting follows the active tab's discarded flag. A saved id may be the
  // same word and still names a live purpose.
  bool active_discarded = false;
  for (const PurposeTab& tab : tabs) {
    if (tab.active && tab.session_id > 0) {
      active_discarded = tab.discarded;
      break;
    }
  }
  layout.current_group_id =
      active_discarded ? std::string("resting") : layout.expanded_purpose_id;
  const bool resting_current = active_discarded;
  std::array<int, 4> folded = {};
  int resting = 0;
  std::vector<PurposeGroup> live;
  std::vector<int32_t> resting_ids;
  for (const PurposeTab& tab : tabs) {
    if (tab.session_id <= 0) {
      continue;
    }
    if (tab.discarded) {
      ++resting;
      resting_ids.push_back(tab.session_id);
      if (tab.pinned || resting_current) {
        layout.visible_session_ids.push_back(tab.session_id);
      }
      continue;
    }
    const std::string id = PurposeIdOf(tab);
    const bool same_purpose = layout.IsExpanded(tab.purpose, id);
    const bool in_working_set =
        tab.pinned || (!resting_current && same_purpose);
    if (in_working_set) {
      layout.visible_session_ids.push_back(tab.session_id);
    }
    if (!tab.pinned && !in_working_set) {
      ++folded[KindIndex(tab.purpose)];
    }
    const PurposeChipKind chip_kind = ChipKindFor(tab.purpose);
    size_t index = live.size();
    for (size_t i = 0; i < live.size(); ++i) {
      if (live[i].id == id && live[i].kind == chip_kind) {
        index = i;
        break;
      }
    }
    if (index == live.size()) {
      PurposeGroup created;
      created.id = id;
      created.label = PurposeLabelOf(tab);
      created.kind = chip_kind;
      live.push_back(std::move(created));
      index = live.size() - 1;
    }
    PurposeGroup& group = live[index];
    if (group.label.empty()) {
      group.label = PurposeLabelOf(tab);
    }
    if (!resting_current && same_purpose) {
      group.current = true;
    }
    group.count += 1;
    group.session_ids.push_back(tab.session_id);
  }
  layout.groups = std::move(live);
  if (resting > 0) {
    PurposeGroup discarded;
    discarded.id = "resting";
    discarded.label = "Resting";
    discarded.kind = PurposeChipKind::kResting;
    discarded.count = resting;
    discarded.current = resting_current;
    discarded.session_ids = std::move(resting_ids);
    layout.groups.push_back(std::move(discarded));
  }
  const tab_groups::TabGroupPurposeKind kOrder[] = {
      tab_groups::TabGroupPurposeKind::kThread,
      tab_groups::TabGroupPurposeKind::kTask,
      tab_groups::TabGroupPurposeKind::kLesson,
      tab_groups::TabGroupPurposeKind::kLoose,
  };
  // std::array's operator[] is bounds-checked here. A C array is not.
  constexpr auto kChip = std::to_array<PurposeChipKind>({
      PurposeChipKind::kThread,
      PurposeChipKind::kTask,
      PurposeChipKind::kLesson,
      PurposeChipKind::kLoose,
  });
  for (tab_groups::TabGroupPurposeKind kind : kOrder) {
    const int count = folded[KindIndex(kind)];
    if (count <= 0) {
      continue;
    }
    layout.chips.push_back(PurposeChip{kChip[KindIndex(kind)], count});
  }
  if (resting > 0) {
    layout.chips.push_back(PurposeChip{PurposeChipKind::kResting, resting});
  }
  return layout;
}

bool CanRestTab(const PurposeTab& tab) {
  return tab.session_id > 0 && !tab.pinned && !tab.discarded;
}

std::optional<tab_groups::TabGroupPurposeKind> AskablePurposeKind(
    PurposeChipKind kind) {
  switch (kind) {
    case PurposeChipKind::kThread:
      return tab_groups::TabGroupPurposeKind::kThread;
    case PurposeChipKind::kTask:
      return tab_groups::TabGroupPurposeKind::kTask;
    case PurposeChipKind::kLesson:
      return tab_groups::TabGroupPurposeKind::kLesson;
    case PurposeChipKind::kLoose:
    case PurposeChipKind::kResting:
      return std::nullopt;
  }
  return std::nullopt;
}

bool AskAcrossMembershipCurrent(const AskAcrossTicketEntry& entry,
                                base::span<const PurposeTab> current_tabs) {
  // The complete current group, not the recorded one: the overview observes
  // its own document, so a purpose reassignment that never navigates the tab
  // leaves the recorded navigation ids valid while the membership is stale.
  const PurposeStripLayout layout = LayoutPurposeStrip(current_tabs);
  std::set<int32_t> minted_ids;
  for (const AskAcrossMember& member : entry.members) {
    minted_ids.insert(member.session_id);
  }
  for (const PurposeGroup& group : layout.groups) {
    if (group.id != entry.purpose_id) {
      continue;
    }
    const std::optional<tab_groups::TabGroupPurposeKind> kind =
        AskablePurposeKind(group.kind);
    if (!kind || *kind != entry.kind) {
      continue;
    }
    const std::set<int32_t> current_ids(group.session_ids.begin(),
                                        group.session_ids.end());
    return current_ids == minted_ids;
  }
  // The recorded purpose is gone or no longer askable.
  return false;
}

bool MarkRested(PurposeTab& tab) {
  if (!CanRestTab(tab)) {
    return false;
  }
  tab.discarded = true;
  return true;
}

bool BackgroundGroupCollapsed(tab_groups::TabGroupPurposeKind expanded,
                              tab_groups::TabGroupPurposeKind group) {
  return group != expanded;
}

bool BackgroundPurposeCollapsed(std::string_view expanded_purpose_id,
                                std::string_view group_purpose_id) {
  return group_purpose_id != expanded_purpose_id;
}

std::vector<PurposeTab> CollectPurposeTabs(TabStripModel& model) {
  std::vector<PurposeTab> tabs;
  for (int i = 0; i < model.count(); ++i) {
    tabs::TabInterface* tab = model.GetTabAtIndex(i);
    content::WebContents* contents = tab ? tab->GetContents() : nullptr;
    if (!contents) {
      continue;
    }
    PurposeTab record;
    record.session_id = sessions::SessionTabHelper::IdForTab(contents).id();
    record.pinned = tab->IsPinned();
    record.discarded = contents->WasDiscarded();
    record.active = model.active_index() == i;
    record.title = base::UTF16ToUTF8(tab->GetTitle());
    const auto purpose = PurposeForTab(*tab);
    if (purpose) {
      record.purpose = purpose->kind;
    }
    if (record.purpose != tab_groups::TabGroupPurposeKind::kLoose) {
      record.purpose_id.clear();
    }
    if (purpose && purpose->id.has_value() && !purpose->id->empty()) {
      record.purpose_id = *purpose->id;
    }
    if (const auto group = tab->GetGroup()) {
      if (record.purpose_id.empty()) {
        record.purpose_id = group->ToString();
      }
    }
    if (record.purpose_id.empty()) {
      record.purpose_id = base::NumberToString(record.session_id);
    }
    tabs.push_back(std::move(record));
  }
  return tabs;
}

bool AskAcrossMembershipCurrentInModel(const AskAcrossTicketEntry& entry,
                                       TabStripModel& model) {
  return AskAcrossMembershipCurrent(entry, CollectPurposeTabs(model));
}

GURL CleanAskAcrossMemberUrl(const GURL& url) {
  if (!url.is_valid() ||
      (url.scheme() != "https" && url.scheme() != "http") ||
      url.has_username() || url.has_password()) {
    return GURL();
  }
  return url.ReplaceComponents(GURL::Replacements().ClearQuery().ClearRef());
}

GURL OverviewDocumentUrl(base::span<const PurposeTab> tabs,
                         const LooseFilingOffer& filing,
                         base::span<const AskAcrossGrant> grants) {
  const std::string json = SnapshotJson(tabs, filing, grants);
  const std::string escaped = base::EscapeQueryParamValue(json, /*use_plus=*/false);
  return GURL(std::string(chrome::kPackagedMagicanUiOrigin) + "/tab-overview#" +
              std::string(kSnapshotPrefix) + escaped);
}

OverviewRequest ParseOverviewFragment(std::string_view fragment) {
  OverviewRequest request;
  if (fragment.empty() || fragment.starts_with(kSnapshotPrefix)) {
    request.kind = OverviewRequestKind::kOpen;
    return request;
  }
  if (fragment == "confirm-loose") {
    request.kind = OverviewRequestKind::kConfirmLoose;
    return request;
  }
  if (fragment == "leave-loose") {
    request.kind = OverviewRequestKind::kLeaveLoose;
    return request;
  }
  if (fragment == "close") {
    request.kind = OverviewRequestKind::kClose;
    return request;
  }
  const std::string_view kRest = "rest:";
  const std::string_view kFocus = "focus:";
  if (fragment.starts_with(kRest) &&
      ParseSessionId(fragment.substr(kRest.size()), &request.session_id)) {
    request.kind = OverviewRequestKind::kRest;
    return request;
  }
  if (fragment.starts_with(kFocus) &&
      ParseSessionId(fragment.substr(kFocus.size()), &request.session_id)) {
    request.kind = OverviewRequestKind::kFocus;
    return request;
  }
  const std::string_view kAskAcross = "ask-across:";
  if (fragment.starts_with(kAskAcross)) {
    // The web UI URL-encodes the ticket; tickets are URL-safe so the encoding
    // is normally the identity, but decode before checking the charset.
    std::string ticket = base::UnescapeURLComponent(
        fragment.substr(kAskAcross.size()),
        base::UnescapeRule::URL_SPECIAL_CHARS_EXCEPT_PATH_SEPARATORS);
    if (IsWellFormedTicket(ticket)) {
      request.kind = OverviewRequestKind::kAskAcross;
      request.ticket = std::move(ticket);
    }
    return request;
  }
  request.kind = OverviewRequestKind::kIgnore;
  return request;
}

std::optional<std::string> OverviewSnapshotJson(std::string_view fragment) {
  if (!fragment.starts_with(kSnapshotPrefix)) {
    return std::nullopt;
  }
  std::string json = base::UnescapeURLComponent(
      fragment.substr(kSnapshotPrefix.size()),
      base::UnescapeRule::SPACES | base::UnescapeRule::PATH_SEPARATORS |
          base::UnescapeRule::URL_SPECIAL_CHARS_EXCEPT_PATH_SEPARATORS);
  if (json.empty() || !json.starts_with('{')) {
    return std::nullopt;
  }
  return json;
}

AskAcrossTicketStore::AskAcrossTicketStore() = default;
AskAcrossTicketStore::~AskAcrossTicketStore() = default;

std::string AskAcrossTicketStore::Mint(
    const void* window_key,
    const void* profile_key,
    tab_groups::TabGroupPurposeKind kind,
    std::string purpose_id,
    std::vector<AskAcrossMember> members,
    base::TimeTicks now) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Purge(now);
  if (members.empty() || members.size() > kMaxMembers ||
      entries_.size() >= kMaxOutstanding) {
    return std::string();
  }
  const std::array<uint8_t, kTicketLength / 2> bytes =
      crypto::RandBytesAsArray<kTicketLength / 2>();
  std::string ticket = base::HexEncodeLower(bytes);
  entries_.push_back(Entry{ticket, reinterpret_cast<uintptr_t>(window_key),
                           reinterpret_cast<uintptr_t>(profile_key), kind,
                           std::move(purpose_id), std::move(members), now});
  return ticket;
}

bool AskAcrossTicketStore::Consume(std::string_view ticket,
                                   const void* window_key,
                                   const void* profile_key,
                                   base::TimeTicks now,
                                   AskAcrossTicketEntry& entry) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Purge(now);
  entry = AskAcrossTicketEntry();
  if (!IsWellFormedTicket(ticket)) {
    return false;
  }
  const size_t index = Find(ticket);
  if (index == entries_.size()) {
    return false;
  }
  const Entry stored = std::move(entries_[index]);
  entries_.erase(entries_.begin() + static_cast<ptrdiff_t>(index));
  if (stored.window_key != reinterpret_cast<uintptr_t>(window_key) ||
      stored.profile_key != reinterpret_cast<uintptr_t>(profile_key)) {
    return false;
  }
  entry.kind = stored.kind;
  entry.purpose_id = stored.purpose_id;
  entry.members = stored.members;
  entry.ticket = stored.ticket;
  return true;
}

void AskAcrossTicketStore::RevokeWindow(const void* window_key) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  std::erase_if(entries_, [window_key](const Entry& entry) {
    return entry.window_key == reinterpret_cast<uintptr_t>(window_key);
  });
}

void AskAcrossTicketStore::Purge(base::TimeTicks now) {
  std::erase_if(entries_, [now](const Entry& entry) {
    return now - entry.minted > kLifetime;
  });
}

size_t AskAcrossTicketStore::Find(std::string_view ticket) const {
  size_t found = entries_.size();
  for (size_t i = 0; i < entries_.size(); ++i) {
    if (crypto::SecureMemEqual(base::as_byte_span(entries_[i].ticket),
                               base::as_byte_span(ticket))) {
      found = i;
    }
  }
  return found;
}

AskAcrossTicketStore& GetAskAcrossTicketStore() {
  static base::NoDestructor<AskAcrossTicketStore> store;
  return *store;
}

}  // namespace magican::purposes
