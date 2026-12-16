// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/test/task_environment.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/signals/ambient_collector.h"
#include "chrome/browser/magican/signals/ambient_script.h"
#include "chrome/browser/magican/signals/page_duties.h"
#include "chrome/browser/magican/signals/whatsapp_call_controller.h"
#include "chrome/browser/magican/signals/whatsapp_ring.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::signals {

namespace {

// Two bound documents (two PageSignalsHosts).
constexpr DocumentId kDoc = 1001;
constexpr DocumentId kOtherDoc = 1002;

// Records what would go out on the control connection.
struct FakeLink {
  bool connected = true;
  std::vector<std::pair<std::string, base::DictValue>> sent;

  bool Send(std::string_view method, const base::DictValue& params) {
    if (!connected) {
      return false;
    }
    sent.emplace_back(std::string(method), params.Clone());
    return true;
  }

  const std::string* LastDecision() const {
    return sent.empty() ? nullptr : sent.back().second.FindString("decision");
  }
  const std::string* LastCallId() const {
    return sent.empty() ? nullptr : sent.back().second.FindString("callId");
  }
  const std::string* LastSource() const {
    return sent.empty() ? nullptr : sent.back().second.FindString("source");
  }
};

base::DictValue Signal(int n) {
  base::DictValue signal;
  signal.Set("signal_id", "s" + std::to_string(n));
  signal.Set("origin", "https://example.com");
  return signal;
}

class FakeCallObserver : public WhatsAppCallController::Observer {
 public:
  void OnWhatsAppOfferChanged() override { ++offer_changes; }
  void OnWhatsAppApply(RingApply decision, const CallTarget& target) override {
    applied.push_back(decision);
    targets.push_back(target);
  }

  int offer_changes = 0;
  std::vector<RingApply> applied;
  std::vector<CallTarget> targets;
};

RingMessage PageRing(std::string decision,
                     std::string caller = std::string(),
                     std::string surface = std::string(),
                     int occurrence = 1) {
  RingMessage message;
  message.decision = std::move(decision);
  message.url = "https://web.whatsapp.com/";
  message.title = "(161) WhatsApp";
  message.caller = std::move(caller);
  message.surface = std::move(surface);
  message.occurrence = occurrence;
  return message;
}

void ExpectPlan(const RingPlan& plan,
                std::optional<std::string> applied,
                std::optional<RingApply> apply,
                bool keep_polling) {
  EXPECT_EQ(applied, plan.applied);
  EXPECT_EQ(apply, plan.apply);
  EXPECT_EQ(keep_polling, plan.keep_polling);
}

// A controller on a fake link, with one observer.
struct CallFixture {
  CallFixture()
      : controller(
            base::BindRepeating(&FakeLink::Send, base::Unretained(&link))) {
    controller.AddObserver(&observer);
  }
  ~CallFixture() { controller.RemoveObserver(&observer); }

  std::string Token() const { return std::string(controller.token()); }

  FakeLink link;
  WhatsAppCallController controller;
  FakeCallObserver observer;
};

}  // namespace

TEST(MagicanSignalsTest, AmbientMetadataAvoidsDomSerialization) {
  const std::string_view script = AmbientScript();
  EXPECT_EQ(std::string_view::npos, script.find("outerHTML"));
  EXPECT_NE(std::string_view::npos,
            script.find("form,input,textarea,select,button,a,h1,h2,h3,h4,h5,h6,iframe"));
  EXPECT_NE(std::string_view::npos, script.find("const domEstimatedBytes = null"));
  EXPECT_NE(std::string_view::npos,
            script.find("summary.passwordInputCount > 0"));
  EXPECT_NE(std::string_view::npos, script.find("headings.length < 5"));
  EXPECT_NE(std::string_view::npos, script.find("if (!metadata) return"));
  EXPECT_NE(std::string_view::npos,
            script.find("sensitivity: hasPasswordField ? 'sensitive' : 'unknown'"));
}

// Vectors from magicutor/extension/whatsapp_call_ring.test.cjs:71-117.
TEST(MagicanSignalsTest, PlanRingApplyMatchesTheExtension) {
  ExpectPlan(PlanRingApply(std::nullopt, "approved"), "join", RingApply::kJoin,
             true);
  ExpectPlan(PlanRingApply("approved", "approved"), "join", std::nullopt,
             false);
  ExpectPlan(PlanRingApply("join", "approved"), "join", std::nullopt, false);
  ExpectPlan(PlanRingApply(std::nullopt, "listening"), "listen",
             RingApply::kListen, true);
  ExpectPlan(PlanRingApply("listen", "listening"), "listen", std::nullopt,
             false);
  ExpectPlan(PlanRingApply(std::nullopt, "leaving"), "leave", RingApply::kLeave,
             true);
  ExpectPlan(PlanRingApply("leave", "leaving"), "leave", std::nullopt, true);
  ExpectPlan(PlanRingApply(std::nullopt, "cancelled"), "cancel",
             RingApply::kCancel, false);
  ExpectPlan(PlanRingApply(std::nullopt, "ongoing"), std::nullopt,
             std::nullopt, true);
  ExpectPlan(PlanRingApply(std::nullopt, "ignored"), "ignored",
             RingApply::kIgnore, false);
  ExpectPlan(PlanRingApply("ignored", "incoming"), std::nullopt, std::nullopt,
             true);
  ExpectPlan(PlanRingApply("join", "idle"), std::nullopt, std::nullopt, false);
}

