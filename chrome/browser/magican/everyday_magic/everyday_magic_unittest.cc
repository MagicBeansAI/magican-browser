// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/em_admit.h"
#include "chrome/browser/magican/everyday_magic/em_denylist.h"
#include "chrome/browser/magican/everyday_magic/em_detectors.h"
#include "chrome/browser/magican/everyday_magic/em_moment.h"
#include "chrome/browser/magican/everyday_magic/em_page.h"
#include "chrome/browser/magican/everyday_magic/em_selection_result.h"
#include "chrome/browser/magican/everyday_magic/em_switch.h"
#include "chrome/browser/magican/everyday_magic/em_text.h"
#include "chrome/browser/magican/everyday_magic/em_url.h"

#include <optional>
#include <string>

#include "base/json/json_reader.h"
#include "base/strings/string_util.h"
#include "base/time/time.h"
#include "net/base/ip_address.h"
#include "net/base/net_errors.h"
#include "net/http/http_response_headers.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican::em {
namespace {

base::TimeTicks At(int seconds) {
  return base::TimeTicks() + base::Seconds(seconds);
}

PageFacts PublicPage(const char* url) {
  PageFacts facts;
  facts.primary = true;
  facts.network_public = true;
  facts.url = GURL(url);
  return facts;
}

std::string Repeat(char c, size_t n) {
  return std::string(n, c);
}

base::DictValue Parse(std::string_view json) {
  std::optional<base::DictValue> dict =
      base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  EXPECT_TRUE(dict);
  return dict ? std::move(*dict) : base::DictValue();
}

MomentDraft SelectDraft() {
  MomentDraft draft;
  draft.kind = MomentKind::kSelect;
  draft.moment_id = "momentid12";
  draft.tab_id = "tabid123456";
  draft.generation = 2;
  draft.url = "https://example.com/a?id=1";
  draft.title = "A public page";
  draft.selection = "hello world!";
  return draft;
}

}  // namespace

TEST(EmUrlTest, SanitizeStripsTrackingAndFragment) {
  const std::optional<GURL> cleaned = SanitizePageUrl(GURL(
      "https://Example.COM/A?utm_source=x&id=1#frag"));
  ASSERT_TRUE(cleaned);
  EXPECT_EQ(cleaned->spec(), "https://example.com/A?id=1");

  const std::optional<GURL> encoded = SanitizePageUrl(
      GURL("https://example.com/a?utm%5Fsource=x&id=2"));
  ASSERT_TRUE(encoded);
  EXPECT_EQ(encoded->spec(), "https://example.com/a?id=2");

  const std::optional<GURL> only_tracking =
      SanitizePageUrl(GURL("https://example.com/A?utm_source=1#x"));
  ASSERT_TRUE(only_tracking);
  EXPECT_EQ(only_tracking->spec(), "https://example.com/A");
}

TEST(EmUrlTest, SanitizeRefusesNonPageUrls) {
  EXPECT_FALSE(SanitizePageUrl(GURL("file:///tmp/secret")));
  EXPECT_FALSE(SanitizePageUrl(GURL("https://user:pass@example.com/a")));
  EXPECT_FALSE(SanitizePageUrl(GURL("chrome://settings")));
  const std::string huge = "https://example.com/" + Repeat('a', 2100);
  EXPECT_FALSE(SanitizePageUrl(GURL(huge)));
}

TEST(EmUrlTest, PrivateAndPublicHosts) {
  const char* private_hosts[] = {
      "http://10.1.2.3/",
      "http://192.168.1.1/",
      "http://127.0.0.1/",
      "http://[::1]/",
      "http://169.254.1.1/",
      "http://localhost/",
      "http://foo.local/",
      "http://foo.internal/",
      "http://foo.localhost/",
      "http://100.64.0.1/",
      "http://[::ffff:10.1.2.3]/",
      "http://[::ffff:127.0.0.1]/",
      "http://0.0.0.0/",
  };
  for (const char* url : private_hosts) {
    EXPECT_TRUE(IsPrivateOrInternalHost(GURL(url))) << url;
  }
  const char* public_hosts[] = {
      "http://1.1.1.1/",
      "http://8.8.8.8/",
      "https://example.com/a",
      "http://[::ffff:1.1.1.1]/",
  };
  for (const char* url : public_hosts) {
    const GURL parsed(url);
    EXPECT_TRUE(parsed.is_valid()) << url;
    EXPECT_FALSE(IsPrivateOrInternalHost(parsed)) << url;
  }
  EXPECT_TRUE(IsPrivateOrInternalHost(GURL("http://intranet/")));
  EXPECT_TRUE(IsPrivateOrInternalHost(GURL("http://printer/")));
}

TEST(EmUrlTest, PublicRoutableAddressUnmaps) {
  const net::IPAddress public_v4(1, 1, 1, 1);
  const net::IPAddress private_v4(10, 1, 2, 3);
  EXPECT_TRUE(IsPublicRoutableAddress(public_v4));
  EXPECT_TRUE(IsPublicRoutableAddress(net::ConvertIPv4ToIPv4MappedIPv6(public_v4)));
  EXPECT_FALSE(IsPublicRoutableAddress(private_v4));
  EXPECT_FALSE(IsPublicRoutableAddress(net::IPAddress()));
  EXPECT_FALSE(
      IsPublicRoutableAddress(net::ConvertIPv4ToIPv4MappedIPv6(private_v4)));
}

TEST(EmUrlTest, LoopbackEngine) {
  EXPECT_TRUE(IsLoopbackEngine(GURL("http://127.0.0.1:3002/")));
  EXPECT_TRUE(IsLoopbackEngine(GURL("http://[::1]:3002/")));
  EXPECT_TRUE(IsLoopbackEngine(GURL("http://[::ffff:127.0.0.1]:3002/")));
  EXPECT_FALSE(IsLoopbackEngine(GURL("http://localhost:3002/")));
  EXPECT_FALSE(IsLoopbackEngine(GURL("https://1.1.1.1:3002/")));
  EXPECT_FALSE(IsLoopbackEngine(GURL("http://user:pw@127.0.0.1:3002/")));
  EXPECT_FALSE(IsLoopbackEngine(GURL("http://127.0.0.1:3002/?q=1")));
}

