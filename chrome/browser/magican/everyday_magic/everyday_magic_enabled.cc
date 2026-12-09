// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/everyday_magic/everyday_magic_enabled.h"

#include <optional>

#include "base/feature_list.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/common/magican_features.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"

namespace magican::everyday_magic {
namespace {

bool UsableProfile(content::BrowserContext* context) {
  const auto* profile = Profile::FromBrowserContext(context);
  return profile && profile->IsRegularProfile() && !profile->IsOffTheRecord() &&
         !profile->IsGuestSession();
}

base::DictValue Error(std::string_view error) {
  return base::DictValue().Set("ok", false).Set("error", error);
}

base::DictValue Ok(bool enabled) {
  return base::DictValue().Set("ok", true).Set("value", enabled);
}

}  // namespace

bool IsEnabled(content::BrowserContext* context) {
  if (!UsableProfile(context)) {
    return false;
  }
  if (const std::optional<bool> overridden =
          base::FeatureList::GetStateIfOverridden(
              chrome::features::kMagicanEverydayMagic)) {
    return *overridden;
  }
  return Profile::FromBrowserContext(context)->GetPrefs()->GetBoolean(
      prefs::kMagicanEverydayMagicEnabled);
}

bool AreFramesEnabled(content::BrowserContext* context) {
  if (const std::optional<bool> overridden =
          base::FeatureList::GetStateIfOverridden(
              chrome::features::kMagicanEverydayMagicFrames);
      overridden && !*overridden) {
    return false;
  }
  return IsEnabled(context);
}

base::DictValue ApplySettingsCommand(content::BrowserContext* context,
                                     std::string_view command,
                                     const base::DictValue& args) {
  if (!UsableProfile(context)) {
    return Error("Everyday Magic stays off for this profile.");
  }
  auto* prefs = Profile::FromBrowserContext(context)->GetPrefs();
  if (command == "everydayMagicGet") {
    if (!args.empty()) {
      return Error("Invalid Everyday Magic request.");
    }
    return Ok(prefs->GetBoolean(prefs::kMagicanEverydayMagicEnabled));
  }
  if (command == "everydayMagicSet") {
    const std::optional<bool> enabled = args.FindBool("enabled");
    if (args.size() != 1 || !enabled) {
      return Error("Invalid Everyday Magic request.");
    }
    prefs->SetBoolean(prefs::kMagicanEverydayMagicEnabled, *enabled);
    return Ok(prefs->GetBoolean(prefs::kMagicanEverydayMagicEnabled));
  }
  return Error("Invalid Everyday Magic request.");
}

}  // namespace magican::everyday_magic
