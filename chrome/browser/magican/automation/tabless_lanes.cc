// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/tabless_lanes.h"

#include <algorithm>
#include <utility>

#include "base/barrier_closure.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory_coordinator/traits.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/magican/automation/lane_partition.h"
#include "chrome/browser/profiles/profile.h"
#include "components/sessions/content/session_tab_helper.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_process_host.h"
#include "content/public/browser/site_instance.h"
#include "content/public/browser/storage_partition.h"
#include "content/public/browser/storage_partition_config.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "services/network/public/mojom/cookie_manager.mojom.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "ui/gfx/geometry/rect.h"
#include "url/gurl.h"

namespace magican::automation {

namespace {

constexpr base::MemoryConsumerTraits kTablessMemoryTraits(
    base::MemoryConsumerTraits::ConsumerType::kPassive,
    // The lanes' pages live in child renderer processes.
    base::MemoryConsumerTraits::InProcess::kNo);

constexpr char kReclaimedEvent[] = "Magican.tablessReclaimed";

// How often a draining slot that something still uses is checked again.
constexpr base::TimeDelta kDrainRetry = base::Seconds(2);

std::optional<std::string> TargetIdOf(content::WebContents* contents) {
  if (!contents) {
    return std::nullopt;
  }
  scoped_refptr<content::DevToolsAgentHost> agent =
      content::DevToolsAgentHost::GetOrCreateFor(contents);
  if (!agent) {
    return std::nullopt;
  }
  return agent->GetId();
}

}  // namespace

// A tab still uses its lane's slot (a promoted target's tab, or an isolated
// visible lane's tab): the slot is wiped only after that tab is gone.
class TablessLaneStore::SlotTabWatcher : public content::WebContentsObserver {
 public:
  SlotTabWatcher(base::WeakPtr<TablessLaneStore> store,
                 content::WebContents* contents,
                 int slot)
      : content::WebContentsObserver(contents),
        store_(std::move(store)),
        slot_(slot) {}

  int slot() const { return slot_; }

  void WebContentsDestroyed() override {
    Observe(nullptr);
    // Deletes `this`, after this call returns.
    if (store_) {
      store_->OnSlotTabGone(this);
    }
  }

