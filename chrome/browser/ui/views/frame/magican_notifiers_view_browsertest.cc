// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/magican_notifiers_view.h"

#include <array>

#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/test/base/in_process_browser_test.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"

using MagicanNotifiersViewBrowserTest = InProcessBrowserTest;

IN_PROC_BROWSER_TEST_F(MagicanNotifiersViewBrowserTest,
                       ClipToPageAndRejectOtherDocuments) {
  magican::MagicanNotifiersView overlay(browser()->profile());
  overlay.SetPageArea(gfx::Rect(210, 90, 650, 640), 800,
                      /*presentation=*/false);
  EXPECT_EQ(gfx::Rect(210, 100, 650, 616), overlay.bounds());
  EXPECT_FALSE(overlay.GetVisible());
  EXPECT_FALSE(overlay.HitTestPoint(gfx::Point(500, 40)));

  auto* page = browser()->tab_strip_model()->GetActiveWebContents();
  ASSERT_TRUE(page);
  auto* frame = page->GetPrimaryMainFrame();
  ASSERT_TRUE(frame);
  ASSERT_FALSE(overlay.CanBind(*frame));
  const std::array regions = {gfx::Rect(400, 0, 250, 40)};
  EXPECT_FALSE(overlay.SetHitRegions(*frame, overlay.revision(), regions));

  const uint32_t initial_revision = overlay.revision();
  overlay.SetPageArea(gfx::Rect(210, 90, 650, 200), 800,
                      /*presentation=*/false);
  EXPECT_EQ(gfx::Rect(210, 100, 650, 190), overlay.bounds());
  EXPECT_NE(initial_revision, overlay.revision());

  const uint32_t revision_before_presentation = overlay.revision();
  overlay.SetPageArea(gfx::Rect(210, 90, 650, 200), 800,
                      /*presentation=*/true);
  EXPECT_NE(revision_before_presentation, overlay.revision());
  EXPECT_FALSE(overlay.GetVisible());
}