TEST(EmDenylistTest, SeedAndBoundary) {
  const Denylist list({}, {});
  EXPECT_TRUE(list.Matches(GURL("https://mail.google.com/mail")));
  EXPECT_FALSE(list.Matches(GURL("https://notmail.google.com/")));
  EXPECT_TRUE(list.Matches(GURL("https://www.chase.com/")));
  EXPECT_FALSE(list.Matches(GURL("https://notchase.com/")));
  EXPECT_FALSE(list.Matches(GURL("https://www.google.com/")));
  EXPECT_TRUE(list.Matches(GURL("https://docs.google.com/document/d/1")));
}

TEST(EmDenylistTest, CorrespondenceIsSelectionOnly) {
  const Denylist list({}, {});
  PageFacts page;
  page.primary = true;
  page.network_public = true;
  page.url = GURL("https://mail.google.com/mail/u/0/#inbox");
  EXPECT_EQ(ExcludePage(page, list), Exclusion::kSensitive);
  EXPECT_EQ(ExcludePage(page, list, /*allow_correspondence_selection=*/true),
            Exclusion::kNone);
  EXPECT_EQ(list.CorrespondenceFor(page.url), CorrespondenceKind::kMail);
  EXPECT_EQ(list.CorrespondenceFor(GURL("https://web.whatsapp.com/")),
            CorrespondenceKind::kChat);
  EXPECT_FALSE(list.CorrespondenceFor(GURL("https://mail.google.com:8443/")));
  EXPECT_FALSE(list.CorrespondenceFor(GURL("https://login.mail.google.com/")));

  const Denylist denied({}, {"google.com"});
  EXPECT_EQ(ExcludePage(page, denied, /*allow_correspondence_selection=*/true),
            Exclusion::kSensitive);
  page.no_ai = true;
  EXPECT_EQ(ExcludePage(page, list, /*allow_correspondence_selection=*/true),
            Exclusion::kNoAi);
}

TEST(EmDenylistTest, UserAndAdminSuffixes) {
  const Denylist list({"https://bad.com", "has space.com", "nodot",
                       "example.test.", "Example.Test"},
                      {"admin.example"});
  EXPECT_TRUE(list.Matches(GURL("https://www.example.test/a")));
  EXPECT_FALSE(list.Matches(GURL("https://notexample.test/")));
  EXPECT_TRUE(list.Matches(GURL("https://notes.admin.example/")));
  EXPECT_FALSE(list.Matches(GURL("https://bad.com/")));
  EXPECT_FALSE(HostMatchesSuffix("notchase.com", "chase.com"));
  EXPECT_TRUE(HostMatchesSuffix("www.chase.com", "chase.com"));
}

TEST(EmSwitchTest, PositiveReadIsDefaultOrOwner) {
  const SettingsRead on = ParseSettingsBody(
      200, R"({"enabled":true,"set_by":"default"})");
  EXPECT_TRUE(IsPositiveSettings(on));
  const SettingsRead owner = ParseSettingsBody(
      200, R"({"enabled":true,"set_by":"owner"})");
  EXPECT_TRUE(IsPositiveSettings(owner));
  const SettingsRead unreadable = ParseSettingsBody(
      200, R"({"enabled":true,"set_by":"unreadable"})");
  EXPECT_FALSE(IsPositiveSettings(unreadable));
  const SettingsRead off =
      ParseSettingsBody(200, R"({"enabled":false,"set_by":"owner"})");
  EXPECT_FALSE(IsPositiveSettings(off));
  EXPECT_FALSE(IsPositiveSettings(ParseSettingsBody(500, "{}")));
  EXPECT_FALSE(IsPositiveSettings(ParseSettingsBody(200, "{")));
  EXPECT_FALSE(IsPositiveSettings(
      ParseSettingsBody(200, R"({"enabled":true})")));
}

TEST(EmSwitchTest, CorrespondenceRequiresPositiveOwnerOptIn) {
  EXPECT_TRUE(
      ParseSettingsBody(
          200,
          R"({"enabled":true,"set_by":"owner","notice_correspondence":true})")
          .notice_correspondence);
  for (
      const auto* body : {
          R"({"enabled":true,"set_by":"owner"})",
          R"({"enabled":true,"set_by":"owner","notice_correspondence":"true"})",
          R"({"enabled":false,"set_by":"owner","notice_correspondence":true})",
          R"({"enabled":true,"set_by":"default","notice_correspondence":true})",
      }) {
    EXPECT_FALSE(ParseSettingsBody(200, body).notice_correspondence);
  }
}

TEST(EmSwitchTest, OffRefreshRetiresStreamWithDelayedCorrespondenceOn) {
  const auto delayed_on = ParseSettingsBody(
      200, R"({"enabled":true,"set_by":"owner","notice_correspondence":true})");
  ASSERT_TRUE(delayed_on.notice_correspondence);
  EXPECT_TRUE(CanKeepSettingsStream(delayed_on, /*binding_current=*/true));

  const auto refresh_off = ParseSettingsBody(
      200, R"({"enabled":true,"set_by":"owner","notice_correspondence":false})");
  ASSERT_TRUE(IsPositiveSettings(refresh_off));
  // Even in the same scope, a successful global refresh cannot resume from
  // this subscription. Its delayed On belongs to the retired stream epoch.
  EXPECT_FALSE(CanKeepSettingsStream(refresh_off, /*binding_current=*/true));
  EXPECT_FALSE(CanKeepSettingsStream(delayed_on, /*binding_current=*/false));
  EXPECT_FALSE(CanKeepSettingsStream(
      ParseSettingsBody(200, R"({"enabled":true,"set_by":"owner"})"),
      /*binding_current=*/true));
}

