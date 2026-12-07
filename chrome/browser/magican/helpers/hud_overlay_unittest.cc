// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/hud_overlay.h"

#include "base/test/bind.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::helpers {
namespace {

scoped_refptr<HudOverlay> ServingOverlay() {
  auto overlay = base::MakeRefCounted<HudOverlay>();
  overlay->SetServing(true);
  return overlay;
}

bool ShowUntilFinished(HudOverlay* overlay,
                       std::optional<OverlayFrame>* sent,
                       bool accepted) {
  bool reported = false;
  overlay->Show(base::BindLambdaForTesting([&](bool ok) { reported = ok; }),
                base::BindLambdaForTesting([&] {
                  auto frame = overlay->Take();
                  ASSERT_TRUE(frame);
                  if (sent) {
                    *sent = frame;
                  }
                  overlay->Finish(accepted);
                }));
  return reported;
}

}  // namespace

TEST(HudOverlayTest, LaunchDoesNotAcquire) {
  auto overlay = base::MakeRefCounted<HudOverlay>();
  bool reported = true;
  bool woke = false;
  overlay->Show(base::BindLambdaForTesting([&](bool ok) { reported = ok; }),
                base::BindLambdaForTesting([&] { woke = true; }));
  EXPECT_FALSE(reported);
  EXPECT_FALSE(woke);
  EXPECT_FALSE(overlay->Take());
  EXPECT_TRUE(overlay->held_lease().empty());
}

TEST(HudOverlayTest, ShowAcquiresOverlayOnItsOwnLease) {
  auto overlay = ServingOverlay();
  std::optional<OverlayFrame> sent;
  EXPECT_TRUE(ShowUntilFinished(overlay.get(), &sent, true));
  ASSERT_TRUE(sent);
  EXPECT_EQ(sent->verb, OverlayFrame::Verb::kAcquire);
  EXPECT_EQ(OverlayMethod(*sent), "surface.acquire");
  const base::DictValue body = OverlayRequestBody(*sent);
  EXPECT_EQ(*body.FindString("label"), "overlay");
  EXPECT_EQ(*body.FindString("lease"), sent->lease);
  EXPECT_FALSE(body.contains("owner"));
  EXPECT_FALSE(body.contains("hidden"));
  EXPECT_EQ(overlay->held_lease(), sent->lease);

  bool again = false;
  bool woke = false;
  overlay->Show(base::BindLambdaForTesting([&](bool ok) { again = ok; }),
                base::BindLambdaForTesting([&] { woke = true; }));
  EXPECT_TRUE(again);
  EXPECT_FALSE(woke);
  EXPECT_FALSE(overlay->Take());
  EXPECT_EQ(overlay->held_lease(), sent->lease);
}

TEST(HudOverlayTest, HideReleasesThatLeaseAndTheNextShowMintsAnother) {
  auto overlay = ServingOverlay();
  std::optional<OverlayFrame> first;
  ASSERT_TRUE(ShowUntilFinished(overlay.get(), &first, true));

  std::optional<OverlayFrame> released;
  overlay->Hide(base::BindLambdaForTesting([&] {
    released = overlay->Take();
    ASSERT_TRUE(released);
    overlay->Finish(true);
  }));
  ASSERT_TRUE(released);
  EXPECT_EQ(released->verb, OverlayFrame::Verb::kRelease);
  EXPECT_EQ(released->lease, first->lease);
  EXPECT_EQ(OverlayMethod(*released), "surface.release");
  EXPECT_EQ(*OverlayRequestBody(*released).FindString("label"), "overlay");
  EXPECT_TRUE(overlay->held_lease().empty());

  std::optional<OverlayFrame> second;
  ASSERT_TRUE(ShowUntilFinished(overlay.get(), &second, true));
  EXPECT_NE(second->lease, first->lease);
}

TEST(HudOverlayTest, HideWithoutAWindowDoesNotSend) {
  auto overlay = ServingOverlay();
  bool woke = false;
  overlay->Hide(base::BindLambdaForTesting([&] { woke = true; }));
  EXPECT_FALSE(woke);
  EXPECT_FALSE(overlay->Take());
  EXPECT_TRUE(overlay->held_lease().empty());
}

TEST(HudOverlayTest, AReleaseRefusalKeepsTheLease) {
  auto overlay = ServingOverlay();
  ASSERT_TRUE(ShowUntilFinished(overlay.get(), nullptr, true));
  const std::string held = overlay->held_lease();
  overlay->Hide(base::BindLambdaForTesting([&] {
    ASSERT_TRUE(overlay->Take());
    overlay->Finish(false);
  }));
  EXPECT_EQ(overlay->held_lease(), held);
  EXPECT_FALSE(overlay->Take());
}

