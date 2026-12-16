// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/opaque_control.h"

#include <memory>
#include <optional>
#include <utility>

#include "base/functional/bind.h"
#include "base/test/bind.h"
#include "base/test/run_until.h"
#include "base/test/test_future.h"
#include "chrome/browser/magican/automation/browser_automation_host.h"
#include "chrome/browser/tab_list/tab_list_interface.h"
#include "components/tabs/public/tab_interface.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "content/public/browser/browser_accessibility_state.h"
#include "content/public/browser/devtools_agent_host.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/scoped_accessibility_mode.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/accessibility/ax_node.h"
#include "ui/accessibility/ax_node_id_forward.h"
#include "url/gurl.h"

namespace magican::live_automation {
namespace {

const ui::AXNode* FindQuery(const ui::AXNode& node) {
  if (node.GetRole() == ax::mojom::Role::kTextField &&
      node.GetNameUTF8() == "Find a report") {
    return &node;
  }
  for (size_t i = 0; i < node.GetChildCount(); ++i) {
    if (const auto* match = FindQuery(*node.GetChildAtIndex(i))) {
      return match;
    }
  }
  return nullptr;
}

class OpaqueControlBrowserTest : public InProcessBrowserTest {
 public:
  void SetUpOnMainThread() override {
    embedded_test_server()->ServeFilesFromSourceDirectory(
        "chrome/browser/magican/live_automation/testdata");
    ASSERT_TRUE(embedded_test_server()->Start());
    ASSERT_TRUE(content::NavigateToURL(tab(), ReportsUrl()));
    mode_ = content::BrowserAccessibilityState::GetInstance()
                ->CreateScopedModeForWebContents(
                    tab(), ui::kAXModeBasic | ui::AXMode::kExtendedProperties);
    ASSERT_TRUE(mode_);
  }

 protected:
  content::WebContents* tab() const {
    return GetTabListInterface()->GetActiveTab()->GetContents();
  }

  GURL ReportsUrl() const {
    return embedded_test_server()->GetURL("/reports.html");
  }

  int32_t QueryNode() {
    const ui::AXNode* found = nullptr;
    EXPECT_TRUE(base::test::RunUntil([&] {
      const auto* root = tab()->GetAccessibilityRootNode();
      found = root ? FindQuery(*root) : nullptr;
      return found != nullptr;
    }));
    return found ? found->id() : ui::kInvalidAXNodeID;
  }

  OpaquePreparedTarget PrepareQuery() {
    base::test::TestFuture<std::optional<OpaquePreparedTarget>> future;
    const int32_t id = QueryNode();
    PrepareOpaqueTarget(*tab(), tab()->GetPrimaryMainFrame()->GetAXTreeID(),
                        id, mojom::NativeControlAction::kEdit,
                        base::BindRepeating([] { return true; }),
                        future.GetCallback());
    if (!future.Wait()) {
      ADD_FAILURE() << "Preparation timed out";
      return {};
    }
    auto prepared = future.Take();
    EXPECT_TRUE(prepared);
    if (!prepared) {
      return {};
    }
    return std::move(*prepared);
  }

  OpaqueReceipt Dispatch(OpaquePreparedTarget& prepared,
                         OpaqueValidity validity,
                         base::RepeatingCallback<bool()> consume) {
    base::test::TestFuture<OpaqueReceipt> future;
    DispatchOpaqueTarget(*tab(), prepared, mojom::NativeControlAction::kEdit,
                         "Q4", base::TimeTicks::Now() + base::Seconds(10), 0,
                         std::move(validity), std::move(consume),
                         future.GetCallback());
    if (!future.Wait()) {
      ADD_FAILURE() << "Dispatch timed out";
      return OpaqueReceipt::kUnknown;
    }
    return future.Get();
  }

  std::unique_ptr<content::ScopedAccessibilityMode> mode_;
};

IN_PROC_BROWSER_TEST_F(OpaqueControlBrowserTest,
                       LiveRevisionTracksDocumentAndTransientChanges) {
  mode_.reset();  // The production watcher must bring up its own AX mode.
  automation::BrowserAutomationHost host;
  host.StartWheel();
  auto devtools = content::DevToolsAgentHost::GetOrCreateFor(tab());
  ASSERT_TRUE(devtools);
  const auto target = host.FindTarget(devtools->GetId());
  ASSERT_TRUE(target);
  const auto key = target->tab;
  host.registry().GrantLane("lane");
  ASSERT_TRUE(host.registry().Own("lane", key));
  ASSERT_TRUE(host.PinNativeWheelInput("lane", key, *tab()->GetPrimaryMainFrame()));
  const auto read = [&] { return host.LiveRevision("lane", key); };
  ASSERT_TRUE(base::test::RunUntil([&] {
    auto revision = read();
    return revision && !revision->empty();
  }));
  const auto before = read();
  ASSERT_TRUE(before);
  EXPECT_EQ(before, read());
  ASSERT_TRUE(content::ExecJs(tab(), "document.querySelector('input').value='Q2'"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    const auto* root = tab()->GetAccessibilityRootNode();
    const auto* field = root ? FindQuery(*root) : nullptr;
    return field &&
           field->GetStringAttribute(ax::mojom::StringAttribute::kValue) == "Q2";
  }));
  const auto edited = read();
  ASSERT_TRUE(edited);
  EXPECT_NE(before, edited);
  ASSERT_TRUE(content::ExecJs(tab(), "document.querySelector('input').value='Q3'"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    auto restored = read();
    return restored && !restored->empty() && restored != edited &&
           restored != before;
  }));
  host.registry().SetControl(key, automation::Control::kUser);
  EXPECT_FALSE(read());
}