TEST(EmSelectTest, FloorClipDedupAndUtf8) {
  std::string digest;
  base::TimeTicks last;
  EXPECT_FALSE(ConsiderSelect("short", false, At(10), &last, &digest));
  EXPECT_FALSE(
      ConsiderSelect("hello world!", true, At(10), &last, &digest));
  EXPECT_FALSE(ConsiderSelect("hello \xff world", false, At(10), &last,
                              &digest));

  const std::optional<std::string> first =
      ConsiderSelect("hello world!", false, At(10), &last, &digest);
  ASSERT_TRUE(first);
  EXPECT_EQ(*first, "hello world!");
  EXPECT_FALSE(
      ConsiderSelect("hello world!", false, At(69), &last, &digest));
  const std::optional<std::string> later =
      ConsiderSelect("hello world!", false, At(70), &last, &digest);
  ASSERT_TRUE(later);

  const std::optional<std::string> other =
      ConsiderSelect("another phrase", false, At(71), &last, &digest);
  ASSERT_TRUE(other);
  EXPECT_EQ(*other, "another phrase");

  EXPECT_EQ(digest.size(), 64u);
  const std::string common = Repeat('a', 60);
  EXPECT_TRUE(ConsiderSelect(common + "one", false, At(72), &last, &digest));
  EXPECT_TRUE(ConsiderSelect(common + "two", false, At(73), &last, &digest));
  EXPECT_FALSE(ConsiderSelect(common + "two", false, At(74), &last, &digest));

  const std::optional<std::string> clipped =
      ConsiderSelect(Repeat('a', 1600), false, At(200), &last, &digest);
  ASSERT_TRUE(clipped);
  EXPECT_EQ(clipped->size(), 1500u);
}

TEST(EmDwellTest, ThresholdWindowAndEmptyUrl) {
  DwellDetector dwell;
  const std::string_view page = "https://example.com/a";
  const std::string_view other = "https://example.com/b";
  EXPECT_FALSE(dwell.Tick(true, true, base::Seconds(39), page, At(10)));
  EXPECT_FALSE(dwell.Tick(false, true, base::Seconds(40), page, At(11)));
  EXPECT_TRUE(dwell.Tick(true, true, base::Seconds(1), page, At(12)));
  EXPECT_FALSE(dwell.Tick(true, true, base::Seconds(40), page, At(20)));
  EXPECT_TRUE(dwell.Tick(true, true, base::Seconds(40), other, At(21)));
  EXPECT_TRUE(dwell.Tick(true, true, base::Seconds(40), page, At(700)));

  DwellDetector empty;
  EXPECT_FALSE(empty.Tick(true, true, base::Seconds(30), page, At(10)));
  EXPECT_FALSE(empty.Tick(true, true, base::Seconds(30), "", At(11)));
  EXPECT_FALSE(empty.Tick(true, true, base::Seconds(20), page, At(12)));
  EXPECT_TRUE(empty.Tick(true, true, base::Seconds(20), page, At(13)));
  EXPECT_FALSE(empty.Tick(true, false, base::Seconds(40), other, At(14)));
}

TEST(EmDwellTest, UncommittedFireStaysReady) {
  DwellDetector dwell;
  const std::string_view page = "https://example.com/a";
  EXPECT_FALSE(
      dwell.Tick(true, true, base::Seconds(39), page, At(10), false));
  EXPECT_TRUE(dwell.Tick(true, true, base::Seconds(1), page, At(11), false));
  EXPECT_TRUE(dwell.Tick(true, true, base::Seconds(1), page, At(12), false));
  EXPECT_TRUE(
      dwell.Tick(true, true, base::TimeDelta(), page, At(12), true));
  EXPECT_FALSE(
      dwell.Tick(true, true, base::Seconds(40), page, At(13), false));
}

TEST(EmFinishTest, OneCrossingThenStable) {
  FinishDetector finish;
  FinishSample sample;
  sample.scroll_y = 110;
  sample.doc_h = 250;
  sample.view_h = 100;
  sample.user_scroll = false;
  sample.article = true;
  sample.gesture_since_navigation = true;
  EXPECT_EQ(finish.Consider(sample, At(1)), FinishSignal::kNone);

  sample.user_scroll = true;
  EXPECT_EQ(finish.Consider(sample, At(2)), FinishSignal::kWait);
  sample.user_scroll = false;
  EXPECT_EQ(finish.Consider(sample, At(2)), FinishSignal::kWait);
  EXPECT_EQ(finish.Consider(sample, At(3)), FinishSignal::kFire);
  EXPECT_EQ(finish.Consider(sample, At(4)), FinishSignal::kNone);

  FinishDetector grew;
  sample.user_scroll = true;
  EXPECT_EQ(grew.Consider(sample, At(2)), FinishSignal::kWait);
  sample.doc_h = 500;
  sample.user_scroll = false;
  EXPECT_EQ(grew.Consider(sample, At(4)), FinishSignal::kCancel);

  FinishDetector left;
  sample.doc_h = 250;
  sample.user_scroll = true;
  EXPECT_EQ(left.Consider(sample, At(2)), FinishSignal::kWait);
  sample.scroll_y = 0;
  EXPECT_EQ(left.Consider(sample, At(4)), FinishSignal::kCancel);

  FinishDetector short_page;
  sample.scroll_y = 0;
  sample.doc_h = 150;
  sample.view_h = 100;
  sample.user_scroll = true;
  EXPECT_EQ(short_page.Consider(sample, At(2)), FinishSignal::kNone);

  FinishDetector no_article;
  sample.doc_h = 250;
  sample.scroll_y = 110;
  sample.article = false;
  EXPECT_EQ(no_article.Consider(sample, At(2)), FinishSignal::kNone);

  FinishDetector no_gesture;
  sample.article = true;
  sample.gesture_since_navigation = false;
  EXPECT_EQ(no_gesture.Consider(sample, At(2)), FinishSignal::kNone);

  FinishDetector gap;
  sample.gesture_since_navigation = true;
  sample.user_scroll = true;
  EXPECT_EQ(gap.Consider(sample, At(2)), FinishSignal::kWait);
  FinishSample zero;
  zero.article = true;
  zero.gesture_since_navigation = true;
  EXPECT_EQ(gap.Consider(zero, At(3)), FinishSignal::kWait);
  EXPECT_EQ(gap.Consider(sample, At(4)), FinishSignal::kFire);
}