 private:
  // Weak: OnSlotTabGone deletes a watcher on a posted task, which can run
  // after the store is gone.
  const base::WeakPtr<TablessLaneStore> store_;
  const int slot_;
};

TablessLaneStore::DialogManager::Pending::Pending() = default;
TablessLaneStore::DialogManager::Pending::Pending(Pending&&) = default;
TablessLaneStore::DialogManager::Pending&
TablessLaneStore::DialogManager::Pending::operator=(Pending&&) = default;
TablessLaneStore::DialogManager::Pending::~Pending() = default;

TablessLaneStore::DialogManager::DialogManager() = default;
TablessLaneStore::DialogManager::~DialogManager() = default;

void TablessLaneStore::DialogManager::RunJavaScriptDialog(
    content::WebContents* web_contents,
    content::RenderFrameHost* render_frame_host,
    content::JavaScriptDialogType dialog_type,
    const std::u16string& message_text,
    const std::u16string& default_prompt_text,
    DialogClosedCallback callback,
    bool* did_suppress_message) {
  // One dialog at a time per target, as a tab shows one.
  if (pending_.contains(web_contents)) {
    *did_suppress_message = true;
    return;
  }
  Pending pending;
  pending.callback = std::move(callback);
  pending.is_alert = dialog_type == content::JAVASCRIPT_DIALOG_TYPE_ALERT;
  pending.timer = std::make_unique<base::OneShotTimer>();
  pending.timer->Start(FROM_HERE, tabless::kDialogTimeout,
                       base::BindOnce(&DialogManager::Expire,
                                      weak_factory_.GetWeakPtr(),
                                      base::Unretained(web_contents)));
  pending_.insert_or_assign(web_contents, std::move(pending));
}

void TablessLaneStore::DialogManager::RunBeforeUnloadDialog(
    content::WebContents* web_contents,
    content::RenderFrameHost* render_frame_host,
    bool is_reload,
    DialogClosedCallback callback) {
  // No user to ask: leave the page.
  std::move(callback).Run(/*success=*/true, std::u16string());
}

bool TablessLaneStore::DialogManager::HandleJavaScriptDialog(
    content::WebContents* web_contents,
    bool accept,
    const std::u16string* prompt_override) {
  if (!pending_.contains(web_contents)) {
    return false;
  }
  Close(web_contents, accept,
        prompt_override ? *prompt_override : std::u16string());
  return true;
}

void TablessLaneStore::DialogManager::CancelDialogs(
    content::WebContents* web_contents,
    bool reset_state) {
  if (pending_.contains(web_contents)) {
    Close(web_contents, /*accept=*/false, std::u16string());
  }
}

void TablessLaneStore::DialogManager::Close(content::WebContents* web_contents,
                                            bool accept,
                                            const std::u16string& input) {
  auto it = pending_.find(web_contents);
  if (it == pending_.end()) {
    return;
  }
  DialogClosedCallback callback = std::move(it->second.callback);
  // Erased first: the callback can reenter (a new dialog right away).
  pending_.erase(it);
  if (callback) {
    std::move(callback).Run(accept, input);
  }
}

void TablessLaneStore::DialogManager::Expire(
    content::WebContents* web_contents) {
  auto it = pending_.find(web_contents);
  if (it == pending_.end()) {
    return;
  }
  // An alert has only OK. A confirm or a prompt left unanswered is
  // cancelled, which is what a page sees when a user dismisses it.
  Close(web_contents, /*accept=*/it->second.is_alert, std::u16string());
}

TablessLaneStore::Entry::Entry() = default;
TablessLaneStore::Entry::Entry(Entry&&) = default;
TablessLaneStore::Entry& TablessLaneStore::Entry::operator=(Entry&&) = default;
TablessLaneStore::Entry::~Entry() = default;

TablessLaneStore::LaneState::LaneState() = default;
TablessLaneStore::LaneState::~LaneState() = default;

TablessLaneStore::TablessLaneStore(BrowserAutomationHost* host) : host_(host) {
  memory_registration_.emplace(
      /*consumer_name=*/"MagicanTablessLanes", kTablessMemoryTraits, this,
      base::MemoryConsumerRegistration::CheckUnregister::kDisabled);
}

TablessLaneStore::~TablessLaneStore() {
  shutting_down_ = true;
  memory_registration_.reset();
  // The contents go first, while the host that watches them still exists
  // (the host destroys the store at the start of its own destructor).
  std::vector<TabKey> keys;
  for (const auto& [key, entry] : entries_) {
    keys.push_back(key);
  }
  for (TabKey key : keys) {
    Destroy(key);
  }
  slot_tabs_.clear();
}

AutomationHost::TablessGrant TablessLaneStore::GrantLane(
    const std::string& lane) {
  return Grant(lane, /*isolated=*/false);
}

AutomationHost::TablessGrant TablessLaneStore::GrantIsolatedLane(
    const std::string& lane) {
  return Grant(lane, /*isolated=*/true);
}

AutomationHost::TablessGrant TablessLaneStore::Grant(const std::string& lane,
                                                     bool isolated) {
  if (!GetProfile()) {
    return AutomationHost::TablessGrant::kUnavailable;
  }
  // The session ends a run of the other kind before it grants this one; a
  // lane never holds a slot of the wrong kind.
  if (const LaneState* existing = FindLane(lane);
      existing && existing->isolated != isolated) {
    return AutomationHost::TablessGrant::kUnavailable;
  }
  if (!pool_.SlotOf(lane)) {
    if (!tabless::AcceptsNewWork(CurrentPressure()) ||
        !pool_.Reserve(lane, isolated)) {
      return AutomationHost::TablessGrant::kNoCapacity;
    }
  }
  auto [it, inserted] = lanes_.try_emplace(lane);
  if (inserted) {
    it->second = std::make_unique<LaneState>();
    it->second->isolated = isolated;
  }
  LaneState& state = *it->second;
  state.reclaimed = false;
  state.orphan.Stop();
  OnLaneConnectionsChanged(lane, host_->registry().LiveConnections(lane));
  return AutomationHost::TablessGrant::kOk;
}

bool TablessLaneStore::IsTablessLane(const std::string& lane) const {
  const LaneState* state = FindLane(lane);
  return state && !state->isolated;
}

bool TablessLaneStore::IsIsolatedLane(const std::string& lane) const {
  const LaneState* state = FindLane(lane);
  return state && state->isolated;
}

void TablessLaneStore::OnLaneRevoked(const std::string& lane) {
  LaneState* state = FindLane(lane);
  if (!state) {
    return;
  }
  if (!state->isolated) {
    StartOrphanTimer(lane);
    return;
  }
  // Contract v1.3.1: revokeLane closes an isolated lane's window and its
  // slot drains now. The lane stays isolated (and reclaimed), so a late
  // createTarget is refused rather than opened in the user's jar.
  Reclaim(lane, tabless::ReclaimReason::kOrphaned);
}

void TablessLaneStore::StartOrphanTimer(const std::string& lane) {
  LaneState* state = FindLane(lane);
  if (!state || state->reclaimed || state->orphan.IsRunning()) {
    return;
  }
  state->orphan.Start(
      FROM_HERE, tabless::kOrphanGrace,
      base::BindOnce(&TablessLaneStore::Reclaim, weak_factory_.GetWeakPtr(),
                     lane, tabless::ReclaimReason::kOrphaned));
}

void TablessLaneStore::OnControlConnectionChanged(bool connected) {
  for (auto& [lane, state] : lanes_) {
    if (!connected) {
      StartOrphanTimer(lane);
    } else if (host_->registry().IsGranted(lane)) {
      // A revoked lane stays on its own orphan timer until it is granted.
      state->orphan.Stop();
    }
  }
}

void TablessLaneStore::OnLaneConnectionsChanged(const std::string& lane,
                                                int live) {
  LaneState* state = FindLane(lane);
  if (!state) {
    return;
  }
  // An isolated lane's window is visible and the user may be at it: no idle
  // reclaim (v1.3.1). Owner loss still reclaims it.
  if (live > 0 || state->reclaimed || state->isolated) {
    state->idle.Stop();
    return;
  }
  if (!state->idle.IsRunning()) {
    state->idle.Start(
        FROM_HERE, tabless::kIdleReclaim,
        base::BindOnce(&TablessLaneStore::Reclaim, weak_factory_.GetWeakPtr(),
                       lane, tabless::ReclaimReason::kIdle));
  }
}

void TablessLaneStore::EndLane(const std::string& lane) {
  if (!FindLane(lane)) {
    return;
  }
  // X1 I-2: the reservation goes now, so a fresh grant of the same lane id
  // can never inherit this run's jar. Only this run's targets close.
  const std::optional<int> slot = pool_.Release(lane);
  lanes_.erase(lane);
  if (slot) {
    CloseIsolatedSlot(*slot, lane);
  }
  CloseRunTargets(lane, slot);
  if (slot) {
    MaybeWipe(*slot);
  }
}

void TablessLaneStore::OnRunEnded(const std::string& lane) {
  if (!FindLane(lane)) {
    return;
  }
  // Called from a registry observer: the bookkeeping changes now, before a
  // fresh grant of the lane id can run; the targets close on a task.
  const std::optional<int> slot = pool_.Release(lane);
  lanes_.erase(lane);
  if (slot) {
    CloseIsolatedSlot(*slot, lane);
  }
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(&TablessLaneStore::CloseRunTargets,
                     weak_factory_.GetWeakPtr(), lane, slot));
}

