// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/native_report_fixture.h"

#include <array>
#include <chrono>
#include <optional>
#include <string>
#include <utility>

#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/json/json_writer.h"
#include "base/run_loop.h"
#include "base/strings/string_number_conversions.h"
#include "base/test/bind.h"
#include "base/test/test_future.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "chrome/browser/magican/automation/automation_service.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/magican/automation/client_identity.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/live_automation/dispatch_session.h"
#include "chrome/browser/magican/live_automation/paired_stream.h"
#include "chrome/browser/magican/live_automation/report_hit.h"
#include "chrome/browser/magican/live_automation/report_projection.h"
#include "chrome/common/magican/native_control.mojom.h"
#include "content/public/browser/browser_accessibility_state.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/scoped_accessibility_mode.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/test/browser_test_utils.h"
#include "crypto/random.h"
#include "mojo/public/cpp/bindings/associated_remote.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "third_party/blink/public/common/associated_interfaces/associated_interface_provider.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/accessibility/ax_node.h"
#include "ui/accessibility/ax_node_id_forward.h"
#include "ui/accessibility/ax_tree.h"
#include "ui/accessibility/ax_updates_and_events.h"
#include "ui/accessibility/ax_location_and_scroll_updates.h"
#include "url/gurl.h"

namespace magican::live_automation {
namespace {
using Clock = std::chrono::steady_clock;
constexpr InputGate::Owner kOwner{7, 11};
constexpr char kLane[] = "isolated-native-report";
constexpr char kCapability[] = "liveBrowserNativeFixture.v1";

std::string Frame(const char* method, base::DictValue params) {
  base::DictValue frame;
  frame.Set("method", method);
  frame.Set("params", std::move(params));
  return base::WriteJson(frame).value_or("");
}

// Any navigation before activation is a stop. The sole expected destination
// is a fragment on the very same primary document. No grant follows a route.
class Watch final : public content::WebContentsObserver {
 public:
  Watch(content::WebContents& tab, GURL destination)
      : WebContentsObserver(&tab), destination_(std::move(destination)) {}
  void DidStartNavigation(content::NavigationHandle* handle) override {
    if (!activating || !handle->IsInPrimaryMainFrame() ||
        handle->GetURL() != destination_ || started) {
      stopped = true;
    }
    started = true;
  }
  void DidFinishNavigation(content::NavigationHandle* handle) override {
    if (!activating || !handle->IsInPrimaryMainFrame() ||
        !handle->IsSameDocument() || !handle->HasCommitted() ||
        handle->GetURL() != destination_ || arrived) {
      stopped = true;
    }
    arrived = true;
  }
  void AccessibilityEventReceived(const ui::AXUpdatesAndEvents& bundle) override {
    if (!binding || stopped) {
      return;
    }
    // Notifications precede tree application. A changed dependency must
    // retire even if an identical control reappears before the hit callback.
    if (bundle.updates.size() > 256) {
      stopped = true;
      return;
    }
    size_t budget = 256;
    for (const auto& update : bundle.updates) {
      if (update.nodes.size() > budget ||
          update.node_id_to_clear != ui::kInvalidAXNodeID ||
          (update.has_tree_data && update.tree_data.focus_id != binding->focus_id)) {
        stopped = true;
        return;
      }
      budget -= update.nodes.size();
      for (const auto& node : update.nodes) {
        if (node.id == binding->field || node.id == binding->region) {
          stopped = true;
          return;
        }
        for (size_t i = 0; i < binding->count; ++i) {
          if (node.id == binding->rows[i].node) {
            stopped = true;
            return;
          }
        }
      }
    }
  }
  void AccessibilityLocationChangesReceived(
      const ui::AXTreeID&, ui::AXLocationAndScrollUpdates&) override {
    if (binding) {
      stopped = true;
    }
  }
  void AXTreeIDForMainFrameHasChanged() override { stopped = true; }
  std::optional<ReportProjection> binding;
  void WebContentsDestroyed() override { stopped = true; }
  void PrimaryPageChanged(content::Page&) override { stopped = true; }
  bool activating = false;
  bool started = false;
  bool arrived = false;
  bool stopped = false;

