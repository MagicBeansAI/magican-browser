// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/magican_quick_box.h"

#include "chrome/browser/magican/shell/hud_session.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::shell {
namespace {

// Command-W reaches OnWidgetDestroying with no further click. The session
// must drop its scope and release once, and a later show starts clean.
// An explicit Hide after that releases once more.
TEST(MagicanQuickBoxTest, NativeCloseThenShowThenHideReleasesOnceEach) {
  StubHudWindowAcquisition window;
  HudSession session(&window);
  MagicanQuickBox box(nullptr);
  box.SetHudSession(&session);
  const HudScope desktop = HudScope::Desktop();
  ASSERT_EQ(HudResult::kOk, session.Show(desktop));
  ASSERT_EQ(HudResult::kOk, session.SetExpanded(desktop, true));
  ASSERT_EQ(HudResult::kOk, session.SetFilePickerOpen(desktop, true));
  ASSERT_EQ(HudResult::kOk, session.SelectExecution(desktop, "exec-1"));
  box.OnFileChooserOpened();
  // Show and SetExpanded each present, so the count is whatever those
  // calls acquired. Reopen is that count plus one.
  const int shown = window.acquire_count();
  EXPECT_EQ(0, window.release_count());

  box.OnWidgetDestroying(nullptr);
  const HudState closed = session.state();
  EXPECT_FALSE(closed.visible);
  EXPECT_FALSE(closed.expanded);
  EXPECT_FALSE(closed.file_picker_open);
  EXPECT_TRUE(closed.thread_id.empty());
  EXPECT_TRUE(closed.selected_execution_id.empty());
  EXPECT_EQ(1, window.release_count());

  box.OnWidgetDestroying(nullptr);
  EXPECT_EQ(1, window.release_count());

  ASSERT_EQ(HudResult::kOk, session.Show(desktop));
  EXPECT_TRUE(session.state().visible);
  EXPECT_FALSE(session.state().expanded);
  EXPECT_EQ(shown + 1, window.acquire_count());

  box.Hide();
  EXPECT_FALSE(session.state().visible);
  EXPECT_EQ(2, window.release_count());
  box.Hide();
  EXPECT_EQ(2, window.release_count());
}

TEST(MagicanQuickBoxTest, ToggleReportsWhenAnotherHudScopeOwnsTheSession) {
  StubHudWindowAcquisition window;
  HudSession session(&window);
  MagicanQuickBox box(nullptr);
  box.SetHudSession(&session);
  HudScope other;
  other.thread_id = "another-thread";
  ASSERT_EQ(HudResult::kOk, session.Show(other));

  EXPECT_FALSE(box.Toggle());
  EXPECT_EQ(session.state().thread_id, other.thread_id);
  EXPECT_FALSE(box.IsShowing());
}

}  // namespace

TEST(MagicanQuickBoxTest, AcceptsPackagedHudDocument) {
  EXPECT_TRUE(MagicanQuickBox::IsHudPath(
      GURL("chrome-untrusted://magican-app/hud")));
  EXPECT_TRUE(MagicanQuickBox::IsHudPath(GURL("http://localhost:5173/hud/")));
  EXPECT_FALSE(MagicanQuickBox::IsHudPath(
      GURL("chrome-untrusted://magican-app/home")));
  EXPECT_FALSE(MagicanQuickBox::IsHudPath(
      GURL("chrome-untrusted://other-app/hud")));
}

TEST(MagicanQuickBoxTest, PinsPackagedComposerDocument) {
  EXPECT_TRUE(MagicanQuickBox::IsComposerPath(
      GURL("chrome-untrusted://magican-app/composer")));
  EXPECT_TRUE(MagicanQuickBox::IsComposerPath(
      GURL("chrome-untrusted://magican-app/composer#draft")));
  EXPECT_FALSE(MagicanQuickBox::IsComposerPath(
      GURL("chrome-untrusted://magican-app/composer?panel=1")));
  EXPECT_FALSE(MagicanQuickBox::IsComposerPath(
      GURL("chrome-untrusted://other-app/composer")));
  EXPECT_FALSE(
      MagicanQuickBox::IsComposerPath(GURL("http://localhost:5173/composer")));
  EXPECT_FALSE(MagicanQuickBox::IsComposerPath(
      GURL("chrome-untrusted://magican-app/hud")));
}

}  // namespace magican::shell
