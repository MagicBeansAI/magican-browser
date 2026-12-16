// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/live_automation/private_preview.h"

#include <unistd.h>

#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/command_line.h"
#include "base/check.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/run_loop.h"
#include "base/test/bind.h"
#include "base/test/run_until.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "chrome/browser/magican/automation/client_identity.h"
#include "chrome/browser/magican/common/no_ai_tab.h"
#include "chrome/browser/magican/live_automation/catalog_runner.h"
#include "chrome/browser/magican/live_automation/native_report_fixture.h"
#include "chrome/browser/magican/live_automation/paired_stream.h"
#include "chrome/browser/tab_list/tab_list_interface.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "content/public/test/browser_test_utils.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "url/gurl.h"

namespace magican::live_automation {
namespace {

using Scope = ReportObserver::Scope;
constexpr Scope kOwner{{7, 11}, 12, 13, 14, 15, 16, 17, 18};

// The preview session has no browser grants or tab channels. It exists only
// to exercise the real verified Magician hello and its private event sender.
class PreviewHost final : public automation::AutomationHost {
 public:
  automation::LaneRegistry& registry() override { return registry_; }
  std::string BrowserProduct() override { return "Magican/test"; }
  std::vector<automation::TabTarget> ListTabs() override { return {}; }
  std::vector<automation::TabTarget> ListUnattachableOwned(
      const std::string&) override {
    return {};
  }
  automation::ClosedTabLog& closed_tab_log() override { return closed_tab_log_; }
  std::optional<automation::TabTarget> FindTarget(std::string_view) override {
    return std::nullopt;
  }
  std::optional<automation::TabTarget> CreateTab(const std::string&,
                                                  const std::string&,
                                                  bool) override {
    return std::nullopt;
  }
  void SetLanePresentation(const std::string&,
                           const automation::LanePresentation&) override {}
  void EndLanePresentation(const std::string&) override {}
  base::expected<automation::TabTarget, automation::BindRefusal> BindTab(
      const std::string&,
      int,
      std::string_view) override {
    return base::unexpected(automation::BindRefusal::kNoSuchTab);
  }
  void ReleaseLaneSurface(const std::string&,
                          const std::vector<automation::TabKey>&) override {}
  bool CloseTab(automation::TabKey) override { return false; }
  std::unique_ptr<automation::TabChannel> Attach(
      const automation::TabTarget&,
      automation::TabChannelClient*) override {
    return nullptr;
  }

 private:
  automation::LaneRegistry registry_;
  automation::ClosedTabLog closed_tab_log_;
};

struct QueuedFrame {
  std::string json;
  scoped_refptr<automation::TabOutputCancellation> cancellation;
};

class PrivatePreviewBrowserTest : public InProcessBrowserTest {};

class RehearsalHarness {
 public:
  RehearsalHarness(content::WebContents& tab,
                   GURL url,
                   PreviewHost& host)
      : tab_(tab), url_(std::move(url)) {
    auto session = std::make_unique<automation::AutomationSession>(
        &host, automation::PeerIdentity::Verified("com.magicbeans.magician"),
        base::BindLambdaForTesting([&](std::string message) {
          frames.push_back(std::move(message));
          return true;
        }),
        base::DoNothing());
    session->OnClientMessage(
        R"({"id":0,"method":"Magican.hello","params":{"protocol":0,"client":"magician","lane":null}})");
    CHECK(session->hello_done());
    CHECK(session->has_verified_peer());
    frames.clear();
    preview_ = std::make_unique<PrivatePreview>(
        std::move(session),
        base::BindLambdaForTesting([&](
            std::string message,
            scoped_refptr<automation::TabOutputCancellation> cancellation) {
          if (!cancellation || cancellation->data.IsSet()) {
            return false;
          }
          frames.push_back(std::move(message));
          return true;
        }),
        tab_, kOwner, std::chrono::steady_clock::now() + std::chrono::seconds(20),
        base::BindLambdaForTesting([&](content::WebContents& page, Scope scope) {
          return &page == &tab_ && page.GetLastCommittedURL() == url_ &&
                 scope == kOwner;
        }),
        true);
  }

