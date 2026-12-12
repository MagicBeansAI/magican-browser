// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/location_bar/doors_button.h"
#include "chrome/browser/ui/views/location_bar/doors_request.h"

#include "chrome/common/magican_ui_origin.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican {
namespace {

DoorsButtonContext NormalWindow() {
  DoorsButtonContext context;
  context.has_browser = true;
  context.normal_window = true;
  context.regular_profile = true;
  context.popup = false;
  context.full_webui_omnibox = false;
  return context;
}

TEST(DoorsButton, ShownOnANormalWindowWithoutTheVerbFeature) {
  // CanUseMagicanVerbs is false when kMagicanNativeAutomation is off, and it
  // is false on Linux. This predicate does not read that feature, Phase 3,
  // or the platform. The location bar calls it outside that guard.
  EXPECT_TRUE(ShouldShowDoorsButton(NormalWindow()));
}

TEST(DoorsButton, AbsentOnAPopupAndOnOtherWindows) {
  DoorsButtonContext popup = NormalWindow();
  popup.popup = true;
  EXPECT_FALSE(ShouldShowDoorsButton(popup));

  DoorsButtonContext app = NormalWindow();
  app.normal_window = false;
  EXPECT_FALSE(ShouldShowDoorsButton(app));

  DoorsButtonContext guest = NormalWindow();
  guest.regular_profile = false;
  EXPECT_FALSE(ShouldShowDoorsButton(guest));

  DoorsButtonContext webui = NormalWindow();
  webui.full_webui_omnibox = true;
  EXPECT_FALSE(ShouldShowDoorsButton(webui));

  EXPECT_FALSE(ShouldShowDoorsButton(DoorsButtonContext{}));
}

TEST(DoorsRequest, OpeningTheDocumentIsNotALoomHandoff) {
  const GURL url = DoorsDocumentUrl();
  EXPECT_TRUE(chrome::IsPackagedMagicanUiUrl(url));
  EXPECT_EQ(url.path(), "/doors");
  EXPECT_TRUE(url.ref().empty());
  const DoorsRequest request = ParseDoorsFragment(url.ref());
  EXPECT_EQ(request.kind, DoorsRequestKind::kOpen);
}

TEST(DoorsRequest, OnlyAdmittedSheetRoutes) {
  const char* kRoutes[] = {"/work", "/chat", "/crew", "/work?view=goals",
                           "/notes", "/apps", "/vibe", "/settings"};
  for (const char* route : kRoutes) {
    const GURL url = DoorsRouteUrl(route);
    EXPECT_TRUE(url.is_valid()) << route;
    EXPECT_TRUE(chrome::IsPackagedMagicanUiUrl(url)) << route;
    EXPECT_EQ(url.path(), route == std::string_view("/work?view=goals")
                              ? "/work"
                              : route);
    const DoorsRequest request =
        ParseDoorsFragment(std::string("open=") + route);
    EXPECT_EQ(request.kind, DoorsRequestKind::kOpenRoute) << route;
    EXPECT_EQ(request.route, route);
  }

  EXPECT_EQ(ParseDoorsFragment("focus-loom").kind, DoorsRequestKind::kFocusLoom);
  EXPECT_EQ(ParseDoorsFragment("close").kind, DoorsRequestKind::kClose);
  EXPECT_EQ(ParseDoorsFragment("open=%2Fwork").kind, DoorsRequestKind::kOpenRoute);
  EXPECT_EQ(ParseDoorsFragment("open=%2Fwork").route, "/work");

  EXPECT_FALSE(IsDoorsRoute("/settings/models"));
  EXPECT_FALSE(IsDoorsRoute("/work?view=goals&extra=1"));
  EXPECT_EQ(ParseDoorsFragment("open=%2Fvibe").route, "/vibe");
  EXPECT_FALSE(IsDoorsRoute("/vibe?project=stored"));
  EXPECT_FALSE(IsDoorsRoute("/vibe#preview"));
  EXPECT_FALSE(IsDoorsRoute("/loom"));
  EXPECT_FALSE(IsDoorsRoute("https://example.com/work"));
  EXPECT_FALSE(IsDoorsRoute("/work/../settings"));
  EXPECT_EQ(ParseDoorsFragment("open=%2Fsettings%2Fmodels").kind,
            DoorsRequestKind::kIgnore);
  EXPECT_EQ(ParseDoorsFragment("confirm-loose").kind, DoorsRequestKind::kIgnore);
  EXPECT_FALSE(DoorsRouteUrl("/loom").is_valid());
}

}  // namespace
}  // namespace magican