TEST(EmFinishTest, UncommittedFireCanStillCancel) {
  FinishDetector finish;
  FinishSample sample;
  sample.scroll_y = 110;
  sample.doc_h = 250;
  sample.view_h = 100;
  sample.user_scroll = true;
  sample.article = true;
  sample.gesture_since_navigation = true;
  EXPECT_EQ(finish.Consider(sample, At(2)), FinishSignal::kWait);
  sample.user_scroll = false;
  EXPECT_EQ(finish.Consider(sample, At(3), false), FinishSignal::kFire);
  sample.doc_h = 500;
  EXPECT_EQ(finish.Consider(sample, At(4), false), FinishSignal::kCancel);
  sample.doc_h = 250;
  sample.user_scroll = true;
  EXPECT_EQ(finish.Consider(sample, At(5)), FinishSignal::kWait);
  sample.user_scroll = false;
  EXPECT_EQ(finish.Consider(sample, At(6)), FinishSignal::kFire);

  FinishDetector held;
  sample.doc_h = 250;
  sample.user_scroll = true;
  EXPECT_EQ(held.Consider(sample, At(2)), FinishSignal::kWait);
  sample.user_scroll = false;
  EXPECT_EQ(held.Consider(sample, At(3), false), FinishSignal::kFire);
  EXPECT_EQ(held.Consider(sample, At(3), true), FinishSignal::kFire);
  EXPECT_EQ(held.Consider(sample, At(4)), FinishSignal::kNone);
}

TEST(EmDwellClockTest, CreditsOnlyAdmittedIntervals) {
  DwellClock clock;
  EXPECT_EQ(clock.Advance(true, At(10)), base::TimeDelta());
  EXPECT_EQ(clock.Advance(true, At(11)), base::Seconds(1));
  clock.Break();
  EXPECT_EQ(clock.Advance(true, At(12)), base::TimeDelta());
  EXPECT_EQ(clock.Advance(true, At(13)), base::Seconds(1));
  EXPECT_EQ(clock.Advance(false, At(14)), base::TimeDelta());
  EXPECT_EQ(clock.Advance(true, At(15)), base::TimeDelta());
  EXPECT_EQ(clock.Advance(true, At(18)), kDwellTickCap);
  EXPECT_EQ(clock.Advance(true, At(18)), base::TimeDelta());
  EXPECT_EQ(clock.Advance(true, At(17)), base::TimeDelta());
}

TEST(EmAmbientGateTest, QuietPeriodFollowsUpload) {
  AmbientGate gate;
  const uint64_t first = gate.TryReserve(At(10));
  EXPECT_NE(first, 0u);
  EXPECT_EQ(gate.TryReserve(At(14)), 0u);
  const uint64_t second = gate.TryReserve(At(15));
  EXPECT_NE(second, 0u);
  EXPECT_NE(second, first);
  EXPECT_FALSE(gate.Owns(first));
  EXPECT_TRUE(gate.Owns(second));
  gate.NoteSent(first, At(16));
  EXPECT_TRUE(gate.Owns(second));
  gate.NoteSent(second, At(16));
  EXPECT_FALSE(gate.Owns(second));
  EXPECT_EQ(gate.TryReserve(At(20)), 0u);
  EXPECT_NE(gate.TryReserve(At(21)), 0u);

  AmbientGate early;
  const uint64_t held = early.TryReserve(At(15));
  early.NoteSent(held, At(12));
  EXPECT_EQ(early.TryReserve(At(19)), 0u);
  EXPECT_NE(early.TryReserve(At(20)), 0u);

  AmbientGate dropped;
  const uint64_t flight = dropped.TryReserve(At(10));
  dropped.Release(flight);
  EXPECT_FALSE(dropped.Owns(flight));
  EXPECT_EQ(dropped.TryReserve(At(14)), 0u);
  const uint64_t again = dropped.TryReserve(At(15));
  EXPECT_NE(again, 0u);
  dropped.Release(0);
  dropped.NoteSent(0, At(16));
  EXPECT_TRUE(dropped.Owns(again));
  EXPECT_EQ(dropped.TryReserve(At(19)), 0u);

  AmbientGate waiting;
  const uint64_t queued = waiting.TryReserve(At(10));
  waiting.HoldForUpload(queued);
  EXPECT_TRUE(waiting.Owns(queued));
  EXPECT_EQ(waiting.TryReserve(At(30)), 0u);
  waiting.NoteSent(queued, At(30));
  EXPECT_FALSE(waiting.Owns(queued));
  EXPECT_EQ(waiting.TryReserve(At(34)), 0u);
  EXPECT_NE(waiting.TryReserve(At(35)), 0u);
}

TEST(EmAmbientGateTest, OlderAttemptDoesNotReleaseNewerFlight) {
  AmbientGate gate;
  const uint64_t older = gate.TryReserve(At(10));
  ASSERT_NE(older, 0u);
  gate.HoldForUpload(older);
  base::TimeTicks ready;
  EXPECT_EQ(gate.NextAction(older, /*retried=*/false, At(10), &ready),
            AmbientAction::kSend);
  gate.NoteSent(older, At(10));
  EXPECT_EQ(gate.NextAction(0, /*retried=*/true, At(10), &ready),
            AmbientAction::kDrop);

  const uint64_t newer = gate.TryReserve(At(15));
  ASSERT_NE(newer, 0u);
  EXPECT_NE(newer, older);
  gate.HoldForUpload(newer);
  EXPECT_EQ(gate.NextAction(newer, /*retried=*/false, At(15), &ready),
            AmbientAction::kSend);

  // The older body's retry and its discard use the older id. An earlier
  // stamp does not move the newer body's clock.
  EXPECT_EQ(gate.NextAction(older, /*retried=*/true, At(16), &ready),
            AmbientAction::kRetry);
  gate.Release(older);
  EXPECT_TRUE(gate.Owns(newer));
  gate.NoteAttempt(At(14));
  EXPECT_EQ(gate.NextAction(newer, /*retried=*/false, At(15), &ready),
            AmbientAction::kSend);
  gate.NoteAttempt(At(16));
  EXPECT_TRUE(gate.Owns(newer));
  EXPECT_EQ(gate.TryReserve(At(20)), 0u);
  EXPECT_EQ(gate.NextAction(newer, /*retried=*/false, At(20), &ready),
            AmbientAction::kWait);
  EXPECT_EQ(ready, At(21));
  EXPECT_EQ(gate.UploadReadyAt(newer), At(21));
  EXPECT_EQ(gate.NextAction(older, /*retried=*/true, At(20), &ready),
            AmbientAction::kRetry);

  EXPECT_EQ(gate.NextAction(newer, /*retried=*/false, At(21), &ready),
            AmbientAction::kSend);
  gate.NoteSent(newer, At(21));
  EXPECT_FALSE(gate.Owns(newer));
  EXPECT_EQ(gate.NextAction(newer, /*retried=*/false, At(22), &ready),
            AmbientAction::kDrop);
  EXPECT_EQ(gate.TryReserve(At(25)), 0u);
  EXPECT_NE(gate.TryReserve(At(26)), 0u);
}

