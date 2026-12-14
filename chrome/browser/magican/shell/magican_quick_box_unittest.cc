// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/magican_quick_box.h"

#include <string>

#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "chrome/browser/magican/shell/hud_session.h"
#include "chrome/common/magican/composer.mojom.h"
#include "testing/gtest/include/gtest/gtest.h"

#if BUILDFLAG(IS_MAC)
#include "base/time/time.h"
#include "components/input/native_web_keyboard_event.h"
#include "content/public/browser/keyboard_event_processing_result.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/test_renderer_host.h"
#include "ui/events/keycodes/keyboard_codes.h"
#endif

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

#if BUILDFLAG(IS_MAC)
class ComposerPanelKeyTest : public content::RenderViewHostTestHarness {};

TEST_F(ComposerPanelKeyTest, EscapeRepeatStaysNative) {
  using Event = blink::WebInputEvent;
  using Result = content::KeyboardEventProcessingResult;
  MagicanQuickBox box(nullptr);
  box.composer_mode_ = true;
  box.web_contents_ = CreateTestWebContents();
  auto* panel = box.web_contents_.get();

  input::NativeWebKeyboardEvent escape(Event::Type::kRawKeyDown, 0,
                                      base::TimeTicks());
  escape.windows_key_code = ui::VKEY_ESCAPE;
  EXPECT_EQ(Result::NOT_HANDLED, box.PreHandleKeyboardEvent(panel, escape));

  input::NativeWebKeyboardEvent repeat(Event::Type::kRawKeyDown,
                                      Event::kIsAutoRepeat, base::TimeTicks());
  repeat.windows_key_code = ui::VKEY_ESCAPE;
  EXPECT_EQ(Result::HANDLED, box.PreHandleKeyboardEvent(panel, repeat));
  EXPECT_EQ(Result::NOT_HANDLED,
            box.PreHandleKeyboardEvent(web_contents(), repeat));

  box.OnFileChooserOpened();
  EXPECT_EQ(Result::NOT_HANDLED, box.PreHandleKeyboardEvent(panel, repeat));
}
#endif

TEST(MagicanQuickBoxTest, AcceptsPackagedHudDocument) {
  EXPECT_TRUE(MagicanQuickBox::IsHudPath(
      GURL("chrome-untrusted://magican-app/hud")));
  EXPECT_TRUE(MagicanQuickBox::IsHudPath(GURL("http://localhost:5173/hud/")));
  EXPECT_FALSE(MagicanQuickBox::IsHudPath(
      GURL("chrome-untrusted://magican-app/home")));
  EXPECT_FALSE(MagicanQuickBox::IsHudPath(
      GURL("chrome-untrusted://other-app/hud")));
}

