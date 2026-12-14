// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/permission_request_mac.h"

#include "testing/gtest/include/gtest/gtest.h"

namespace magican::os {
namespace {

// The factory is the browser process's supported entry; nothing here calls
// Request, so no macOS prompt is raised by the test.
TEST(MagicanMacPermissionRequestTest, FactoryIsSupported) {
  const auto request = CreateMacPermissionRequest();
  ASSERT_TRUE(request);
  EXPECT_EQ(OsAvailability::kSupported, request->Availability());
}

TEST(MagicanMacPermissionRequestTest, HandlesTheBrowserTccPrompts) {
  EXPECT_TRUE(MacPermissionRequestHandles(PermissionKind::kMicrophone));
  EXPECT_TRUE(MacPermissionRequestHandles(PermissionKind::kAccessibility));
  EXPECT_TRUE(MacPermissionRequestHandles(PermissionKind::kScreenRecording));
  EXPECT_TRUE(MacPermissionRequestHandles(PermissionKind::kInputMonitoring));
}

TEST(MagicanMacPermissionRequestTest, CallerRouteKindsStayWithTheirOwners) {
  // Full Disk Access keeps setup's System Settings row, Speech Recognition
  // keeps the helper's speech lease, and Messages Automation keeps setup's
  // probe (setup_ui_mac.mm); the factory forwards them to the base.
  for (const PermissionKind kind :
       {PermissionKind::kFullDiskAccess, PermissionKind::kSpeechRecognition,
        PermissionKind::kMessagesAutomation}) {
    EXPECT_FALSE(MacPermissionRequestHandles(kind));
  }
}

}  // namespace
}  // namespace magican::os
