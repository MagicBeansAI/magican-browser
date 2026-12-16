// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/catalog_runner.h"

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <utility>

#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/json/json_writer.h"
#include "base/memory/weak_ptr.h"
#include "base/rand_util.h"
#include "base/run_loop.h"
#include "base/strings/string_number_conversions.h"
#include "base/test/bind.h"
#include "base/test/test_future.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "chrome/browser/magican/automation/automation_service.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/live_automation/catalog_projection.h"
#include "chrome/browser/magican/live_automation/input_gate.h"
#include "chrome/browser/magican/live_automation/opaque_control.h"
#include "chrome/browser/magican/live_automation/paired_stream.h"
#include "content/public/browser/browser_accessibility_state.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/scoped_accessibility_mode.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "crypto/random.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/accessibility/ax_location_and_scroll_updates.h"
#include "ui/accessibility/ax_node.h"
#include "ui/accessibility/ax_node_id_forward.h"
#include "ui/accessibility/ax_tree.h"
#include "ui/accessibility/ax_updates_and_events.h"
#include "url/gurl.h"

namespace magican::live_automation {
namespace {
using Phase = CatalogProjection::Phase;
using Action = mojom::NativeControlAction;
using Clock = std::chrono::steady_clock;
constexpr char kLane[] = "isolated-catalog";
constexpr InputGate::Owner kOwner{7, 11};

std::string Frame(const char* method, base::DictValue params) {
  base::DictValue frame;
  frame.Set("method", method);
  frame.Set("params", std::move(params));
  return base::WriteJson(frame).value_or("");
}

const char* PhaseName(Phase phase) {
  switch (phase) {
    case Phase::kSearch: return "search";
    case Phase::kResults: return "results";
    case Phase::kPanel: return "panel";
    case Phase::kDetail: return "detail";
    case Phase::kAmbiguous: return "ambiguous";
    case Phase::kPending: return "pending";
  }
  return "";
}

std::optional<CatalogProjection> Read(content::WebContents& tab) {
  const auto* root = tab.GetAccessibilityRootNode();
  if (!root || !root->tree() || root->tree()->GetTreeUpdateInProgressState() ||
      root->tree()->GetAXTreeID() != tab.GetPrimaryMainFrame()->GetAXTreeID()) {
    return std::nullopt;
  }
  return ProjectCatalog(*root);
}

// Coalesce AX notifications while awaiting effects. Once a binding is
// published, transient dependency changes retire it even across A -> B -> A.
class Watch final : public content::WebContentsObserver {
 public:
  Watch(content::WebContents& tab, GURL destination)
      : WebContentsObserver(&tab), destination_(std::move(destination)) {}