TEST(HudOverlayTest, ARefusalDoesNotHoldTheWindow) {
  auto overlay = ServingOverlay();
  EXPECT_FALSE(ShowUntilFinished(overlay.get(), nullptr, false));
  EXPECT_TRUE(overlay->held_lease().empty());
}

TEST(HudOverlayTest, ADeadAttemptDropsTheLease) {
  auto overlay = ServingOverlay();
  ASSERT_TRUE(ShowUntilFinished(overlay.get(), nullptr, true));
  overlay->Abandon();
  EXPECT_TRUE(overlay->held_lease().empty());
  bool reported = true;
  overlay->Show(base::BindLambdaForTesting([&](bool ok) { reported = ok; }),
                {});
  EXPECT_FALSE(reported);
  EXPECT_FALSE(overlay->Take());
}

TEST(HudOverlayTest, HideBeforeTheWorkerTakesCancelsTheShow) {
  auto overlay = ServingOverlay();
  bool reported = true;
  overlay->Show(base::BindLambdaForTesting([&](bool ok) { reported = ok; }),
                {});
  overlay->Hide({});
  EXPECT_FALSE(reported);
  EXPECT_FALSE(overlay->Take());
  EXPECT_TRUE(overlay->held_lease().empty());
}

TEST(HudOverlayTest, HideDuringAcquireReleasesTheAcceptedWindow) {
  auto overlay = ServingOverlay();
  std::optional<OverlayFrame> sent;
  std::optional<bool> reported;
  overlay->Show(base::BindLambdaForTesting([&](bool ok) { reported = ok; }),
                base::BindLambdaForTesting([&] { sent = overlay->Take(); }));
  ASSERT_TRUE(sent);
  EXPECT_FALSE(reported.has_value());
  overlay->Hide({});
  EXPECT_FALSE(reported.has_value());
  overlay->Finish(true);
  ASSERT_TRUE(reported.has_value());
  EXPECT_FALSE(*reported);
  EXPECT_EQ(overlay->held_lease(), sent->lease);
  const auto release = overlay->Take();
  ASSERT_TRUE(release);
  EXPECT_EQ(release->verb, OverlayFrame::Verb::kRelease);
  EXPECT_EQ(release->lease, sent->lease);
  EXPECT_EQ(overlay->held_lease(), sent->lease);
  overlay->Finish(true);
  EXPECT_TRUE(overlay->held_lease().empty());
  EXPECT_FALSE(overlay->Take());
}

TEST(HudOverlayTest, ARefusedCompensatingReleaseKeepsTheLease) {
  auto overlay = ServingOverlay();
  std::optional<OverlayFrame> sent;
  std::optional<bool> reported;
  overlay->Show(base::BindLambdaForTesting([&](bool ok) { reported = ok; }),
                base::BindLambdaForTesting([&] { sent = overlay->Take(); }));
  ASSERT_TRUE(sent);
  overlay->Hide({});
  overlay->Finish(true);
  ASSERT_TRUE(reported.has_value());
  EXPECT_FALSE(*reported);
  EXPECT_EQ(overlay->held_lease(), sent->lease);

  const auto release = overlay->Take();
  ASSERT_TRUE(release);
  EXPECT_EQ(release->verb, OverlayFrame::Verb::kRelease);
  EXPECT_EQ(release->lease, sent->lease);
  overlay->Finish(false);
  EXPECT_EQ(overlay->held_lease(), sent->lease);
  EXPECT_FALSE(overlay->Take());

  bool showed = false;
  bool woke = false;
  overlay->Show(base::BindLambdaForTesting([&](bool ok) { showed = ok; }),
                base::BindLambdaForTesting([&] { woke = true; }));
  EXPECT_TRUE(showed);
  EXPECT_FALSE(woke);
  EXPECT_FALSE(overlay->Take());
  EXPECT_EQ(overlay->held_lease(), sent->lease);

  std::optional<OverlayFrame> retry;
  overlay->Hide(base::BindLambdaForTesting([&] { retry = overlay->Take(); }));
  ASSERT_TRUE(retry);
  EXPECT_EQ(retry->verb, OverlayFrame::Verb::kRelease);
  EXPECT_EQ(retry->lease, sent->lease);
  overlay->Finish(true);
  EXPECT_TRUE(overlay->held_lease().empty());
}

TEST(HudOverlayTest, ALateFinishAfterAbandonDoesNotHold) {
  auto overlay = ServingOverlay();
  std::optional<OverlayFrame> sent;
  bool reported = true;
  overlay->Show(base::BindLambdaForTesting([&](bool ok) { reported = ok; }),
                base::BindLambdaForTesting([&] { sent = overlay->Take(); }));
  ASSERT_TRUE(sent);
  overlay->Abandon();
  EXPECT_FALSE(reported);
  overlay->Finish(true);
  EXPECT_TRUE(overlay->held_lease().empty());
  EXPECT_FALSE(overlay->Take());
}

}  // namespace magican::helpers
