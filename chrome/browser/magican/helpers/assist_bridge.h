// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_BRIDGE_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_BRIDGE_H_

#include <optional>
#include <string>
#include <string_view>

#include "base/functional/callback.h"
#include "chrome/browser/magican/helpers/wire.h"

namespace magican::helpers {

using AssistReply = base::OnceCallback<void(std::optional<base::DictValue>)>;
using AssistValidity = base::RepeatingCallback<bool()>;
using AssistRun = base::OnceCallback<void(base::DictValue,
                                          std::string,
                                          std::string,
                                          std::string,
                                          AssistValidity,
                                          AssistReply)>;

inline constexpr char kAssistGenerate[] = "desktop.assist.generate";
inline constexpr char kAssistComplete[] = "desktop.assist.complete";
inline constexpr char kAssistDismiss[] = "desktop.assist.dismiss";

// The helper's renderer selects an action and optional user text. The
// browser tracks the page and session independently of these arguments.
std::optional<Message> MakeAssistGenerateEvent(std::string_view command,
                                               std::string_view lease,
                                               std::string_view presentation,
                                               std::string_view id,
                                               std::string_view action,
                                               std::string_view personality,
                                               std::string_view prompt);

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_BRIDGE_H_