IN_PROC_BROWSER_TEST_F(OpaqueControlBrowserTest,
                       RendererRejectsChangedMeaningAfterBrowserAdmission) {
  auto prepared = PrepareQuery();
  ASSERT_TRUE(prepared.target);
  ASSERT_TRUE(prepared.target->observed);
  // Simulate an IPC whose observation differs from the current renderer
  // while the browser's local snapshot still passes the admission check.
  prepared.target->observed->name = "A different field";
  int consumed = 0;
  EXPECT_EQ(Dispatch(prepared, base::BindRepeating([] { return true; }),
                     base::BindLambdaForTesting([&] { return ++consumed == 1; })),
            OpaqueReceipt::kRefused);
  EXPECT_EQ(consumed, 1);
  EXPECT_EQ(content::EvalJs(tab(), "document.querySelector('input').value"),
            "Q3");
}

IN_PROC_BROWSER_TEST_F(OpaqueControlBrowserTest,
                       ReplacementDocumentLossAndPermitConsumption) {
  int consume_attempts = 0;
  auto reject_permit = base::BindLambdaForTesting([&] {
    ++consume_attempts;
    return false;
  });

  auto edited = PrepareQuery();
  ASSERT_TRUE(edited.target);
  ASSERT_TRUE(content::ExecJs(tab(), "document.querySelector('input').value = 'Q2'"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    const auto* root = tab()->GetAccessibilityRootNode();
    const auto* field = root ? FindQuery(*root) : nullptr;
    return field && field->id() == edited.snapshot.node_id &&
           field->GetStringAttribute(ax::mojom::StringAttribute::kValue) == "Q2";
  }));
  EXPECT_EQ(Dispatch(edited, base::BindRepeating([] { return true; }),
                     reject_permit), OpaqueReceipt::kRefused);
  EXPECT_EQ(consume_attempts, 0);
  ASSERT_TRUE(content::NavigateToURL(tab(), ReportsUrl()));

  // Replacing a target with an identical-looking DOM node retires its AX
  // binding before permit consumption or renderer input.
  auto replaced = PrepareQuery();
  const int32_t original_node = replaced.snapshot.node_id;
  ASSERT_TRUE(content::ExecJs(tab(), R"(
    const old = document.querySelector('input');
    const replacement = old.cloneNode(true);
    old.replaceWith(replacement);
  )"));
  ASSERT_TRUE(base::test::RunUntil([&] {
    const auto* root = tab()->GetAccessibilityRootNode();
    const auto* replacement = root ? FindQuery(*root) : nullptr;
    return replacement && replacement->id() != original_node;
  }));
  EXPECT_EQ(Dispatch(replaced, base::BindRepeating([] { return true; }),
                     reject_permit),
            OpaqueReceipt::kRefused);
  EXPECT_EQ(consume_attempts, 0);
  EXPECT_EQ(content::EvalJs(tab(), "document.querySelector('input').value"),
            "Q3");

  // A document transition invalidates a prepared target even if its node id
  // happens to be reused by the next AX tree.
  ASSERT_TRUE(content::NavigateToURL(tab(), ReportsUrl()));
  auto lost_document = PrepareQuery();
  ASSERT_TRUE(content::NavigateToURL(tab(),
                                     embedded_test_server()->GetURL("/detail.html")));
  EXPECT_EQ(Dispatch(lost_document,
                     base::BindRepeating([] { return true; }), reject_permit),
            OpaqueReceipt::kRefused);
  EXPECT_EQ(consume_attempts, 0);

  // Task invalidation refuses before consuming. A duplicated, already-spent
  // permit is attempted twice and must not reach renderer input.
  ASSERT_TRUE(content::NavigateToURL(tab(), ReportsUrl()));
  auto prepared = PrepareQuery();
  bool task_current = false;
  auto validity = base::BindLambdaForTesting([&] { return task_current; });
  EXPECT_EQ(Dispatch(prepared, validity, reject_permit), OpaqueReceipt::kRefused);
  EXPECT_EQ(consume_attempts, 0);

  task_current = true;
  int spent_permit_attempts = 0;
  auto spent_permit = base::BindLambdaForTesting([&] {
    ++spent_permit_attempts;
    return false;
  });
  EXPECT_EQ(Dispatch(prepared, validity, spent_permit), OpaqueReceipt::kRefused);
  EXPECT_EQ(Dispatch(prepared, validity, spent_permit), OpaqueReceipt::kRefused);
  EXPECT_EQ(spent_permit_attempts, 2);
  EXPECT_EQ(content::EvalJs(tab(), "document.querySelector('input').value"),
            "Q3");
}

}  // namespace
}  // namespace magican::live_automation
