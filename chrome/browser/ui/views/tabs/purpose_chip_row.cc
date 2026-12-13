// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/tabs/purpose_chip_row.h"

#include <optional>
#include <utility>

#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "chrome/browser/magican/purposes/tab_purposes.h"
#include "chrome/browser/ui/tabs/tab_group_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/vertical_tab_strip_state_controller.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/tabs/tab_overview_host.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/tabs/public/tab_group.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/layout/flex_layout.h"

namespace magican {
namespace {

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

// One purpose id per saved purpose. Ungrouped loose tabs share "loose".
void FillPurposeIdentity(TabStripModel& model,
                         tabs::TabInterface& tab,
                         purposes::PurposeTab& record) {
  record.purpose = tab_groups::TabGroupPurposeKind::kLoose;
  record.purpose_id = "loose";
  record.purpose_label = "Loose";
  const std::optional<tab_groups::TabGroupPurpose> purpose =
      purposes::PurposeForTab(tab);
  if (purpose) {
    record.purpose = purpose->kind;
  }
  if (record.purpose != tab_groups::TabGroupPurposeKind::kLoose) {
    record.purpose_id.clear();
    record.purpose_label = KindLabel(record.purpose);
  }
  if (purpose && purpose->id.has_value() && !purpose->id->empty()) {
    record.purpose_id = *purpose->id;
  }
  if (const std::optional<tab_groups::TabGroupId> group = tab.GetGroup()) {
    if (record.purpose_id.empty()) {
      record.purpose_id = group->ToString();
    }
    if (record.purpose != tab_groups::TabGroupPurposeKind::kLoose) {
      if (auto* groups = model.group_model()) {
        const TabGroup* saved = groups->GetTabGroup(*group);
        const tab_groups::TabGroupVisualData* visual =
            saved ? saved->visual_data() : nullptr;
        if (visual && !visual->title().empty()) {
          record.purpose_label = base::UTF16ToUTF8(visual->title());
        }
      }
    }
  }
  if (record.purpose_id.empty()) {
    record.purpose_id = base::NumberToString(record.session_id);
  }
}

std::u16string ChipText(const purposes::PurposeChip& chip) {
  std::u16string name;
  switch (chip.kind) {
    case purposes::PurposeChipKind::kThread:
      name = u"Thread";
      break;
    case purposes::PurposeChipKind::kTask:
      name = u"Task";
      break;
    case purposes::PurposeChipKind::kLesson:
      name = u"Lesson";
      break;
    case purposes::PurposeChipKind::kLoose:
      name = u"Loose";
      break;
    case purposes::PurposeChipKind::kResting:
      name = u"Resting";
      break;
  }
  return name + u" · " + base::NumberToString16(chip.count);
}

}  // namespace

std::vector<purposes::PurposeTab> CollectPurposeTabs(TabStripModel& model) {
  std::vector<purposes::PurposeTab> tabs;
  for (int i = 0; i < model.count(); ++i) {
    tabs::TabInterface* tab = model.GetTabAtIndex(i);
    if (!tab) {
      continue;
    }
    content::WebContents* contents = tab->GetContents();
    if (!contents) {
      continue;
    }
    purposes::PurposeTab record;
    record.session_id = sessions::SessionTabHelper::IdForTab(contents).id();
    record.pinned = tab->IsPinned();
    record.discarded = contents->WasDiscarded();
    record.active = model.active_index() == i;
    record.title = base::UTF16ToUTF8(tab->GetTitle());
    FillPurposeIdentity(model, *tab, record);
    tabs.push_back(std::move(record));
  }
  return tabs;
}

void FoldBackgroundPurposeGroups(TabStripModel& model) {
  if (!model.group_model()) {
    return;
  }
  const purposes::PurposeStripLayout layout =
      purposes::LayoutPurposeStrip(CollectPurposeTabs(model));
  for (const tab_groups::TabGroupId& id : model.group_model()->ListTabGroups()) {
    const std::optional<tab_groups::TabGroupPurpose> purpose =
        purposes::SavedPurposeForGroup(model, id);
    if (!purpose) {
      continue;
    }
    const bool collapse =
        purposes::BackgroundGroupCollapsed(layout.expanded, purpose->kind);
    TabGroup* group = model.group_model()->GetTabGroup(id);
    if (group && group->GetFirstTab() &&
        group->GetFirstTab()->IsMagicanOwned()) {
      continue;
    }
    const tab_groups::TabGroupVisualData* visual =
        group ? group->visual_data() : nullptr;
    if (!visual || visual->is_collapsed() == collapse) {
      continue;
    }
    // is_customized stays false. A true value latches and blocks later sync
    // of the group's own name.
    model.ChangeTabGroupVisuals(
        id,
        tab_groups::TabGroupVisualData(visual->title(), visual->color(),
                                       collapse),
        /*is_customized=*/false);
  }
}

PurposeChipRow::PurposeChipRow(BrowserView* browser_view, bool vertical)
    : browser_view_(browser_view),
      model_(browser_view && browser_view->browser()
                 ? browser_view->browser()->GetTabStripModel()
                 : nullptr),
      vertical_(vertical) {
  SetID(kPurposeChipRowViewId);
  SetLayoutManager(std::make_unique<views::FlexLayout>())
      ->SetOrientation(vertical_ ? views::LayoutOrientation::kVertical
                                 : views::LayoutOrientation::kHorizontal);
  if (model_) {
    model_->AddObserver(this);
    Rebuild();
  }
}

PurposeChipRow::~PurposeChipRow() {
  if (model_) {
    model_->RemoveObserver(this);
  }
}

void PurposeChipRow::OnTabStripModelChanged(
    TabStripModel* tab_strip_model,
    const TabStripModelChange& change,
    const TabStripSelectionChange& selection) {
  Rebuild();
}

void PurposeChipRow::SetPlacementAvailable(bool available) {
  if (placement_available_ == available) {
    return;
  }
  placement_available_ = available;
  SetVisible(placement_available_ && !children().empty());
}

void PurposeChipRow::Rebuild() {
  if (updating_ || !model_) {
    return;
  }
  updating_ = true;
  const auto* controller =
      tabs::VerticalTabStripStateController::From(browser_view_->browser());
  const bool vertical_active =
      controller && controller->ShouldDisplayVerticalTabs();
  if (vertical_active == vertical_) {
    FoldBackgroundPurposeGroups(*model_);
  }
  const purposes::PurposeStripLayout layout =
      purposes::LayoutPurposeStrip(CollectPurposeTabs(*model_));
  RemoveAllChildViews();
  for (const purposes::PurposeChip& chip : layout.chips) {
    auto* button = AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&PurposeChipRow::OpenOverview,
                            base::Unretained(this)),
        ChipText(chip)));
    button->SetAccessibleName(ChipText(chip));
  }
  SetVisible(placement_available_ && !layout.chips.empty());
  updating_ = false;
  PreferredSizeChanged();
}

void PurposeChipRow::OpenOverview() {
  if (browser_view_ && browser_view_->browser()) {
    TabOverviewHost::Show(browser_view_->browser());
  }
}

BEGIN_METADATA(PurposeChipRow)
END_METADATA

}  // namespace magican
