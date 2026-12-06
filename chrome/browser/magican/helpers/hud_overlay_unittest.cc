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

}  // namespace

TEST(HudOverlayTest, LaunchDoesNotAcquire) {
  auto overlay = base::MakeRefCounted<HudOverlay>();
  EXPECT_FALSE(overlay->Acquire({}));
  EXPECT_FALSE(overlay->Take());
  EXPECT_TRUE(overlay->held_lease().empty());
}

TEST(HudOverlayTest, ShowAcquiresOverlayOnItsOwnLease) {
  auto overlay = ServingOverlay();
  std::optional<OverlayFrame> sent;
  EXPECT_TRUE(overlay->Acquire(base::BindLambdaForTesting([&] {
    sent = overlay->Take();
    ASSERT_TRUE(sent);
    overlay->Finish(true);
  })));
  ASSERT_TRUE(sent);
  EXPECT_EQ(sent->verb, OverlayFrame::Verb::kAcquire);
  EXPECT_EQ(OverlayMethod(*sent), "surface.acquire");
  const base::DictValue body = OverlayRequestBody(*sent);
  EXPECT_EQ(*body.FindString("label"), "overlay");
  EXPECT_EQ(*body.FindString("lease"), sent->lease);
  EXPECT_FALSE(body.contains("owner"));
  EXPECT_FALSE(body.contains("hidden"));
  EXPECT_EQ(overlay->held_lease(), sent->lease);

  EXPECT_TRUE(overlay->Acquire({}));
  EXPECT_FALSE(overlay->Take());
  EXPECT_EQ(overlay->held_lease(), sent->lease);
}

TEST(HudOverlayTest, HideReleasesThatLeaseAndTheNextShowMintsAnother) {
  auto overlay = ServingOverlay();
  std::string first;
  ASSERT_TRUE(overlay->Acquire(base::BindLambdaForTesting([&] {
    auto sent = overlay->Take();
    ASSERT_TRUE(sent);
    first = sent->lease;
    overlay->Finish(true);
  })));

  std::optional<OverlayFrame> released;
  overlay->Release(base::BindLambdaForTesting([&] {
    released = overlay->Take();
    ASSERT_TRUE(released);
    overlay->Finish(true);
  }));
  ASSERT_TRUE(released);
  EXPECT_EQ(released->verb, OverlayFrame::Verb::kRelease);
  EXPECT_EQ(released->lease, first);
  EXPECT_EQ(OverlayMethod(*released), "surface.release");
  EXPECT_EQ(*OverlayRequestBody(*released).FindString("label"), "overlay");
  EXPECT_TRUE(overlay->held_lease().empty());

  std::string second;
  ASSERT_TRUE(overlay->Acquire(base::BindLambdaForTesting([&] {
    auto sent = overlay->Take();
    ASSERT_TRUE(sent);
    second = sent->lease;
    overlay->Finish(true);
  })));
  EXPECT_NE(second, first);
}

TEST(HudOverlayTest, HideWithoutAWindowDoesNotSend) {
  auto overlay = ServingOverlay();
  overlay->Release({});
  EXPECT_FALSE(overlay->Take());
  EXPECT_TRUE(overlay->held_lease().empty());
}

TEST(HudOverlayTest, AReleaseRefusalKeepsTheLease) {
  auto overlay = ServingOverlay();
  ASSERT_TRUE(overlay->Acquire(base::BindLambdaForTesting([&] {
    ASSERT_TRUE(overlay->Take());
    overlay->Finish(true);
  })));
  const std::string held = overlay->held_lease();
  overlay->Release(base::BindLambdaForTesting([&] {
    ASSERT_TRUE(overlay->Take());
    overlay->Finish(false);
  }));
  EXPECT_EQ(overlay->held_lease(), held);
  EXPECT_FALSE(overlay->Take());
}

TEST(HudOverlayTest, ARefusalDoesNotHoldTheWindow) {
  auto overlay = ServingOverlay();
  EXPECT_FALSE(overlay->Acquire(base::BindLambdaForTesting([&] {
    ASSERT_TRUE(overlay->Take());
    overlay->Finish(false);
  })));
  EXPECT_TRUE(overlay->held_lease().empty());
}

TEST(HudOverlayTest, ADeadAttemptDropsTheLease) {
  auto overlay = ServingOverlay();
  ASSERT_TRUE(overlay->Acquire(base::BindLambdaForTesting([&] {
    ASSERT_TRUE(overlay->Take());
    overlay->Finish(true);
  })));
  overlay->Abandon();
  EXPECT_TRUE(overlay->held_lease().empty());
  EXPECT_FALSE(overlay->Acquire({}));
  EXPECT_FALSE(overlay->Take());
}

}  // namespace magican::helpers
