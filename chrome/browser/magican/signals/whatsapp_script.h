// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SIGNALS_WHATSAPP_SCRIPT_H_
#define CHROME_BROWSER_MAGICAN_SIGNALS_WHATSAPP_SCRIPT_H_

#include <string_view>

namespace magican::signals {

// magicutor/extension/whatsapp_call_watch.js and whatsapp_call_page.js
// (meetable_bot a61d33085), run in the page-signals world of the
// https://web.whatsapp.com top frame.
std::string_view WhatsAppScript();

}  // namespace magican::signals

#endif  // CHROME_BROWSER_MAGICAN_SIGNALS_WHATSAPP_SCRIPT_H_