TEST(EmMomentTest, JsonKeepsTheContractFields) {
  const std::optional<std::string> select_json = BuildMomentJson(SelectDraft());
  ASSERT_TRUE(select_json);
  const base::DictValue select = Parse(*select_json);
  EXPECT_EQ(*select.FindString("kind"), "select");
  EXPECT_EQ(*select.FindString("selection"), "hello world!");
  EXPECT_EQ(select.FindInt("generation"), std::optional<int>(2));
  EXPECT_EQ(select.FindString("excerpt"), nullptr);
  EXPECT_FALSE(select.FindInt("dwell_ms").has_value());
  EXPECT_EQ(select.FindString("source"), nullptr);
  EXPECT_EQ(select.FindString("offer_id"), nullptr);
  EXPECT_EQ(select.FindString("loudness"), nullptr);

  MomentDraft quiet = SelectDraft();
  quiet.loudness = Loudness::kQuiet;
  const auto quiet_json = BuildMomentJson(quiet);
  ASSERT_TRUE(quiet_json);
  const auto quiet_body = Parse(*quiet_json);
  ASSERT_TRUE(quiet_body.FindString("loudness"));
  EXPECT_EQ(ParseLoudness(*quiet_body.FindString("loudness")),
            Loudness::kQuiet);
  EXPECT_FALSE(ParseLoudness("edge"));

  MomentDraft dwell = SelectDraft();
  dwell.kind = MomentKind::kDwell;
  dwell.selection.clear();
  dwell.dwell_ms = 40000;
  const std::optional<std::string> dwell_json = BuildMomentJson(dwell);
  ASSERT_TRUE(dwell_json);
  const base::DictValue dwell_body = Parse(*dwell_json);
  EXPECT_EQ(*dwell_body.FindString("kind"), "dwell");
  EXPECT_EQ(dwell_body.FindInt("dwell_ms"), std::optional<int>(40000));
  EXPECT_EQ(dwell_body.FindString("excerpt"), nullptr);
  EXPECT_EQ(dwell_body.FindString("selection"), nullptr);
  EXPECT_EQ(dwell_body.FindString("source"), nullptr);

  dwell.dwell_ms = 39999;
  EXPECT_FALSE(BuildMomentJson(dwell));
  dwell.dwell_ms = 40000;
  dwell.selection = "hello world!";
  EXPECT_FALSE(BuildMomentJson(dwell));

  MomentDraft done = SelectDraft();
  done.kind = MomentKind::kArticleDone;
  done.selection.clear();
  const std::optional<std::string> done_json = BuildMomentJson(done);
  ASSERT_TRUE(done_json);
  const base::DictValue done_body = Parse(*done_json);
  EXPECT_EQ(*done_body.FindString("kind"), "article_done");
  EXPECT_EQ(done_body.FindString("excerpt"), nullptr);
  EXPECT_EQ(done_body.FindString("selection"), nullptr);
  EXPECT_FALSE(done_body.FindInt("dwell_ms").has_value());
  done.dwell_ms = 40000;
  EXPECT_FALSE(BuildMomentJson(done));

  MomentDraft over = SelectDraft();
  over.selection = Repeat('b', 1501);
  EXPECT_FALSE(BuildMomentJson(over));
}

TEST(EmMomentTest, VisibleExcerptIsBoundedAndAmbientOnly) {
  MomentDraft draft = SelectDraft();
  draft.excerpt = "visible words";
  EXPECT_FALSE(BuildMomentJson(draft));

  draft.kind = MomentKind::kArticleDone;
  draft.selection.clear();
  const auto sample = BuildMomentJson(draft);
  ASSERT_TRUE(sample);
  const auto body = Parse(*sample);
  ASSERT_TRUE(body.FindString("excerpt"));
  EXPECT_EQ(*body.FindString("excerpt"), "visible words");

  draft.excerpt = std::string(4001, 'a');
  EXPECT_FALSE(BuildMomentJson(draft));
  draft.excerpt = "line\nmarker";
  EXPECT_FALSE(BuildMomentJson(draft));
  draft.excerpt = "visible words";
  draft.url = "https://example.com/article?session=private";
  EXPECT_FALSE(BuildMomentJson(draft));
}

TEST(EmMomentTest, TerminalVideoPositionIsRequiredAndKindSpecific) {
  MomentDraft video = SelectDraft();
  video.kind = MomentKind::kVideoEnded;
  video.selection.clear();
  EXPECT_FALSE(BuildMomentJson(video));
  video.video_position_ms = 107400;
  const auto json = BuildMomentJson(video);
  ASSERT_TRUE(json);
  const auto body = Parse(*json);
  EXPECT_EQ(*body.FindString("kind"), "video_ended");
  EXPECT_EQ(body.FindInt("video_position_ms"), 107400);
  EXPECT_FALSE(body.Find("selection"));
  EXPECT_FALSE(body.Find("excerpt"));

  video.video_position_ms = kMaxVideoPositionMs + 1;
  EXPECT_FALSE(BuildMomentJson(video));
  video.video_position_ms = 107400;
  video.kind = MomentKind::kArticleDone;
  EXPECT_FALSE(BuildMomentJson(video));
}

