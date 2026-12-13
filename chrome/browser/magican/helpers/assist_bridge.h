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
// The drop acknowledgement stays in the browser and never enters the helper
// presentation payload.
struct AssistOutcome {
  base::DictValue result;
  base::OnceClosure acknowledge_delivery;
  std::optional<base::DictValue> refreshed_probe = std::nullopt;
  base::RepeatingCallback<bool()> authorize_delivery = {};
};
using AssistGenerateReply =
    base::OnceCallback<void(std::optional<AssistOutcome>)>;
using AssistValidity = base::RepeatingCallback<bool()>;
// Publish one accepted server token to the active native Assist surface.
// False means the presentation ended or its bounded event queue is full.
using AssistDraftDelta = base::RepeatingCallback<bool(
    std::string_view chat_turn_id,
    std::string_view delta)>;
using AssistRun = base::OnceCallback<void(base::DictValue,
                                          std::string,
                                          std::string,
                                          std::string,
                                          AssistValidity,
                                          AssistDraftDelta,
                                          AssistGenerateReply)>;

inline constexpr char kAssistRetryAction[] = "retry_admission";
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

// `requested` is the presentation the page captured before it awaited the
// bridge. An empty request keeps `current`. A different id must not dispatch
// on the surface's newer presentation.
std::optional<std::string> PresentationToDispatch(std::string_view current,
                                                 std::string_view requested);

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_BRIDGE_H_
