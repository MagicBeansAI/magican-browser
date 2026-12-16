// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/opaque_control.h"

#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/strings/string_util.h"
#include "base/time/time.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/live_automation/report_hit.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test_utils.h"
#include "crypto/hash.h"
#include "mojo/public/cpp/bindings/associated_remote.h"
#include "mojo/public/cpp/bindings/callback_helpers.h"
#include "third_party/blink/public/common/associated_interfaces/associated_interface_provider.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/accessibility/ax_node.h"
#include "ui/accessibility/ax_tree.h"
#include "ui/accessibility/platform/browser_accessibility.h"
#include "ui/accessibility/platform/browser_accessibility_manager.h"

namespace magican::live_automation {
namespace {

std::optional<OpaqueTargetSnapshot> ReadSnapshot(content::WebContents& tab,
                                                ui::AXTreeID tree_id,
                                                int32_t node_id,
                                                mojom::NativeControlAction action) {
  if (tree_id == ui::AXTreeIDUnknown() || node_id <= 0 ||
      !tab.GetPrimaryMainFrame() ||
      tab.GetPrimaryMainFrame()->GetAXTreeID() != tree_id) {
    return std::nullopt;
  }
  auto* manager = ui::BrowserAccessibilityManager::FromID(tree_id);
  if (!manager || !manager->IsRootFrameManager() || !manager->ax_tree() ||
      manager->ax_tree()->GetTreeUpdateInProgressState()) {
    return std::nullopt;
  }
  auto* node = manager->ax_tree()->GetFromId(node_id);
  auto* target = manager->GetFromID(node_id);
  if (!node || !target || node->IsInvisibleOrIgnored() ||
      node->HasState(ax::mojom::State::kProtected) ||
      !node->HasState(ax::mojom::State::kFocusable) ||
      node->data().GetRestriction() != ax::mojom::Restriction::kNone) {
    return std::nullopt;
  }
  // The public AX id is itself the renderer's DOM-node id. Requiring the
  // deprecated AX DOMNodeId attribute would reject valid modern trees.
  const auto role = node->GetRole();
  if ((action == mojom::NativeControlAction::kEdit &&
       role != ax::mojom::Role::kTextField) ||
      (action == mojom::NativeControlAction::kActivate &&
       role != ax::mojom::Role::kButton) ||
      (action != mojom::NativeControlAction::kEdit &&
       action != mojom::NativeControlAction::kActivate)) {
    return std::nullopt;
  }
  const auto& name = node->GetStringAttribute(
      ax::mojom::StringAttribute::kName);
  if (name.empty() || name.size() > 160) {
    return std::nullopt;
  }
  const auto& value = node->GetStringAttribute(ax::mojom::StringAttribute::kValue);
  if (value.size() > 256) return std::nullopt;
  const gfx::Rect bounds = target->GetBoundsRect(
      ui::AXCoordinateSystem::kFrame, ui::AXClippingBehavior::kClipped);
  if (bounds.IsEmpty()) {
    return std::nullopt;
  }
  return OpaqueTargetSnapshot{tree_id, node_id,
                              manager->ax_tree()->data().focus_id,
                              bounds, role, name, crypto::hash::Sha256(value)};
}

bool PrivacyAllows(content::WebContents& tab) {
  const auto privacy = GetNoAiCancellation(&tab);
  return privacy && !privacy->data.IsSet() && !NoAiTab(&tab) &&
         !HasNoAiSiteRule(&tab);
}

bool Current(content::WebContents& tab,
             ui::AXTreeID tree,
             const OpaqueTargetSnapshot& snapshot,
             const blink::DocumentToken& document,
             const OpaqueValidity& validity,
             mojom::NativeControlAction action,
             base::TimeTicks deadline) {
  if (!validity.Run()) {
    return false;
  }
  auto* frame = tab.GetPrimaryMainFrame();
  const auto current_document = frame
                                    ? content::ActiveDocumentTokenForTesting(frame)
                                    : std::nullopt;
  return base::TimeTicks::Now() < deadline && PrivacyAllows(tab) &&
         frame && frame->IsActive() &&
         frame->IsRenderFrameLive() && frame->GetAXTreeID() == tree &&
         current_document && *current_document == document &&
         ReadSnapshot(tab, tree, snapshot.node_id, action) == snapshot;
}

void OnPrepareHit(base::WeakPtr<content::WebContents> tab,
                  ui::AXTreeID tree,
                  int32_t node_id,
                  mojom::NativeControlAction action,
                  OpaqueTargetSnapshot snapshot,
                  blink::DocumentToken document,
                  OpaqueValidity validity,
                  OpaquePrepareCallback callback,
                  scoped_refptr<base::RefCountedData<
                      mojo::AssociatedRemote<mojom::NativeControlAgent>>> remote,
                  bool hit) {
  auto* contents = tab.get();
  if (!hit || !contents ||
      !Current(*contents, tree, snapshot, document, validity, action,
               base::TimeTicks::Max())) {
    std::move(callback).Run(std::nullopt);
    return;
  }
  // ProbeReportTarget performs clipped-bounds hit containment and this
  // callback rechecks the exact AX snapshot after the asynchronous reply.
  OpaquePreparedTarget prepared;
  prepared.target = mojom::NativeControlTarget::New(
      document, node_id,
      mojom::ObservedControl::New(
          snapshot.name, snapshot.focus_id,
          std::vector<uint8_t>(snapshot.value_digest.begin(),
                               snapshot.value_digest.end())));
  prepared.snapshot = std::move(snapshot);
  prepared.remote = std::move(remote);
  std::move(callback).Run(std::move(prepared));
}

void OnDispatchHit(
    base::WeakPtr<content::WebContents> tab,
    scoped_refptr<base::RefCountedData<
        mojo::AssociatedRemote<mojom::NativeControlAgent>>> remote,
    OpaquePreparedTarget prepared,
    mojom::NativeControlAction action,
    std::string text,
    base::TimeTicks deadline,
    int32_t bottom_inset_dips,
    OpaqueValidity validity,
    base::RepeatingCallback<bool()> consume_permit,
    OpaqueReceiptCallback callback,
    bool hit) {
  auto* contents = tab.get();
  if (!hit || !contents ||
      !Current(*contents, prepared.snapshot.tree, prepared.snapshot,
               prepared.target->document, validity, action, deadline) ||
      !remote || !remote->data.is_connected() || !consume_permit.Run()) {
    std::move(callback).Run(OpaqueReceipt::kRefused);
    return;
  }
  remote->data->Dispatch(
      std::move(prepared.target), action, text, deadline, bottom_inset_dips,
      /*describe_for_tape=*/false,
      mojo::WrapCallbackWithDefaultInvokeIfNotRun(base::BindOnce(
          [](OpaqueReceiptCallback done, mojom::NativeControlDispatch result,
             std::optional<std::string> button_name) {
            (void)button_name;
            switch (result) {
              case mojom::NativeControlDispatch::kDispatched:
                std::move(done).Run(OpaqueReceipt::kDispatched);
                return;
              case mojom::NativeControlDispatch::kRejected:
                std::move(done).Run(OpaqueReceipt::kRefused);
                return;
              case mojom::NativeControlDispatch::kUnconfirmed:
                std::move(done).Run(OpaqueReceipt::kUnknown);
                return;
            }
          },
          std::move(callback)),
          mojom::NativeControlDispatch::kUnconfirmed, std::optional<std::string>()));
}

}  // namespace

void PrepareOpaqueTarget(content::WebContents& tab,
                         ui::AXTreeID tree,
                         int32_t node_id,
                         mojom::NativeControlAction action,
                         OpaqueValidity validity,
                         OpaquePrepareCallback callback) {
  if (!validity.Run() || !PrivacyAllows(tab)) {
    std::move(callback).Run(std::nullopt);
    return;
  }
  auto* frame = tab.GetPrimaryMainFrame();
  auto document = frame ? content::ActiveDocumentTokenForTesting(frame)
                        : std::nullopt;
  auto snapshot = ReadSnapshot(tab, tree, node_id, action);
  if (!frame || !frame->IsActive() || !frame->IsRenderFrameLive() ||
      !document || !snapshot) {
    std::move(callback).Run(std::nullopt);
    return;
  }
  auto remote = base::MakeRefCounted<base::RefCountedData<
      mojo::AssociatedRemote<mojom::NativeControlAgent>>>();
  frame->GetRemoteAssociatedInterfaces()->GetInterface(&remote->data);
  if (!remote->data.is_connected()) {
    std::move(callback).Run(std::nullopt);
    return;
  }
  auto weak_tab = tab.GetWeakPtr();
  ProbeReportTarget(
      tree, node_id,
      base::BindOnce(&OnPrepareHit, weak_tab, tree, node_id, action,
                     std::move(*snapshot), *document, std::move(validity),
                     std::move(callback), std::move(remote)));
}

void DispatchOpaqueTarget(
    content::WebContents& tab,
    const OpaquePreparedTarget& prepared,
    mojom::NativeControlAction action,
    std::string text,
    base::TimeTicks deadline,
    int32_t bottom_inset_dips,
    OpaqueValidity validity,
    base::RepeatingCallback<bool()> consume_permit,
    OpaqueReceiptCallback callback) {
  if (!prepared.target || !prepared.target->observed ||
      prepared.snapshot.node_id <= 0 ||
      prepared.target->node_id != prepared.snapshot.node_id ||
      !Current(tab, prepared.snapshot.tree, prepared.snapshot,
               prepared.target->document, validity, action, deadline) ||
      !prepared.remote || !prepared.remote->data.is_connected() ||
      text.size() > 256 || !base::IsStringUTF8(text) ||
      text.find_first_of("\r\n\0", 0, 3) != std::string::npos ||
      (action == mojom::NativeControlAction::kActivate && !text.empty())) {
    std::move(callback).Run(OpaqueReceipt::kRefused);
    return;
  }
  auto weak_tab = tab.GetWeakPtr();
  OpaquePreparedTarget pending;
  pending.target = prepared.target.Clone();
  pending.snapshot = prepared.snapshot;
  pending.remote = prepared.remote;
  ProbeReportTarget(
      prepared.snapshot.tree, prepared.snapshot.node_id,
      base::BindOnce(&OnDispatchHit, weak_tab, prepared.remote,
                     std::move(pending),
                     action, std::move(text), deadline, bottom_inset_dips,
                     std::move(validity), std::move(consume_permit),
                     std::move(callback)));
}

}  // namespace magican::live_automation
