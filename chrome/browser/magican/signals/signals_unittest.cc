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
#include "chrome/browser/magican/signals/page_duties.h"
#include "chrome/browser/magican/signals/whatsapp_call_controller.h"
#include "chrome/browser/magican/signals/whatsapp_ring.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::signals {

namespace {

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
  void OnWhatsAppApply(RingApply decision) override {
    applied.push_back(decision);
  }

  int offer_changes = 0;
  std::vector<RingApply> applied;
};

RingMessage PageRing(std::string decision,
                     std::string caller = std::string(),
                     std::string surface = std::string()) {
  RingMessage message;
  message.decision = std::move(decision);
  message.url = "https://web.whatsapp.com/";
  message.title = "(161) WhatsApp";
  message.caller = std::move(caller);
  message.surface = std::move(surface);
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

}  // namespace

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

// whatsAppRingPayload (whatsapp_call_ring.test.cjs:4-69).
TEST(MagicanSignalsTest, RingReportsKeepThePayloadRules) {
  base::DictValue report;
  report.Set("decision", "decline");
  EXPECT_FALSE(RingMessageFromPage(report));
  report.Set("decision", 7);
  EXPECT_FALSE(RingMessageFromPage(report));

  report.Set("decision", "approved");
  report.Set("url", "https://evil.example/");
  report.Set("title", "  x \n  y  ");
  report.Set("caller", std::string(200, 'a'));
  report.Set("surface", "ringing");
  std::optional<RingMessage> message = RingMessageFromPage(report);
  ASSERT_TRUE(message);
  EXPECT_EQ("", message->url);
  EXPECT_EQ("x y", message->title);
  EXPECT_EQ(std::string(kRingTextLimit, 'a'), message->caller);
  EXPECT_EQ("", message->surface);

  base::DictValue params = RingEventParams(*message, "req-1", "call-1");
  EXPECT_EQ("req-1", *params.FindString("requestId"));
  EXPECT_EQ("call-1", *params.FindString("callId"));
  EXPECT_EQ("approved", *params.FindString("decision"));
  EXPECT_EQ("https://web.whatsapp.com/", *params.FindString("url"));
  EXPECT_EQ("x y", *params.FindString("title"));
  EXPECT_FALSE(params.Find("surface"));
  EXPECT_FALSE(params.Find("profile"));

  RingMessage incoming = PageRing("incoming");
  params = RingEventParams(incoming, "req-2", "call-1");
  EXPECT_FALSE(params.Find("caller"));
  EXPECT_EQ("(161) WhatsApp", *params.FindString("title"));

  // Only an attendance decision carries surface, for Magician's prelude.
  const base::DictValue cancel =
      RingEventParams(PageRing("cancel", "Ada", "ongoing"), "r", "c");
  EXPECT_FALSE(cancel.Find("surface"));
  const base::DictValue listen =
      RingEventParams(PageRing("listen", "Ada", "ongoing"), "r", "c");
  EXPECT_EQ("ongoing", *listen.FindString("surface"));
  const base::DictValue join =
      RingEventParams(PageRing("join", "Ada"), "r", "c");
  EXPECT_EQ("Ada", *join.FindString("caller"));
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
  FakeLink link;
  WhatsAppCallController controller(
      base::BindRepeating(&FakeLink::Send, base::Unretained(&link)));
  FakeCallObserver observer;
  controller.AddObserver(&observer);

  controller.OnPageRing(PageRing("incoming", "Ada"));
  ASSERT_TRUE(controller.offer());
  EXPECT_EQ(OfferKind::kIncoming, controller.offer()->kind);
  EXPECT_EQ("Ada", controller.offer()->caller);
  EXPECT_TRUE(controller.ShouldShowOffer());
  EXPECT_TRUE(controller.watching());
  EXPECT_TRUE(controller.polling());
  EXPECT_EQ(1, observer.offer_changes);
  ASSERT_EQ(1u, link.sent.size());
  EXPECT_EQ(kWhatsAppRingEvent, link.sent[0].first);
  EXPECT_EQ("incoming", *link.sent[0].second.FindString("decision"));
  EXPECT_TRUE(link.sent[0].second.FindString("requestId"));
  EXPECT_EQ(controller.call_key(), *link.sent[0].second.FindString("callId"));

  // The offer shows even when the report cannot go out (background.js:1468).
  link.connected = false;
  controller.OnPageRing(PageRing("ongoing", "Bo"));
  EXPECT_EQ(OfferKind::kOngoing, controller.offer()->kind);
  EXPECT_TRUE(controller.ShouldShowOffer());
  controller.RemoveObserver(&observer);
}

