// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SIGNALS_AMBIENT_SCRIPT_H_
#define CHROME_BROWSER_MAGICAN_SIGNALS_AMBIENT_SCRIPT_H_

#include <string_view>

namespace magican::signals {

// magicutor/extension/ambient_browsing.js:16-157 (meetable_bot a61d33085),
// run in the page-signals world of http(s) top frames.
std::string_view AmbientScript();

}  // namespace magican::signals

#endif  // CHROME_BROWSER_MAGICAN_SIGNALS_AMBIENT_SCRIPT_H_
