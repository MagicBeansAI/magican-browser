// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/wheel/window_occlusion_watcher.h"

#include <utility>

#include "base/functional/bind.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"

namespace magican::wheel {

WindowOcclusionWatcher::WindowOcclusionWatcher(
    tabs::TabInterface& tab,
    base::RepeatingClosure on_change)
    : tab_(&tab), on_change_(std::move(on_change)) {
  // Unretained: this object owns the subscriptions.
  did_insert_ = tab.RegisterDidInsert(base::BindRepeating(
      &WindowOcclusionWatcher::OnDidInsert, base::Unretained(this)));
  will_detach_ = tab.RegisterWillDetach(base::BindRepeating(
      &WindowOcclusionWatcher::OnWillDetach, base::Unretained(this)));
  BindToWindow();
}

WindowOcclusionWatcher::~WindowOcclusionWatcher() = default;

bool WindowOcclusionWatcher::IsOccluded() const {
  return web_contents() &&
         web_contents()->GetVisibility() == content::Visibility::OCCLUDED;
}

void WindowOcclusionWatcher::BindToWindow() {
  active_tab_changed_ = {};
  Observe(nullptr);
  BrowserWindowInterface* window =
      tab_ ? tab_->GetBrowserWindowInterface() : nullptr;
  if (window) {
    active_tab_changed_ = window->RegisterActiveTabDidChange(
        base::BindRepeating(&WindowOcclusionWatcher::OnActiveTabChanged,
                            base::Unretained(this)));
    ObserveActiveTab(window);
  }
  on_change_.Run();
}

void WindowOcclusionWatcher::ObserveActiveTab(BrowserWindowInterface* window) {
  tabs::TabInterface* active = window->GetActiveTabInterface();
  Observe(active ? active->GetContents() : nullptr);
}

void WindowOcclusionWatcher::OnActiveTabChanged(
    BrowserWindowInterface* window) {
  ObserveActiveTab(window);
  on_change_.Run();
}

void WindowOcclusionWatcher::OnDidInsert(tabs::TabInterface* tab) {
  // Into a strip, possibly another window's.
  BindToWindow();
}

void WindowOcclusionWatcher::OnWillDetach(
    tabs::TabInterface* tab,
    tabs::TabInterface::DetachReason reason) {
  // Stop watching the old window. A move re-binds on insertion; a deleted
  // tab is never touched again.
  active_tab_changed_ = {};
  Observe(nullptr);
  if (reason == tabs::TabInterface::DetachReason::kDelete) {
    did_insert_ = {};
    will_detach_ = {};
    tab_ = nullptr;
  }
  on_change_.Run();
}

void WindowOcclusionWatcher::OnVisibilityChanged(
    content::Visibility visibility) {
  on_change_.Run();
}

void WindowOcclusionWatcher::WebContentsDestroyed() {
  // Let go before anyone asks IsOccluded(). The window's next active tab
  // change binds the new contents.
  Observe(nullptr);
  on_change_.Run();
}

}  // namespace magican::wheel