// whatsAppRingPayload (whatsapp_call_ring.test.cjs:4-69), plus the call's
// occurrence in its document.
TEST(MagicanSignalsTest, RingReportsKeepThePayloadRules) {
  base::DictValue report;
  report.Set("decision", "decline");
  report.Set("occurrence", 1);
  EXPECT_FALSE(RingMessageFromPage(report));
  report.Set("decision", 7);
  EXPECT_FALSE(RingMessageFromPage(report));

  // A report must name which of its document's calls it is about.
  report.Set("decision", "approved");
  report.Remove("occurrence");
  EXPECT_FALSE(RingMessageFromPage(report));
  report.Set("occurrence", 0);
  EXPECT_FALSE(RingMessageFromPage(report));
  report.Set("occurrence", 1.5);
  EXPECT_FALSE(RingMessageFromPage(report));
  report.Set("occurrence", "1");
  EXPECT_FALSE(RingMessageFromPage(report));
  report.Set("occurrence", 3);

  report.Set("url", "https://evil.example/");
  report.Set("title", "  x \n  y  ");
  report.Set("caller", std::string(200, 'a'));
  report.Set("surface", "ringing");
  std::optional<RingMessage> message = RingMessageFromPage(report);
  ASSERT_TRUE(message);
  EXPECT_EQ(3, message->occurrence);
  EXPECT_EQ("", message->url);
  EXPECT_EQ("x y", message->title);
  EXPECT_EQ(std::string(kRingTextLimit, 'a'), message->caller);
  EXPECT_EQ("", message->surface);

  base::DictValue params =
      RingEventParams(*message, "req-1", "call-1", RingSource::kPage);
  EXPECT_EQ("req-1", *params.FindString("requestId"));
  EXPECT_EQ("call-1", *params.FindString("callId"));
  EXPECT_EQ("page", *params.FindString("source"));
  EXPECT_EQ("approved", *params.FindString("decision"));
  EXPECT_EQ("https://web.whatsapp.com/", *params.FindString("url"));
  EXPECT_EQ("x y", *params.FindString("title"));
  EXPECT_FALSE(params.Find("surface"));
  EXPECT_FALSE(params.Find("profile"));
  // The occurrence stays in the browser.
  EXPECT_FALSE(params.Find("occurrence"));

  RingMessage incoming = PageRing("incoming");
  params = RingEventParams(incoming, "req-2", "call-1", RingSource::kChoice);
  EXPECT_EQ("choice", *params.FindString("source"));
  EXPECT_FALSE(params.Find("caller"));
  EXPECT_EQ("(161) WhatsApp", *params.FindString("title"));

  // Only an attendance decision carries surface, for Magician's prelude.
  const base::DictValue cancel =
      RingEventParams(PageRing("cancel", "Ada", "ongoing"), "r", "c",
                      RingSource::kChoice);
  EXPECT_FALSE(cancel.Find("surface"));
  const base::DictValue listen =
      RingEventParams(PageRing("listen", "Ada", "ongoing"), "r", "c",
                      RingSource::kPage);
  EXPECT_EQ("ongoing", *listen.FindString("surface"));
  const base::DictValue join =
      RingEventParams(PageRing("join", "Ada"), "r", "c", RingSource::kPage);
  EXPECT_EQ("Ada", *join.FindString("caller"));
}

TEST(MagicanSignalsTest, PrivacyFlipDiscardsOnlyRevokedSignals) {
  base::test::TaskEnvironment task_environment;
  FakeLink link;
  AmbientCollector collector(
      base::BindRepeating(&FakeLink::Send, base::Unretained(&link)));
  auto revocation = base::MakeRefCounted<AmbientCollector::Revocation>();
  collector.Enqueue(Signal(1), revocation);
  collector.Enqueue(Signal(2));
  revocation->data.Set();

  collector.DiscardRevoked();
  EXPECT_EQ(1u, collector.queue_size());
  collector.Flush();
  ASSERT_EQ(1u, link.sent.size());
  const auto* signals = link.sent[0].second.FindList("signals");
  ASSERT_TRUE(signals);
  ASSERT_EQ(1u, signals->size());
  EXPECT_EQ("s2", *(*signals)[0].GetDict().FindString("signal_id"));
}

TEST(MagicanSignalsTest, AmbientQueueDropsTheOldestPastTwoHundred) {
  base::test::TaskEnvironment task_environment;
  FakeLink link;
  AmbientCollector collector(
      base::BindRepeating(&FakeLink::Send, base::Unretained(&link)));
  for (int i = 0; i < 205; ++i) {
    collector.Enqueue(Signal(i));
  }
  EXPECT_EQ(AmbientCollector::kMaxQueue, collector.queue_size());

  collector.Flush();
  ASSERT_EQ(1u, link.sent.size());
  EXPECT_EQ(kAmbientSignalsBatchEvent, link.sent[0].first);
  const base::DictValue& params = link.sent[0].second;
  EXPECT_EQ(200, params.FindInt("client_queue_depth"));
  const base::ListValue* signals = params.FindList("signals");
  ASSERT_TRUE(signals);
  ASSERT_EQ(AmbientCollector::kBatchSize, signals->size());
  // The five oldest were dropped, so the batch starts at s5.
  EXPECT_EQ("s5", *(*signals)[0].GetDict().FindString("signal_id"));
  EXPECT_EQ(160u, collector.queue_size());
}

// chrome.storage.local's quota bounded the extension's queue: a write past
// it failed and lost the new signal, never the queued ones.
TEST(MagicanSignalsTest, AmbientQueueIsBoundedInBytes) {
  base::test::TaskEnvironment task_environment;
  FakeLink link;
  AmbientCollector collector(
      base::BindRepeating(&FakeLink::Send, base::Unretained(&link)));
  base::DictValue big = Signal(1);
  big.Set("title", std::string(AmbientCollector::kMaxQueueBytes / 2, 'x'));
  collector.Enqueue(big.Clone());
  EXPECT_EQ(1u, collector.queue_size());
  EXPECT_GT(collector.queued_bytes(), AmbientCollector::kMaxQueueBytes / 2);

  collector.Enqueue(std::move(big));
  EXPECT_EQ(1u, collector.queue_size());
  collector.Enqueue(Signal(2));
  EXPECT_EQ(2u, collector.queue_size());

  collector.Flush();
  EXPECT_EQ(0u, collector.queue_size());
  EXPECT_EQ(0u, collector.queued_bytes());
}

TEST(MagicanSignalsTest, AmbientBatchIsKeptWhenNothingTookIt) {
  base::test::TaskEnvironment task_environment;
  FakeLink link;
  link.connected = false;
  AmbientCollector collector(
      base::BindRepeating(&FakeLink::Send, base::Unretained(&link)));
  collector.Enqueue(Signal(1));
  collector.Flush();
  EXPECT_EQ(1u, collector.queue_size());
  EXPECT_TRUE(collector.ticking());

  link.connected = true;
  collector.Flush();
  EXPECT_EQ(0u, collector.queue_size());
  ASSERT_EQ(1u, link.sent.size());
  EXPECT_EQ(1, link.sent[0].second.FindInt("client_queue_depth"));
  EXPECT_FALSE(collector.ticking());
}

TEST(MagicanSignalsTest, AmbientQueueFlushesEveryThirtySeconds) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  FakeLink link;
  AmbientCollector collector(
      base::BindRepeating(&FakeLink::Send, base::Unretained(&link)));
  for (int i = 0; i < 50; ++i) {
    collector.Enqueue(Signal(i));
  }
  task_environment.FastForwardBy(base::Seconds(29));
  EXPECT_TRUE(link.sent.empty());
  task_environment.FastForwardBy(base::Seconds(1));
  ASSERT_EQ(1u, link.sent.size());
  EXPECT_EQ(10u, collector.queue_size());
  task_environment.FastForwardBy(AmbientCollector::kFlushPeriod);
  ASSERT_EQ(2u, link.sent.size());
  EXPECT_EQ(10, link.sent[1].second.FindInt("client_queue_depth"));
  EXPECT_EQ(0u, collector.queue_size());
  EXPECT_FALSE(collector.ticking());
}

