// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/report_observer.h"

#include <algorithm>
#include <chrono>
#include <limits>
#include <utility>

#include "base/functional/bind.h"
#include "base/task/sequenced_task_runner.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/live_automation/report_hit.h"
#include "content/public/browser/browser_accessibility_state.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/scoped_accessibility_mode.h"
#include "content/public/browser/web_contents.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/accessibility/ax_location_and_scroll_updates.h"
#include "ui/accessibility/ax_node.h"
#include "ui/accessibility/ax_node_id_forward.h"
#include "ui/accessibility/ax_tree.h"
#include "ui/accessibility/ax_updates_and_events.h"

namespace magican::live_automation {
namespace {
using Clock = std::chrono::steady_clock;
using Result = DecisionPreview::Result;

bool IsDescendantOrSelf(const ui::AXNode* node, int32_t ancestor_id) {
  size_t depth = 0;
  for (auto* current = node; current; current = current->parent()) {
    if (++depth > 25) {
      return true;  // Beyond projection coverage. Invalidate conservatively.
    }
    if (current->id() == ancestor_id) {
      return true;
    }
  }
  return false;
}

bool IsProjectionDependency(const ui::AXNode* node,
                            const ReportProjection& facts) {
  return node &&
         (IsDescendantOrSelf(node, facts.field) ||
          IsDescendantOrSelf(node, facts.region) ||
          IsDescendantOrSelf(node->tree()->GetFromId(facts.field), node->id()) ||
          IsDescendantOrSelf(node->tree()->GetFromId(facts.region), node->id()));
}
}  // namespace

ReportObserver::ReportObserver(content::WebContents& tab,
                               Scope owner,
                               TimePoint deadline,
                               std::string_view capability,
                               std::string_view session,
                               Authority authority,
                               Sender send,
                               base::OnceClosure revoke)
    : content::WebContentsObserver(&tab),
      owner_(owner),
      deadline_(deadline),
      authority_(std::move(authority)),
      send_(std::move(send)),
      revoke_(std::move(revoke)),
      channel_(owner, 4, deadline, capability, session),
      document_(tab.GetPrimaryMainFrame()->GetWeakDocumentPtr()),
      tree_(tab.GetPrimaryMainFrame()->GetAXTreeID()) {
  if (!authority_ || !send_ || !revoke_ || !channel_.admitted() ||
      tree_ == ui::AXTreeIDUnknown() || !Current()) {
    Stop();
    return;
  }
  privacy_ = ObserveNoAiTabChanges(base::BindRepeating(
      &ReportObserver::PrivacyChanged, weak_.GetWeakPtr()));
  const auto remaining = std::chrono::duration_cast<std::chrono::microseconds>(
      deadline_ - Clock::now());
  timer_.Start(FROM_HERE, base::Microseconds(remaining.count()),
               base::BindOnce(&ReportObserver::Stop, weak_.GetWeakPtr()));
  auto mode = content::BrowserAccessibilityState::GetInstance()
                  ->CreateScopedModeForWebContents(&tab, ui::kAXModeBasic | ui::AXMode::kExtendedProperties);
  if (stopped_ || !mode) {
    Stop();
    return;
  }
  mode_ = std::move(mode);
  Schedule();
}

ReportObserver::~ReportObserver() {
  Stop();
}

void ReportObserver::Stop() {
  if (stopped_) {
    return;
  }
  stopped_ = true;
  weak_.InvalidateWeakPtrs();
  timer_.Stop();
  privacy_ = {};
  channel_.preview().Stop();
  state_.Invalidate();
  Observe(nullptr);
  if (revoke_) {
    std::move(revoke_).Run();
  }
  mode_.reset();
}

bool ReportObserver::Current() {
  auto* frame = document_.AsRenderFrameHostIfValid();
  if (stopped_ || Clock::now() >= deadline_ || !web_contents() ||
      web_contents()->IsBeingDestroyed() || NoAiTab(web_contents()) ||
      HasNoAiSiteRule(web_contents()) || !frame ||
      frame != web_contents()->GetPrimaryMainFrame() ||
      !frame->IsActive() || !frame->IsRenderFrameLive() ||
      frame->GetAXTreeID() != tree_ || !authority_.Run(*web_contents(), owner_)) {
    Stop();
    return false;
  }
  return true;
}

void ReportObserver::PrivacyChanged(base::WeakPtr<content::WebContents> tab) {
  if (tab && tab.get() == web_contents()) {
    Stop();
  }
}

void ReportObserver::Schedule() {
  if (!scheduled_ && !stopped_) {
    scheduled_ = true;
    if (!base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
            FROM_HERE, base::BindOnce(&ReportObserver::Pump, weak_.GetWeakPtr()))) {
      Stop();
    }
  }
}

void ReportObserver::InvalidateBinding() {
  state_.Invalidate();
  channel_.preview().OnChange(owner_, Clock::now(),
                              DecisionPreview::Change::kCoverageLost);
  Schedule();
}