void TablessLaneStore::CloseRunTargets(const std::string& lane,
                                       std::optional<int> slot) {
  for (TabKey key : LiveKeys()) {
    const Entry& entry = entries_.at(key);
    // A draining slot is not handed out again before its wipe, and the wipe
    // waits for these targets: the slot names the ended run. A reclaimed
    // run had released its slot already; then every target of the lane id
    // outside a fresh grant's slot is the ended run's.
    const bool ended_run = slot ? entry.slot == *slot
                                : pool_.SlotOf(lane) != entry.slot;
    if (entry.lane == lane && ended_run) {
      Close(key);
    }
  }
  if (slot) {
    MaybeWipe(*slot);
  }
}

void TablessLaneStore::OnProfileWillBeDestroyed() {
  // A WebContents must not outlive its BrowserContext: destroy every target
  // now, not on a posted task. The in-memory partitions die with the
  // profile, so nothing is wiped; a profile loaded again starts with a full
  // pool of fresh partitions.
  std::vector<TabKey> keys;
  for (const auto& [key, entry] : entries_) {
    keys.push_back(key);
  }
  profile_gone_ = true;
  for (TabKey key : keys) {
    Destroy(key);
  }
  profile_gone_ = false;
  lanes_.clear();
  slot_tabs_.clear();
  pool_.Reset();
  slot_users_.fill(0);
  wiping_.fill(false);
  promoted_slot_.fill(false);
  // A wipe in flight belongs to the old profile's partitions.
  wipe_weak_factory_.InvalidateWeakPtrs();
}

std::unique_ptr<content::WebContents> TablessLaneStore::CreateIsolatedContents(
    const std::string& lane,
    const GURL& url) {
  const LaneState* state = FindLane(lane);
  const std::optional<int> slot = pool_.SlotOf(lane);
  Profile* profile = GetProfile();
  if (!state || !state->isolated || state->reclaimed || !slot || !profile ||
      !pool_.IsIsolated(*slot)) {
    return nullptr;
  }
  // A fixed partition, as a tab-less target's: every navigation and every
  // window the page opens stays in the lane's slot (content keeps it across
  // navigations, site_instance.h). `url` only picks the first site; the
  // host loads it once the contents is in its tab, so its tab helpers see
  // the navigation.
  content::WebContents::CreateParams params(
      profile, content::SiteInstance::CreateForFixedStoragePartition(
                   profile, url, ConfigFor(profile, *slot)));
  std::unique_ptr<content::WebContents> contents =
      content::WebContents::Create(params);
  if (!contents) {
    return nullptr;
  }
  // The partition domain already keeps it out of session and tab restore;
  // the mark holds even before its first frame commits.
  sessions::ExcludeFromSessionPersistence(contents.get());
  ++slot_users_[*slot];
  slot_tabs_.push_back(std::make_unique<SlotTabWatcher>(
      weak_factory_.GetWeakPtr(), contents.get(), *slot));
  return contents;
}