TEST(MagicanSignalsTest, InfoBarLayoutFollowsTheBanner) {
  InfoBarLayout incoming = InfoBarLayoutFor(OfferKind::kIncoming);
  EXPECT_EQ(RingChoice::kJoin, incoming.ok);
  EXPECT_EQ(RingChoice::kListen, incoming.extra);
  EXPECT_EQ(RingChoice::kCancel, incoming.cancel);
  EXPECT_EQ(RingChoice::kIgnore, incoming.link);
  InfoBarLayout ongoing = InfoBarLayoutFor(OfferKind::kOngoing);
  EXPECT_EQ(RingChoice::kListen, ongoing.ok);
  EXPECT_FALSE(ongoing.extra);
  EXPECT_EQ(RingChoice::kCancel, ongoing.cancel);
  EXPECT_EQ(RingChoice::kIgnore, ongoing.link);
}

TEST(MagicanSignalsTest, IncomingRingOffersAndReports) {
  CallFixture f;
  EXPECT_TRUE(f.controller.token().empty());
  EXPECT_FALSE(f.controller.target());

  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));
  ASSERT_TRUE(f.controller.offer());
  EXPECT_EQ(OfferKind::kIncoming, f.controller.offer()->kind);
  EXPECT_EQ("Ada", f.controller.offer()->caller);
  EXPECT_TRUE(f.controller.ShouldShowOffer());
  EXPECT_TRUE(f.controller.watching());
  EXPECT_TRUE(f.controller.polling());
  EXPECT_EQ(1, f.observer.offer_changes);
  // The first report of the call mints its token; the offer and the event
  // carry it.
  const std::string token = f.Token();
  EXPECT_FALSE(token.empty());
  EXPECT_EQ(token, f.controller.offer()->token);
  ASSERT_TRUE(f.controller.target());
  EXPECT_EQ(kDoc, f.controller.target()->document);
  EXPECT_EQ(1, f.controller.target()->occurrence);
  ASSERT_EQ(1u, f.link.sent.size());
  EXPECT_EQ(kWhatsAppRingEvent, f.link.sent[0].first);
  EXPECT_EQ("incoming", *f.link.sent[0].second.FindString("decision"));
  EXPECT_TRUE(f.link.sent[0].second.FindString("requestId"));
  EXPECT_EQ(token, *f.link.LastCallId());
  // The page's own watcher speaks for the page.
  EXPECT_EQ("page", *f.link.LastSource());

  // The offer shows even when the report cannot go out (background.js:1468).
  // The call answered in WhatsApp is the same call: same token.
  f.link.connected = false;
  f.controller.OnPageRing(kDoc, PageRing("ongoing", "Bo"));
  EXPECT_EQ(OfferKind::kOngoing, f.controller.offer()->kind);
  EXPECT_TRUE(f.controller.ShouldShowOffer());
  EXPECT_EQ(token, f.Token());
}

// C1 decision on swap-opus-X1-signals-r1 I-1: Join and Listen go to
// Magician; the WhatsApp tab answers only on Magician's approval for the
// same call.
TEST(MagicanSignalsTest, JoinChoiceReportsAndWaitsForMagician) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  CallFixture f;
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));
  f.link.sent.clear();

  f.controller.OnChoice(RingChoice::kJoin, *f.controller.offer());
  ASSERT_EQ(1u, f.link.sent.size());
  const base::DictValue& params = f.link.sent[0].second;
  EXPECT_EQ("join", *params.FindString("decision"));
  EXPECT_EQ("Ada", *params.FindString("caller"));
  EXPECT_EQ(f.Token(), *params.FindString("callId"));
  // An infobar choice is the user's, not the page's: Magician opens its
  // voice gate only on the page's own join after Accept is clicked.
  EXPECT_EQ("choice", *params.FindString("source"));
  EXPECT_FALSE(params.Find("surface"));
  // Hidden while Magician decides; nothing applied, nothing latched.
  EXPECT_FALSE(f.controller.ShouldShowOffer());
  EXPECT_TRUE(f.controller.awaiting());
  EXPECT_TRUE(f.controller.polling());
  EXPECT_FALSE(f.controller.applied());
  EXPECT_TRUE(f.observer.applied.empty());
}

TEST(MagicanSignalsTest, NoAcceptWithoutApproval) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  CallFixture f;
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));

  // Join goes to Magician and nothing answers the call until Magician says
  // it took it: not the ring still incoming, a failed start, Magician still
  // starting, a refusal, or the deadline.
  f.controller.OnChoice(RingChoice::kJoin, *f.controller.offer());
  EXPECT_TRUE(f.observer.applied.empty());
  f.controller.OnRingPushed("incoming", f.Token());
  f.controller.OnRingPushed("failed", f.Token());
  f.controller.OnRingPushed("starting", f.Token());
  EXPECT_TRUE(f.observer.applied.empty());
  EXPECT_TRUE(f.controller.awaiting());
  task_environment.FastForwardBy(kWhatsAppApprovalTimeout);
  EXPECT_TRUE(f.controller.refused());
  EXPECT_TRUE(f.observer.applied.empty());
  EXPECT_FALSE(f.controller.applied());
}

TEST(MagicanSignalsTest, AcceptAfterMatchingApproval) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  CallFixture f;
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));
  f.controller.OnChoice(RingChoice::kJoin, *f.controller.offer());

  task_environment.FastForwardBy(kWhatsAppApprovalTimeout - base::Seconds(1));
  f.controller.OnRingPushed("approved", f.Token());
  ASSERT_EQ(1u, f.observer.applied.size());
  EXPECT_EQ(RingApply::kJoin, f.observer.applied[0]);
  // Addressed to the document and call that rang, nowhere else.
  EXPECT_EQ(kDoc, f.observer.targets[0].document);
  EXPECT_EQ(1, f.observer.targets[0].occurrence);
  EXPECT_EQ("join", f.controller.applied());
  EXPECT_FALSE(f.controller.awaiting());
  // Once, and the timer is gone: no refusal later.
  f.controller.OnRingPushed("approved", f.Token());
  task_environment.FastForwardBy(kWhatsAppApprovalTimeout);
  EXPECT_EQ(1u, f.observer.applied.size());
  EXPECT_FALSE(f.controller.refused());
  EXPECT_FALSE(f.controller.ShouldShowOffer());
  // Observe's Leave: the page hangs up.
  f.controller.OnRingPushed("leaving", f.Token());
  ASSERT_EQ(2u, f.observer.applied.size());
  EXPECT_EQ(RingApply::kLeave, f.observer.applied[1]);

  // Listen on the document's next call (an ongoing one) waits for
  // `listening`, carrying surface for Magician's prelude.
  f.controller.OnPageRing(kDoc, PageRing("ended"));
  f.controller.OnPageRing(kDoc, PageRing("ongoing", "Bo", "ongoing", 2));
  f.link.sent.clear();
  f.controller.OnChoice(RingChoice::kListen, *f.controller.offer());
  ASSERT_EQ(1u, f.link.sent.size());
  EXPECT_EQ("ongoing", *f.link.sent[0].second.FindString("surface"));
  f.controller.OnRingPushed("starting", f.Token());
  EXPECT_EQ(2u, f.observer.applied.size());
  f.controller.OnRingPushed("listening", f.Token());
  ASSERT_EQ(3u, f.observer.applied.size());
  EXPECT_EQ(RingApply::kListen, f.observer.applied[2]);
  EXPECT_EQ(2, f.observer.targets[2].occurrence);
}