  bool OfferAndAccept() {
    if (!preview_->Offer() || frames.empty()) {
      return false;
    }
    auto offer = base::JSONReader::ReadDict(frames.front(), base::JSON_PARSE_RFC);
    const auto* params = offer ? offer->FindDict("params") : nullptr;
    const auto* token = params ? params->FindString("session") : nullptr;
    if (!token || !params->FindString("capability") ||
        *params->FindString("capability") != "liveBrowserRehearsal.v1") {
      return false;
    }
    token_ = *token;
    base::DictValue accepted;
    accepted.Set("capability", "liveBrowserRehearsal.v1");
    accepted.Set("session", token_);
    base::DictValue envelope;
    envelope.Set("method", "Magican.liveBrowserPreviewAccept");
    envelope.Set("params", std::move(accepted));
    preview_->OnMessage(*base::WriteJson(envelope));
    return base::test::RunUntil([&] { return frames.size() >= 2; });
  }

  std::string MatchedPayload() const {
    auto frame = base::JSONReader::ReadDict(frames.back(), base::JSON_PARSE_RFC);
    const auto* params = frame ? frame->FindDict("params") : nullptr;
    const auto* payload = params ? params->FindString("payload") : nullptr;
    auto choice = payload ? base::JSONReader::ReadDict(*payload,
                                                        base::JSON_PARSE_RFC)
                          : std::nullopt;
    const auto* selected = choice ? choice->FindDict("select") : nullptr;
    if (!selected) {
      return {};
    }
    base::DictValue matched;
    matched.Set("session", token_);
    for (const char* key : {"request", "revision", "handle", "step"}) {
      const auto* value = selected->FindString(key);
      if (!value) {
        return {};
      }
      matched.Set(key, *value);
    }
    base::DictValue reply;
    reply.Set("matched", std::move(matched));
    return base::WriteJson(reply).value_or(std::string());
  }

  void Send(std::string method, base::DictValue params) {
    base::DictValue envelope;
    envelope.Set("method", std::move(method));
    envelope.Set("params", std::move(params));
    preview_->OnMessage(*base::WriteJson(envelope));
  }

  PrivatePreview& preview() { return *preview_; }
  std::vector<std::string> frames;
  std::string token_;

