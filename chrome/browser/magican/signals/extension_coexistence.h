// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SIGNALS_EXTENSION_COEXISTENCE_H_
#define CHROME_BROWSER_MAGICAN_SIGNALS_EXTENSION_COEXISTENCE_H_

#include <string_view>

namespace content {
class BrowserContext;
}  // namespace content

namespace magican::signals {

// The native duties that the Magican extension's content scripts also do.
enum class SignalsDuty {
  kAmbient,   // ambient_browsing.js
  kWhatsApp,  // whatsapp_call_page.js: the watch and the call infobar.
};

// The content script whose presence makes `duty` stand down.
std::string_view DutyScriptName(SignalsDuty duty);

// Whether an enabled extension in `context` declares `duty`'s content
// script, so the native duty stays dormant and nothing is sent twice (C1
// decision 3). The extension is unpacked and has no manifest key, so its id
// is not stable; the script's file name is the test. Always false without
// extensions.
bool IsDutyDormant(content::BrowserContext* context, SignalsDuty duty);

}  // namespace magican::signals

#endif  // CHROME_BROWSER_MAGICAN_SIGNALS_EXTENSION_COEXISTENCE_H_