TEST(MagicanSignalsTest, ApprovalForAnotherCallIsIgnored) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  CallFixture f;
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));
  const std::string old_call = f.Token();
  f.controller.OnPageRing(kDoc, PageRing("ended"));
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Bo", "", 2));
  ASSERT_NE(old_call, f.Token());
  f.controller.OnChoice(RingChoice::kJoin, *f.controller.offer());

  f.controller.OnRingPushed("approved", old_call);
  f.controller.OnRingPushed("approved", "");
  f.controller.OnRingPushed(kRingPhaseRefused, old_call);
  EXPECT_TRUE(f.observer.applied.empty());
  EXPECT_TRUE(f.controller.awaiting());
  EXPECT_FALSE(f.controller.refused());

  // Still unanswered at the deadline: refused, the call left ringing.
  task_environment.FastForwardBy(kWhatsAppApprovalTimeout);
  EXPECT_TRUE(f.controller.refused());
  EXPECT_TRUE(f.observer.applied.empty());
}

TEST(MagicanSignalsTest, TimeoutShowsTheRefusal) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  CallFixture f;
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));
  f.controller.OnChoice(RingChoice::kJoin, *f.controller.offer());
  const int changes = f.observer.offer_changes;

  task_environment.FastForwardBy(kWhatsAppApprovalTimeout - base::Seconds(1));
  EXPECT_TRUE(f.controller.awaiting());
  EXPECT_FALSE(f.controller.ShouldShowOffer());
  task_environment.FastForwardBy(base::Seconds(1));
  EXPECT_FALSE(f.controller.awaiting());
  EXPECT_TRUE(f.controller.refused());
  // The offer is back on every tab, with the refusal and the same choices.
  EXPECT_TRUE(f.controller.ShouldShowOffer());
  EXPECT_EQ(changes + 1, f.observer.offer_changes);
  EXPECT_TRUE(f.observer.applied.empty());

  // Choosing again (say, after signing in) waits again; this time
  // Magician takes it.
  f.controller.OnChoice(RingChoice::kListen, *f.controller.offer());
  EXPECT_FALSE(f.controller.refused());
  EXPECT_FALSE(f.controller.ShouldShowOffer());
  f.controller.OnRingPushed("listening", f.Token());
  ASSERT_EQ(1u, f.observer.applied.size());
  EXPECT_EQ(RingApply::kListen, f.observer.applied[0]);
}

TEST(MagicanSignalsTest, RefusalPushShowsTheRefusal) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  CallFixture f;
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));

  // A refusal with nothing waiting changes nothing.
  f.controller.OnRingPushed(kRingPhaseRefused, f.Token());
  EXPECT_FALSE(f.controller.refused());

  f.controller.OnChoice(RingChoice::kJoin, *f.controller.offer());
  f.controller.OnRingPushed(kRingPhaseRefused, f.Token());
  EXPECT_FALSE(f.controller.awaiting());
  EXPECT_TRUE(f.controller.refused());
  EXPECT_TRUE(f.controller.ShouldShowOffer());
  EXPECT_TRUE(f.observer.applied.empty());
  // The timer went with the wait.
  const int changes = f.observer.offer_changes;
  task_environment.FastForwardBy(kWhatsAppApprovalTimeout);
  EXPECT_EQ(changes, f.observer.offer_changes);

  // Cancel stays local and immediate, and ends the refusal.
  f.controller.OnChoice(RingChoice::kCancel, *f.controller.offer());
  EXPECT_FALSE(f.controller.refused());
  EXPECT_FALSE(f.controller.offer());
  ASSERT_EQ(1u, f.observer.applied.size());
  EXPECT_EQ(RingApply::kCancel, f.observer.applied[0]);
}

TEST(MagicanSignalsTest, ChoiceWithoutAConnectionIsRefused) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  CallFixture f;
  f.controller.OnPageRing(kDoc, PageRing("ongoing", "Ada", "ongoing"));
  f.link.connected = false;

  // As a failed post: not noted. No approval can come, so the refusal
  // shows at once and the tab is told nothing.
  f.controller.OnChoice(RingChoice::kListen, *f.controller.offer());
  EXPECT_TRUE(f.controller.ShouldShowOffer());
  EXPECT_TRUE(f.controller.refused());
  EXPECT_FALSE(f.controller.awaiting());
  EXPECT_FALSE(f.controller.applied());
  EXPECT_TRUE(f.observer.applied.empty());

  // Cancel with no connection still hangs up, as before.
  f.controller.OnChoice(RingChoice::kCancel, *f.controller.offer());
  ASSERT_EQ(1u, f.observer.applied.size());
  EXPECT_EQ(RingApply::kCancel, f.observer.applied[0]);
}

// Ignore stays local: it hides the offer and drops a Join still waiting,
// whose deadline then brings nothing back.
TEST(MagicanSignalsTest, IgnoreWhileWaitingDropsTheWait) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  CallFixture f;
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));
  f.controller.OnChoice(RingChoice::kJoin, *f.controller.offer());

  // An ignore from another document, or about another call, is not this
  // call's.
  f.controller.OnPageIgnore(kOtherDoc, 1);
  f.controller.OnPageIgnore(kDoc, 2);
  EXPECT_TRUE(f.controller.awaiting());

  f.controller.OnPageIgnore(kDoc, 1);
  EXPECT_FALSE(f.controller.awaiting());
  task_environment.FastForwardBy(kWhatsAppApprovalTimeout);
  EXPECT_FALSE(f.controller.refused());
  EXPECT_FALSE(f.controller.ShouldShowOffer());
  ASSERT_EQ(1u, f.observer.applied.size());
  EXPECT_EQ(RingApply::kIgnore, f.observer.applied[0]);
}

TEST(MagicanSignalsTest, IgnoreHidesAndAppliesWithoutReporting) {
  CallFixture f;
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));
  f.link.sent.clear();

  f.controller.OnChoice(RingChoice::kIgnore, *f.controller.offer());
  EXPECT_TRUE(f.link.sent.empty());
  EXPECT_TRUE(f.controller.dismissed());
  EXPECT_FALSE(f.controller.ShouldShowOffer());
  ASSERT_EQ(1u, f.observer.applied.size());
  EXPECT_EQ(RingApply::kIgnore, f.observer.applied[0]);

  // The same ring again stays dismissed; a new kind offers again.
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));
  EXPECT_FALSE(f.controller.ShouldShowOffer());
  f.controller.OnPageRing(kDoc, PageRing("ongoing", "Ada"));
  EXPECT_TRUE(f.controller.ShouldShowOffer());
}

