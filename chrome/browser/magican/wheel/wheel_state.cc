// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/wheel_state.h"

#include <utility>

#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/no_destructor.h"
#include "chrome/common/magican_features.h"

namespace magican::wheel {
namespace {

struct ProviderSlot {
  raw_ptr<WheelStateProvider> provider = nullptr;
  base::RepeatingClosureList changed;
};

ProviderSlot& Slot() {
  static base::NoDestructor<ProviderSlot> slot;
  return *slot;
}

}  // namespace

void SetWheelStateProvider(WheelStateProvider* provider) {
  if (Slot().provider == provider) {
    return;
  }
  Slot().provider = provider;
  Slot().changed.Notify();
}

bool HasWheelStateProvider() {
  return Slot().provider != nullptr;
}

bool IsWheelUiEnabled() {
  return base::FeatureList::IsEnabled(chrome::features::kMagicanPhase3);
}

WheelSnapshot ReadWheelState(automation::TabKey tab) {
  WheelSnapshot snapshot;
  if (IsWheelUiEnabled() && Slot().provider) {
    auto observation = Slot().provider->WatchWheel(
        tab, base::BindRepeating([](WheelSnapshot* result,
                                    WheelSnapshot value) { *result = value; },
                                 &snapshot));
  }
  return snapshot;
}

WheelStateObservation::WheelStateObservation(automation::TabKey tab,
                                             WheelChanged callback)
    : tab_(tab), callback_(std::move(callback)) {
  if (!IsWheelUiEnabled()) {
    return;
  }
  provider_changed_ = Slot().changed.Add(base::BindRepeating(
      &WheelStateObservation::Connect, weak_factory_.GetWeakPtr()));
  Connect();
}

WheelStateObservation::~WheelStateObservation() = default;

void WheelStateObservation::Connect() {
  watched_tab_ = {};
  auto* provider = Slot().provider.get();
  if (!provider) {
    callback_.Run(WheelSnapshot{});
    return;
  }
  auto weak = weak_factory_.GetWeakPtr();
  auto subscription = provider->WatchWheel(tab_, callback_);
  if (weak && Slot().provider == provider) {
    weak->watched_tab_ = std::move(subscription);
  }
}

}  // namespace magican::wheel
