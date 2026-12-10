// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/assist_bridge.h"

#include "base/strings/string_util.h"
#include "base/uuid.h"

namespace magican::helpers {

std::optional<Message> MakeAssistGenerateEvent(std::string_view command,
                                               std::string_view lease,
                                               std::string_view presentation,
                                               std::string_view id,
                                               std::string_view action,
                                               std::string_view personality,
                                               std::string_view prompt) {
  if (command != "invoke_contextual_assist_action" ||
      !base::Uuid::ParseLowercase(lease).is_valid() ||
      !base::Uuid::ParseLowercase(presentation).is_valid() ||
      !base::Uuid::ParseLowercase(id).is_valid() || action.empty() ||
      action.size() > 96 ||
      !base::ContainsOnlyChars(action,
                               "abcdefghijklmnopqrstuvwxyz0123456789-_") ||
      personality.size() > 128 || prompt.size() > 8192 ||
      personality.find('\0') != std::string_view::npos ||
      prompt.find('\0') != std::string_view::npos) {
    return std::nullopt;
  }
  return Message{
      Message::Kind::kEvent, 0, kAssistGenerate,
      base::DictValue()
          .Set("lease", lease)
          .Set("presentation", presentation)
          .Set("id", id)
          .Set("action", action)
          .Set("personality", personality.empty() ? "active" : personality)
          .Set("prompt", prompt)};
}

std::optional<std::string> PresentationToDispatch(std::string_view current,
                                                 std::string_view requested) {
  // The two-argument trim returns a view into its argument. That view does
  // not copy-initialize a string, so the copy happens only on the way out.
  const std::string_view current_id =
      base::TrimWhitespaceASCII(current, base::TRIM_ALL);
  const std::string_view requested_id =
      base::TrimWhitespaceASCII(requested, base::TRIM_ALL);
  if (current_id.empty()) {
    return std::nullopt;
  }
  if (!requested_id.empty() && requested_id != current_id) {
    return std::nullopt;
  }
  return std::string(current_id);
}

}  // namespace magican::helpers