TEST(MagicanSignalsTest, PushesApplyOnlyWhilePolling) {
  CallFixture f;
  // No call yet: a push is not applied (no poll was running, no token).
  f.controller.OnRingPushed("approved", "");
  EXPECT_TRUE(f.observer.applied.empty());

  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));
  const std::string token = f.Token();
  f.controller.OnChoice(RingChoice::kCancel, *f.controller.offer());
  EXPECT_FALSE(f.controller.offer());
  EXPECT_FALSE(f.controller.watching());
  ASSERT_EQ(1u, f.observer.applied.size());
  // Cancel keeps the call until the page says it is gone.
  EXPECT_EQ(token, f.Token());
  // Magician confirms the cancel: already applied, and the poll stops.
  f.controller.OnRingPushed("cancelled", token);
  EXPECT_EQ(1u, f.observer.applied.size());
  EXPECT_FALSE(f.controller.polling());
  f.controller.OnRingPushed("approved", token);
  EXPECT_EQ(1u, f.observer.applied.size());
}

TEST(MagicanSignalsTest, DormancyStartsFromEmptyState) {
  CallFixture f;
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));
  ASSERT_TRUE(f.controller.ShouldShowOffer());

  f.controller.SetDormant(true);
  EXPECT_FALSE(f.controller.offer());
  EXPECT_FALSE(f.controller.ShouldShowOffer());
  EXPECT_TRUE(f.controller.token().empty());
  f.link.sent.clear();
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));
  EXPECT_TRUE(f.link.sent.empty());
  EXPECT_FALSE(f.controller.offer());

  f.controller.SetDormant(false);
  EXPECT_FALSE(f.controller.polling());
  // The page's watcher restarts and reports what it sees as a new call.
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada", "", 2));
  EXPECT_TRUE(f.controller.ShouldShowOffer());
  EXPECT_FALSE(f.controller.token().empty());
}

// swap-codex-P1signals-r2 #1: a decision goes only to the document and call
// that rang. A replacement document (reload, another tab) gets a new token,
// and nothing bound to the old one reaches it.
TEST(MagicanSignalsTest, DecisionsGoOnlyToTheCallsOwnDocument) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  CallFixture f;
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));
  const Offer offer_a = *f.controller.offer();
  const std::string token_a = f.Token();

  // A ends with its document (a reload) before any terminal report; B rings
  // first in a new document, as its occurrence 1.
  f.controller.OnDocumentGone(kDoc);
  f.controller.OnPageRing(kOtherDoc, PageRing("incoming", "Bo"));
  const std::string token_b = f.Token();
  ASSERT_NE(token_a, token_b);
  EXPECT_EQ(kOtherDoc, f.controller.target()->document);
  f.link.sent.clear();

  // A's Join (a click queued on A's infobar) and Magician's approval for A
  // do nothing to B.
  f.controller.OnChoice(RingChoice::kJoin, offer_a);
  EXPECT_TRUE(f.link.sent.empty());
  EXPECT_FALSE(f.controller.awaiting());
  f.controller.OnRingPushed("approved", token_a);
  EXPECT_TRUE(f.observer.applied.empty());

  // A report from the old document, or about another of the new
  // document's calls, is not B's.
  f.controller.OnPageRing(kDoc, PageRing("join"));
  f.controller.OnPageRing(kOtherDoc, PageRing("ended", "", "", 2));
  EXPECT_TRUE(f.link.sent.empty());
  EXPECT_EQ(token_b, f.Token());

  // B's own Join and approval reach only B's document.
  f.controller.OnChoice(RingChoice::kJoin, *f.controller.offer());
  f.controller.OnRingPushed("approved", token_b);
  ASSERT_EQ(1u, f.observer.targets.size());
  EXPECT_EQ(kOtherDoc, f.observer.targets[0].document);
  EXPECT_EQ(1, f.observer.targets[0].occurrence);
}

// r2 #1 in the document's host: a decision kept for a page that is not
// ready yet goes only to the call it was made for, and not after 60 s.
TEST(MagicanSignalsTest, KeptDecisionGoesOnlyToItsCall) {
  const base::TimeTicks t0 = base::TimeTicks() + base::Seconds(100);
  PageDuties duties(/*ambient=*/true, /*whatsapp=*/true);
  EXPECT_FALSE(duties.Apply(RingApply::kListen, /*occurrence=*/1, t0));
  // A later decision for the same call replaces the kept one.
  EXPECT_FALSE(duties.Apply(RingApply::kJoin, 1, t0 + base::Seconds(1)));
  EXPECT_EQ(RingApply::kJoin,
            duties.OnWhatsAppReady(1, t0 + base::Seconds(20)));
  // Delivered once; from now on decisions go out at once.
  EXPECT_FALSE(duties.OnWhatsAppReady(1, t0 + base::Seconds(21)));
  EXPECT_EQ(RingApply::kLeave,
            duties.Apply(RingApply::kLeave, 1, t0 + base::Seconds(22)));

  // The page's live call is another one by the time it is ready.
  PageDuties replaced(/*ambient=*/true, /*whatsapp=*/true);
  EXPECT_FALSE(replaced.Apply(RingApply::kJoin, 1, t0));
  EXPECT_FALSE(replaced.OnWhatsAppReady(2, t0 + base::Seconds(1)));

  // Older than one ring.
  PageDuties stale(/*ambient=*/true, /*whatsapp=*/true);
  EXPECT_FALSE(stale.Apply(RingApply::kJoin, 1, t0));
  EXPECT_FALSE(stale.OnWhatsAppReady(1, t0 + kWhatsAppKeptDecisionLifetime));
  PageDuties fresh(/*ambient=*/true, /*whatsapp=*/true);
  EXPECT_FALSE(fresh.Apply(RingApply::kJoin, 1, t0));
  EXPECT_EQ(RingApply::kJoin,
            fresh.OnWhatsAppReady(
                1, t0 + kWhatsAppKeptDecisionLifetime - base::Seconds(1)));

  // An extension taking the WhatsApp duty over drops the kept decision.
  PageDuties stood_down(/*ambient=*/true, /*whatsapp=*/true);
  EXPECT_FALSE(stood_down.Apply(RingApply::kJoin, 1, t0));
  stood_down.SetDormancy(/*ambient_dormant=*/false, /*whatsapp_dormant=*/true);
  stood_down.SetDormancy(false, false);
  EXPECT_FALSE(stood_down.OnWhatsAppReady(1, t0));

  // A page without the WhatsApp duty never keeps or sends one.
  PageDuties ambient_page(/*ambient=*/true, /*whatsapp=*/false);
  EXPECT_FALSE(ambient_page.Apply(RingApply::kJoin, 1, t0));
  EXPECT_FALSE(ambient_page.OnWhatsAppReady(1, t0));
}