 private:
  const GURL destination_;
};

std::optional<ReportProjection> Read(content::WebContents& tab) {
  const auto* root = tab.GetAccessibilityRootNode();
  if (!root || !root->tree() || root->tree()->GetTreeUpdateInProgressState() ||
      root->tree()->GetAXTreeID() != tab.GetPrimaryMainFrame()->GetAXTreeID()) {
    return std::nullopt;
  }
  auto view = ProjectReports(*root);
  if (view && !view->matches) {
    const auto* field = root->tree()->GetFromId(view->field);
    if (!field || field->GetStringAttribute(ax::mojom::StringAttribute::kValue) != "Q3") {
      return std::nullopt;
    }
  }
  return view;
}

// Read() has already bounded the entire tree to 256 nodes and depth 24.
bool CheckHeadings(const ui::AXNode& node, size_t& count) {
  if (node.GetRole() == ax::mojom::Role::kHeading) {
    if (node.IsInvisibleOrIgnored() || node.GetNameUTF8() != "Q4 report 4" ||
        ++count != 1) {
      return false;
    }
  }
  for (size_t i = 0; i < node.GetChildCount(); ++i) {
    if (!CheckHeadings(*node.GetChildAtIndex(i), count)) {
      return false;
    }
  }
  return true;
}

bool AtReport(content::WebContents& tab) {
  const auto view = Read(tab);
  size_t headings = 0;
  return view && view->matches && !view->count && view->results_complete &&
         view->query_generation == 2 &&
         CheckHeadings(*tab.GetAccessibilityRootNode(), headings) && headings == 1;
}

void Capture(DispatchSession& session, const ReportProjection& facts,
             uint64_t revision) {
  session.RequestRefresh();
  const auto token = session.TakeRead();
  ASSERT_NE(token.sequence, 0u);
  const uint64_t field = revision * 66;
  std::array<ReportRow, 64> rows{};
  for (size_t i = 0; i < facts.count; ++i) {
    rows[i] = {facts.rows[i].report, field + i + 1};
  }
  session.OnObservation(token, {.revision = revision,
                                .field_binding_id = field,
                                .query_generation = facts.query_generation,
                                .query_matches = facts.matches,
                                .results_complete = facts.results_complete,
                                .rows = std::span(rows).first(facts.count)});
}
}  // namespace

void RunNativeReport(PairedStream& stream,
                     automation::AutomationHost& hello_only,
                     content::WebContents& tab,
                     automation::TabKey key,
                     const GURL& page,
                     base::RepeatingCallback<bool()> active) {
  const auto& command = *base::CommandLine::ForCurrentProcess();
  ASSERT_FALSE(automation::ShouldBindAutomationSocket(
      command, automation::UsingDefaultUserDataDir()));
  ASSERT_FALSE(command.HasSwitch(automation::kControlFdSwitch));
  ASSERT_FALSE(automation::GetBrowserAutomationHost());
  const std::string scenario = command.GetSwitchValueASCII("magican-paired-native");
  ASSERT_TRUE(scenario == "complete" || scenario == "takeover" ||
              scenario == "replace");
  ASSERT_GT(key, 0);
  ASSERT_EQ(page, tab.GetLastCommittedURL());
  ASSERT_EQ(page.host(), "127.0.0.1");
  ASSERT_EQ(page.path(), "/reports.html");
  ASSERT_TRUE(base::TimeTicks::IsConsistentAcrossProcesses());
  const auto end_ticks = base::TimeTicks::Now() + base::Seconds(20);
  const auto deadline = Clock::now() + std::chrono::seconds(20);
  const auto destination = page.Resolve("#report-4");
  Watch watch(tab, destination);
  auto pinned = tab.GetPrimaryMainFrame()->GetWeakDocumentPtr();
  const auto privacy = GetNoAiCancellation(&tab);
  auto current = [&] {
    auto* frame = pinned.AsRenderFrameHostIfValid();
    return stream.open() && Clock::now() < deadline && !watch.stopped &&
           frame && frame->IsActive() && frame->IsRenderFrameLive() &&
           frame == tab.GetPrimaryMainFrame() && active.Run() &&
           privacy && !privacy->data.IsSet() && !NoAiTab(&tab) &&
           !HasNoAiSiteRule(&tab) &&
           (tab.GetLastCommittedURL() == page ||
            (watch.activating && tab.GetLastCommittedURL() == destination));
  };
  // Only the test harness pumps the inherited nonblocking descriptor.
  // The coordinator never spins or waits on the UI sequence.
  auto wait = [&](auto ready) {
    base::RunLoop loop;
    base::RepeatingTimer timer;
    bool done = false;
    timer.Start(FROM_HERE, base::Milliseconds(4), base::BindLambdaForTesting([&] {
      if (!current() || (done = ready())) {
        loop.Quit();
      }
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
  ASSERT_TRUE(expect(hello));
  automation::AutomationSession control(
      &hello_only, automation::PeerIdentity::SupervisorChannel(),
      base::BindLambdaForTesting([&](std::string bytes) {
        return stream.Send(std::move(bytes));
      }), base::BindOnce(&PairedStream::Close, base::Unretained(&stream)));
  control.OnClientMessage(hello);
  ASSERT_TRUE(control.hello_done() && control.has_verified_peer());
  const std::string token = base::HexEncodeLower(crypto::RandBytesAsArray<16>());
  base::DictValue offer;
  offer.Set("capability", kCapability);
  offer.Set("scenario", scenario);
  offer.Set("session", token);
  auto accepted = Frame("Magican.fixtureAccept", offer.Clone());
  offer.Set("url", page.spec());
  ASSERT_TRUE(stream.Send(Frame("Magican.fixtureOffer", std::move(offer))));
  ASSERT_TRUE(expect(accepted));

  // This host is never registered with a socket or passed to control.
  automation::BrowserAutomationHost host(automation::AutomationHost::Driver::kLive);
  host.StartWheel();
  auto devtools = content::DevToolsAgentHost::GetOrCreateFor(&tab);
  ASSERT_TRUE(devtools && !devtools->IsAttached());
  const auto controlled_target = host.FindTarget(devtools->GetId());
  ASSERT_TRUE(controlled_target && controlled_target->tab == key);
  host.registry().GrantLane(kLane);
  ASSERT_TRUE(host.registry().Own(kLane, key));
  ASSERT_FALSE(host.registry().Own("ordinary", key));
  const auto grant_epoch = host.registry().GrantGeneration(kLane);
  ASSERT_NE(grant_epoch, 0u);
  auto wheel = host.PinNativeWheelInput(kLane, key, *tab.GetPrimaryMainFrame());
  ASSERT_TRUE(wheel);
  auto owns = [&] {
    return current() && !automation::GetBrowserAutomationHost() &&
           !devtools->IsAttached() && host.IsTabVisible(key) &&
           host.registry().GrantGeneration(kLane) == grant_epoch &&
           host.registry().LiveConnections(kLane) == 0 &&
           !host.NativeInputTargetError(kLane, key, tab.GetPrimaryMainFrame()) &&
           host.ResolveNativeWheelInput(*wheel) == tab.GetPrimaryMainFrame();
  };
  auto mode = content::BrowserAccessibilityState::GetInstance()
                  ->CreateScopedModeForWebContents(
                      &tab, ui::kAXModeBasic | ui::AXMode::kExtendedProperties);
  ASSERT_TRUE(mode);
  const auto tree = tab.GetPrimaryMainFrame()->GetAXTreeID();
  mojo::AssociatedRemote<mojom::NativeControlAgent> renderer;
  tab.GetPrimaryMainFrame()->GetRemoteAssociatedInterfaces()->GetInterface(&renderer);
  const uint64_t tab_id = static_cast<uint64_t>(key);
  DispatchSession session(kOwner, 4, DispatchSession::Grant{tab_id, 14, "Q4", "4", deadline});
  std::optional<ReportProjection> facts;
  ASSERT_TRUE(wait([&] {
    facts = Read(tab);
    return facts && facts->query_generation == 1 && !facts->matches &&
           facts->results_complete && !facts->count;
  }));
  ASSERT_NO_FATAL_FAILURE(Capture(session, *facts, 1));
  for (uint64_t op : {1u, 2u}) {
    const bool edit = op == 1;
    const auto decision = session.coordinator().decision();
    ASSERT_TRUE(decision);
    ASSERT_EQ(decision->step, edit ? Step::kEdit : Step::kActivate);
    ASSERT_EQ(decision->revision, op);
    ASSERT_EQ(decision->query_generation, op);
    ASSERT_EQ(decision->binding_id, edit ? 66u : 134u);
    ASSERT_TRUE(owns() && stream.Quiet() && Read(tab) == facts);
    ASSERT_EQ(tab.GetPrimaryMainFrame()->GetAXTreeID(), tree);
    int32_t node = facts->field;
    if (!edit) {
      ASSERT_EQ(facts->count, 2u);
      ASSERT_EQ(facts->rows[0].report, 3u);
      ASSERT_EQ(facts->rows[1].report, 4u);
      node = facts->rows[1].node;
    }
    ASSERT_GT(node, 0);
    const InputGate::Request request{
        kOwner, decision->request_id, decision->revision, 14,
        {edit ? InputGate::Kind::kEdit : InputGate::Kind::kActivate,
         {decision->binding_id, tab_id, 17, static_cast<uint32_t>(node), op},
         edit ? "Q4" : "4", edit ? 2u : 4u}};
    watch.binding = facts;
    ASSERT_TRUE(session.BeginRequest(request, deadline));
    const auto operation = base::NumberToString(op);
    const std::string fields = "\"session\":\"" + token +
        "\",\"request\":\"" + base::NumberToString(decision->request_id) +
        "\",\"revision\":\"" + operation + "\",\"handle\":\"" +
        base::NumberToString(decision->binding_id) + "\",\"step\":\"" +
        (edit ? "edit" : "activate") + "\"";
    base::DictValue selection;
    selection.Set("payload", "{\"select\":{" + fields + "}}");
    ASSERT_TRUE(stream.Send(Frame("Magican.fixtureSelect", std::move(selection))));
    base::DictValue identity;
    identity.Set("operation", operation);
    identity.Set("session", token);
    auto permit = identity.Clone();
    permit.Set("payload", "{\"matched\":{" + fields + "}}");

    // Preparation overlaps the host decision and journal sync. Only these
    // fixed controls are eligible. A replacement never inherits a permit.
    const auto action = edit ? mojom::NativeControlAction::kEdit
                             : mojom::NativeControlAction::kActivate;
    base::test::TestFuture<mojom::NativeControlTargetPtr> prepared;
    renderer->Prepare(
        edit ? "body > label > input#query[type=text]:not([form])"
             : "body > section > button#open-q4[type=button]:not([form])",
        action, prepared.GetCallback());
    ASSERT_TRUE(expect(Frame("Magican.fixturePermit", std::move(permit))));
    ASSERT_TRUE(wait([&] { return prepared.IsReady(); }));
    auto target = prepared.Take();
    ASSERT_TRUE(target);
    ASSERT_EQ(target->node_id, node);
    ASSERT_TRUE(owns() && Read(tab) == facts);
    base::test::TestFuture<bool> hit;
    ProbeReportTarget(tree, node, hit.GetCallback());
    ASSERT_TRUE(wait([&] { return hit.IsReady(); }));
    ASSERT_TRUE(hit.Get());
    // Faults land after the durable permit and hit but before consumption.
    // Neither can fall through to renderer dispatch, even on a failed check.
    if ((edit && scenario == "takeover") || (!edit && scenario == "replace")) {
      watch.binding.reset();
      if (edit) {
        host.registry().SetControl(key, automation::Control::kUser);
        ASSERT_FALSE(owns());
      } else {
        ASSERT_TRUE(content::ExecJs(&tab, "window.reportFixture.replace()"));
        ASSERT_TRUE(wait([&] {
          const auto replaced = Read(tab);
          return replaced && replaced->count == 2 &&
                 replaced->rows[1].node != node;
        }));
        ASSERT_NE(Read(tab), facts);
      }
      session.Invalidate();
      ASSERT_EQ(session.Dispatch({request, op, deadline}, request, Clock::now()),
                InputGate::Result::kRefusedBeforeInput);
      const auto unused = session.settlement();
      ASSERT_TRUE(unused && unused->operation_id == op &&
                  unused->delivery == Delivery::kRefusedBeforeInput &&
                  !unused->effect_verified);
      ASSERT_TRUE(stream.Send(Frame("Magican.fixtureUnused", identity.Clone())));
      ASSERT_TRUE(expect(Frame("Magican.fixtureSettled", identity.Clone())));
      session.OnSettlement(kOwner, *unused, true);
      session.Stop();
      EXPECT_EQ(edit ? "Q3" : "Q4",
                content::EvalJs(&tab, "document.querySelector('input').value"));
      EXPECT_EQ(0, content::EvalJs(&tab, "window.reportFixture.activations"));
      return;
    }
    base::test::TestFuture<mojom::NativeControlDispatch, std::optional<std::string>> receipt;
    ASSERT_TRUE(owns() && tab.GetPrimaryMainFrame()->GetAXTreeID() == tree &&
                Read(tab) == facts && renderer.is_connected() &&
                stream.Quiet() && base::TimeTicks::Now() < end_ticks);
    const int inset = host.ComposerBottomInset(key);
    watch.binding.reset();
    watch.activating = !edit;
    ASSERT_EQ(session.Dispatch({request, op, deadline}, request, Clock::now()),
              InputGate::Result::kAdmitted);
    renderer->Dispatch(std::move(target), action, edit ? "Q4" : "", end_ticks,
                       inset, false, receipt.GetCallback());
    ASSERT_TRUE(wait([&] { return receipt.IsReady(); }));
    ASSERT_EQ(receipt.Get<0>(), mojom::NativeControlDispatch::kDispatched);
    session.OnReceipt(kOwner, op, Delivery::kAccepted);
    ASSERT_TRUE(owns() && stream.Quiet());
    ASSERT_TRUE(stream.Send(Frame("Magican.fixtureDispatched", identity.Clone())));

    if (edit) {
      // Only the test server's response release is scripted. No script
      // sets the field, clicks a control or supplies verification evidence.
      ASSERT_TRUE(wait([&] {
        const auto pending = Read(tab);
        return pending && pending->field == facts->field && pending->matches &&
               pending->query_generation == 2 && pending->busy &&
               !pending->results_complete;
      }));
      ASSERT_TRUE(owns() && stream.Quiet());
      ASSERT_TRUE(content::ExecJs(&tab, R"(
        if (window.reportFixture.complete(1)) throw Error('old response accepted');
        if (!window.reportFixture.complete(2)) throw Error('release failed');
      )"));
      const auto field = facts->field;
      ASSERT_TRUE(wait([&] {
        facts = Read(tab);
        return facts && facts->field == field && facts->matches &&
               facts->query_generation == 2 && facts->results_complete &&
               facts->count == 2;
      }));
      watch.binding = facts;
      ASSERT_NO_FATAL_FAILURE(Capture(session, *facts, 2));
    } else {
      ASSERT_TRUE(wait([&] {
        return watch.arrived && tab.GetLastCommittedURL() == destination &&
               AtReport(tab);
      }));
      session.RequestRefresh();
      const auto read = session.TakeRead();
      ASSERT_NE(read.sequence, 0u);
      session.OnObservation(read, {.revision = 3, .destination_report_id = 4,
                                   .authorized_destination = true,
                                   .heading_matches = true});
    }
    const auto settlement = session.settlement();
    ASSERT_TRUE(settlement && settlement->effect_verified &&
                settlement->operation_id == op &&
                settlement->delivery == Delivery::kAccepted);
    auto observation = identity.Clone();
    observation.Set("revision", base::NumberToString(op + 1));
    ASSERT_TRUE(owns() && stream.Quiet());
    ASSERT_TRUE(stream.Send(Frame(edit ? "Magican.fixtureResults"
                                       : "Magican.fixtureDestination",
                                  std::move(observation))));
    ASSERT_TRUE(expect(Frame("Magican.fixtureSettled", identity.Clone())));
    ASSERT_TRUE(owns() && (edit ? Read(tab) == facts :
                           tab.GetLastCommittedURL() == destination && AtReport(tab)));
    session.OnSettlement(kOwner, *settlement, true);
  }
  ASSERT_EQ(session.coordinator().state(), Coordinator::State::kSucceeded);
  EXPECT_EQ("Q4", content::EvalJs(&tab, "document.querySelector('input').value"));
  EXPECT_EQ(1, content::EvalJs(&tab, "window.reportFixture.activations"));
}

}  // namespace magican::live_automation