TEST(EmMomentTest, VideoCaptionIsOptionalGenericContent) {
  MomentDraft video = SelectDraft();
  video.kind = MomentKind::kVideoEnded;
  video.selection.clear();
  video.video_position_ms = 12000;
  video.url = "https://example.org/watch";
  video.excerpt = "Welcome to the planetarium.";
  const auto json = BuildMomentJson(video);
  ASSERT_TRUE(json);
  const auto body = Parse(*json);
  EXPECT_EQ(*body.FindString("excerpt"), video.excerpt);
  EXPECT_EQ(body.FindInt("video_position_ms"), 12000);
  EXPECT_FALSE(body.Find("video_captions"));

  video.excerpt = Repeat('x', kMaxVisibleExcerptBytes + 1);
  EXPECT_FALSE(BuildMomentJson(video));
  video.excerpt = "bad\ncaption";
  EXPECT_FALSE(BuildMomentJson(video));
  video.excerpt = "Public captions";
  video.url = "https://example.org/watch?private=42";
  EXPECT_FALSE(BuildMomentJson(video));
  video.url = "http://example.org/watch";
  EXPECT_FALSE(BuildMomentJson(video));
}

TEST(EmMomentTest, CorrespondenceOpenCarriesOnlyTheExactOrigin) {
  MomentDraft notice = SelectDraft();
  notice.title.clear();
  notice.selection.clear();
  notice.url = "https://mail.google.com/";
  notice.kind = MomentKind::kEmailOpened;
  const auto email = BuildMomentJson(notice);
  ASSERT_TRUE(email);
  const auto body = Parse(*email);
  EXPECT_EQ(*body.FindString("kind"), "email_opened");
  EXPECT_EQ(*body.FindString("url"), notice.url);
  EXPECT_FALSE(body.Find("selection"));
  EXPECT_FALSE(body.Find("excerpt"));
  notice.url = "https://mail.google.com/mail/u/0/";
  EXPECT_FALSE(BuildMomentJson(notice));
  notice.kind = MomentKind::kChatOpened;
  notice.url = "https://web.whatsapp.com/";
  ASSERT_TRUE(BuildMomentJson(notice));
  notice.title = "A private conversation";
  EXPECT_FALSE(BuildMomentJson(notice));
  notice.title.clear();
  notice.selection = "A private message";
  EXPECT_FALSE(BuildMomentJson(notice));
}

TEST(EmMomentTest, ClassifyAndQueue) {
  EXPECT_EQ(ClassifyIngress(net::OK, 202), IngressDisposition::kAccept);
  EXPECT_EQ(ClassifyIngress(net::ERR_FAILED, 0), IngressDisposition::kRetry);
  EXPECT_EQ(ClassifyIngress(net::OK, 429), IngressDisposition::kRetry);
  EXPECT_EQ(ClassifyIngress(net::OK, 503), IngressDisposition::kRetry);
  EXPECT_EQ(ClassifyIngress(net::OK, 400), IngressDisposition::kDrop);
  EXPECT_EQ(ClassifyIngress(net::OK, 401), IngressDisposition::kDrop);
  EXPECT_EQ(ClassifyIngress(net::OK, 403), IngressDisposition::kDrop);
  EXPECT_EQ(ClassifyIngress(net::OK, 409), IngressDisposition::kDrop);
  EXPECT_EQ(IngressErrorCode(R"({"error":"em_disabled"})"), "em_disabled");
  EXPECT_TRUE(IngressErrorCode("nope").empty());

  MomentQueue queue;
  for (int i = 0; i < 8; ++i) {
    QueuedMoment item;
    item.tab_id = i < 3 ? "tab-a" : "tab-b";
    item.moment_id = "m" + std::to_string(i);
    item.body = "body";
    EXPECT_TRUE(queue.Push(std::move(item)));
  }
  QueuedMoment extra;
  extra.tab_id = "tab-c";
  extra.moment_id = "m8";
  extra.body = "overflow";
  EXPECT_FALSE(queue.Push(std::move(extra)));
  EXPECT_EQ(queue.size(), 8u);
  queue.DropTab("tab-a");
  EXPECT_EQ(queue.size(), 5u);
  queue.DropAll();
  EXPECT_TRUE(queue.empty());

  EXPECT_FALSE(BuildRevokeJson("tab", -1, "nope", false));
  const std::optional<std::string> all =
      BuildRevokeJson("", 0, "em_off", true);
  ASSERT_TRUE(all);
  const base::DictValue all_body = Parse(*all);
  EXPECT_EQ(all_body.FindBool("all"), std::optional<bool>(true));
  EXPECT_EQ(*all_body.FindString("reason"), "em_off");
  EXPECT_EQ(all_body.FindString("tab_id"), nullptr);

  const std::optional<std::string> one =
      BuildRevokeJson("tabid123456", 4, "navigated", false);
  ASSERT_TRUE(one);
  const base::DictValue one_body = Parse(*one);
  EXPECT_EQ(*one_body.FindString("tab_id"), "tabid123456");
  EXPECT_EQ(one_body.FindInt("generation"), std::optional<int>(4));
  EXPECT_FALSE(one_body.FindBool("all").has_value());
}

TEST(EmAdmitTest, LoopbackScopeOnly) {
  std::optional<Caller> ok = AdmitCaller(GURL("http://127.0.0.1:3002/"),
                                         "sekret", "owner-1", "ws_1");
  ASSERT_TRUE(ok);
  EXPECT_EQ(ok->bearer, "sekret");
  EXPECT_EQ(ok->principal, "owner-1");
  EXPECT_EQ(ok->workspace, "ws_1");
  EXPECT_TRUE(IsLoopbackEngine(ok->origin));

  EXPECT_TRUE(AdmitCaller(GURL("http://[::1]:3002/"), "sekret", "owner-1",
                          "ws_1"));
  EXPECT_FALSE(AdmitCaller(GURL("https://engine.example/"), "sekret",
                           "owner-1", "ws_1"));
  EXPECT_FALSE(AdmitCaller(GURL("http://localhost:3002/"), "sekret", "owner-1",
                           "ws_1"));
  EXPECT_FALSE(AdmitCaller(GURL("http://127.0.0.1:3002/"), "", "owner-1",
                           "ws_1"));
  EXPECT_FALSE(AdmitCaller(GURL("http://127.0.0.1:3002/"), "sekret", "own\ner",
                           "ws_1"));
  EXPECT_FALSE(AdmitCaller(GURL("http://user:pw@127.0.0.1:3002/"), "sekret",
                           "owner-1", "ws_1"));
  EXPECT_FALSE(AdmitCaller(GURL("http://127.0.0.1:3002/"), "sekret", "a:b",
                           "ws_1"));
}