// r2 #2: an infobar click posted while its call ended and another rang in
// the same document acts on neither.
TEST(MagicanSignalsTest, QueuedChoiceForAnEndedCallIsDropped) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  CallFixture f;
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));
  const Offer offer_a = *f.controller.offer();
  f.controller.OnPageRing(kDoc, PageRing("cleared"));
  EXPECT_TRUE(f.controller.token().empty());
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada", "", 2));
  f.link.sent.clear();

  // Same document, same caller, even the same kind: still another call.
  f.controller.OnChoice(RingChoice::kJoin, offer_a);
  f.controller.OnChoice(RingChoice::kCancel, offer_a);
  f.controller.OnChoice(RingChoice::kIgnore, offer_a);
  EXPECT_TRUE(f.link.sent.empty());
  EXPECT_TRUE(f.observer.applied.empty());
  EXPECT_FALSE(f.controller.awaiting());
  EXPECT_TRUE(f.controller.ShouldShowOffer());
  // The offer on screen now is the new call's.
  EXPECT_NE(offer_a.token, f.controller.offer()->token);
}

// r2 #3: Magician's push about a call the browser has since replaced, in
// this document or another, never answers the new one.
TEST(MagicanSignalsTest, LatePushForAReplacedCallIsDropped) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  CallFixture f;
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));
  const std::string token_a = f.Token();
  f.controller.OnChoice(RingChoice::kJoin, *f.controller.offer());

  // A clears and B rings before the socket update about A is read.
  f.controller.OnPageRing(kDoc, PageRing("cleared"));
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Bo", "", 2));
  EXPECT_FALSE(f.controller.awaiting());
  f.controller.OnRingPushed("approved", token_a);
  f.controller.OnRingPushed("leaving", token_a);
  f.controller.OnRingPushed("cancelled", token_a);
  EXPECT_TRUE(f.observer.applied.empty());
  EXPECT_FALSE(f.controller.applied());

  // B in another document after A's went away: same.
  f.controller.OnDocumentGone(kDoc);
  f.controller.OnPageRing(kOtherDoc, PageRing("incoming", "Cy"));
  f.controller.OnRingPushed("approved", token_a);
  EXPECT_TRUE(f.observer.applied.empty());
}

// r2 #6: when the call's document goes away (tab closed or crashed,
// discarded, reloaded or navigated), the call's token dies, the offer goes
// from every tab, a waiting choice is dropped, and Magician hears the call
// is over for it.
TEST(MagicanSignalsTest, DocumentGoneEndsItsCall) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  CallFixture f;
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));
  const std::string ringing = f.Token();
  f.controller.OnChoice(RingChoice::kJoin, *f.controller.offer());

  // Another document going away is nothing to this call.
  f.controller.OnDocumentGone(kOtherDoc);
  EXPECT_EQ(ringing, f.Token());
  EXPECT_TRUE(f.controller.awaiting());

  f.link.sent.clear();
  const int changes = f.observer.offer_changes;
  f.controller.OnDocumentGone(kDoc);
  EXPECT_TRUE(f.controller.token().empty());
  EXPECT_FALSE(f.controller.offer());
  EXPECT_FALSE(f.controller.ShouldShowOffer());
  EXPECT_FALSE(f.controller.awaiting());
  EXPECT_FALSE(f.controller.polling());
  EXPECT_EQ(changes + 1, f.observer.offer_changes);
  // Still ringing when it went: cleared, about that call.
  ASSERT_EQ(1u, f.link.sent.size());
  EXPECT_EQ("cleared", *f.link.LastDecision());
  EXPECT_EQ(ringing, *f.link.LastCallId());
  EXPECT_EQ("page", *f.link.LastSource());
  // The wait's deadline brings nothing back.
  task_environment.FastForwardBy(kWhatsAppApprovalTimeout);
  EXPECT_FALSE(f.controller.refused());
  EXPECT_FALSE(f.controller.ShouldShowOffer());
  f.controller.OnRingPushed("approved", ringing);
  EXPECT_TRUE(f.observer.applied.empty());

  // A call that was answered is reported ended.
  f.controller.OnPageRing(kOtherDoc, PageRing("incoming", "Bo"));
  f.controller.OnChoice(RingChoice::kJoin, *f.controller.offer());
  f.controller.OnRingPushed("approved", f.Token());
  const std::string answered = f.Token();
  f.controller.OnDocumentGone(kOtherDoc);
  EXPECT_EQ("ended", *f.link.LastDecision());
  EXPECT_EQ(answered, *f.link.LastCallId());
  // Once: the document is gone and holds no call.
  const size_t sent = f.link.sent.size();
  f.controller.OnDocumentGone(kOtherDoc);
  EXPECT_EQ(sent, f.link.sent.size());
}

// r2 #7, the browser's half: after the other side hangs up a joined call,
// the page reports it ended and the next ring in the same document is a new
// call with a new token and an offer. (The page script's half, which
// retires the reducer on the hang-up, is JavaScript with no C++ harness;
// whatsapp_script.cc documents it.)
TEST(MagicanSignalsTest, HangUpThenNextCallInTheSameDocument) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  CallFixture f;
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));
  f.controller.OnChoice(RingChoice::kJoin, *f.controller.offer());
  f.controller.OnRingPushed("approved", f.Token());
  f.controller.OnPageRing(kDoc, PageRing("join", "Ada"));
  const std::string first = f.Token();
  EXPECT_EQ("join", f.controller.applied());

  f.link.sent.clear();
  f.controller.OnPageRing(kDoc, PageRing("ended", "Ada"));
  EXPECT_EQ("ended", *f.link.LastDecision());
  EXPECT_EQ(first, *f.link.LastCallId());
  EXPECT_TRUE(f.controller.token().empty());

  f.controller.OnPageRing(kDoc, PageRing("incoming", "Bo", "", 2));
  EXPECT_NE(first, f.Token());
  EXPECT_TRUE(f.controller.ShouldShowOffer());
  EXPECT_FALSE(f.controller.applied());
  EXPECT_EQ("Bo", f.controller.offer()->caller);
}