// C1 decision on swap-opus-X1-signals-r1 I-1: Join and Listen go to
// Magician; the WhatsApp tab answers only on Magician's approval for the
// same call.
TEST(MagicanSignalsTest, JoinChoiceReportsAndWaitsForMagician) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  FakeLink link;
  WhatsAppCallController controller(
      base::BindRepeating(&FakeLink::Send, base::Unretained(&link)));
  FakeCallObserver observer;
  controller.AddObserver(&observer);
  controller.OnPageRing(PageRing("incoming", "Ada"));
  link.sent.clear();

  const Offer shown = *controller.offer();
  controller.OnChoice(RingChoice::kJoin, shown);
  ASSERT_EQ(1u, link.sent.size());
  const base::DictValue& params = link.sent[0].second;
  EXPECT_EQ("join", *params.FindString("decision"));
  EXPECT_EQ("Ada", *params.FindString("caller"));
  EXPECT_EQ(controller.call_key(), *params.FindString("callId"));
  EXPECT_FALSE(params.Find("surface"));
  // Hidden while Magician decides; nothing applied, nothing latched.
  EXPECT_FALSE(controller.ShouldShowOffer());
  EXPECT_TRUE(controller.awaiting());
  EXPECT_TRUE(controller.polling());
  EXPECT_FALSE(controller.applied());
  EXPECT_TRUE(observer.applied.empty());
  controller.RemoveObserver(&observer);
}

TEST(MagicanSignalsTest, NoAcceptWithoutApproval) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  FakeLink link;
  WhatsAppCallController controller(
      base::BindRepeating(&FakeLink::Send, base::Unretained(&link)));
  FakeCallObserver observer;
  controller.AddObserver(&observer);
  controller.OnPageRing(PageRing("incoming", "Ada"));

  // Magician approving a call the user made no choice for answers nothing.
  controller.OnRingPushed("approved", controller.call_key());
  controller.OnRingPushed("listening", controller.call_key());
  EXPECT_TRUE(observer.applied.empty());
  EXPECT_FALSE(controller.applied());

  // While Join waits, Magician's view saying anything but `approved` (the
  // ring still incoming, a failed start, Listen) answers nothing.
  controller.OnChoice(RingChoice::kJoin, *controller.offer());
  controller.OnRingPushed("incoming", controller.call_key());
  controller.OnRingPushed("failed", controller.call_key());
  controller.OnRingPushed("listening", controller.call_key());
  controller.OnRingPushed("starting", controller.call_key());
  EXPECT_TRUE(observer.applied.empty());
  EXPECT_TRUE(controller.awaiting());
  controller.RemoveObserver(&observer);
}

TEST(MagicanSignalsTest, AcceptAfterMatchingApproval) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  FakeLink link;
  WhatsAppCallController controller(
      base::BindRepeating(&FakeLink::Send, base::Unretained(&link)));
  FakeCallObserver observer;
  controller.AddObserver(&observer);
  controller.OnPageRing(PageRing("incoming", "Ada"));
  controller.OnChoice(RingChoice::kJoin, *controller.offer());

  task_environment.FastForwardBy(kWhatsAppApprovalTimeout - base::Seconds(1));
  controller.OnRingPushed("approved", controller.call_key());
  ASSERT_EQ(1u, observer.applied.size());
  EXPECT_EQ(RingApply::kJoin, observer.applied[0]);
  EXPECT_EQ("join", controller.applied());
  EXPECT_FALSE(controller.awaiting());
  // Once, and the timer is gone: no refusal later.
  controller.OnRingPushed("approved", controller.call_key());
  task_environment.FastForwardBy(kWhatsAppApprovalTimeout);
  EXPECT_EQ(1u, observer.applied.size());
  EXPECT_FALSE(controller.refused());
  EXPECT_FALSE(controller.ShouldShowOffer());
  // Observe's Leave: the page hangs up.
  controller.OnRingPushed("leaving", controller.call_key());
  ASSERT_EQ(2u, observer.applied.size());
  EXPECT_EQ(RingApply::kLeave, observer.applied[1]);

  // Listen on an ongoing call waits for `listening`, carrying surface for
  // Magician's prelude.
  controller.OnPageRing(PageRing("ended"));
  controller.OnPageRing(PageRing("ongoing", "Bo", "ongoing"));
  link.sent.clear();
  controller.OnChoice(RingChoice::kListen, *controller.offer());
  ASSERT_EQ(1u, link.sent.size());
  EXPECT_EQ("ongoing", *link.sent[0].second.FindString("surface"));
  controller.OnRingPushed("approved", controller.call_key());
  EXPECT_EQ(2u, observer.applied.size());
  controller.OnRingPushed("listening", controller.call_key());
  ASSERT_EQ(3u, observer.applied.size());
  EXPECT_EQ(RingApply::kListen, observer.applied[2]);
  controller.RemoveObserver(&observer);
}