TEST(EmPageTest, BrowserExclusionsWin) {
  const Denylist list({}, {});
  PageFacts incognito = PublicPage("https://example.com/");
  incognito.off_the_record = true;
  EXPECT_EQ(ExcludePage(incognito, list), Exclusion::kIncognito);
  EXPECT_EQ(ExcludePage(PublicPage("file:///tmp/a"), list), Exclusion::kScheme);
  EXPECT_EQ(ExcludePage(PublicPage("chrome://settings/"), list),
            Exclusion::kScheme);
  EXPECT_EQ(ExcludePage(PublicPage("http://10.1.2.3/"), list),
            Exclusion::kPrivateHost);
  EXPECT_EQ(ExcludePage(PublicPage("https://www.chase.com/"), list),
            Exclusion::kSensitive);
  EXPECT_EQ(ExcludePage(PublicPage("https://example.com/a"), list),
            Exclusion::kNone);
  EXPECT_EQ(ExcludePage(PublicPage("http://intranet/"), list),
            Exclusion::kPrivateHost);
  PageFacts unverified = PublicPage("https://example.com/a");
  unverified.network_public = false;
  EXPECT_EQ(ExcludePage(unverified, list), Exclusion::kPrivateHost);
  EXPECT_EQ(ExcludePage(PublicPage("https://www.google.com/"), list),
            Exclusion::kNone);

  PageFacts devtools = PublicPage("https://example.com/");
  devtools.devtools = true;
  EXPECT_EQ(ExcludePage(devtools, list), Exclusion::kDevTools);
}

TEST(EmPageTest, ExcerptRequiresAnExplicitStaticPublicArticleResponse) {
  const GURL article("https://www.rfc-editor.org/rfc/rfc9110.html");
  auto headers = [](std::string_view cache_policy, std::string_view csp,
                    std::string_view vary) {
    return net::HttpResponseHeaders::Builder(net::HttpVersion(1, 1), "200 OK")
        .AddHeader("Content-Type", "text/html; charset=utf-8")
        .AddHeader("Cache-Control", cache_policy)
        .AddHeader("Content-Security-Policy", csp)
        .AddHeader("Vary", vary)
        .Build();
  };
  constexpr std::string_view kPublic = "public, s-maxage=3600";
  constexpr std::string_view kStatic = "default-src 'none'";
  EXPECT_TRUE(IsPublicStaticArticleResponse(
      article, *headers(kPublic, kStatic, "Accept-Encoding")));
  for (const auto* policy : {"private, public, s-maxage=3600", "public",
                             "public, s-maxage=0", "public, s-maxage=5, s-maxage=10"}) {
    EXPECT_FALSE(IsPublicStaticArticleResponse(
        article, *headers(policy, kStatic, "Accept-Encoding")));
  }
  EXPECT_FALSE(IsPublicStaticArticleResponse(
      article, *headers(kPublic, kStatic, "Cookie")));
  EXPECT_FALSE(IsPublicStaticArticleResponse(
      article, *headers(kPublic, "default-src 'none'; script-src-elem 'self'",
                        "Accept-Encoding")));
  EXPECT_FALSE(IsPublicStaticArticleResponse(
      GURL("https://www.rfc-editor.org/rfc/rfc9110.html?view=preview"),
      *headers(kPublic, kStatic, "Accept-Encoding")));
}

TEST(EmPageTest, CaptionCannotAuthorizeASignedInEmbeddingDocument) {
  const GURL player("https://example.org/public-video.html");
  const auto public_document =
      net::HttpResponseHeaders::Builder(net::HttpVersion(1, 1), "200 OK")
          .AddHeader("Content-Type", "text/html")
          .AddHeader("Cache-Control", "public, s-maxage=3600")
          .AddHeader("Content-Security-Policy",
                     "default-src 'none'; media-src 'self'")
          .Build();
  EXPECT_TRUE(
      IsPublicCaptionDocumentResponse(player, *public_document, true));
  // Identical URL, public response directives and a separately eligible VTT
  // track cannot override a credentialed top-level navigation.
  EXPECT_FALSE(
      IsPublicCaptionDocumentResponse(player, *public_document, false));

  const auto personalized_document =
      net::HttpResponseHeaders::Builder(net::HttpVersion(1, 1), "200 OK")
          .AddHeader("Content-Type", "text/html")
          .AddHeader("Cache-Control", "public, s-maxage=3600")
          .AddHeader("Vary", "Cookie")
          .AddHeader("Content-Security-Policy",
                     "default-src 'none'; media-src 'self'")
          .Build();
  EXPECT_FALSE(
      IsPublicCaptionDocumentResponse(player, *personalized_document, true));
}

TEST(EmTextTest, RefusesInvalidUtf8) {
  EXPECT_FALSE(CleanClip("bad\xff", 20));
  EXPECT_FALSE(ScalarCount("bad\xff"));
  const std::optional<std::string> clipped = CleanClip("a\nb", 10);
  ASSERT_TRUE(clipped);
  EXPECT_EQ(*clipped, "ab");
  const std::optional<std::string> tab = CleanClip("a\tb", 10);
  ASSERT_TRUE(tab);
  EXPECT_EQ(*tab, "ab");
  EXPECT_TRUE(IsOpaqueId(NewOpaqueId("tab")));
}