// The token follows the call, not each report about it.
TEST(MagicanSignalsTest, TokenChangesOnlyWithTheCall) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  CallFixture f;
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));
  const std::string ringing = f.Token();
  // The same call: a repeated ring, the answer turning it ongoing, a join
  // and an ignore keep it.
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));
  f.controller.OnPageRing(kDoc, PageRing("ongoing", "Ada"));
  f.controller.OnChoice(RingChoice::kJoin, *f.controller.offer());
  f.controller.OnChoice(RingChoice::kIgnore, *f.controller.offer());
  EXPECT_EQ(ringing, f.Token());

  // Cancel drops the offer, but the call is up until the page says it is
  // gone; its later reports still count.
  f.controller.OnPageRing(kDoc, PageRing("ended"));
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Bo", "", 2));
  const std::string next = f.Token();
  EXPECT_NE(ringing, next);
  f.controller.OnChoice(RingChoice::kCancel, *f.controller.offer());
  EXPECT_FALSE(f.controller.offer());
  EXPECT_EQ(next, f.Token());
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Bo", "", 2));
  EXPECT_EQ(next, f.Token());

  // A ring for the same call in another document is a new call there.
  f.controller.OnPageRing(kOtherDoc, PageRing("incoming", "Bo", "", 2));
  EXPECT_NE(next, f.Token());
  EXPECT_EQ(kOtherDoc, f.controller.target()->document);

  // Tokens are fresh v4 UUIDs.
  EXPECT_EQ(36u, f.Token().size());
}

// r2 #4: duties and checks come from the committed origin, which a CSP
// sandbox makes opaque while the URL still looks like the real one.
TEST(MagicanSignalsTest, DutiesComeFromTheCommittedOrigin) {
  const url::Origin whatsapp =
      url::Origin::Create(GURL("https://web.whatsapp.com/"));
  const url::Origin site = url::Origin::Create(GURL("https://example.com/a"));

  DocumentDuties duties = DutiesForOrigin(whatsapp);
  EXPECT_TRUE(duties.ambient);
  EXPECT_TRUE(duties.whatsapp);
  duties = DutiesForOrigin(site);
  EXPECT_TRUE(duties.ambient);
  EXPECT_FALSE(duties.whatsapp);
  duties = DutiesForOrigin(url::Origin::Create(GURL("http://example.com/")));
  EXPECT_TRUE(duties.ambient);
  duties = DutiesForOrigin(
      url::Origin::Create(GURL("http://web.whatsapp.com/")));
  EXPECT_FALSE(duties.whatsapp);
  duties = DutiesForOrigin(url::Origin::Create(GURL("file:///tmp/x.html")));
  EXPECT_FALSE(duties.ambient);
  EXPECT_FALSE(duties.whatsapp);

  // Sandboxed documents: opaque origins derived from the real ones.
  const url::Origin sandboxed_whatsapp = whatsapp.DeriveNewOpaqueOrigin();
  const url::Origin sandboxed_site = site.DeriveNewOpaqueOrigin();
  duties = DutiesForOrigin(sandboxed_whatsapp);
  EXPECT_FALSE(duties.ambient);
  EXPECT_FALSE(duties.whatsapp);
  EXPECT_FALSE(IsWhatsAppOrigin(sandboxed_whatsapp));
  EXPECT_TRUE(IsWhatsAppOrigin(whatsapp));

  // The script names new URL(location.href).origin, which a sandbox does
  // not change: it never matches an opaque committed origin.
  EXPECT_TRUE(AmbientOriginMatches(site, "https://example.com"));
  EXPECT_FALSE(AmbientOriginMatches(site, "https://other.example"));
  EXPECT_FALSE(AmbientOriginMatches(sandboxed_site, "https://example.com"));
  EXPECT_FALSE(AmbientOriginMatches(sandboxed_site, "null"));
  EXPECT_FALSE(AmbientOriginMatches(url::Origin(), "null"));
}

// A WhatsApp Web page serves both duties. Enabling an extension that
// declares only ambient_browsing.js stops ambient capture there and keeps
// the call watch (swap-codex-P1signals-r1, Important 1).
TEST(MagicanSignalsTest, AmbientOnlyExtensionKeepsTheWhatsAppDuty) {
  PageDuties duties(/*ambient=*/true, /*whatsapp=*/true);
  EXPECT_FALSE(
      duties.SetDormancy(/*ambient_dormant=*/true, /*whatsapp_dormant=*/false));
  EXPECT_FALSE(duties.ambient());
  EXPECT_TRUE(duties.whatsapp());
  EXPECT_TRUE(duties.any_installed());

  // Both taken over: nothing served, but the scripts are still installed.
  duties.SetDormancy(true, true);
  EXPECT_FALSE(duties.ambient());
  EXPECT_FALSE(duties.whatsapp());
  EXPECT_TRUE(duties.any_installed());
}

// r2 #8: an extension letting go gives an installed duty back on the same
// document, without a reload. The WhatsApp watcher comes back with a
// restart. A duty never installed in this document never starts (no late
// injection).
TEST(MagicanSignalsTest, DutyAnExtensionGivesBackResumes) {
  PageDuties duties(/*ambient=*/true, /*whatsapp=*/true);
  EXPECT_FALSE(duties.SetDormancy(false, /*whatsapp_dormant=*/true));
  EXPECT_FALSE(duties.whatsapp());
  EXPECT_TRUE(duties.ambient());
  // The extension is disabled: the watcher resumes, and is restarted once.
  EXPECT_TRUE(duties.SetDormancy(false, false));
  EXPECT_TRUE(duties.whatsapp());
  EXPECT_FALSE(duties.SetDormancy(false, false));

  // Ambient comes back the same way; it needs no restart.
  EXPECT_FALSE(duties.SetDormancy(true, false));
  EXPECT_FALSE(duties.ambient());
  EXPECT_FALSE(duties.SetDormancy(false, false));
  EXPECT_TRUE(duties.ambient());

  // Readiness the script announced while an extension had the watch still
  // counts once the watch comes back: the restarted script does not
  // announce it again, and decisions must go out (self-P1signals-r7).
  const base::TimeTicks t0 = base::TimeTicks() + base::Seconds(100);
  PageDuties ready_while_dormant(/*ambient=*/false, /*whatsapp=*/true);
  ready_while_dormant.SetDormancy(false, true);
  EXPECT_FALSE(ready_while_dormant.OnWhatsAppReady(1, t0));
  EXPECT_FALSE(ready_while_dormant.Apply(RingApply::kJoin, 1, t0));
  EXPECT_TRUE(ready_while_dormant.SetDormancy(false, false));
  EXPECT_EQ(RingApply::kJoin,
            ready_while_dormant.Apply(RingApply::kJoin, 2, t0));

  // An ambient-only page never gains the call watch.
  PageDuties ambient_page(/*ambient=*/true, /*whatsapp=*/false);
  EXPECT_FALSE(ambient_page.SetDormancy(false, true));
  EXPECT_FALSE(ambient_page.SetDormancy(false, false));
  EXPECT_FALSE(ambient_page.whatsapp());
  EXPECT_TRUE(ambient_page.ambient());
}