bool TablessLaneStore::IsCurrentDrain(int slot, uint64_t generation) const {
  return pool_.IsCurrentDrain(slot, generation);
}

base::expected<TabKey, AutomationHost::TablessCreateError>
TablessLaneStore::Create(const std::string& lane,
                         const GURL& url,
                         gfx::Size size) {
  using Error = AutomationHost::TablessCreateError;
  LaneState* state = FindLane(lane);
  const std::optional<int> slot = pool_.SlotOf(lane);
  if (!state || state->reclaimed || !slot) {
    return base::unexpected(Error::kCapacity);
  }
  Profile* profile = GetProfile();
  if (!profile) {
    return base::unexpected(Error::kUnavailable);
  }
  if (LiveCount(lane) >= tabless::kMaxTargetsPerLane ||
      !tabless::AcceptsNewWork(CurrentPressure())) {
    return base::unexpected(Error::kCapacity);
  }
  // A fixed partition: every navigation, and every popup the page opens,
  // stays in the lane's slot.
  content::WebContents::CreateParams params(
      profile, content::SiteInstance::CreateForFixedStoragePartition(
                   profile, url, ConfigFor(profile, *slot)));
  params.initially_hidden = true;
  std::unique_ptr<content::WebContents> contents =
      content::WebContents::Create(params);
  if (!contents) {
    return base::unexpected(Error::kUnavailable);
  }
  const TabKey key = Adopt(lane, *slot, std::move(contents), size);
  content::NavigationController::LoadURLParams load(url);
  load.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  Contents(key)->GetController().LoadURLWithParams(load);
  return key;
}

content::WebContents* TablessLaneStore::Contents(TabKey key) const {
  auto it = entries_.find(key);
  if (it == entries_.end() || it->second.closing) {
    return nullptr;
  }
  return it->second.contents.get();
}

std::optional<TabKey> TablessLaneStore::KeyOf(
    const content::WebContents* contents) const {
  if (!contents) {
    return std::nullopt;
  }
  for (const auto& [key, entry] : entries_) {
    if (entry.contents.get() == contents && !entry.closing) {
      return key;
    }
  }
  return std::nullopt;
}

bool TablessLaneStore::InLaneSlot(TabKey key,
                                  content::RenderFrameHost* frame) const {
  auto it = entries_.find(key);
  Profile* profile = GetProfile();
  if (!frame || !profile || it == entries_.end() || it->second.closing ||
      pool_.SlotOf(it->second.lane) != it->second.slot) {
    return false;
  }
  content::StoragePartition* slot_partition = profile->GetStoragePartition(
      ConfigFor(profile, it->second.slot), /*can_create=*/false);
  return slot_partition && frame->GetStoragePartition() == slot_partition;
}

std::vector<TabKey> TablessLaneStore::LiveKeys() const {
  std::vector<TabKey> keys;
  for (const auto& [key, entry] : entries_) {
    if (!entry.closing) {
      keys.push_back(key);
    }
  }
  return keys;
}

bool TablessLaneStore::Close(TabKey key) {
  auto it = entries_.find(key);
  if (it == entries_.end() || it->second.closing) {
    return false;
  }
  it->second.closing = true;
  it->second.capture.RunAndReset();
  // Not now: the caller may be inside the session that drives this target,
  // or inside a delegate call of the contents itself.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&TablessLaneStore::Destroy,
                                weak_factory_.GetWeakPtr(), key));
  return true;
}

bool TablessLaneStore::IsClosing(TabKey key) const {
  auto it = entries_.find(key);
  return it != entries_.end() && it->second.closing;
}

void TablessLaneStore::SetAttached(TabKey key, bool attached) {
  auto it = entries_.find(key);
  if (it == entries_.end() || it->second.closing) {
    return;
  }
  Entry& entry = it->second;
  if (!attached) {
    entry.capture.RunAndReset();
    return;
  }
  if (!entry.capture) {
    // D1: the renderers are told the page is visible while a client drives
    // it, so it paints, runs rAF and lazy loads. No wake lock, and the
    // capture does not count as user activity.
    entry.capture = entry.contents->IncrementCapturerCount(
        entry.size, /*stay_hidden=*/false, /*stay_awake=*/false,
        /*is_activity=*/false);
  }
}