TEST(MagicanSignalsTest, ApprovalForAnotherCallIsIgnored) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  FakeLink link;
  WhatsAppCallController controller(
      base::BindRepeating(&FakeLink::Send, base::Unretained(&link)));
  FakeCallObserver observer;
  controller.AddObserver(&observer);
  controller.OnPageRing(PageRing("incoming", "Ada"));
  const std::string old_call = controller.call_key();
  controller.OnPageRing(PageRing("ended"));
  controller.OnPageRing(PageRing("incoming", "Bo"));
  controller.OnChoice(RingChoice::kJoin, *controller.offer());

  controller.OnRingPushed("approved", old_call);
  controller.OnRingPushed("approved", "");
  controller.OnRingPushed(kRingPhaseRefused, old_call);
  EXPECT_TRUE(observer.applied.empty());
  EXPECT_TRUE(controller.awaiting());
  EXPECT_FALSE(controller.refused());

  // Still unanswered at the deadline: refused, the call left ringing.
  task_environment.FastForwardBy(kWhatsAppApprovalTimeout);
  EXPECT_TRUE(controller.refused());
  EXPECT_TRUE(observer.applied.empty());
  controller.RemoveObserver(&observer);
}

TEST(MagicanSignalsTest, TimeoutShowsTheRefusal) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  FakeLink link;
  WhatsAppCallController controller(
      base::BindRepeating(&FakeLink::Send, base::Unretained(&link)));
  FakeCallObserver observer;
  controller.AddObserver(&observer);
  controller.OnPageRing(PageRing("incoming", "Ada"));
  controller.OnChoice(RingChoice::kJoin, *controller.offer());
  const int changes = observer.offer_changes;

  task_environment.FastForwardBy(kWhatsAppApprovalTimeout - base::Seconds(1));
  EXPECT_TRUE(controller.awaiting());
  EXPECT_FALSE(controller.ShouldShowOffer());
  task_environment.FastForwardBy(base::Seconds(1));
  EXPECT_FALSE(controller.awaiting());
  EXPECT_TRUE(controller.refused());
  // The offer is back on every tab, with the refusal and the same choices.
  EXPECT_TRUE(controller.ShouldShowOffer());
  EXPECT_EQ(changes + 1, observer.offer_changes);
  EXPECT_TRUE(observer.applied.empty());

  // A late approval does not answer a call the user was told Magician
  // could not take.
  controller.OnRingPushed("approved", controller.call_key());
  EXPECT_TRUE(observer.applied.empty());
  EXPECT_FALSE(controller.applied());

  // Choosing again (say, after signing in) waits again; this time
  // Magician takes it.
  controller.OnChoice(RingChoice::kListen, *controller.offer());
  EXPECT_FALSE(controller.refused());
  EXPECT_FALSE(controller.ShouldShowOffer());
  controller.OnRingPushed("listening", controller.call_key());
  ASSERT_EQ(1u, observer.applied.size());
  EXPECT_EQ(RingApply::kListen, observer.applied[0]);
  controller.RemoveObserver(&observer);
}