void ReportObserver::Refresh() {
  const auto* root = web_contents()->GetAccessibilityRootNode();
  using Change = ProjectionState<ReportProjection>::Change;
  const bool stable = root && root->tree() &&
                      !root->tree()->GetTreeUpdateInProgressState() &&
                      root->tree()->GetAXTreeID() == tree_;
  auto projection = stable ? ProjectReports(*root) : std::nullopt;
  if (projection) {
    // A complete but rolled-back group must not revive an older query.
    // Keep this high-water mark even when observation coverage is lost.
    if (projection->query_generation < latest_generation_ ||
        (projection->query_generation == latest_generation_ &&
         projection->matches != latest_matches_)) {
      Stop();
      return;
    }
    latest_generation_ = projection->query_generation;
    latest_matches_ = projection->matches;
  }
  const auto change = state_.Update(std::move(projection));
  if (change == Change::kSame) {
    return;
  }
  if (change == Change::kExhausted) {
    Stop();
    return;
  }
  const auto& facts = state_.facts();
  auto& preview = channel_.preview();
  preview.OnChange(owner_, Clock::now(), DecisionPreview::Change::kRelevant);
  if (!facts) {
    return;
  }
  const auto read = preview.TakeRead(owner_, Clock::now());
  if (!read) {
    Stop();
    return;
  }
  // Opaque, read-local handles. No AX identifier leaves this object.
  const auto revision = state_.revision();
  if (revision > std::numeric_limits<uint64_t>::max() / 66) {
    Stop();
    return;
  }
  const uint64_t field = (revision - 1) * 66 + 1;
  std::array<ReportRow, 64> rows{};
  for (size_t i = 0; i < facts->count; ++i) {
    rows[i] = {facts->rows[i].report, field + 1 + i};
  }
  preview.OnObservation(owner_, Clock::now(), *read,
                        {.revision = revision,
                         .field_binding_id = field,
                         .query_generation = facts->query_generation,
                         .query_matches = facts->matches,
                         .results_complete = facts->results_complete,
                         .rows = std::span(rows).first(facts->count)});
}

void ReportObserver::Pump() {
  scheduled_ = false;
  if (!Current()) {
    return;
  }
  Refresh();
  if (!Current()) {
    return;
  }
  auto payload = channel_.Next(owner_, owner_, Clock::now());
  if (payload && (!Current() || !send_.Run(owner_, std::move(*payload)))) {
    Stop();
  }
}

Result ReportObserver::Receive(Scope sender, std::string_view bytes) {
  if (!Current() || sender != owner_) {
    return Result::kIgnored;
  }
  // Even if the notification is delayed, compare a fresh bounded projection
  // before accepting the reply. This never dispatches input.
  Refresh();
  if (!Current()) {
    return Result::kIgnored;
  }
  const auto result = channel_.Receive(owner_, sender, Clock::now(), bytes);
  if (result == Result::kMatched) {
    const auto& facts = state_.facts();
    if (!facts) {
      Stop();
      return Result::kStale;
    }
    int32_t target = facts->field;
    if (facts->matches) {
      target = 0;
      for (size_t i = 0; i < facts->count; ++i) {
        if (facts->rows[i].report == 4) {
          if (target) {
            Stop();
            return Result::kDeclined;
          }
          target = facts->rows[i].node;
        }
      }
      if (!target || !facts->results_complete) {
        Stop();
        return Result::kDeclined;
      }
    }
    matched_node_ = target;
    matched_revision_ = state_.revision();
    ProbeReportTarget(tree_, target, base::BindOnce(
        &ReportObserver::OnHit, weak_.GetWeakPtr(), state_.revision()));
  } else if (result == Result::kDeclined) {
    Stop();
  } else if (result == Result::kStale) {
    Schedule();
  }
  return result;
}

void ReportObserver::OnHit(uint64_t revision, bool hit) {
  if (!Current() || !state_.Current(revision)) {
    return;
  }
  Refresh();
  if (!Current() || !state_.Current(revision)) {
    Schedule();
    return;
  }
  if (!hit) {
    Stop();
    return;
  }
  verified_revision_ = revision;
}

bool ReportObserver::MatchCurrent() {
  return matched_revision_ && Current() && state_.Current(matched_revision_);
}

bool ReportObserver::RehearseRefusal(InputGate& gate) {
  if (!MatchCurrent() || verified_revision_ != matched_revision_ ||
      !matched_node_) {
    return false;
  }
  const auto decision = channel_.preview().CurrentDecision();
  if (!decision || decision->attempt_id != owner_.owner.attempt_id) {
    return false;
  }
  const bool edit = decision->step == Step::kEdit;
  const InputGate::Request request{
      owner_.owner, decision->request_id, decision->revision,
      owner_.policy_revision,
      {edit ? InputGate::Kind::kEdit : InputGate::Kind::kActivate,
       {decision->binding_id, owner_.tab, owner_.document_epoch,
        static_cast<uint32_t>(matched_node_), matched_revision_},
       edit ? "Q4" : "4", edit ? decision->query_generation + 1 : 4}};
  if (!gate.BeginRequest(request, deadline_)) {
    return false;
  }
  // Consume the only operation number on the refusal path. No grant,
  // execution callback or admitted handoff exists in the rehearsal.
  gate.Invalidate();
  return gate.TryConsume({request, 1, deadline_}, request, Clock::now()) ==
         InputGate::Result::kRefusedBeforeInput;
}

