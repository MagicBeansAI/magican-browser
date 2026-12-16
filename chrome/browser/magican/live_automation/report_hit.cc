// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/report_hit.h"

#include <utility>

#include "base/functional/bind.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/accessibility/platform/browser_accessibility_manager.h"
#include "ui/gfx/geometry/rect.h"

namespace magican::live_automation {
namespace {

gfx::Rect Bounds(ui::BrowserAccessibilityManager* manager, int32_t id) {
  auto* target = manager ? manager->GetFromID(id) : nullptr;
  if (!target || !manager->ax_tree() ||
      manager->ax_tree()->GetTreeUpdateInProgressState() ||
      !manager->IsRootFrameManager()) {
    return {};
  }
  return target->GetBoundsRect(ui::AXCoordinateSystem::kFrame,
                               ui::AXClippingBehavior::kClipped);
}

void OnHit(ui::AXTreeID tree,
           int32_t expected,
           gfx::Rect bounds,
           base::OnceCallback<void(bool)> done,
           ui::AXPlatformTreeManager* hit_manager,
           ui::AXNodeID hit) {
  auto* manager = ui::BrowserAccessibilityManager::FromID(tree);
  if (!manager || manager != hit_manager || Bounds(manager, expected) != bounds) {
    std::move(done).Run(false);
    return;
  }
  // Blink can return the static text of a button or the inline text of a
  // field. Never walk through another focusable control or another frame.
  auto* node = manager->ax_tree()->GetFromId(hit);
  for (int depth = 0; node && depth <= 24; ++depth, node = node->GetParent()) {
    if (node->id() == expected) {
      std::move(done).Run(true);
      return;
    }
    if (node->HasState(ax::mojom::State::kFocusable)) {
      break;
    }
  }
  std::move(done).Run(false);
}

}  // namespace

void ProbeReportTarget(ui::AXTreeID tree,
                       int32_t node,
                       base::OnceCallback<void(bool)> done) {
  auto* manager = ui::BrowserAccessibilityManager::FromID(tree);
  const auto bounds = Bounds(manager, node);
  if (!manager || bounds.IsEmpty() || !manager->delegate()) {
    std::move(done).Run(false);
    return;
  }
  manager->delegate()->AccessibilityHitTest(
      bounds.CenterPoint(), ax::mojom::Event::kNone, 0,
      base::BindOnce(&OnHit, tree, node, bounds, std::move(done)));
}

}  // namespace magican::live_automation
