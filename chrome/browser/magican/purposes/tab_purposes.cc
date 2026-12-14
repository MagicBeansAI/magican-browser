// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/purposes/tab_purposes.h"

#include <cstddef>
#include <utility>

#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/logging.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/notreached.h"
#include "base/task/sequenced_task_runner.h"
#include "chrome/browser/magican/automation/url_policy.h"
#include "chrome/browser/magican/common/automation_link.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/sync/sync_service_factory.h"
#include "chrome/browser/tab_group_sync/tab_group_sync_service_factory.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_group_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_delegate.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/magican_ui_origin.h"
#include "chrome/grit/generated_resources.h"
#include "components/saved_tab_groups/public/tab_group_sync_service.h"
#include "components/sync/service/sync_service.h"
#include "components/tab_groups/tab_group_color.h"
#include "components/tab_groups/tab_group_visual_data.h"
#include "components/tabs/public/tab_group.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_user_data.h"
#include "ui/base/l10n/l10n_util.h"
#include "url/gurl.h"

namespace magican::purposes {
namespace {

using tab_groups::TabGroupPurpose;
using tab_groups::TabGroupPurposeKind;

bool EnabledForProfile(Profile& profile) {
  return base::FeatureList::IsEnabled(chrome::features::kMagicanPhase3) &&
         profile.IsRegularProfile();
}

bool IsEligiblePage(content::WebContents& contents) {
  const GURL ui_origin = chrome::GetMagicanUiOrigin();
  return !NoAiTab(&contents) &&
         contents.GetLastCommittedURL().SchemeIsHTTPOrHTTPS() &&
         !automation::IsMagicianUiUrl(contents.GetLastCommittedURL(),
                                      ui_origin) &&
         !automation::IsMagicianUiUrl(contents.GetVisibleURL(), ui_origin);
}

TabStripModel* PurposeStrip(tabs::TabInterface& tab) {
  BrowserWindowInterface* window = tab.GetBrowserWindowInterface();
  if (!window || window->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      !EnabledForProfile(*window->GetProfile())) {
    return nullptr;
  }
  auto* strip = window->GetTabStripModel();
  return strip && strip->SupportsTabGroups() ? strip : nullptr;
}

bool HasLaneOwner(content::WebContents& contents) {
  auto* link = GetAutomationLink();
  return link && link->OwnsTab(contents);
}

class PurposeActivity : public content::WebContentsUserData<PurposeActivity> {
 public:
  base::ScopedClosureRunner Acquire() {
    ++active_;
    return base::ScopedClosureRunner(
        base::BindOnce(&PurposeActivity::Release, weak_factory_.GetWeakPtr()));
  }

  bool active() const { return active_ != 0; }

 private:
  friend class content::WebContentsUserData<PurposeActivity>;

  explicit PurposeActivity(content::WebContents* contents)
      : content::WebContentsUserData<PurposeActivity>(*contents) {
    no_ai_tab_subscription_ = ObserveNoAiTabChanges(base::BindRepeating(
        [](PurposeActivity* activity,
           base::WeakPtr<content::WebContents> changed) {
          if (changed.get() == &activity->GetWebContents() &&
              NoAiTab(changed.get())) {
            activity->weak_factory_.InvalidateWeakPtrs();
            activity->active_ = 0;
          }
        },
        base::Unretained(this)));
  }

  void Release() { --active_; }

  size_t active_ = 0;
  base::CallbackListSubscription no_ai_tab_subscription_;
  base::WeakPtrFactory<PurposeActivity> weak_factory_{this};

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(PurposeActivity);

class TeachStageTab : public content::WebContentsUserData<TeachStageTab> {
 public:
  ~TeachStageTab() override = default;

  std::optional<TabGroupPurpose> ReadPurpose() const {
    return still_presenting_.Run() ? std::optional(purpose_) : std::nullopt;
  }

 private:
  friend class content::WebContentsUserData<TeachStageTab>;

  TeachStageTab(content::WebContents* contents,
                TabGroupPurpose purpose,
                base::RepeatingCallback<bool()> still_presenting)
      : WebContentsUserData(*contents),
        purpose_(std::move(purpose)),
        still_presenting_(std::move(still_presenting)) {}