 private:
  content::WebContents& tab_;
  GURL url_;
  std::unique_ptr<PrivatePreview> preview_;
};

IN_PROC_BROWSER_TEST_F(PrivatePreviewBrowserTest, PairedCatalog) {
  const auto* command = base::CommandLine::ForCurrentProcess();
  if (!command->HasSwitch("magican-paired-catalog")) {
    GTEST_SKIP();
  }
  const auto scenario = command->GetSwitchValueASCII("magican-paired-catalog");
  ASSERT_TRUE(scenario == "complete" || scenario == "already" ||
              scenario == "ambiguous");
  ASSERT_FALSE(command->HasSwitch("magican-paired-native"));
  ASSERT_FALSE(command->HasSwitch("magican-native-automation"));
  ASSERT_FALSE(command->HasSwitch("magican-paired-preview"));
  ASSERT_FALSE(command->HasSwitch("magican-rehearse-settlement"));
  ASSERT_FALSE(command->HasSwitch("remote-debugging-port"));
  ASSERT_FALSE(command->HasSwitch("remote-debugging-pipe"));
  PairedStream stream(STDIN_FILENO);
  ASSERT_TRUE(stream.open());
  embedded_test_server()->ServeFilesFromSourceDirectory(
      "chrome/browser/magican/live_automation/testdata");
  ASSERT_TRUE(embedded_test_server()->Start());
  const char* path = scenario == "already" ? "/detail.html"
                     : scenario == "ambiguous" ? "/catalog.html?ambiguous"
                                                 : "/catalog.html";
  const auto page = embedded_test_server()->GetURL(path);
  auto* active = GetTabListInterface()->GetActiveTab();
  ASSERT_TRUE(active);
  auto* tab = active->GetContents();
  ASSERT_TRUE(content::NavigateToURL(tab, page));
  PreviewHost hello_only;
  ASSERT_TRUE(RunCatalog(
      stream, hello_only, *tab, active->GetHandle().raw_value(), page, scenario,
      base::BindLambdaForTesting([&] {
        return GetTabListInterface()->GetTabCount() == 1 &&
               GetTabListInterface()->GetActiveTab() == active &&
               active->GetContents() == tab;
      })));
  stream.Close();
  EXPECT_EQ(tab->GetLastCommittedURL(),
            scenario == "complete" ? page.Resolve("/detail.html") : page);
}

IN_PROC_BROWSER_TEST_F(PrivatePreviewBrowserTest, PairedNativeReport) {
  const auto* command = base::CommandLine::ForCurrentProcess();
  if (!command->HasSwitch("magican-paired-native")) {
    GTEST_SKIP();
  }
  for (const char* incompatible : {"magican-paired-preview",
                                   "magican-rehearse-settlement",
                                   "magican-native-automation",
                                   "remote-debugging-port",
                                   "remote-debugging-pipe"}) {
    ASSERT_FALSE(command->HasSwitch(incompatible));
  }
  PairedStream stream(STDIN_FILENO);
  ASSERT_TRUE(stream.open());
  embedded_test_server()->ServeFilesFromSourceDirectory(
      "chrome/browser/magican/live_automation/testdata");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* active = GetTabListInterface()->GetActiveTab();
  ASSERT_TRUE(active);
  auto* tab = active->GetContents();
  const GURL url = embedded_test_server()->GetURL("/reports.html");
  ASSERT_TRUE(content::NavigateToURL(tab, url));
  PreviewHost hello_only;
  ASSERT_NO_FATAL_FAILURE(RunNativeReport(
      stream, hello_only, *tab, active->GetHandle().raw_value(), url,
      base::BindLambdaForTesting([&] {
        return GetTabListInterface()->GetTabCount() == 1 &&
               GetTabListInterface()->GetActiveTab() == active &&
               active->GetContents() == tab;
      })));
  stream.Close();
}

// Only the explicitly launched supervisor test inherits this socket. The
// synthetic document is pinned locally and the host cannot choose a target.
IN_PROC_BROWSER_TEST_F(PrivatePreviewBrowserTest, PairedMagicianReadOnly) {
  const auto* command = base::CommandLine::ForCurrentProcess();
  if (!command->HasSwitch("magican-paired-preview")) {
    ASSERT_FALSE(command->HasSwitch("magican-rehearse-settlement"));
    GTEST_SKIP();
  }
  const bool rehearsal = command->HasSwitch("magican-rehearse-settlement");
  ASSERT_TRUE(command->HasSwitch("single-process-tests"));
  const bool replace = command->GetSwitchValueASCII("magican-paired-preview") ==
                       "replace";
  PairedStream stream(STDIN_FILENO);
  ASSERT_TRUE(stream.open());
  embedded_test_server()->ServeFilesFromSourceDirectory(
      "chrome/browser/magican/live_automation/testdata");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* tab = GetTabListInterface()->GetActiveTab()->GetContents();
  const auto url = embedded_test_server()->GetURL("/reports.html");
  ASSERT_TRUE(content::NavigateToURL(tab, url));

  const auto pinned = tab->GetPrimaryMainFrame()->GetWeakDocumentPtr();
  PreviewHost host;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  size_t private_frames = 0;
  bool matched = false;
  std::unique_ptr<PrivatePreview> preview;
  base::RunLoop loop;
  base::RepeatingTimer pump;
  pump.Start(FROM_HERE, base::Milliseconds(2), base::BindLambdaForTesting([&] {
    if (!stream.open() || !pinned.AsRenderFrameHostIfValid() ||
        std::chrono::steady_clock::now() >= deadline ||
        (preview && !preview->Active())) {
      loop.Quit();
      return;
    }
    auto frame = stream.Read();
    if (!frame) {
      if (stream.open() && preview &&
          (rehearsal ? preview->Settled() : preview->VerifiedMatch())) {
        matched = true;
        loop.Quit();
      }
      return;
    }
    if (preview) {
      preview->OnMessage(*frame);
      if (rehearsal && preview->Settled()) {
        matched = true;
        loop.Quit();
      }
      return;
    }
    // No general automation request ever reaches this session.
    if (*frame != R"({"id":0,"method":"Magican.hello","params":{"protocol":0,"client":"magician","lane":null}})") {
      stream.Close();
      return;
    }
    auto session = std::make_unique<automation::AutomationSession>(
        &host, automation::PeerIdentity::SupervisorChannel(),
        base::BindLambdaForTesting([&](std::string bytes) {
          return stream.Send(std::move(bytes));
        }),
        base::BindOnce(&PairedStream::Close, base::Unretained(&stream)));
    session->OnClientMessage(*frame);
    if (!session->hello_done() || !stream.open()) {
      stream.Close();
      return;
    }
    preview = std::make_unique<PrivatePreview>(
        std::move(session),
        base::BindLambdaForTesting([&](
            std::string bytes,
            scoped_refptr<automation::TabOutputCancellation> cancelled) {
          if (!cancelled || cancelled->data.IsSet() ||
              !stream.Send(std::move(bytes))) {
            return false;
          }
          // The offer is frame one, the initial selection is frame two.
          // Test stimulus only. The host has no way to supply this script.
          if (++private_frames == 2 && replace) {
            content::ExecuteScriptAsync(tab, R"(
              const input = document.querySelector('#query');
              input.value = 'Q4';
              input.dispatchEvent(new Event('input'));
              window.reportFixture.complete(window.reportFixture.generation);
            )");
          }
          return true;
        }),
        *tab, kOwner, deadline,
        base::BindLambdaForTesting([&](content::WebContents& page, Scope scope) {
          return stream.open() && &page == tab && scope == kOwner &&
                 page.GetLastCommittedURL() == url &&
                 GetTabListInterface()->GetActiveTab() &&
                 GetTabListInterface()->GetActiveTab()->GetContents() == tab;
        }),
        rehearsal);
    if (!preview->Offer()) {
      stream.Close();
    }
  }));
  loop.Run();
  pump.Stop();
  if (preview) {
    preview->Stop();
  }
  stream.Close();
  ASSERT_TRUE(matched);
  EXPECT_EQ(replace ? "Q4" : "Q3",
            content::EvalJs(tab, "document.querySelector('input').value"));
  EXPECT_EQ(0, content::EvalJs(tab, "window.reportFixture.activations"));
}

IN_PROC_BROWSER_TEST_F(PrivatePreviewBrowserTest,
                       PrivateControlOfferAndNoAiCancelsQueuedReport) {
  embedded_test_server()->ServeFilesFromSourceDirectory(
      "chrome/browser/magican/live_automation/testdata");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* tab = GetTabListInterface()->GetActiveTab()->GetContents();
  const GURL url = embedded_test_server()->GetURL("/reports.html");
  ASSERT_TRUE(content::NavigateToURL(tab, url));

  PreviewHost host;
  std::vector<std::string> control_messages;
  auto session = std::make_unique<automation::AutomationSession>(
      &host,
      automation::PeerIdentity::Verified("com.magicbeans.magician"),
      base::BindLambdaForTesting([&](std::string message) {
        control_messages.push_back(std::move(message));
        return true;
      }),
      base::DoNothing());
  session->OnClientMessage(
      R"({"id":0,"method":"Magican.hello","params":{"protocol":0,"client":"magician","lane":null}})");
  ASSERT_TRUE(session->hello_done());
  ASSERT_TRUE(session->has_verified_peer());
  ASSERT_FALSE(session->lane().has_value());
  ASSERT_FALSE(session->delegated());
  control_messages.clear();

  std::vector<std::string> unrelated_messages;
  automation::AutomationSession unrelated(
      &host, automation::PeerIdentity::Verified("com.magicbeans.magician"),
      base::BindLambdaForTesting([&](std::string message) {
        unrelated_messages.push_back(std::move(message));
        return true;
      }),
      base::DoNothing());
  unrelated.OnClientMessage(
      R"({"id":0,"method":"Magican.hello","params":{"protocol":0,"client":"magician","lane":null}})");
  ASSERT_TRUE(unrelated.hello_done());
  unrelated_messages.clear();

  std::vector<QueuedFrame> queued;
  auto authority = base::BindLambdaForTesting(
      [&](content::WebContents& page, Scope scope) {
        return &page == tab && page.GetLastCommittedURL() == url &&
               scope == kOwner;
      });
  PrivatePreview preview(
      std::move(session),
      base::BindLambdaForTesting(
          [&](std::string message,
              scoped_refptr<automation::TabOutputCancellation> cancellation) {
            queued.push_back({std::move(message), std::move(cancellation)});
            return true;
          }),
      *tab, kOwner, std::chrono::steady_clock::now() + std::chrono::seconds(30),
      std::move(authority));

  ASSERT_TRUE(preview.Offer());
  ASSERT_EQ(1u, queued.size());
  auto offer = base::JSONReader::ReadDict(queued.back().json,
                                         base::JSON_PARSE_RFC);
  ASSERT_TRUE(offer);
  ASSERT_TRUE(offer->FindString("method"));
  EXPECT_EQ("Magican.liveBrowserPreviewOffer", *offer->FindString("method"));
  const auto* offer_params = offer->FindDict("params");
  ASSERT_TRUE(offer_params);
  const auto* token = offer_params->FindString("session");
  ASSERT_TRUE(token);
  ASSERT_TRUE(offer_params->FindString("capability"));
  EXPECT_EQ("liveBrowserPreview.v1", *offer_params->FindString("capability"));
  EXPECT_TRUE(control_messages.empty());
  EXPECT_TRUE(unrelated_messages.empty());

  preview.OnMessage(
      std::string(R"({"method":"Magican.liveBrowserPreviewAccept","params":{"capability":"liveBrowserPreview.v1","session":")") +
      *token + R"("}})");
  ASSERT_TRUE(base::test::RunUntil([&] { return queued.size() >= 2; }));
  auto report = base::JSONReader::ReadDict(queued.back().json,
                                           base::JSON_PARSE_RFC);
  ASSERT_TRUE(report);
  ASSERT_TRUE(report->FindString("method"));
  EXPECT_EQ("Magican.liveBrowserPreview", *report->FindString("method"));
  EXPECT_TRUE(unrelated_messages.empty());