TEST(EmTextTest, MapsBreaksToOneSpace) {
  const std::optional<std::string> line =
      CleanClip("a\nb", 10, CleanBreaks::kSpace);
  ASSERT_TRUE(line);
  EXPECT_EQ(*line, "a b");
  EXPECT_FALSE(HasControlScalar(*line));

  const std::optional<std::string> crlf =
      CleanClip("a\r\n\r\nb", 10, CleanBreaks::kSpace);
  ASSERT_TRUE(crlf);
  EXPECT_EQ(*crlf, "a b");

  const std::optional<std::string> tab =
      CleanClip("a\tb", 10, CleanBreaks::kSpace);
  ASSERT_TRUE(tab);
  EXPECT_EQ(*tab, "a b");

  const std::optional<std::string> nel =
      CleanClip("a\xC2\x85" "b", 10, CleanBreaks::kSpace);
  ASSERT_TRUE(nel);
  EXPECT_EQ(*nel, "a b");
  const std::optional<std::string> separators = CleanClip(
      "a\xE2\x80\xA8" "b\xE2\x80\xA9" "c", 10, CleanBreaks::kSpace);
  ASSERT_TRUE(separators);
  EXPECT_EQ(*separators, "a b c");

  const std::optional<std::string> trimmed =
      CleanClip("\n\ta\r\n", 10, CleanBreaks::kSpace);
  ASSERT_TRUE(trimmed);
  EXPECT_EQ(*trimmed, "a");

  const std::optional<std::string> other =
      CleanClip("a\x01" "b\v" "c", 10, CleanBreaks::kSpace);
  ASSERT_TRUE(other);
  EXPECT_EQ(*other, "abc");

  const std::optional<std::string> capped =
      CleanClip("a\nbc", 3, CleanBreaks::kSpace);
  ASSERT_TRUE(capped);
  EXPECT_EQ(*capped, "a b");

  EXPECT_FALSE(CleanClip("a\n\xff", 10, CleanBreaks::kSpace));
}

TEST(EverydayMagicSelectionResultTest, ProjectsOnlyTheOfferDisplay) {
  const auto result = ParseSelectionResult("offer", R"({
    "offer": {"id":"o_1","moment_id":"m_1","family":"deeper","line":"One idea",
      "placement":"chip","scores":{"surprise":1,"relevance":1},
      "source_text":"private source","source_title":"private title"}
  })");
  ASSERT_TRUE(result);
  EXPECT_EQ(result->moment_id, "m_1");
  ASSERT_TRUE(result->offer);
  EXPECT_EQ(result->offer->line, "One idea");
  EXPECT_DOUBLE_EQ(result->offer->score, 0.6);
  EXPECT_TRUE(result->offer->rare);
  EXPECT_EQ(result->offer->placement, SelectionPlacement::kChip);
  EXPECT_FALSE(ParseSelectionResult("offer", R"({
    "offer": {"id":"o_1","moment_id":"m_1","family":"deeper","line":"One idea",
      "placement":"edge","scores":{}}
  })"));
  EXPECT_FALSE(ParseSelectionResult("moments", R"({"moment_id":"m_1"})"));
}

TEST(EverydayMagicSelectionResultTest, KeepsHoldSeparateFromNoResult) {
  const auto held = ParseSelectionResult("consent_needed",
                                         R"({"moment_id":"m_1","kind":"health"})");
  ASSERT_TRUE(held);
  EXPECT_EQ(held->stage, SelectionStage::kWaitingForConsent);
  EXPECT_FALSE(ParseSelectionResult(
      "gate", R"({"moment_id":"m_1","verdict":{"worth":false,"sensitive":true}})"));
  EXPECT_FALSE(ParseSelectionResult("consent",
                                    R"({"moment_id":"m_1","allowed":true})"));
  const auto empty =
      ParseSelectionResult("budget", R"({"moment_id":"m_1","placement":null})");
  ASSERT_TRUE(empty);
  EXPECT_EQ(empty->stage, SelectionStage::kEmpty);
}

TEST(EverydayMagicSelectionResultTest, ProjectsOneVerifiedSavedConnection) {
  constexpr std::string_view kOffer = R"({
    "offer": {"id":"o_2","moment_id":"m_1","thread_id":"t_1","family":"connect","line":"Compare the examples",
      "placement":"chip","scores":{"surprise":0.95,"relevance":0.9,"confidence":0.8},
      "memory_used":[" ","Saved example","Other detail"]}
  })";
  const auto result = ParseSelectionResult("offer", kOffer);
  ASSERT_TRUE(result && result->offer);
  EXPECT_EQ(result->offer->saved_context, "Saved example");
  EXPECT_TRUE(result->offer->connection_extra);

  std::string private_offer(kOffer);
  private_offer.insert(private_offer.find("\"memory_used\""),
                       "\"private_comms\":true,");
  const auto hidden = ParseSelectionResult("offer", private_offer);
  ASSERT_TRUE(hidden && hidden->offer);
  EXPECT_TRUE(hidden->offer->private_offer);
  EXPECT_TRUE(hidden->offer->saved_context.empty());
  EXPECT_FALSE(hidden->offer->connection_extra);
}

TEST(EverydayMagicSelectionResultTest,
     KeepsOnlyCompletePublicChipMeasurements) {
  constexpr std::string_view kOffer = R"({
    "offer": {
      "id":"o_3","moment_id":"m_7","family":"deeper","line":"The clamp fits",
      "placement":"chip","render":"card","scores":{},
      "source_measurements":{
        "selection_sha256":"012345678901234567890123456789012345678901234567890123456789abcd",
        "tab_generation":4,
        "selected":{"source_id":"spec_1","label":"Product specifications","value":"5 cm"},
        "saved":{"source_id":"memory:desk","label":"Saved desk edge","value":"3.5 cm"}
      }
    }
  })";
  const auto result = ParseSelectionResult("offer", kOffer);
  ASSERT_TRUE(result && result->offer && result->offer->measurements);
  const auto& proof = *result->offer->measurements;
  EXPECT_EQ(proof.generation, 4);
  EXPECT_EQ(proof.selected.value, "5 cm");
  EXPECT_EQ(proof.saved.value, "3.5 cm");

  std::string private_offer(kOffer);
  private_offer.insert(private_offer.find("\"source_measurements\""),
                       "\"sensitive\":true,");
  const auto private_result = ParseSelectionResult("offer", private_offer);
  ASSERT_TRUE(private_result && private_result->offer);
  EXPECT_FALSE(private_result->offer->measurements);

  std::string reuse(kOffer);
  reuse.replace(reuse.find("memory:desk"),
                std::string_view("memory:desk").size(), "spec_1");
  const auto reused_result = ParseSelectionResult("offer", reuse);
  ASSERT_TRUE(reused_result && reused_result->offer);
  EXPECT_FALSE(reused_result->offer->measurements);
}

}  // namespace magican::em