// swap-opus-X1-signals-r2 I-2 (C1): an approval made in Magician's Observe
// panel reaches the browser as `approved`/`listening` for the live call's
// token with no infobar choice. It answers that call, in its own document
// only, and hides the offer.
TEST(MagicanSignalsTest, ObserveApprovalAnswersWithoutAChoice) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  CallFixture f;
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));
  ASSERT_FALSE(f.controller.awaiting());

  // Not without the token, and not for another call.
  f.controller.OnRingPushed("approved", "");
  f.controller.OnRingPushed("approved", "not-a-call");
  EXPECT_TRUE(f.observer.applied.empty());

  f.controller.OnRingPushed("approved", f.Token());
  ASSERT_EQ(1u, f.observer.applied.size());
  EXPECT_EQ(RingApply::kJoin, f.observer.applied[0]);
  EXPECT_EQ(kDoc, f.observer.targets[0].document);
  EXPECT_EQ(1, f.observer.targets[0].occurrence);
  EXPECT_EQ("join", f.controller.applied());
  EXPECT_FALSE(f.controller.ShouldShowOffer());
  // Repeats of the same view answer nothing more.
  f.controller.OnRingPushed("approved", f.Token());
  EXPECT_EQ(1u, f.observer.applied.size());

  // Listen from Observe on the document's next call.
  f.controller.OnPageRing(kDoc, PageRing("ended"));
  f.controller.OnPageRing(kDoc, PageRing("ongoing", "Bo", "ongoing", 2));
  f.controller.OnRingPushed("listening", f.Token());
  ASSERT_EQ(2u, f.observer.applied.size());
  EXPECT_EQ(RingApply::kListen, f.observer.applied[1]);
  EXPECT_EQ(2, f.observer.targets[1].occurrence);
}

// swap-opus-X1-signals-r2 I-2 (C1): where Magician can take a call only from
// Observe, it refuses the infobar's Join or Listen with reason
// "use_observe". The infobar then says so and its OK button opens Observe;
// an Observe approval afterwards answers the call. Other refusals keep the
// plain refusal and the usual choices.
TEST(MagicanSignalsTest, UseObserveRefusalOffersObserve) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  CallFixture f;
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Ada"));
  f.controller.OnChoice(RingChoice::kJoin, *f.controller.offer());
  f.controller.OnRingPushed(kRingPhaseRefused, f.Token(),
                            kRefusalReasonUseObserve);
  EXPECT_EQ(Refusal::kUseObserve, f.controller.refusal());
  EXPECT_TRUE(f.controller.ShouldShowOffer());
  EXPECT_TRUE(f.observer.applied.empty());

  const InfoBarLayout observe =
      InfoBarLayoutFor(OfferKind::kIncoming, Refusal::kUseObserve);
  EXPECT_TRUE(observe.ok_opens_observe);
  EXPECT_FALSE(observe.extra);
  EXPECT_EQ(RingChoice::kCancel, observe.cancel);
  EXPECT_EQ(RingChoice::kIgnore, observe.link);
  EXPECT_EQ(std::string_view("magican://observe"), kMagicanObserveUrl);

  // The user answers in Observe.
  f.controller.OnRingPushed("approved", f.Token());
  EXPECT_EQ(Refusal::kNone, f.controller.refusal());
  ASSERT_EQ(1u, f.observer.applied.size());
  EXPECT_EQ(RingApply::kJoin, f.observer.applied[0]);
  EXPECT_FALSE(f.controller.ShouldShowOffer());

  // Any other reason, or none, is the plain refusal with the usual layout.
  f.controller.OnPageRing(kDoc, PageRing("ended"));
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Bo", "", 2));
  f.controller.OnChoice(RingChoice::kListen, *f.controller.offer());
  f.controller.OnRingPushed(kRingPhaseRefused, f.Token(), "scope_unavailable");
  EXPECT_EQ(Refusal::kRefused, f.controller.refusal());
  const InfoBarLayout plain =
      InfoBarLayoutFor(OfferKind::kIncoming, Refusal::kRefused);
  EXPECT_FALSE(plain.ok_opens_observe);
  EXPECT_EQ(RingChoice::kJoin, plain.ok);
  EXPECT_EQ(RingChoice::kListen, plain.extra);
  // A timeout is a plain refusal too.
  f.controller.OnChoice(RingChoice::kJoin, *f.controller.offer());
  task_environment.FastForwardBy(kWhatsAppApprovalTimeout);
  EXPECT_EQ(Refusal::kRefused, f.controller.refusal());
  // Magician's own answer arriving after the deadline corrects the text.
  f.controller.OnRingPushed(kRingPhaseRefused, f.Token(),
                            kRefusalReasonUseObserve);
  EXPECT_EQ(Refusal::kUseObserve, f.controller.refusal());
  EXPECT_TRUE(f.controller.ShouldShowOffer());
  EXPECT_EQ(1u, f.observer.applied.size());
}

// C1 on swap-opus-X1-signals-r2 (not counted): when a second call rings in
// the same tab, the first call's end still reaches Magician with the first
// call's token, before the second call's ring.
TEST(MagicanSignalsTest, SecondCallReportsTheFirstOnesEnd) {
  CallFixture f;
  // The user answered A in WhatsApp; B rings while A is up (call waiting).
  f.controller.OnPageRing(kDoc, PageRing("ongoing", "Ada", "ongoing"));
  const std::string first = f.Token();
  f.link.sent.clear();
  f.controller.OnPageRing(kDoc, PageRing("incoming", "Bo", "", 2));
  const std::string second = f.Token();
  ASSERT_NE(first, second);
  ASSERT_EQ(2u, f.link.sent.size());
  EXPECT_EQ("ended", *f.link.sent[0].second.FindString("decision"));
  EXPECT_EQ(first, *f.link.sent[0].second.FindString("callId"));
  EXPECT_EQ("page", *f.link.sent[0].second.FindString("source"));
  EXPECT_EQ("incoming", *f.link.sent[1].second.FindString("decision"));
  EXPECT_EQ(second, *f.link.sent[1].second.FindString("callId"));

  // A ringing call replaced by another document's ring is reported
  // cleared, with its own token.
  f.link.sent.clear();
  f.controller.OnPageRing(kOtherDoc, PageRing("incoming", "Cy"));
  ASSERT_EQ(2u, f.link.sent.size());
  EXPECT_EQ("cleared", *f.link.sent[0].second.FindString("decision"));
  EXPECT_EQ(second, *f.link.sent[0].second.FindString("callId"));

  // The same call reporting again replaces nothing.
  f.link.sent.clear();
  f.controller.OnPageRing(kOtherDoc, PageRing("incoming", "Cy"));
  ASSERT_EQ(1u, f.link.sent.size());
  EXPECT_EQ("incoming", *f.link.LastDecision());
}

}  // namespace magican::signals