  // The report is queued on this connection; a No-AI transition revokes the
  // private capability and marks that queued write as cancelled.
  SetNoAiTab(tab, true);
  ASSERT_TRUE(queued.back().cancellation);
  EXPECT_TRUE(queued.back().cancellation->data.IsSet());
  EXPECT_TRUE(unrelated_messages.empty());
  preview.Stop();
}

IN_PROC_BROWSER_TEST_F(PrivatePreviewBrowserTest,
                       RehearsalRejectsPlainMatchedReply) {
  embedded_test_server()->ServeFilesFromSourceDirectory(
      "chrome/browser/magican/live_automation/testdata");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* tab = GetTabListInterface()->GetActiveTab()->GetContents();
  const GURL url = embedded_test_server()->GetURL("/reports.html");
  ASSERT_TRUE(content::NavigateToURL(tab, url));

  PreviewHost host;
  RehearsalHarness rehearsal(*tab, url, host);
  ASSERT_TRUE(rehearsal.OfferAndAccept());
  const auto matched = rehearsal.MatchedPayload();
  ASSERT_FALSE(matched.empty());
  const size_t frames_before_reply = rehearsal.frames.size();

  base::DictValue params;
  params.Set("payload", matched);
  rehearsal.Send("Magican.liveBrowserPreviewReply", std::move(params));

  EXPECT_FALSE(rehearsal.preview().Active());
  EXPECT_EQ(frames_before_reply, rehearsal.frames.size());
}