bool ReportObserver::VerifiedMatch() {
  if (!verified_revision_ || !Current() ||
      !state_.Current(verified_revision_)) {
    return false;
  }
  Refresh();
  if (!Current() || !state_.Current(verified_revision_)) {
    Schedule();
    return false;
  }
  return true;
}

void ReportObserver::DidStartNavigation(content::NavigationHandle* navigation) {
  if (navigation->IsInPrimaryMainFrame()) {
    Stop();
  }
}

void ReportObserver::DidFinishNavigation(content::NavigationHandle* navigation) {
  if (navigation->IsInPrimaryMainFrame() && navigation->HasCommitted()) {
    Stop();
  }
}

void ReportObserver::PrimaryPageChanged(content::Page&) { Stop(); }
void ReportObserver::PrimaryMainFrameRenderProcessGone(base::TerminationStatus) {
  Stop();
}
void ReportObserver::WebContentsDestroyed() { Stop(); }
void ReportObserver::AXTreeIDForMainFrameHasChanged() { Stop(); }

void ReportObserver::AccessibilityEventReceived(
    const ui::AXUpdatesAndEvents& bundle) {
  if (bundle.ax_tree_id != tree_) {
    return;
  }
  if (bundle.updates.size() > 256) {
    Stop();
    return;
  }
  // Coalescing must not hide a transient edit or row replacement. Inspect
  // bounded dependency IDs here. Read the projection outside the callback.
  const auto& prior = state_.facts();
  const auto* root = web_contents() ? web_contents()->GetAccessibilityRootNode()
                                    : nullptr;
  const auto* tree = root ? root->tree() : nullptr;
  size_t budget = 256;
  if (!tree || tree->GetTreeUpdateInProgressState() ||
      tree->GetAXTreeID() != tree_) {
    InvalidateBinding();
    return;
  }
  bool lost = false;
  // Chromium notifies us before applying this bundle. Only same-role,
  // non-structural static text outside all dependencies can skip a read.
  bool unrelated = prior && !bundle.updates.empty();
  for (const auto& update : bundle.updates) {
    if (update.node_id_to_clear != ui::kInvalidAXNodeID ||
        update.nodes.size() > budget) {
      lost = true;
      break;
    }
    budget -= update.nodes.size();
    if (prior && update.has_tree_data &&
        update.tree_data.focus_id != prior->focus_id) {
      lost = true;
      break;
    }
    if (update.nodes.empty() || update.root_id != ui::kInvalidAXNodeID) {
      unrelated = false;
    }
    if (!prior) {
      continue;
    }
    for (const auto& node : update.nodes) {
      const auto* live_node = tree->GetFromId(node.id);
      if (!live_node || node.role != ax::mojom::Role::kStaticText ||
          live_node->GetRole() != node.role || !node.child_ids.empty() ||
          live_node->GetChildCount() ||
          node.HasStringAttribute(ax::mojom::StringAttribute::kChildTreeId)) {
        unrelated = false;
      }
      if (node.id == prior->field || node.id == prior->region ||
          IsProjectionDependency(live_node, *prior)) {
        lost = true;
      }
      for (size_t i = 0; i < prior->count; ++i) {
        if (node.id == prior->rows[i].node) {
          lost = true;
          break;
        }
      }
      if (lost) {
        break;
      }
    }
    if (lost) {
      break;
    }
  }
  if (lost) {
    InvalidateBinding();
  } else if (!unrelated) {
    Schedule();
  }
}

void ReportObserver::AccessibilityLocationChangesReceived(
    const ui::AXTreeID& tree, ui::AXLocationAndScrollUpdates& updates) {
  if (tree != tree_ || !state_.facts()) {
    return;
  }
  const auto* root = web_contents() ? web_contents()->GetAccessibilityRootNode()
                                    : nullptr;
  const auto* ax_tree = root ? root->tree() : nullptr;
  if (!ax_tree || ax_tree->GetTreeUpdateInProgressState() ||
      ax_tree->GetAXTreeID() != tree_ || updates.location_changes.size() > 256 ||
      updates.scroll_changes.size() > 256) {
    InvalidateBinding();
    return;
  }
  const auto changed = [&](const auto& change) {
    auto* node = ax_tree->GetFromId(change.id);
    return !node || IsProjectionDependency(node, *state_.facts());
  };
  if (std::ranges::any_of(updates.location_changes, changed) ||
      std::ranges::any_of(updates.scroll_changes, changed)) {
    InvalidateBinding();
  }
}

}  // namespace magican::live_automation