std::unique_ptr<content::WebContents> TablessLaneStore::TakeForPromotion(
    TabKey key) {
  auto it = entries_.find(key);
  if (it == entries_.end() || it->second.closing) {
    return nullptr;
  }
  Entry& entry = it->second;
  const int slot = entry.slot;
  entry.capture.RunAndReset();
  std::unique_ptr<content::WebContents> contents = std::move(entry.contents);
  entries_.erase(it);
  dialogs_.CancelDialogs(contents.get(), /*reset_state=*/true);
  // The tab strip installs its own delegate on insertion.
  contents->SetDelegate(nullptr);
  // Review C2 (C1 ruling): a slot that was ever promoted is retired, never
  // reused. Its jar is now shared with visible tabs the user can duplicate
  // or open windows from, which the store does not see.
  promoted_slot_[slot] = true;
  // The slot use moves from the entry to the promoted tab.
  slot_tabs_.push_back(std::make_unique<SlotTabWatcher>(
      weak_factory_.GetWeakPtr(), contents.get(), slot));
  return contents;
}

base::ListValue TablessLaneStore::List() const {
  std::map<std::string, base::ListValue> by_lane;
  for (const auto& [lane, state] : lanes_) {
    // Magician's "working offscreen" list: an isolated lane is visible
    // (v1.3.1) and has no offscreen targets.
    if (!state->isolated) {
      by_lane[lane];
    }
  }
  for (const auto& [key, entry] : entries_) {
    if (entry.closing) {
      continue;
    }
    std::optional<std::string> target_id = TargetIdOf(entry.contents.get());
    if (!target_id) {
      continue;
    }
    base::DictValue target;
    target.Set("targetId", *target_id);
    target.Set("url", entry.contents->GetLastCommittedURL().spec());
    target.Set("title", base::UTF16ToUTF8(entry.contents->GetTitle()));
    by_lane[entry.lane].Append(std::move(target));
  }
  base::ListValue lanes;
  for (auto& [lane, targets] : by_lane) {
    base::DictValue item;
    item.Set("lane", lane);
    item.Set("targets", std::move(targets));
    lanes.Append(std::move(item));
  }
  return lanes;
}

content::WebContents* TablessLaneStore::OpenURLFromTab(
    content::WebContents* source,
    const content::OpenURLParams& params,
    base::OnceCallback<void(content::NavigationHandle&)>
        navigation_handle_callback) {
  // A tab-less target navigates itself. Anything that would open another
  // window from the browser side is refused: script popups arrive through
  // AddNewContents, where the lane claims them.
  if (!KeyOf(source) ||
      params.disposition != WindowOpenDisposition::kCurrentTab) {
    return nullptr;
  }
  content::NavigationController::LoadURLParams load(params);
  base::WeakPtr<content::NavigationHandle> handle =
      source->GetController().LoadURLWithParams(load);
  if (handle && navigation_handle_callback) {
    std::move(navigation_handle_callback).Run(*handle);
  }
  return source;
}

content::WebContents* TablessLaneStore::AddNewContents(
    content::WebContents* source,
    std::unique_ptr<content::WebContents> new_contents,
    const GURL& target_url,
    WindowOpenDisposition disposition,
    const blink::mojom::WindowFeatures& window_features,
    bool user_gesture,
    bool* was_blocked) {
  const std::optional<TabKey> opener = KeyOf(source);
  Profile* profile = GetProfile();
  if (!opener || !new_contents || !profile) {
    return nullptr;
  }
  const Entry& opener_entry = entries_.at(*opener);
  const std::string lane = opener_entry.lane;
  const int slot = opener_entry.slot;
  const gfx::Size size = opener_entry.size;
  LaneState* state = FindLane(lane);
  if (!state || state->reclaimed || pool_.SlotOf(lane) != slot ||
      !host_->registry().RunIsOpen(lane) ||
      !host_->registry().IsOwned(lane, *opener)) {
    // Dropped: the popup closes with `new_contents`.
    return nullptr;
  }
  // The popup must share the opener's slot. Content keeps a fixed
  // partition across window.open; never adopt a contents that left it.
  content::StoragePartition* slot_partition =
      profile->GetStoragePartition(ConfigFor(profile, slot),
                                   /*can_create=*/false);
  if (!slot_partition ||
      profile->GetStoragePartition(new_contents->GetSiteInstance(),
                                   /*can_create=*/false) != slot_partition) {
    return nullptr;
  }
  if (LiveCount(lane) >= tabless::kMaxTargetsPerLane ||
      !tabless::AcceptsNewWork(CurrentPressure())) {
    base::ListValue ids;
    if (std::optional<std::string> id = TargetIdOf(new_contents.get())) {
      ids.Append(*id);
    }
    base::DictValue params;
    params.Set("lane", lane);
    params.Set("reason",
               tabless::ReclaimReasonName(tabless::ReclaimReason::kLimit));
    params.Set("targetIds", std::move(ids));
    host_->SendControlEvent(kReclaimedEvent, params);
    return nullptr;
  }
  const TabKey key = Adopt(lane, slot, std::move(new_contents), size);
  content::WebContents* contents = Contents(key);
  host_->OnTablessPopup(*opener, key, contents);
  return contents;
}

