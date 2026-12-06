// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/hud_session.h"

#include <string>

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::shell {
namespace {

HudScope Scope(std::string thread, std::string session) {
  HudScope scope;
  scope.thread_id = std::move(thread);
  scope.session_id = std::move(session);
  return scope;
}

TEST(HudSessionTest, ShowBindsDesktopAndStubDeclinesTheWindow) {
  StubHudWindowAcquisition window;
  HudSession session(&window);
  ASSERT_EQ(HudResult::kOk, session.Show(HudScope::Desktop()));

  const HudState state = session.state();
  EXPECT_TRUE(state.visible);
  EXPECT_FALSE(state.expanded);
  EXPECT_FALSE(state.file_picker_open);
  EXPECT_FALSE(state.window_acquired);
  EXPECT_EQ("desktop-general", state.thread_id);
  EXPECT_TRUE(state.session_id.empty());
  EXPECT_EQ(1, window.acquire_count());
  EXPECT_EQ(0, window.release_count());
  EXPECT_EQ("desktop-general", window.last().thread_id);
  EXPECT_TRUE(window.last().visible);
  EXPECT_FALSE(window.last().expanded);
}

TEST(HudSessionTest, ShowAgainKeepsExpandAndPresentsAgain) {
  StubHudWindowAcquisition window;
  HudSession session(&window);
  ASSERT_EQ(HudResult::kOk, session.Show(HudScope::Desktop()));
  ASSERT_EQ(HudResult::kOk, session.SetExpanded(HudScope::Desktop(), true));
  const int acquires = window.acquire_count();

  EXPECT_EQ(HudResult::kOk, session.Show(HudScope::Desktop()));
  EXPECT_TRUE(session.state().expanded);
  EXPECT_EQ(acquires + 1, window.acquire_count());
  EXPECT_TRUE(window.last().expanded);
}

TEST(HudSessionTest, OtherScopeDoesNotStealALiveSession) {
  StubHudWindowAcquisition window;
  HudSession session(&window);
  ASSERT_EQ(HudResult::kOk, session.Show(HudScope::Desktop()));
  const int acquires = window.acquire_count();

  EXPECT_EQ(HudResult::kScopeMismatch,
            session.Show(Scope("desktop-general", "chat-1")));
  EXPECT_EQ(HudResult::kScopeMismatch,
            session.Show(Scope("other-thread", "")));
  EXPECT_TRUE(session.state().session_id.empty());
  EXPECT_EQ("desktop-general", session.state().thread_id);
  EXPECT_EQ(acquires, window.acquire_count());
}

TEST(HudSessionTest, BadTokenRefusesAndLeavesTheSession) {
  StubHudWindowAcquisition window;
  HudSession session(&window);
  EXPECT_EQ(HudResult::kRefused, session.Show(Scope("", "")));
  EXPECT_EQ(HudResult::kRefused, session.Show(Scope("has space", "")));
  EXPECT_EQ(HudResult::kRefused,
            session.Show(Scope(std::string(129, 'a'), "")));
  EXPECT_FALSE(session.state().visible);
  EXPECT_EQ(0, window.acquire_count());

  ASSERT_EQ(HudResult::kOk, session.Show(Scope(std::string(128, 'a'), "")));
  EXPECT_EQ(HudResult::kRefused,
            session.SetExpanded(Scope("bad token", ""), true));
  EXPECT_FALSE(session.state().expanded);
}

TEST(HudSessionTest, DestroyReleasesAVisibleSessionOnce) {
  StubHudWindowAcquisition window;
  {
    HudSession session(&window);
    ASSERT_EQ(HudResult::kOk, session.Show(HudScope::Desktop()));
    EXPECT_EQ(0, window.release_count());
    EXPECT_EQ(HudResult::kOk, session.Hide());
    EXPECT_EQ(1, window.release_count());
  }
  EXPECT_EQ(1, window.release_count());

  {
    HudSession session(&window);
    ASSERT_EQ(HudResult::kOk, session.Show(HudScope::Desktop()));
  }
  EXPECT_EQ(2, window.release_count());
}

TEST(HudSessionTest, HideClearsAndASecondHideDoesNotRelease) {
  StubHudWindowAcquisition window;
  HudSession session(&window);
  ASSERT_EQ(HudResult::kOk, session.Show(HudScope::Desktop()));
  ASSERT_EQ(HudResult::kOk,
            session.SetFilePickerOpen(HudScope::Desktop(), true));
  ASSERT_EQ(HudResult::kOk,
            session.SelectExecution(HudScope::Desktop(), "exec-1"));
  ASSERT_EQ(HudResult::kOk, session.SetExpanded(HudScope::Desktop(), true));

  EXPECT_EQ(HudResult::kOk, session.Hide());
  const HudState state = session.state();
  EXPECT_FALSE(state.visible);
  EXPECT_FALSE(state.expanded);
  EXPECT_FALSE(state.file_picker_open);
  EXPECT_FALSE(state.window_acquired);
  EXPECT_TRUE(state.thread_id.empty());
  EXPECT_TRUE(state.session_id.empty());
  EXPECT_TRUE(state.selected_execution_id.empty());
  EXPECT_EQ(1, window.release_count());

  EXPECT_EQ(HudResult::kOk, session.Hide());
  EXPECT_EQ(1, window.release_count());
}

TEST(HudSessionTest, ExpandAndPickerAndSelectionHonorScope) {
  StubHudWindowAcquisition window;
  HudSession session(&window);
  const HudScope desktop = HudScope::Desktop();
  EXPECT_EQ(HudResult::kRefused, session.SetExpanded(desktop, true));
  EXPECT_EQ(HudResult::kRefused, session.SetFilePickerOpen(desktop, true));
  EXPECT_EQ(HudResult::kRefused, session.SelectExecution(desktop, "exec-1"));

  ASSERT_EQ(HudResult::kOk, session.Show(desktop));
  const int after_show = window.acquire_count();
  EXPECT_EQ(HudResult::kOk, session.SetExpanded(desktop, true));
  EXPECT_EQ(after_show + 1, window.acquire_count());
  EXPECT_EQ(HudResult::kOk, session.SetExpanded(desktop, true));
  EXPECT_EQ(after_show + 1, window.acquire_count());

  const HudScope other = Scope("desktop-general", "other");
  EXPECT_EQ(HudResult::kScopeMismatch, session.SetExpanded(other, false));
  EXPECT_EQ(HudResult::kScopeMismatch, session.SetFilePickerOpen(other, true));
  EXPECT_TRUE(session.state().expanded);

  EXPECT_EQ(HudResult::kOk, session.SetFilePickerOpen(desktop, true));
  EXPECT_EQ(after_show + 1, window.acquire_count());
  EXPECT_TRUE(session.file_picker_open());
  EXPECT_FALSE(window.last().file_picker_open);

  EXPECT_EQ(HudResult::kOk, session.SelectExecution(desktop, "exec.1"));
  EXPECT_EQ("exec.1", session.state().selected_execution_id);
  EXPECT_EQ(after_show + 1, window.acquire_count());
  EXPECT_EQ(HudResult::kRefused, session.SelectExecution(desktop, "exec/1"));
  EXPECT_EQ("exec.1", session.state().selected_execution_id);
  EXPECT_EQ(HudResult::kOk, session.SelectExecution(desktop, ""));
  EXPECT_TRUE(session.state().selected_execution_id.empty());
}

TEST(HudSessionTest, OverlayLogTrimsAndCapsOnAUtf8Boundary) {
  StubHudWindowAcquisition window;
  HudSession session(&window);
  EXPECT_EQ("", session.OverlayLog("   "));
  EXPECT_TRUE(session.last_overlay_log().empty());

  EXPECT_EQ("hello", session.OverlayLog("  hello  "));
  EXPECT_EQ("hello", session.last_overlay_log());

  const std::string four_hundred(400, 'a');
  EXPECT_EQ(four_hundred, session.OverlayLog(four_hundred + "b"));
  EXPECT_EQ(400u, session.last_overlay_log().size());

  const std::string prefix(399, 'a');
  const std::string with_accent = prefix + "\xC3\xA9";
  ASSERT_EQ(401u, with_accent.size());
  EXPECT_EQ(prefix, session.OverlayLog(with_accent));
  EXPECT_EQ(prefix, session.last_overlay_log());
}

}  // namespace
}  // namespace magican::shell
