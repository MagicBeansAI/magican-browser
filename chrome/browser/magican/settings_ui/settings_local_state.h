// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETTINGS_UI_SETTINGS_LOCAL_STATE_H_
#define CHROME_BROWSER_MAGICAN_SETTINGS_UI_SETTINGS_LOCAL_STATE_H_

#include "base/values.h"

class GURL;

namespace base {
class FilePath;
}

namespace magican::settings_ui {

enum class LocalStateCommand {
  kOnboardingGet,
  kOnboardingPatch,
  kConversationGet,
  kConversationSelect,
};

// Blocking. Reads and modifies browser-profile state under the same lock.
// Keys and revisions are validated against the closed command schemas and
// the selected server before any access to the durable document.
base::DictValue RunLocalStateCommand(LocalStateCommand command,
                                     const base::FilePath& profile_path,
                                     const GURL& engine,
                                     const base::DictValue& args);

}  // namespace magican::settings_ui

#endif  // CHROME_BROWSER_MAGICAN_SETTINGS_UI_SETTINGS_LOCAL_STATE_H_
