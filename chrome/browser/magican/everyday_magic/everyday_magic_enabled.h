// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EVERYDAY_MAGIC_ENABLED_H_
#define CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EVERYDAY_MAGIC_ENABLED_H_

#include <string_view>

#include "base/values.h"

namespace content {
class BrowserContext;
}

namespace magican::everyday_magic {

// Regular profiles only. An explicit --enable-features or --disable-features
// override of MagicanEverydayMagic wins. Otherwise the unsynced profile pref
// `magican.everyday_magic.enabled` decides. Off-the-record and guest profiles
// stay off even when that override or the pref would allow it.
bool IsEnabled(content::BrowserContext* context);

// Frames follow IsEnabled unless MagicanEverydayMagicFrames is explicitly
// disabled on the command line. An explicit enable of the frames feature does
// not turn frames on by itself.
bool AreFramesEnabled(content::BrowserContext* context);

// chrome://magican-settings handler for everydayMagicGet and
// everydayMagicSet. Reads and writes the pref. It does not apply a
// command-line override; new loads consult IsEnabled.
base::DictValue ApplySettingsCommand(content::BrowserContext* context,
                                     std::string_view command,
                                     const base::DictValue& args);

}  // namespace magican::everyday_magic

#endif  // CHROME_BROWSER_MAGICAN_EVERYDAY_MAGIC_EVERYDAY_MAGIC_ENABLED_H_