  void DidStartNavigation(content::NavigationHandle* h) override {
    if (!allow_destination || navigating || arrived ||
        !h->IsInPrimaryMainFrame() || h->GetURL() != destination_) {
      stopped = true;
    }
    navigating = true;
  }
  void DidFinishNavigation(content::NavigationHandle* h) override {
    if (!navigating || !allow_destination || !h->HasCommitted() ||
        h->IsSameDocument() || !h->IsInPrimaryMainFrame() || h->IsErrorPage() ||
        h->GetURL() != destination_ || h->GetRedirectChain().size() != 1) {
      stopped = true;
    }
    navigating = false;
    arrived = dirty = true;
  }
  void PrimaryPageChanged(content::Page&) override {
    if (!allow_destination) stopped = true;
    dirty = true;
  }
  void AXTreeIDForMainFrameHasChanged() override {
    if (!allow_destination) stopped = true;
    dirty = true;
  }
  void WebContentsDestroyed() override { stopped = true; }
  void PrimaryMainFrameRenderProcessGone(base::TerminationStatus) override {
    stopped = true;
  }
  void AccessibilityEventReceived(const ui::AXUpdatesAndEvents& bundle) override {
    if (!binding) {
      dirty = true;
      return;
    }
    const auto* root = web_contents()->GetAccessibilityRootNode();
    const auto* tree = root ? root->tree() : nullptr;
    if (!tree || tree->GetTreeUpdateInProgressState() ||
        tree->GetAXTreeID() != bundle.ax_tree_id || bundle.updates.size() > 256) {
      stopped = true;
      return;
    }
    size_t remaining = 256;
    for (const auto& update : bundle.updates) {
      if (update.node_id_to_clear != ui::kInvalidAXNodeID ||
          update.nodes.size() > remaining ||
          (update.has_tree_data && update.tree_data.focus_id != binding->focus_id)) {
        stopped = true;
        return;
      }
      remaining -= update.nodes.size();
      for (const auto& node : update.nodes) {
        // The callback precedes application. Only unrelated static leaves
        // can be ignored without missing a transient change of meaning.
        const auto* prior = tree->GetFromId(node.id);
        if (!prior || prior->GetRole() != ax::mojom::Role::kStaticText ||
            node.role != prior->GetRole() || !node.child_ids.empty() ||
            prior->GetChildCount() ||
            node.HasStringAttribute(ax::mojom::StringAttribute::kChildTreeId) ||
            DependsOn(prior)) {
          stopped = true;
          return;
        }
      }
    }
  }
  void AccessibilityLocationChangesReceived(
      const ui::AXTreeID& id, ui::AXLocationAndScrollUpdates& changes) override {
    if (!binding) {
      dirty = true;
      return;
    }
    const auto* root = web_contents()->GetAccessibilityRootNode();
    const auto* tree = root ? root->tree() : nullptr;
    if (!tree || tree->GetTreeUpdateInProgressState() ||
        tree->GetAXTreeID() != id || changes.location_changes.size() > 256 ||
        changes.scroll_changes.size() > 256) {
      stopped = true;
      return;
    }
    auto relevant = [&](const auto& change) {
      const auto* node = tree->GetFromId(change.id);
      return !node || DependsOn(node);
    };
    if (std::ranges::any_of(changes.location_changes, relevant) ||
        std::ranges::any_of(changes.scroll_changes, relevant)) {
      stopped = true;
    }
  }

  bool stopped = false;
  bool allow_destination = false;
  bool navigating = false;
  bool arrived = false;
  bool dirty = true;
  std::optional<CatalogProjection> binding;

 private:
  bool DependsOn(const ui::AXNode* node) const {
    for (int depth = 0; node && depth <= 24; ++depth, node = node->GetParent()) {
      if (node->id() == binding->field || node->id() == binding->region ||
          node->id() == binding->heading || node->id() == binding->target) {
        return true;
      }
    }
    return node != nullptr;
  }

