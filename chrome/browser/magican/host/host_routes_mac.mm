// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_routes.h"

#import <ApplicationServices/ApplicationServices.h>

#include "base/values.h"
#include "chrome/browser/magican/credential/credential_mac.h"
#include "chrome/browser/magican/helpers/helper_permissions.h"
#include "chrome/browser/magican/host/host_group4.h"

namespace magican::host {
namespace {

std::string_view HelperWord(const base::DictValue& snapshot,
                            std::string_view key) {
  const auto* word = snapshot.FindString(key);
  return word ? std::string_view(*word) : "unknown";
}

std::string CombineGrants(std::string_view browser, std::string_view helper) {
  if (browser == "missing" || helper == "missing") {
    return "missing";
  }
  return browser == "granted" && helper == "granted" ? "granted" : "unknown";
}

}  // namespace

std::optional<bool> ReadMacAppleEventsPermission(std::string_view bundle_id) {
  AEAddressDesc target = {typeNull, nullptr};
  if (AECreateDesc(typeApplicationBundleID, bundle_id.data(),
                   static_cast<Size>(bundle_id.size()), &target) != noErr) {
    return std::nullopt;
  }
  const OSStatus status = AEDeterminePermissionToAutomateTarget(
      &target, typeWildCard, typeWildCard, /*askUserIfNeeded=*/false);
  AEDisposeDesc(&target);
  if (status == noErr) {
    return true;
  }
  if (status == errAEEventNotPermitted ||
      status == errAEEventWouldRequireUserConsent) {
    return false;
  }
  return std::nullopt;
}

PermissionWords ReadMacPermissionWords() {
  const auto browser = credential::CreateMacTccStatus()->Read();
  const auto helper = helpers::ReadHelperPermissions();
  PermissionWords words;
  words.microphone = HelperWord(helper, "microphone");
  words.speech_recognition = HelperWord(helper, "speech_recognition");
  words.accessibility =
      CombineGrants(browser.accessibility, HelperWord(helper, "accessibility"));
  words.screen_recording = CombineGrants(browser.screen_recording,
                                        HelperWord(helper, "screen_recording"));
  words.full_disk_access = browser.full_disk_access;
  words.input_monitoring =
      CGPreflightListenEventAccess() ? "granted" : "missing";
  if (const auto messages = ReadMacAppleEventsPermission("com.apple.iChat")) {
    words.automation_messages = *messages ? "granted" : "missing";
  }
  // Installation alone cannot establish the driver's own TCC grants.
  if (!ResolveHostCuaDriver()) {
    words.cua_driver = "missing";
  }
  return words;
}

}  // namespace magican::host