TEST(MagicanSignalsTest, RefusalPushShowsTheRefusal) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  FakeLink link;
  WhatsAppCallController controller(
      base::BindRepeating(&FakeLink::Send, base::Unretained(&link)));
  FakeCallObserver observer;
  controller.AddObserver(&observer);
  controller.OnPageRing(PageRing("incoming", "Ada"));

  // A refusal with nothing waiting changes nothing.
  controller.OnRingPushed(kRingPhaseRefused, controller.call_key());
  EXPECT_FALSE(controller.refused());

  controller.OnChoice(RingChoice::kJoin, *controller.offer());
  controller.OnRingPushed(kRingPhaseRefused, controller.call_key());
  EXPECT_FALSE(controller.awaiting());
  EXPECT_TRUE(controller.refused());
  EXPECT_TRUE(controller.ShouldShowOffer());
  EXPECT_TRUE(observer.applied.empty());
  // The timer went with the wait.
  const int changes = observer.offer_changes;
  task_environment.FastForwardBy(kWhatsAppApprovalTimeout);
  EXPECT_EQ(changes, observer.offer_changes);

  // Cancel stays local and immediate, and ends the refusal.
  controller.OnChoice(RingChoice::kCancel, *controller.offer());
  EXPECT_FALSE(controller.refused());
  EXPECT_FALSE(controller.offer());
  ASSERT_EQ(1u, observer.applied.size());
  EXPECT_EQ(RingApply::kCancel, observer.applied[0]);
  controller.RemoveObserver(&observer);
}

TEST(MagicanSignalsTest, ChoiceWithoutAConnectionIsRefused) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  FakeLink link;
  WhatsAppCallController controller(
      base::BindRepeating(&FakeLink::Send, base::Unretained(&link)));
  FakeCallObserver observer;
  controller.AddObserver(&observer);
  controller.OnPageRing(PageRing("ongoing", "Ada", "ongoing"));
  link.connected = false;

  // As a failed post: not noted. No approval can come, so the refusal
  // shows at once and the tab is told nothing.
  controller.OnChoice(RingChoice::kListen, *controller.offer());
  EXPECT_TRUE(controller.ShouldShowOffer());
  EXPECT_TRUE(controller.refused());
  EXPECT_FALSE(controller.awaiting());
  EXPECT_FALSE(controller.applied());
  EXPECT_TRUE(observer.applied.empty());

  // Cancel with no connection still hangs up, as before.
  controller.OnChoice(RingChoice::kCancel, *controller.offer());
  ASSERT_EQ(1u, observer.applied.size());
  EXPECT_EQ(RingApply::kCancel, observer.applied[0]);
  controller.RemoveObserver(&observer);
}

// Ignore stays local: it hides the offer and drops a Join still waiting,
// whose deadline then brings nothing back.
TEST(MagicanSignalsTest, IgnoreWhileWaitingDropsTheWait) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  FakeLink link;
  WhatsAppCallController controller(
      base::BindRepeating(&FakeLink::Send, base::Unretained(&link)));
  FakeCallObserver observer;
  controller.AddObserver(&observer);
  controller.OnPageRing(PageRing("incoming", "Ada"));
  controller.OnChoice(RingChoice::kJoin, *controller.offer());

  controller.OnPageIgnore();
  EXPECT_FALSE(controller.awaiting());
  task_environment.FastForwardBy(kWhatsAppApprovalTimeout);
  EXPECT_FALSE(controller.refused());
  EXPECT_FALSE(controller.ShouldShowOffer());
  controller.OnRingPushed("approved", controller.call_key());
  ASSERT_EQ(1u, observer.applied.size());
  EXPECT_EQ(RingApply::kIgnore, observer.applied[0]);
  controller.RemoveObserver(&observer);
}

TEST(MagicanSignalsTest, IgnoreHidesAndAppliesWithoutReporting) {
  FakeLink link;
  WhatsAppCallController controller(
      base::BindRepeating(&FakeLink::Send, base::Unretained(&link)));
  FakeCallObserver observer;
  controller.AddObserver(&observer);
  controller.OnPageRing(PageRing("incoming", "Ada"));
  link.sent.clear();

  controller.OnChoice(RingChoice::kIgnore, *controller.offer());
  EXPECT_TRUE(link.sent.empty());
  EXPECT_TRUE(controller.dismissed());
  EXPECT_FALSE(controller.ShouldShowOffer());
  ASSERT_EQ(1u, observer.applied.size());
  EXPECT_EQ(RingApply::kIgnore, observer.applied[0]);

  // The same ring again stays dismissed; a new kind offers again.
  controller.OnPageRing(PageRing("incoming", "Ada"));
  EXPECT_FALSE(controller.ShouldShowOffer());
  controller.OnPageRing(PageRing("ongoing", "Ada"));
  EXPECT_TRUE(controller.ShouldShowOffer());
  controller.RemoveObserver(&observer);
}

