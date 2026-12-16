// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_OPAQUE_CONTROL_H_
#define CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_OPAQUE_CONTROL_H_

#include <array>
#include <cstdint>
#include <optional>
#include <string>

#include "base/functional/callback.h"
#include "base/memory/ref_counted.h"
#include "base/time/time.h"
#include "chrome/common/magican/native_control.mojom.h"
#include "mojo/public/cpp/bindings/associated_remote.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/accessibility/ax_tree_id.h"
#include "ui/gfx/geometry/rect.h"

namespace content {
class WebContents;
}
namespace magican::live_automation {

// Captured only from a positive browser-observed DOM-backed AX node. The
// accessible name is bounded and is the only page text retained here.
struct OpaqueTargetSnapshot {
  ui::AXTreeID tree;
  int32_t node_id = 0;
  int32_t focus_id = 0;
  gfx::Rect bounds;
  ax::mojom::Role role = ax::mojom::Role::kUnknown;
  std::string name;
  std::array<uint8_t, 32> value_digest{};
  bool operator==(const OpaqueTargetSnapshot&) const = default;
};

struct OpaquePreparedTarget {
  mojom::NativeControlTargetPtr target;
  OpaqueTargetSnapshot snapshot;
  scoped_refptr<base::RefCountedData<
      mojo::AssociatedRemote<mojom::NativeControlAgent>>> remote;
};

enum class OpaqueReceipt { kDispatched, kRefused, kUnknown };

// The owner implements this against its current task, wheel pin, observation,
// and deadline. It must have no consuming side effect.
using OpaqueValidity = base::RepeatingCallback<bool()>;
using OpaquePrepareCallback =
    base::OnceCallback<void(std::optional<OpaquePreparedTarget>)>;
using OpaqueReceiptCallback = base::OnceCallback<void(OpaqueReceipt)>;

// Starts preparation without consuming an input permit. `node_id` must be
// copied from the current browser AX observation; this function never queries
// the DOM by selector. The asynchronous hit test is followed by a full
// document/tree/focus/bounds/meaning recheck.
void PrepareOpaqueTarget(content::WebContents& tab,
                         ui::AXTreeID tree,
                         int32_t node_id,
                         mojom::NativeControlAction action,
                         OpaqueValidity validity,
                         OpaquePrepareCallback callback);

// Revalidates the prepared snapshot and repeats the asynchronous hit test
// before the final synchronous authority/permit callback and Mojo send. The
// caller must keep `prepared` alive until `callback` so its associated remote
// remains connected through renderer settlement.
// Renderer privacy and control checks remain mandatory on every dispatch.
void DispatchOpaqueTarget(
    content::WebContents& tab,
    const OpaquePreparedTarget& prepared,
    mojom::NativeControlAction action,
    std::string text,
    base::TimeTicks deadline,
    int32_t bottom_inset_dips,
    OpaqueValidity validity,
    base::RepeatingCallback<bool()> consume_permit,
    OpaqueReceiptCallback callback);

}  // namespace magican::live_automation

#endif  // CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_OPAQUE_CONTROL_H_