void TablessLaneStore::CloseContents(content::WebContents* source) {
  if (std::optional<TabKey> key = KeyOf(source)) {
    Close(*key);
  }
}

void TablessLaneStore::CanDownload(const GURL& url,
                                   const std::string& request_method,
                                   base::OnceCallback<void(bool)> callback) {
  // D3: no downloads from tab-less lanes in v1.
  std::move(callback).Run(false);
}

bool TablessLaneStore::CanEnterFullscreenModeForTab(
    content::RenderFrameHost* requesting_frame) {
  return false;
}

content::JavaScriptDialogManager* TablessLaneStore::GetJavaScriptDialogManager(
    content::WebContents* source) {
  return &dialogs_;
}

void TablessLaneStore::OnUpdateMemoryLimit() {
  if (CurrentPressure() == tabless::Pressure::kCritical) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&TablessLaneStore::ReclaimForMemory,
                                  weak_factory_.GetWeakPtr()));
  }
}

tabless::Pressure TablessLaneStore::CurrentPressure() const {
  if (memory_limit() <= base::MemoryLimit::CriticalPressureThreshold()) {
    return tabless::Pressure::kCritical;
  }
  if (memory_limit() <= base::MemoryLimit::ModeratePressureThreshold()) {
    return tabless::Pressure::kModerate;
  }
  return tabless::Pressure::kNone;
}

Profile* TablessLaneStore::GetProfile() const {
  return host_->AutomationProfile();
}

content::StoragePartitionConfig TablessLaneStore::ConfigFor(Profile* profile,
                                                           int slot) const {
  // v1.3.1: the slot's kind picks the partition, so an isolated visible
  // lane and a tab-less lane never meet in one jar.
  return content::StoragePartitionConfig::Create(
      profile, tabless::kPartitionDomain,
      tabless::PartitionName(slot, pool_.IsIsolated(slot)),
      /*in_memory=*/true);
}

TablessLaneStore::LaneState* TablessLaneStore::FindLane(
    const std::string& lane) {
  auto it = lanes_.find(lane);
  return it == lanes_.end() ? nullptr : it->second.get();
}

const TablessLaneStore::LaneState* TablessLaneStore::FindLane(
    const std::string& lane) const {
  auto it = lanes_.find(lane);
  return it == lanes_.end() ? nullptr : it->second.get();
}

size_t TablessLaneStore::LiveCount(const std::string& lane) const {
  return static_cast<size_t>(
      std::ranges::count_if(entries_, [&lane](const auto& item) {
        return !item.second.closing && item.second.lane == lane;
      }));
}

TabKey TablessLaneStore::Adopt(const std::string& lane,
                               int slot,
                               std::unique_ptr<content::WebContents> contents,
                               gfx::Size size) {
  const TabKey key = next_key_--;
  contents->SetDelegate(this);
  contents->Resize(gfx::Rect(size));
  Entry entry;
  entry.lane = lane;
  entry.slot = slot;
  entry.size = size;
  entry.contents = std::move(contents);
  entries_.emplace(key, std::move(entry));
  ++slot_users_[slot];
  return key;
}

void TablessLaneStore::Destroy(TabKey key) {
  auto it = entries_.find(key);
  if (it == entries_.end()) {
    return;
  }
  const int slot = it->second.slot;
  std::unique_ptr<content::WebContents> contents =
      std::move(it->second.contents);
  // Erasing runs the capture release while the contents is still alive.
  entries_.erase(it);
  if (contents) {
    dialogs_.CancelDialogs(contents.get(), /*reset_state=*/true);
    contents->SetDelegate(nullptr);
  }
  // The host's watcher hears WebContentsDestroyed and drops the target.
  contents.reset();
  ReleaseSlotUse(slot);
}