TEST(MagicanSignalsTest, PushesApplyOnlyWhilePolling) {
  FakeLink link;
  WhatsAppCallController controller(
      base::BindRepeating(&FakeLink::Send, base::Unretained(&link)));
  FakeCallObserver observer;
  controller.AddObserver(&observer);

  // Nothing noted yet: a push is not applied (no poll was running).
  controller.OnRingPushed("approved", controller.call_key());
  EXPECT_TRUE(observer.applied.empty());

  controller.OnPageRing(PageRing("incoming", "Ada"));
  controller.OnChoice(RingChoice::kCancel, *controller.offer());
  EXPECT_FALSE(controller.offer());
  EXPECT_FALSE(controller.watching());
  ASSERT_EQ(1u, observer.applied.size());
  // Magician confirms the cancel: already applied, and the poll stops.
  controller.OnRingPushed("cancelled", controller.call_key());
  EXPECT_EQ(1u, observer.applied.size());
  EXPECT_FALSE(controller.polling());
  controller.OnRingPushed("approved", controller.call_key());
  EXPECT_EQ(1u, observer.applied.size());
  controller.RemoveObserver(&observer);
}

TEST(MagicanSignalsTest, DormancyStartsFromEmptyState) {
  FakeLink link;
  WhatsAppCallController controller(
      base::BindRepeating(&FakeLink::Send, base::Unretained(&link)));
  controller.OnPageRing(PageRing("incoming", "Ada"));
  ASSERT_TRUE(controller.ShouldShowOffer());

  controller.SetDormant(true);
  EXPECT_FALSE(controller.offer());
  EXPECT_FALSE(controller.ShouldShowOffer());
  link.sent.clear();
  controller.OnPageRing(PageRing("incoming", "Ada"));
  EXPECT_TRUE(link.sent.empty());
  EXPECT_FALSE(controller.offer());

  controller.SetDormant(false);
  EXPECT_FALSE(controller.polling());
  controller.OnPageRing(PageRing("incoming", "Ada"));
  EXPECT_TRUE(controller.ShouldShowOffer());
}

// A WhatsApp Web page serves both duties. Enabling an extension that
// declares only ambient_browsing.js stops ambient capture there and keeps
// the call watch (swap-codex-P1signals-r1, Important 1).
TEST(MagicanSignalsTest, AmbientOnlyExtensionKeepsTheWhatsAppDuty) {
  PageDuties duties(/*ambient=*/true, /*whatsapp=*/true);
  duties.StandDown(/*ambient_dormant=*/true, /*whatsapp_dormant=*/false);
  EXPECT_FALSE(duties.ambient());
  EXPECT_TRUE(duties.whatsapp());
  EXPECT_TRUE(duties.any());

  // Unloading the extension does not restart ambient capture on this page.
  duties.StandDown(false, false);
  EXPECT_FALSE(duties.ambient());
  EXPECT_TRUE(duties.whatsapp());

  // The other duty going too leaves nothing to bind.
  duties.StandDown(false, true);
  EXPECT_FALSE(duties.any());
}

// The reverse transition: an extension with only the WhatsApp scripts
// stops the call watch and keeps ambient capture.
TEST(MagicanSignalsTest, WhatsAppOnlyExtensionKeepsTheAmbientDuty) {
  PageDuties duties(/*ambient=*/true, /*whatsapp=*/true);
  duties.StandDown(/*ambient_dormant=*/false, /*whatsapp_dormant=*/true);
  EXPECT_TRUE(duties.ambient());
  EXPECT_FALSE(duties.whatsapp());
  EXPECT_TRUE(duties.any());

  duties.StandDown(false, false);
  EXPECT_TRUE(duties.ambient());
  EXPECT_FALSE(duties.whatsapp());

  // An ambient-only page loses its one duty.
  PageDuties ambient_page(/*ambient=*/true, /*whatsapp=*/false);
  ambient_page.StandDown(false, true);
  EXPECT_TRUE(ambient_page.any());
  ambient_page.StandDown(true, false);
  EXPECT_FALSE(ambient_page.any());
}