IN_PROC_BROWSER_TEST_F(PrivatePreviewBrowserTest,
                       RehearsalRequiresVerifiedHitAndSettlement) {
  embedded_test_server()->ServeFilesFromSourceDirectory(
      "chrome/browser/magican/live_automation/testdata");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* tab = GetTabListInterface()->GetActiveTab()->GetContents();
  const GURL url = embedded_test_server()->GetURL("/reports.html");
  ASSERT_TRUE(content::NavigateToURL(tab, url));
  PreviewHost host;
  RehearsalHarness rehearsal(*tab, url, host);
  ASSERT_TRUE(rehearsal.OfferAndAccept());
  const auto before = rehearsal.frames.size();
  base::DictValue params;
  params.Set("operation", "1");
  params.Set("session", rehearsal.token_);
  params.Set("payload", rehearsal.MatchedPayload());
  rehearsal.Send("Magican.liveBrowserReserved", std::move(params));
  EXPECT_FALSE(rehearsal.preview().Settled());
  ASSERT_TRUE(base::test::RunUntil([&] {
    return !rehearsal.preview().Active() || rehearsal.frames.size() > before;
  }));
  ASSERT_TRUE(rehearsal.preview().Active());
  ASSERT_EQ(before + 1, rehearsal.frames.size());
  auto unused = base::JSONReader::ReadDict(rehearsal.frames.back(),
                                           base::JSON_PARSE_RFC);
  ASSERT_TRUE(unused && unused->FindString("method") && unused->FindDict("params"));
  EXPECT_EQ("Magican.liveBrowserUnused", *unused->FindString("method"));
  EXPECT_FALSE(rehearsal.preview().Settled());
  rehearsal.Send("Magican.liveBrowserSettled", unused->FindDict("params")->Clone());
  EXPECT_TRUE(rehearsal.preview().Settled());
  EXPECT_EQ("Q3", content::EvalJs(tab, "document.querySelector('input').value"));
  EXPECT_EQ(0, content::EvalJs(tab, "window.reportFixture.activations"));
}

IN_PROC_BROWSER_TEST_F(PrivatePreviewBrowserTest,
                       RehearsalRejectsInvalidReservationEnvelope) {
  embedded_test_server()->ServeFilesFromSourceDirectory(
      "chrome/browser/magican/live_automation/testdata");
  ASSERT_TRUE(embedded_test_server()->Start());
  auto* tab = GetTabListInterface()->GetActiveTab()->GetContents();
  const GURL url = embedded_test_server()->GetURL("/reports.html");
  ASSERT_TRUE(content::NavigateToURL(tab, url));

  PreviewHost host;
  RehearsalHarness rehearsal(*tab, url, host);
  ASSERT_TRUE(rehearsal.OfferAndAccept());

  base::DictValue params;
  params.Set("operation", "2");
  params.Set("payload", R"({"matched":{}})");
  params.Set("session", rehearsal.token_);
  rehearsal.Send("Magican.liveBrowserReserved", std::move(params));

  EXPECT_FALSE(rehearsal.preview().Active());
  EXPECT_FALSE(rehearsal.preview().Settled());
}

}  // namespace
}  // namespace magican::live_automation
