// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/surface_title.h"

#include <string>
#include <string_view>

#include "testing/gtest/include/gtest/gtest.h"

// Expected values come from running the extension's own functions
// (magicutor/extension/automation_surface.js groupTitle, colorFor) and the
// proxy's label rule (cdp_proxy.rs:103-110) on the same inputs.
namespace magican::automation {
namespace {

TEST(MagicanSurfaceTitleTest, LabelWhitespaceCollapses) {
  EXPECT_EQ("Reddit launch research",
            NormalizeLaneLabel("  Reddit\t launch\n research ").value_or(""));
  // NBSP and NEL are Unicode whitespace too.
  EXPECT_EQ("a b c", NormalizeLaneLabel("a\xC2\xA0"
                                        "b\xC2\x85"
                                        "c")
                         .value_or(""));
  EXPECT_FALSE(NormalizeLaneLabel(""));
  EXPECT_FALSE(NormalizeLaneLabel(" \t\n "));
}

TEST(MagicanSurfaceTitleTest, LabelKeepsEightyCodePoints) {
  EXPECT_EQ(std::string(80, 'a'),
            NormalizeLaneLabel(std::string(100, 'a')).value_or(""));
  std::string accents;
  for (int i = 0; i < 85; ++i) {
    accents += "\xC3\xA9";  // é, two bytes.
  }
  EXPECT_EQ(accents.substr(0, 160), NormalizeLaneLabel(accents).value_or(""));
}

TEST(MagicanSurfaceTitleTest, SurfaceKinds) {
  EXPECT_EQ(SurfaceKind::kAuto, ParseSurfaceKind("auto"));
  EXPECT_EQ(SurfaceKind::kInWindow, ParseSurfaceKind("in_window"));
  EXPECT_EQ(SurfaceKind::kOwnWindow, ParseSurfaceKind("own_window"));
  EXPECT_EQ(SurfaceKind::kAuto, ParseSurfaceKind("own_window_group"));
  EXPECT_EQ(SurfaceKind::kAuto, ParseSurfaceKind(""));
}

TEST(MagicanSurfaceTitleTest, DefaultLabel) {
  EXPECT_EQ("Chat", DefaultLaneLabel("magician-chat-123"));
  EXPECT_EQ("Task", DefaultLaneLabel("magician-exec_1"));
  EXPECT_EQ("Task", DefaultLaneLabel("chat-magician-"));
}

// automation_surface.test.cjs, "group titles carry the mark, fit the tab
// strip and show status".
TEST(MagicanSurfaceTitleTest, TitleCarriesMarkAndStatus) {
  EXPECT_EQ(u"✱ Reddit launch research",
            GroupTitle("Reddit launch research", GroupMark::kNone));
  EXPECT_EQ(u"✱ Reddit launch research ⏸",
            GroupTitle("Reddit launch research", GroupMark::kWaiting));
  EXPECT_EQ(u"✱ Reddit launch research ✓",
            GroupTitle("Reddit launch research", GroupMark::kDone));
}

TEST(MagicanSurfaceTitleTest, LongTitlesAreCut) {
  const std::string long_label =
      "Compare every speedrun accelerator application deadline";
  EXPECT_EQ(u"✱ Compare every speedrun…",
            GroupTitle(long_label, GroupMark::kNone));
  EXPECT_EQ(u"✱ Compare every speedrun… ⏸",
            GroupTitle(long_label, GroupMark::kWaiting));
  // No space past the middle: cut mid-word.
  EXPECT_EQ(u"✱ Supercalifragilisticexpia…",
            GroupTitle("Supercalifragilisticexpialidocious-and-more",
                       GroupMark::kNone));
  // Trailing punctuation goes before the ellipsis.
  EXPECT_EQ(
      u"✱ Research, notes; and… ✓",
      GroupTitle("Research, notes; and more things here", GroupMark::kDone));
  for (GroupMark mark :
       {GroupMark::kNone, GroupMark::kWaiting, GroupMark::kDone}) {
    EXPECT_LE(GroupTitle(long_label, mark).size(), 28u);
  }
}

TEST(MagicanSurfaceTitleTest, TitleSpacesAndEmptyLabels) {
  EXPECT_EQ(u"✱ a b c", GroupTitle("  a\xC2\xA0 b\tc  ", GroupMark::kNone));
  EXPECT_EQ(u"✱ Task", GroupTitle("", GroupMark::kNone));
  EXPECT_EQ(u"✱ Task", GroupTitle("   ", GroupMark::kNone));
}

// The extension cut 14 emoji after a lone lead surrogate; the port drops it.
TEST(MagicanSurfaceTitleTest, CutNeverSplitsASurrogatePair) {
  std::string emoji;
  std::u16string kept;
  for (int i = 0; i < 14; ++i) {
    emoji += "\xF0\x9F\x98\x80";  // U+1F600
    if (i < 12) {
      kept += u"\U0001F600";
    }
  }
  EXPECT_EQ(u"✱ " + kept + u"…", GroupTitle(emoji, GroupMark::kNone));
}

TEST(MagicanSurfaceTitleTest, ColorHashesCodePoints) {
  EXPECT_EQ(0u, GroupColorIndex("magician-exec_1"));
  EXPECT_EQ(0u, GroupColorIndex("magician-chat-abc"));
  EXPECT_EQ(1u, GroupColorIndex("thread-1"));
  EXPECT_EQ(1u, GroupColorIndex(""));
  // Code points, not bytes (1) or UTF-16 units (2): é, U+1F600, x.
  EXPECT_EQ(0u, GroupColorIndex("\xC3\xA9\xF0\x9F\x98\x80x"));
  EXPECT_EQ("cyan", kGroupColorNames[GroupColorIndex("thread-1")]);
}

// Task groups never wear a driver hue.
TEST(MagicanSurfaceTitleTest, ColorsAvoidDriverHues) {
  EXPECT_EQ(3u, kGroupColorNames.size());
  for (std::string_view name : kGroupColorNames) {
    EXPECT_TRUE(name == "grey" || name == "cyan" || name == "pink") << name;
  }
}

}  // namespace
}  // namespace magican::automation