// A choice made while the WhatsApp page reloads waits until the new
// document's script has its handler and has seen the call, then goes to it
// once (swap-codex-P1signals-r1, Important 2).
TEST(MagicanSignalsTest, WhatsAppDecisionWaitsForThePageScript) {
  const base::TimeTicks t0 = base::TimeTicks() + base::Seconds(100);
  PageDuties duties(/*ambient=*/true, /*whatsapp=*/true);
  EXPECT_FALSE(duties.Apply(RingApply::kListen, /*call_id=*/3, t0));
  // A later decision for the same call replaces the kept one.
  EXPECT_FALSE(duties.Apply(RingApply::kJoin, 3, t0 + base::Seconds(1)));
  EXPECT_EQ(RingApply::kJoin,
            duties.OnWhatsAppReady(3, t0 + base::Seconds(20)));
  // Delivered once; from now on decisions go out at once.
  EXPECT_FALSE(duties.OnWhatsAppReady(3, t0 + base::Seconds(21)));
  EXPECT_EQ(RingApply::kLeave,
            duties.Apply(RingApply::kLeave, 3, t0 + base::Seconds(22)));

  // A document whose script was ready before any decision has nothing kept.
  PageDuties ready_first(/*ambient=*/true, /*whatsapp=*/true);
  EXPECT_FALSE(ready_first.OnWhatsAppReady(3, t0));
  EXPECT_EQ(RingApply::kCancel, ready_first.Apply(RingApply::kCancel, 3, t0));

  // A page without the WhatsApp duty never keeps or sends one.
  PageDuties ambient_page(/*ambient=*/true, /*whatsapp=*/false);
  EXPECT_FALSE(ambient_page.Apply(RingApply::kJoin, 3, t0));
  EXPECT_FALSE(ambient_page.OnWhatsAppReady(3, t0));
  EXPECT_FALSE(ambient_page.Apply(RingApply::kJoin, 3, t0));
}

TEST(MagicanSignalsTest, KeptWhatsAppDecisionIsDroppedWhenTheCallChanges) {
  const base::TimeTicks t0 = base::TimeTicks() + base::Seconds(100);
  PageDuties duties(/*ambient=*/true, /*whatsapp=*/true);
  EXPECT_FALSE(duties.Apply(RingApply::kJoin, /*call_id=*/3, t0));
  EXPECT_FALSE(duties.OnWhatsAppReady(4, t0 + base::Seconds(1)));
  // Ready now, so later decisions still go out.
  EXPECT_EQ(RingApply::kIgnore,
            duties.Apply(RingApply::kIgnore, 4, t0 + base::Seconds(2)));

  // A page that died mid-call never reported it ended, so a decision older
  // than one ring never answers whatever call the page shows next.
  PageDuties stale(/*ambient=*/true, /*whatsapp=*/true);
  EXPECT_FALSE(stale.Apply(RingApply::kJoin, 3, t0));
  EXPECT_FALSE(stale.OnWhatsAppReady(3, t0 + kWhatsAppKeptDecisionLifetime));
  PageDuties fresh(/*ambient=*/true, /*whatsapp=*/true);
  EXPECT_FALSE(fresh.Apply(RingApply::kJoin, 3, t0));
  EXPECT_EQ(RingApply::kJoin,
            fresh.OnWhatsAppReady(
                3, t0 + kWhatsAppKeptDecisionLifetime - base::Seconds(1)));

  // An extension taking the WhatsApp duty over drops the kept decision.
  PageDuties stood_down(/*ambient=*/true, /*whatsapp=*/true);
  EXPECT_FALSE(stood_down.Apply(RingApply::kJoin, 3, t0));
  stood_down.StandDown(/*ambient_dormant=*/false, /*whatsapp_dormant=*/true);
  EXPECT_FALSE(stood_down.OnWhatsAppReady(3, t0));
}