void TablessLaneStore::Reclaim(const std::string& lane,
                               tabless::ReclaimReason reason) {
  LaneState* state = FindLane(lane);
  if (!state || state->reclaimed) {
    return;
  }
  state->reclaimed = true;
  state->orphan.Stop();
  state->idle.Stop();
  base::ListValue ids;
  for (TabKey key : LiveKeys()) {
    Entry& entry = entries_.at(key);
    if (entry.lane != lane) {
      continue;
    }
    if (std::optional<std::string> id = TargetIdOf(entry.contents.get())) {
      ids.Append(*id);
    }
    Close(key);
  }
  if (std::optional<int> slot = pool_.Release(lane)) {
    // v1.3.1: an isolated lane's tabs (its window) close too.
    CloseIsolatedSlot(*slot, lane);
    MaybeWipe(*slot);
  }
  // An isolated lane is visible: Magician revoked it, or is gone; its tabs
  // close as tabs do, and it reports no offscreen targets.
  if (state->isolated) {
    return;
  }
  base::DictValue params;
  params.Set("lane", lane);
  params.Set("reason", tabless::ReclaimReasonName(reason));
  params.Set("targetIds", std::move(ids));
  // Nobody hears it when the reason is the control connection's absence;
  // Magician learns from the closed targets once it is back.
  host_->SendControlEvent(kReclaimedEvent, params);
}

void TablessLaneStore::ReclaimForMemory() {
  if (CurrentPressure() != tabless::Pressure::kCritical) {
    return;
  }
  std::vector<std::string> idle;
  for (const auto& [lane, state] : lanes_) {
    // An isolated lane's window is visible: memory reclaim leaves it.
    if (!state->reclaimed && !state->isolated &&
        host_->registry().LiveConnections(lane) == 0) {
      idle.push_back(lane);
    }
  }
  for (const std::string& lane : idle) {
    Reclaim(lane, tabless::ReclaimReason::kMemory);
  }
  if (!memory_escalation_.IsRunning()) {
    memory_escalation_.Start(
        FROM_HERE, tabless::kCriticalEscalation,
        base::BindOnce(&TablessLaneStore::EscalateMemoryReclaim,
                       weak_factory_.GetWeakPtr()));
  }
}

void TablessLaneStore::EscalateMemoryReclaim() {
  if (CurrentPressure() != tabless::Pressure::kCritical) {
    return;
  }
  std::map<std::string, size_t> targets;
  for (const auto& [lane, state] : lanes_) {
    if (!state->reclaimed && !state->isolated) {
      targets[lane] = LiveCount(lane);
    }
  }
  if (std::optional<std::string> busiest = tabless::BusiestLane(targets)) {
    Reclaim(*busiest, tabless::ReclaimReason::kMemory);
  }
}

void TablessLaneStore::ReleaseSlotUse(int slot) {
  if (slot_users_[slot] > 0) {
    --slot_users_[slot];
  }
  MaybeWipe(slot);
}

void TablessLaneStore::MaybeWipe(int slot) {
  if (shutting_down_ || profile_gone_ || wiping_[slot] ||
      !pool_.IsDraining(slot)) {
    return;
  }
  // Review C2: retired at once, and never wiped: the user's tabs may still
  // live in it.
  if (promoted_slot_[slot]) {
    pool_.FinishWipe(slot, /*ok=*/false);
    return;
  }
  if (slot_users_[slot] > 0) {
    return;
  }
  // X1 I-1: the store does not see every user of a slot (a promoted tab's
  // own popup, a service worker). Any renderer process or contents still
  // in the partition keeps it draining; the check runs again shortly.
  if (SlotStillInUse(slot)) {
    if (!drain_retry_.IsRunning()) {
      drain_retry_.Start(FROM_HERE, kDrainRetry,
                         base::BindRepeating(&TablessLaneStore::RetryDrains,
                                             base::Unretained(this)));
    }
    return;
  }
  WipeSlot(slot);
}

bool TablessLaneStore::SlotStillInUse(int slot) const {
  Profile* profile = GetProfile();
  content::StoragePartition* partition =
      profile ? profile->GetStoragePartition(ConfigFor(profile, slot),
                                             /*can_create=*/false)
              : nullptr;
  if (!partition) {
    return false;
  }
  for (content::RenderProcessHost::iterator it =
           content::RenderProcessHost::AllHostsIterator();
       !it.IsAtEnd(); it.Advance()) {
    if (it.GetCurrentValue()->GetStoragePartition() == partition) {
      return true;
    }
  }
  for (const scoped_refptr<content::DevToolsAgentHost>& agent :
       content::DevToolsAgentHost::GetOrCreateAll()) {
    content::WebContents* contents = agent->GetWebContents();
    if (contents && !contents->IsBeingDestroyed() &&
        PartitionOf(contents) == partition) {
      return true;
    }
  }
  return false;
}