  const TabGroupPurpose purpose_;
  const base::RepeatingCallback<bool()> still_presenting_;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(TeachStageTab);

auto& TeachStageObservers() {
  static base::NoDestructor<
      base::RepeatingCallbackList<void(content::WebContents&)>>
      observers;
  return *observers;
}

}  // namespace

bool CanWritePurposes(Profile& profile) {
  if (!EnabledForProfile(profile)) {
    return false;
  }
  auto* sync = SyncServiceFactory::GetForProfile(&profile);
  if (sync && sync->GetTransportState() ==
                  syncer::SyncService::TransportState::ACTIVE) {
    static bool logged = false;
    if (!logged) {
      LOG(WARNING)
          << "Magican tab purposes are unavailable while sync is active";
      logged = true;
    }
    return false;
  }
  auto* groups =
      tab_groups::TabGroupSyncServiceFactory::GetForProfile(&profile);
  return groups && groups->CanStoreLocalMagicanPurpose();
}

std::optional<TabGroupPurpose> SavedPurposeForGroup(
    TabStripModel& strip,
    const tab_groups::TabGroupId& group) {
  if (!EnabledForProfile(*strip.profile())) {
    return std::nullopt;
  }
  auto* service =
      tab_groups::TabGroupSyncServiceFactory::GetForProfile(strip.profile());
  auto saved = service ? service->GetGroup(group) : std::nullopt;
  return saved ? saved->magican_purpose() : std::nullopt;
}

std::optional<TabGroupPurpose> PurposeForTab(tabs::TabInterface& tab) {
  auto* strip = PurposeStrip(tab);
  auto* contents = tab.GetContents();
  if (strip && contents && tab.IsMagicanOwned() && !tab.IsPinned() &&
      !tab.GetSplit() && !NoAiTab(contents)) {
    if (const auto* stage = TeachStageTab::FromWebContents(contents)) {
      if (auto purpose = stage->ReadPurpose()) {
        purpose->storage_scope.clear();
        return purpose;
      }
    }
  }
  if (!strip || !contents || !IsEligiblePage(*contents)) {
    return std::nullopt;
  }
  if (const auto group = tab.GetGroup()) {
    if (auto purpose = SavedPurposeForGroup(*strip, *group)) {
      purpose->storage_scope.clear();
      return purpose;
    }
  }
  return TabGroupPurpose{TabGroupPurposeKind::kLoose, std::nullopt};
}

std::optional<wheel::TabPurposeLabel> PurposeLabelForTab(
    tabs::TabInterface& tab) {
  if (!tab.IsMagicanOwned()) {
    return std::nullopt;
  }
  const auto purpose = PurposeForTab(tab);
  if (!purpose) {
    return std::nullopt;
  }
  switch (purpose->kind) {
    case TabGroupPurposeKind::kThread:
      return wheel::TabPurposeLabel::kThread;
    case TabGroupPurposeKind::kLesson:
      return wheel::TabPurposeLabel::kTeach;
    case TabGroupPurposeKind::kTask:
    case TabGroupPurposeKind::kLoose:
      return std::nullopt;
  }
  NOTREACHED();
}

void RegisterTeachStageTab(content::WebContents& contents,
                           TabGroupPurpose purpose,
                           base::RepeatingCallback<bool()> still_presenting) {
  TeachStageTab::CreateForWebContents(&contents, std::move(purpose),
                                      std::move(still_presenting));
  RefreshTeachStagePurpose(contents);
}

void RefreshTeachStagePurpose(content::WebContents& contents) {
  if (!TeachStageTab::FromWebContents(&contents)) {
    return;
  }
  // Creation attaches the tab to the lane after returning its target.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(
                     [](base::WeakPtr<content::WebContents> contents) {
                       if (contents) {
                         TeachStageObservers().Notify(*contents);
                       }
                     },
                     contents.GetWeakPtr()));
}

base::CallbackListSubscription ObserveTeachStagePurpose(
    base::RepeatingCallback<void(content::WebContents&)> callback) {
  return TeachStageObservers().Add(std::move(callback));
}

bool IsLooseTabEligible(tabs::TabInterface& tab) {
  auto* strip = PurposeStrip(tab);
  auto* contents = tab.GetContents();
  return strip && contents && !tab.IsPinned() && !tab.GetSplit() &&
         !tab.GetGroup() && IsEligiblePage(*contents) &&
         !HasLaneOwner(*contents);
}

bool AssignPurposeToTab(tabs::TabInterface& tab,
                        int64_t navigation_id,
                        const TabGroupPurpose& purpose) {
  // Purpose groups never take Chromium's next colour: driver hues are
  // reserved in the frame, so only grey, cyan and pink are used.
  int title_id = IDS_MAGICAN_PURPOSE_TASK;
  tab_groups::TabGroupColorId color = tab_groups::TabGroupColorId::kGrey;
  switch (purpose.kind) {
    case TabGroupPurposeKind::kThread:
      title_id = IDS_MAGICAN_PURPOSE_THREAD;
      color = tab_groups::TabGroupColorId::kCyan;
      break;
    case TabGroupPurposeKind::kTask:
      break;
    case TabGroupPurposeKind::kLesson:
      title_id = tab.IsMagicanOwned() ? IDS_MAGICAN_OMNIBOX_TEACH
                                      : IDS_MAGICAN_PURPOSE_LESSON;
      color = tab_groups::TabGroupColorId::kPink;
      break;
    case TabGroupPurposeKind::kLoose:
      return false;
  }

  const bool is_task = purpose.kind == TabGroupPurposeKind::kTask;
  auto* strip = PurposeStrip(tab);
  auto* contents = tab.GetContents();
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (!strip || !frame || !IsEligiblePage(*contents) ||
      frame->GetNavigationId() != navigation_id || !purpose.HasValidId() ||
      purpose.storage_scope.empty() || !CanWritePurposes(*strip->profile())) {
    return false;
  }
  if (const auto group = tab.GetGroup()) {
    return !is_task && SavedPurposeForGroup(*strip, *group) == purpose;
  }
  const int index = strip->GetIndexOfTab(&tab);
  // Label a confirmed Teach stage even when its native lane is already live.
  // A borrowed page still needs the original loose-tab admission.
  const bool is_owned_teach_stage =
      purpose.kind == TabGroupPurposeKind::kLesson && tab.IsMagicanOwned() &&
      !tab.IsPinned() && !tab.GetSplit();
  if (index == TabStripModel::kNoTab ||
      (!is_owned_teach_stage && !IsLooseTabEligible(tab)) ||
      ((is_task || is_owned_teach_stage) &&
       !strip->delegate()->IsTabStripEditable())) {
    return false;
  }

  auto* service =
      tab_groups::TabGroupSyncServiceFactory::GetForProfile(strip->profile());
  // Borrowed tabs keep their position. They may get a purpose label, but
  // only a tab Magican opened can join another Magican purpose group.
  if (!is_task && tab.IsMagicanOwned()) {
    for (const auto& group : service->GetAllGroups()) {
      if (group.magican_purpose() == purpose && group.local_group_id() &&
          strip->group_model()->ContainsTabGroup(*group.local_group_id())) {
        const auto* local =
            strip->group_model()->GetTabGroup(*group.local_group_id());
        const auto* first = local->GetFirstTab();
        if (first && first->IsMagicanOwned()) {
          strip->AddToExistingGroup({index}, *group.local_group_id());
          return tab.GetGroup() == group.local_group_id();
        }
      }
    }
  }
  const auto group = strip->AddToNewGroup({index});
  if (!service->SetLocalMagicanPurpose(group, purpose)) {
    // Roll back the temporary group when purpose storage rejects the write.
    // A rejected Teach or Thread assignment must not leave the page grouped.
    if (tab.GetGroup() == group) {
      const int current_index = strip->GetIndexOfTab(&tab);
      if (current_index != TabStripModel::kNoTab) {
        strip->RemoveFromGroup({current_index});
      }
    }
    return false;
  }
  const bool collapsed =
      strip->group_model()->GetTabGroup(group)->visual_data()->is_collapsed();
  strip->ChangeTabGroupVisuals(
      group, tab_groups::TabGroupVisualData(
                 l10n_util::GetStringUTF16(title_id), color, collapsed));
  return true;
}

void TagTaskGroup(TabStripModel& strip,
                  const tab_groups::TabGroupId& group,
                  const std::string& execution_id) {
  if (execution_id.empty() || !IsNativeAutomationEnabled() ||
      !CanWritePurposes(*strip.profile())) {
    return;
  }
  auto* service =
      tab_groups::TabGroupSyncServiceFactory::GetForProfile(strip.profile());
  service->SetLocalMagicanPurpose(group,
                                  {TabGroupPurposeKind::kTask, execution_id});
}

base::ScopedClosureRunner ProtectTabWhilePurposeActive(
    content::WebContents& contents) {
  if (NoAiTab(&contents) ||
      !base::FeatureList::IsEnabled(chrome::features::kMagicanPhase3)) {
    return {};
  }
  PurposeActivity::CreateForWebContents(&contents);
  return PurposeActivity::FromWebContents(&contents)->Acquire();
}

bool HasLivePurposeWork(content::WebContents& contents) {
  if (!base::FeatureList::IsEnabled(chrome::features::kMagicanPhase3)) {
    return false;
  }
  const auto* activity = PurposeActivity::FromWebContents(&contents);
  return (activity && activity->active()) || HasLaneOwner(contents);
}

}  // namespace magican::purposes