  const GURL destination_;
};
}  // namespace

bool RunCatalog(PairedStream& stream, automation::AutomationHost& hello_only,
                content::WebContents& tab, automation::TabKey key,
                const GURL& page, const std::string& scenario,
                base::RepeatingCallback<bool()> active) {
  const auto& command = *base::CommandLine::ForCurrentProcess();
  if (automation::ShouldBindAutomationSocket(command, automation::UsingDefaultUserDataDir()) ||
      command.HasSwitch(automation::kControlFdSwitch) ||
      automation::GetBrowserAutomationHost() || key <= 0 ||
      !base::TimeTicks::IsConsistentAcrossProcesses() ||
      page.host() != "127.0.0.1" || page != tab.GetLastCommittedURL()) {
    return false;
  }
  const auto end = base::TimeTicks::Now() + base::Seconds(75);
  const auto deadline = Clock::now() + std::chrono::seconds(75);
  const auto destination = page.Resolve("/detail.html");
  Watch watch(tab, destination);
  const auto pinned = tab.GetPrimaryMainFrame()->GetWeakDocumentPtr();
  const auto privacy = GetNoAiCancellation(&tab);
  auto current = [&] {
    if (watch.stopped || !stream.open() || Clock::now() >= deadline ||
        !privacy || privacy->data.IsSet() || !active.Run() ||
        NoAiTab(&tab) || HasNoAiSiteRule(&tab) ||
        automation::GetBrowserAutomationHost()) {
      return false;
    }
    auto* frame = tab.GetPrimaryMainFrame();
    if (watch.navigating) return watch.allow_destination;
    return frame && frame->IsActive() && frame->IsRenderFrameLive() &&
           (watch.arrived ? frame != pinned.AsRenderFrameHostIfValid() &&
                            tab.GetLastCommittedURL() == destination
                          : frame == pinned.AsRenderFrameHostIfValid() &&
                            tab.GetLastCommittedURL() == page);
  };
  // Test-only socket pump. Idle ticks never submit a model call or walk AX.
  auto wait = [&](auto ready) {
    if (!current()) return false;
    if (ready()) return current();
    base::RunLoop loop;
    base::RepeatingTimer timer;
    bool done = false;
    timer.Start(FROM_HERE, base::Milliseconds(5), base::BindLambdaForTesting([&] {
      if (!current() || (done = ready()) || watch.stopped) loop.Quit();
    }));
    loop.Run();
    timer.Stop();
    return done && current();
  };
  auto expect = [&](const std::string& expected) {
    std::optional<std::string> frame;
    return !expected.empty() && wait([&] {
      frame = stream.Read();
      return frame.has_value();
    }) && *frame == expected;
  };
  constexpr char hello[] =
      R"({"id":0,"method":"Magican.hello","params":{"protocol":0,"client":"magician","lane":null}})";
  if (!expect(hello)) return false;
  automation::AutomationSession control(
      &hello_only, automation::PeerIdentity::SupervisorChannel(),
      base::BindLambdaForTesting([&](std::string bytes) {
        return stream.Send(std::move(bytes));
      }), base::BindOnce(&PairedStream::Close, base::Unretained(&stream)));
  control.OnClientMessage(hello);
  if (!control.hello_done() || !control.has_verified_peer()) return false;
  const auto token = base::HexEncodeLower(crypto::RandBytesAsArray<16>());
  base::DictValue offer;
  offer.Set("capability", "liveBrowserCatalog.v1");
  offer.Set("scenario", scenario);
  offer.Set("session", token);
  offer.Set("url", page.spec());
  if (!stream.Send(Frame("Magican.catalogOffer", offer.Clone())) ||
      !expect(Frame("Magican.catalogAccept", std::move(offer)))) return false;

  automation::BrowserAutomationHost host(automation::AutomationHost::Driver::kLive);
  host.StartWheel();
  auto devtools = content::DevToolsAgentHost::GetOrCreateFor(&tab);
  if (!devtools || devtools->IsAttached() || host.accepts_sessions() ||
      host.HasNativeControls() || host.HasNativeScroll()) return false;
  const auto target = host.FindTarget(devtools->GetId());
  automation::AutomationHost& authority = host;
  if (!target || target->tab != key || authority.IsTabPrivate(key) ||
      authority.GetTabOutputCancellation(key) != privacy) {
    return false;
  }
  host.registry().GrantLane(kLane);
  if (!host.registry().Own(kLane, key) || host.registry().Own("ordinary", key)) {
    return false;
  }
  const auto generation = host.registry().GrantGeneration(kLane);
  if (!generation) return false;
  auto wheel = host.PinNativeWheelInput(kLane, key, *tab.GetPrimaryMainFrame());
  const auto wheel_epoch = host.WheelMutationRevision(key);
  if (!wheel || !wheel_epoch) return false;
  auto owns = [&] {
    return current() && !devtools->IsAttached() && host.IsTabVisible(key) &&
           host.WheelMutationRevision(key) == wheel_epoch &&
           host.registry().GrantGeneration(kLane) == generation &&
           host.registry().LiveConnections(kLane) == 0 &&
           host.registry().RunIsOpen(kLane) && host.registry().IsOwned(kLane, key) &&
           host.registry().GetControl(key) == automation::Control::kAgent &&
           (watch.navigating ||
            (!host.NativeInputTargetError(kLane, key, tab.GetPrimaryMainFrame()) &&
             (watch.arrived ||
              host.ResolveNativeWheelInput(*wheel) == tab.GetPrimaryMainFrame())));
  };
  auto mode = content::BrowserAccessibilityState::GetInstance()
                  ->CreateScopedModeForWebContents(
                      &tab, ui::kAXModeBasic | ui::AXMode::kExtendedProperties);
  if (!mode) return false;
  const auto start = scenario == "already" ? Phase::kDetail :
                     scenario == "ambiguous" ? Phase::kAmbiguous : Phase::kSearch;
  std::optional<CatalogProjection> facts;
  const auto initial_deadline = Clock::now() + std::chrono::seconds(10);
  if (!wait([&] {
        if (Clock::now() >= initial_deadline || !stream.Quiet()) {
          watch.stopped = true;
          return true;
        }
        if (!std::exchange(watch.dirty, false)) return false;
        facts = Read(tab);
        return facts && facts->phase == start;
      }) || !owns()) return false;
  const auto tree = tab.GetPrimaryMainFrame()->GetAXTreeID();
  auto view = [&](Phase phase, uint64_t handle, uint64_t operation) {
    base::DictValue message;
    message.Set("handle", base::NumberToString(handle));
    message.Set("operation", base::NumberToString(operation));
    message.Set("phase", PhaseName(phase));
    message.Set("session", token);
    return message;
  };
  uint64_t handle = scenario == "complete" ? base::RandUint64() : 0;
  if (!stream.Quiet() || (scenario == "complete" && !handle) ||
      !stream.Send(Frame("Magican.catalogView", view(start, handle, 0)))) return false;
  if (scenario != "complete") {
    return expect(Frame("Magican.catalogFinished", view(start, 0, 0))) &&
           owns() && Read(tab) == facts;
  }
  InputGate gate(kOwner);
  using Preparation = base::test::TestFuture<std::optional<OpaquePreparedTarget>>;
  std::unique_ptr<Preparation> upcoming;
  base::WeakPtrFactory<Watch> session_lifetime(&watch);
  // Keep a single non-consuming hit probe ahead of the input gate. Its
  // callback owns its projection, never a reference into an earlier turn.
  auto prepare = [&](const CatalogProjection& binding) {
    watch.binding = binding;
    upcoming = std::make_unique<Preparation>();
    const bool edit = binding.phase == Phase::kSearch;
    PrepareOpaqueTarget(
        tab, tree, edit ? binding.field : binding.target,
        edit ? Action::kEdit : Action::kActivate,
        base::BindLambdaForTesting(
            [&, binding, weak = session_lifetime.GetWeakPtr()] {
              return weak && owns() && !watch.navigating && !watch.arrived &&
                     watch.binding == binding && Read(tab) == binding;
            }),
        upcoming->GetCallback());
  };
  prepare(*facts);
  for (uint64_t op = 1; op <= 3; ++op) {
    const bool edit = op == 1;
    const bool navigate = op == 3;
    const auto action = edit ? Action::kEdit : Action::kActivate;
    const int32_t node = edit ? facts->field : facts->target;
    if (!handle || node <= 0 || !owns() || watch.arrived || watch.navigating ||
        Read(tab) != facts) return false;
    const InputGate::Request request{
        kOwner, op, op, 14,
        {edit ? InputGate::Kind::kEdit : InputGate::Kind::kActivate,
         {handle, static_cast<uint64_t>(key), 1, static_cast<uint32_t>(node), op},
         edit ? "Atlas" : navigate ? "View details" : "Atlas notebook", op + 1}};
    auto prepared = std::move(upcoming);
    if (!prepared) return false;
    base::test::TestFuture<OpaqueReceipt> receipt;
    bool consumed = false;
    // Both callbacks can outlive a failed wait. Check the weak token before
    // touching any stack references, even if the tab itself is still live.
    auto effect_deadline = deadline;
    base::WeakPtrFactory<Watch> lifetime(&watch);
    auto validity = base::BindLambdaForTesting(
        [&, weak = lifetime.GetWeakPtr()] {
          return weak && !consumed && owns() && !watch.navigating &&
                 !watch.arrived && watch.binding == facts &&
                 tab.GetPrimaryMainFrame()->GetAXTreeID() == tree &&
                 Read(tab) == facts;
        });
    // The browser rechecks its binding while Magician is deciding. Stop
    // locally on lost ownership; a provider never holds the browser open.
    const auto expected = Frame("Magican.catalogPermit", view(facts->phase, handle, op));
    bool authorized = false;
    if (!wait([&] {
          if (!owns() || (std::exchange(watch.dirty, false) && Read(tab) != facts) ||
              (prepared->IsReady() && !prepared->Get())) {
            watch.stopped = true;
            return true;
          }
          if (!authorized) {
            if (auto message = stream.Read()) {
              if (*message != expected) {
                watch.stopped = true;
                return true;
              }
              authorized = true;
            }
          }
          return authorized && prepared->IsReady();
        }) || !authorized || !stream.Quiet()) return false;
    if (op > 1 && !gate.AcknowledgeSettlement(kOwner, op - 1)) return false;
    if (!gate.BeginRequest(request, deadline)) return false;
    effect_deadline = Clock::now() + std::chrono::seconds(10);
    auto consume = base::BindLambdaForTesting(
        [&, weak = lifetime.GetWeakPtr()] {
          if (!weak || consumed || Clock::now() >= effect_deadline ||
              !stream.Quiet() || !owns() ||
              gate.TryConsume({request, op, deadline}, request, Clock::now()) !=
                  InputGate::Result::kAdmitted) return false;
          consumed = true;
          watch.binding.reset();
          watch.allow_destination = navigate;
          watch.dirty = true;
          return true;
        });
    DispatchOpaqueTarget(tab, *prepared->Get(), action, edit ? "Atlas" : "",
                         std::min(end, base::TimeTicks::Now() + base::Seconds(10)),
                         host.ComposerBottomInset(key), validity,
                         consume, receipt.GetCallback());
    bool reported = false;
    bool pending_seen = false;
    std::optional<CatalogProjection> next;
    uint64_t next_handle = 0;
    // Publish whichever event arrives first. A receipt cannot manufacture
    // evidence and a new document is never an input target in this session.
    if (!wait([&] {
          if (Clock::now() >= effect_deadline || !owns() || !stream.Quiet() ||
              (upcoming && upcoming->IsReady() && !upcoming->Get())) {
            watch.stopped = true;
            return true;
          }
          if (!reported && receipt.IsReady()) {
            if (!consumed || receipt.Get() != OpaqueReceipt::kDispatched) {
              watch.stopped = true;
              return true;
            }
            base::DictValue disposition;
            disposition.Set("operation", base::NumberToString(op));
            disposition.Set("session", token);
            if (!stream.Send(Frame("Magican.catalogDispatched", std::move(disposition)))) {
              watch.stopped = true;
              return true;
            }
            reported = true;
          }
          if (consumed && !watch.navigating && std::exchange(watch.dirty, false)) {
            const auto fresh = Read(tab);
            if (next && fresh != next) {
              watch.stopped = true;
              return true;
            }
            if (fresh && !next) {
              if (fresh->phase == Phase::kAmbiguous) {
                watch.stopped = true;
                return true;
              }
              const bool same_search = fresh->field == facts->field &&
                                       fresh->region == facts->region &&
                                       fresh->query_is_atlas;
              if (edit && same_search && fresh->phase == Phase::kPending &&
                  fresh->busy) pending_seen = true;
              const bool complete = same_search && fresh->results_complete;
              if ((edit && pending_seen && complete && fresh->phase == Phase::kResults) ||
                  (op == 2 && complete && fresh->phase == Phase::kPanel &&
                   fresh->heading_is_atlas_notebook) ||
                  (navigate && watch.arrived && fresh->phase == Phase::kDetail &&
                   fresh->heading_is_atlas_notebook)) {
                next = fresh;
                if (!navigate) prepare(*next);
                next_handle = navigate ? 0 : base::RandUint64();
                if (!stream.Send(Frame("Magican.catalogView",
                                       view(next->phase, next_handle, op)))) {
                  watch.stopped = true;
                  return true;
                }
              }
            }
          }
          return reported && next.has_value();
        }) || !next || !reported) return false;
    facts = next;
    handle = next_handle;
  }
  return expect(Frame("Magican.catalogFinished", view(Phase::kDetail, 0, 3))) &&
         owns() && watch.arrived && Read(tab) == facts &&
         gate.AcknowledgeSettlement(kOwner, 3);
}

}  // namespace magican::live_automation