void TablessLaneStore::RetryDrains() {
  bool pending = false;
  for (size_t slot = 0; slot < pool_.size(); ++slot) {
    const int index = static_cast<int>(slot);
    if (pool_.IsDraining(index) && !wiping_[slot]) {
      pending = true;
      MaybeWipe(index);
    }
  }
  if (!pending) {
    drain_retry_.Stop();
  }
}

void TablessLaneStore::WipeSlot(int slot) {
  Profile* profile = GetProfile();
  if (!profile) {
    pool_.FinishWipe(slot, /*ok=*/false);
    return;
  }
  content::StoragePartition* partition = profile->GetStoragePartition(
      ConfigFor(profile, slot), /*can_create=*/false);
  if (!partition) {
    // Never used: nothing to wipe.
    pool_.FinishWipe(slot, /*ok=*/true);
    return;
  }
  wiping_[slot] = true;
  // D2: cookies, every storage type and the code caches first, then a fresh
  // network context (sockets, TLS sessions, HSTS, host and auth caches and
  // the in-memory HTTP cache go with the old one).
  base::RepeatingClosure cleared = base::BarrierClosure(
      2, base::BindOnce(&TablessLaneStore::OnSlotDataCleared,
                        wipe_weak_factory_.GetWeakPtr(), slot));
  partition->ClearData(content::StoragePartition::REMOVE_DATA_MASK_ALL,
                       /*filter_builder=*/nullptr,
                       content::StoragePartition::StorageKeyPolicyMatcherFunction(),
                       network::mojom::CookieDeletionFilter::New(),
                       /*perform_storage_cleanup=*/true, base::Time(),
                       base::Time::Max(), cleared);
  partition->ClearCodeCaches(base::Time(), base::Time::Max(),
                             base::RepeatingCallback<bool(const GURL&)>(),
                             cleared);
}

void TablessLaneStore::OnSlotDataCleared(int slot) {
  wiping_[slot] = false;
  Profile* profile = GetProfile();
  content::StoragePartition* partition =
      profile ? profile->GetStoragePartition(ConfigFor(profile, slot),
                                             /*can_create=*/false)
              : nullptr;
  if (!partition) {
    pool_.FinishWipe(slot, /*ok=*/false);
    return;
  }
  // Review C2: something took the partition up while it was cleared. It is
  // not reset under a live user; the slot is retired instead.
  if (SlotStillInUse(slot)) {
    pool_.FinishWipe(slot, /*ok=*/false);
    return;
  }
  partition->ResetNetworkContextForMagican();
  pool_.FinishWipe(slot, /*ok=*/true);
}

void TablessLaneStore::OnSlotTabGone(SlotTabWatcher* watcher) {
  const int slot = watcher->slot();
  auto it = std::ranges::find_if(slot_tabs_, [watcher](const auto& item) {
    return item.get() == watcher;
  });
  if (it == slot_tabs_.end()) {
    return;
  }
  // Called from the watcher's own WebContentsDestroyed: delete it after
  // that call returns.
  base::SingleThreadTaskRunner::GetCurrentDefault()->DeleteSoon(
      FROM_HERE, std::move(*it));
  slot_tabs_.erase(it);
  ReleaseSlotUse(slot);
}

void TablessLaneStore::CloseIsolatedSlot(int slot, const std::string& lane) {
  // Called right after the release: the generation names this drain.
  if (pool_.IsDraining(slot) && pool_.IsIsolated(slot)) {
    CloseSlotTabs(slot, lane, pool_.Generation(slot));
  }
}

void TablessLaneStore::CloseSlotTabs(int slot,
                                     const std::string& lane,
                                     uint64_t generation) {
  // Not now: the caller may be a registry observer or a control command,
  // and closing a tab reenters the tab strip and the host's watchers.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(&TablessLaneStore::DoCloseSlotTabs,
                     wipe_weak_factory_.GetWeakPtr(), slot, lane, generation));
}

void TablessLaneStore::DoCloseSlotTabs(int slot,
                                       const std::string& lane,
                                       uint64_t generation) {
  // Only for the drain this was queued for: once the slot was wiped and
  // reserved again (even if it is draining again), its partition belongs to
  // a later run (X1 T5 r2 I-3).
  if (!pool_.IsCurrentDrain(slot, generation) || !pool_.IsIsolated(slot)) {
    return;
  }
  Profile* profile = GetProfile();
  content::StoragePartition* partition =
      profile ? profile->GetStoragePartition(ConfigFor(profile, slot),
                                             /*can_create=*/false)
              : nullptr;
  if (partition) {
    host_->CloseTabsInPartition(partition, lane, slot, generation);
  }
  MaybeWipe(slot);
}

}  // namespace magican::automation
