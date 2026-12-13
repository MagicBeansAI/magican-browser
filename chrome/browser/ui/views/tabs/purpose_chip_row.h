// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_TABS_PURPOSE_CHIP_ROW_H_
#define CHROME_BROWSER_UI_VIEWS_TABS_PURPOSE_CHIP_ROW_H_

#include <string>
#include <vector>

#include "base/memory/raw_ptr.h"
#include "chrome/browser/magican/purposes/purpose_strip.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/views/view.h"

class BrowserView;
class TabStripModel;

namespace magican {

std::vector<purposes::PurposeTab> CollectPurposeTabs(TabStripModel& model);
void FoldBackgroundPurposeGroups(TabStripModel& model);

// Stable for the purpose-overview browser test. Not a command id.
inline constexpr int kPurposeChipRowViewId = 90413013;

// Named purpose groups for the tabs rail. Sits in the tab-strip region, beside
// the strip, and does not replace a tab or the wheel chip. The vertical rail
// draws a Purposes header, each group with its count, then the current
// purpose's name above that purpose's tabs. A click on the current group opens
// the packaged tab overview. A click on another group activates its first tab.
// It does not confirm Loose and it does not discard.
class PurposeChipRow : public views::View, public TabStripModelObserver {
  METADATA_HEADER(PurposeChipRow, views::View)

 public:
  explicit PurposeChipRow(BrowserView* browser_view, bool vertical = false);
  PurposeChipRow(const PurposeChipRow&) = delete;
  PurposeChipRow& operator=(const PurposeChipRow&) = delete;
  ~PurposeChipRow() override;

  void SetPlacementAvailable(bool available);

  // TabStripModelObserver:
  void OnTabStripModelChanged(
      TabStripModel* tab_strip_model,
      const TabStripModelChange& change,
      const TabStripSelectionChange& selection) override;

 private:
  void Rebuild();
  void AddSectionHeader(const std::u16string& title,
                        const std::u16string& tail);
  void AddGroupRow(const purposes::PurposeGroup& group);
  void SelectGroup(purposes::PurposeChipKind kind, const std::string& group_id);
  void OpenOverview();

  raw_ptr<BrowserView> browser_view_ = nullptr;
  raw_ptr<TabStripModel> model_ = nullptr;
  const bool vertical_;
  bool placement_available_ = true;
  bool updating_ = false;
};

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_TABS_PURPOSE_CHIP_ROW_H_
