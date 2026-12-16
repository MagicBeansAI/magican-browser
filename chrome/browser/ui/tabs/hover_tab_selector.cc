// Copyright 2012 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/tabs/hover_tab_selector.h"

#include "base/compiler_specific.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/task/single_thread_task_runner.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_user_gesture_details.h"
#include "components/tabs/public/tab_interface.h"

HoverTabSelector::HoverTabSelector(TabStripModel* tab_strip_model)
    : tab_strip_model_(tab_strip_model), tab_transition_tab_index_(-1) {
  CHECK(tab_strip_model_, base::NotFatalUntil::M162);
}

HoverTabSelector::~HoverTabSelector() = default;

void HoverTabSelector::StartTabTransition(int index) {
  auto* active = tab_strip_model_->GetActiveTab();
  if (!active || !tab_strip_model_->ContainsIndex(index) ||
      index == tab_strip_model_->active_index()) {
    CancelTabTransition();
    return;
  }

  auto* destination = tab_strip_model_->GetTabAtIndex(index);
  if (weak_factory_.HasWeakPtrs() && index == tab_transition_tab_index_ &&
      destination_.get() == destination && active_at_start_.get() == active) {
    return;
  }
  CancelTabTransition();
  active_at_start_ = active->GetWeakPtr();
  destination_ = destination->GetWeakPtr();
  tab_transition_tab_index_ = index;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE,
      base::BindOnce(&HoverTabSelector::PerformTabTransition,
                     weak_factory_.GetWeakPtr()),
      base::Milliseconds(500));
}

void HoverTabSelector::CancelTabTransition() {
  if (weak_factory_.HasWeakPtrs()) {
    weak_factory_.InvalidateWeakPtrs();
  }
}

void HoverTabSelector::PerformTabTransition() {
  if (!active_at_start_ || !destination_ ||
      active_at_start_.get() != tab_strip_model_->GetActiveTab() ||
      !tab_strip_model_->ContainsIndex(tab_transition_tab_index_) ||
      tab_strip_model_->GetTabAtIndex(tab_transition_tab_index_) !=
          destination_.get()) {
    return;
  }
  tab_strip_model_->ActivateTabAt(
      tab_transition_tab_index_,
      TabStripUserGestureDetails(
          TabStripUserGestureDetails::GestureType::kOther));
}