// The call id follows the call, not each report about it.
TEST(MagicanSignalsTest, CallIdChangesOnlyWithTheCall) {
  base::test::TaskEnvironment task_environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  FakeLink link;
  WhatsAppCallController controller(
      base::BindRepeating(&FakeLink::Send, base::Unretained(&link)));
  const uint64_t idle = controller.call_id();
  const std::string idle_key = controller.call_key();
  EXPECT_FALSE(idle_key.empty());

  controller.OnPageRing(PageRing("incoming", "Ada"));
  const uint64_t ringing = controller.call_id();
  const std::string ringing_key = controller.call_key();
  EXPECT_NE(idle, ringing);
  // The wire id follows the internal one.
  EXPECT_NE(idle_key, ringing_key);
  // The same call: a repeated ring, the answer turning it ongoing, a join
  // and an ignore keep it.
  controller.OnPageRing(PageRing("incoming", "Ada"));
  controller.OnPageRing(PageRing("ongoing", "Ada"));
  controller.OnChoice(RingChoice::kJoin, *controller.offer());
  controller.OnChoice(RingChoice::kIgnore, *controller.offer());
  EXPECT_EQ(ringing, controller.call_id());
  EXPECT_EQ(ringing_key, controller.call_key());

  controller.OnPageRing(PageRing("ended"));
  const uint64_t ended = controller.call_id();
  EXPECT_NE(ringing, ended);
  controller.OnPageRing(PageRing("incoming", "Bo"));
  const uint64_t next = controller.call_id();
  EXPECT_NE(ended, next);

  // Cancel drops the offer, but the call is up until the page says it is
  // gone. A page that reloads meanwhile reports the same ring again before
  // it is ready, and must still get the kept cancel.
  FakeCallObserver observer;
  controller.AddObserver(&observer);
  controller.OnChoice(RingChoice::kCancel, *controller.offer());
  EXPECT_FALSE(controller.offer());
  EXPECT_EQ(next, controller.call_id());
  ASSERT_EQ(1u, observer.applied.size());
  EXPECT_EQ(RingApply::kCancel, observer.applied[0]);
  controller.RemoveObserver(&observer);
  controller.OnPageRing(PageRing("incoming", "Bo"));
  EXPECT_EQ(next, controller.call_id());

  // The hang-up clears the call; the next ring is a new one.
  controller.OnPageRing(PageRing("cleared"));
  const uint64_t cleared = controller.call_id();
  EXPECT_NE(next, cleared);
  controller.OnPageRing(PageRing("incoming", "Cy"));
  const uint64_t third = controller.call_id();
  EXPECT_NE(cleared, third);

  controller.SetDormant(true);
  EXPECT_NE(third, controller.call_id());
}

// Magician's push names the call its view is about. A push about another
// call (one that ended, or one from before a browser restart), or one that
// names none, changes nothing (C1 decision on swap-opus-X1-signals-r1 I-1).
TEST(MagicanSignalsTest, PushForAnotherCallIsIgnored) {
  FakeLink link;
  WhatsAppCallController controller(
      base::BindRepeating(&FakeLink::Send, base::Unretained(&link)));
  FakeCallObserver observer;
  controller.AddObserver(&observer);
  controller.OnPageRing(PageRing("incoming", "Ada"));
  const std::string first = controller.call_key();
  controller.OnPageRing(PageRing("ended"));
  // The ended report is about the call that ended, not the next state.
  EXPECT_EQ("ended", *link.sent.back().second.FindString("decision"));
  EXPECT_EQ(first, *link.sent.back().second.FindString("callId"));
  EXPECT_NE(first, controller.call_key());
  controller.OnPageRing(PageRing("incoming", "Bo"));
  ASSERT_NE(first, controller.call_key());
  EXPECT_EQ(controller.call_key(),
            *link.sent.back().second.FindString("callId"));

  controller.OnRingPushed("leaving", first);
  controller.OnRingPushed("cancelled", "");
  controller.OnRingPushed("ignored", "not-a-call");
  EXPECT_TRUE(observer.applied.empty());
  EXPECT_FALSE(controller.applied());
  EXPECT_TRUE(controller.polling());

  controller.OnRingPushed("leaving", controller.call_key());
  ASSERT_EQ(1u, observer.applied.size());
  EXPECT_EQ(RingApply::kLeave, observer.applied[0]);
  controller.RemoveObserver(&observer);
}

}  // namespace magican::signals