TEST(MagicanQuickBoxTest, ChoosesDocumentForSurface) {
  MagicanQuickBox quick_automate(nullptr,
                                MagicanQuickBox::Surface::kQuickAutomate);
  EXPECT_FALSE(quick_automate.composer_mode_);
  const GURL hud = quick_automate.BoxDocumentUrl();
  EXPECT_EQ(GURL("chrome-untrusted://magican-app/hud"), hud);
  EXPECT_TRUE(MagicanQuickBox::IsHudPath(hud));
  EXPECT_FALSE(MagicanQuickBox::IsComposerPath(hud));

  MagicanQuickBox standard(nullptr);
  standard.composer_mode_ = true;
  EXPECT_TRUE(MagicanQuickBox::IsComposerPath(standard.BoxDocumentUrl()));
  EXPECT_FALSE(MagicanQuickBox::IsHudPath(standard.BoxDocumentUrl()));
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

TEST(MagicanQuickBoxTest, CentersAndClampsComposer) {
  MagicanQuickBox box(nullptr);
  box.composer_mode_ = true;
  box.composer_work_area_ = gfx::Rect(-1000, 40, 1000, 800);
  box.composer_anchor_ = box.CenteredComposerAnchor();
  box.composer_height_ = 56;
  EXPECT_EQ(gfx::Rect(-900, 412, 800, 56), box.ComputeBounds());
  box.composer_expanded_ = true;
  EXPECT_EQ(gfx::Rect(-920, 412, 840, 56), box.ComputeBounds());

  // A lifted sheet reserves space above without moving the capsule.
  box.composer_height_ = 286;
  box.composer_above_ = 230;
  EXPECT_EQ(gfx::Rect(-920, 182, 840, 286), box.ComputeBounds());

  box.composer_anchor_ = box.ClampComposerAnchor(gfx::Point(-1100, 10));
  EXPECT_EQ(gfx::Rect(-1000, 40, 840, 56), box.ComputeBounds());

  // Narrow screens keep the 16 px gutters and clamp even the moved capsule.
  box.composer_work_area_ = gfx::Rect(0, 0, 400, 300);
  box.composer_above_ = 0;
  box.composer_height_ = 56;
  box.composer_anchor_ = box.ClampComposerAnchor(gfx::Point(420, 320));
  EXPECT_EQ(gfx::Rect(32, 244, 368, 56), box.ComputeBounds());
}

TEST(MagicanQuickBoxTest, ComposerQuickChatKeepsInputAtAnchor) {
  MagicanQuickBox box(nullptr);
  box.composer_mode_ = true;
  box.composer_ready_ = true;
  box.composer_pending_ = true;
  box.composer_work_area_ = gfx::Rect(-1000, 40, 1000, 800);
  box.composer_anchor_ = box.CenteredComposerAnchor();
  box.OnComposerMode(mojom::ComposerMode::kDev, mojom::ComposerMotion::kStill);

  box.OnComposerHeight(56);
  const int input_y = box.ComputeBounds().y();
  box.OnComposerEnvelope(256, 200, /*quick_chat_open=*/true);
  EXPECT_TRUE(box.composer_quick_chat_open_);
  EXPECT_EQ(input_y, box.ComputeBounds().y() + 200);
  EXPECT_EQ(256, box.ComputeBounds().height());

  // A legacy height report has no capsule offset. A delayed report must
  // not overwrite the modern envelope or the Quick Chat face.
  box.OnComposerHeight(56);
  EXPECT_TRUE(box.composer_quick_chat_open_);
  EXPECT_EQ(input_y, box.ComputeBounds().y() + 200);

  // A tall transcript is clipped to the available area above the input.
  box.OnComposerEnvelope(556, 500, /*quick_chat_open=*/true);
  EXPECT_EQ(box.composer_work_area_.y(), box.ComputeBounds().y());
  EXPECT_EQ(input_y + 56, box.ComputeBounds().bottom());

  box.OnComposerEnvelope(56, 0, /*quick_chat_open=*/false);
  EXPECT_FALSE(box.composer_quick_chat_open_);
  EXPECT_EQ(input_y, box.ComputeBounds().y());

  box.OnComposerEnvelope(56, 56, /*quick_chat_open=*/true);
  EXPECT_FALSE(box.composer_quick_chat_open_);
  EXPECT_EQ(input_y, box.ComputeBounds().y());
}

TEST(MagicanQuickBoxTest, ComposerSheetOpensAboveWhenLow) {
  MagicanQuickBox box(nullptr);
  box.composer_work_area_ = gfx::Rect(100, 40, 1200, 800);
  box.composer_anchor_ = box.CenteredComposerAnchor();
  auto room = box.GetComposerRoom();
  EXPECT_EQ(372u, room->above);
  EXPECT_EQ(428u, room->below);
  EXPECT_FALSE(room->opens_above);

  box.composer_anchor_.Offset(0, 96);
  EXPECT_FALSE(box.GetComposerRoom()->opens_above);
  box.composer_anchor_.Offset(0, 1);
  room = box.GetComposerRoom();
  EXPECT_EQ(469u, room->above);
  EXPECT_EQ(331u, room->below);
  EXPECT_TRUE(room->opens_above);
}

TEST(MagicanQuickBoxTest, ComposerSettleUsesTheSharedMotion) {
  using Motion = mojom::ComposerMotion;
  // composer.html "One motion": 320 ms in Full, 160 ms in Calm, none in
  // Still. Reduced motion has no travel whatever the level.
  EXPECT_EQ(base::Milliseconds(320),
            MagicanQuickBox::ComposerSettleDuration(Motion::kFull, false));
  EXPECT_EQ(base::Milliseconds(160),
            MagicanQuickBox::ComposerSettleDuration(Motion::kCalm, false));
  EXPECT_TRUE(
      MagicanQuickBox::ComposerSettleDuration(Motion::kStill, false).is_zero());
  EXPECT_TRUE(
      MagicanQuickBox::ComposerSettleDuration(Motion::kFull, true).is_zero());
  EXPECT_TRUE(
      MagicanQuickBox::ComposerSettleDuration(Motion::kCalm, true).is_zero());

  const std::string open =
      base::UTF16ToUTF8(MagicanQuickBox::ComposerSettleScript(
          /*opening=*/true, base::Milliseconds(320), /*input_top=*/200));
  EXPECT_NE(std::string::npos, open.find("cubic-bezier(0.22, 1, 0.36, 1)"));
  EXPECT_NE(std::string::npos, open.find("})(true, 320)"));
  const std::string calm =
      base::UTF16ToUTF8(MagicanQuickBox::ComposerSettleScript(
          /*opening=*/false, base::Milliseconds(160), /*input_top=*/0));
  EXPECT_NE(std::string::npos, calm.find("})(false, 160)"));
  EXPECT_EQ(std::string::npos, calm.find("__"));
}

TEST(MagicanQuickBoxTest, ComposerSettleKeepsTheInputStill) {
  const std::string script =
      base::UTF16ToUTF8(MagicanQuickBox::ComposerSettleScript(
          /*opening=*/true, base::Milliseconds(320),
          /*input_top=*/200));
  // Nothing translates or scales the input row, so focus, the caret and an
  // IME composition stay where the panel opened. The panel grows upward
  // from the input's top line.
  EXPECT_EQ(std::string::npos, script.find("transform"));
  EXPECT_EQ(std::string::npos, script.find("translate"));
  EXPECT_EQ(std::string::npos, script.find("scale"));
  EXPECT_NE(std::string::npos, script.find("inset(200px 0px 0px 0px)"));
  EXPECT_NE(std::string::npos, script.find("inset(0px 0px 0px 0px)"));
  EXPECT_EQ(std::string::npos, script.find("__"));

  // A capsule reported above the window clamps to its top edge.
  const std::string clamped =
      base::UTF16ToUTF8(MagicanQuickBox::ComposerSettleScript(
          /*opening=*/true, base::Milliseconds(160),
          /*input_top=*/-4));
  EXPECT_EQ(std::string::npos, clamped.find("inset(-4px"));
}

}  // namespace magican::shell
