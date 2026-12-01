// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_HOST_SPEECH_PROTOCOL_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_HOST_SPEECH_PROTOCOL_H_

#include <array>
#include <cstddef>
#include <optional>
#include <string_view>

namespace magican::helpers {

inline constexpr size_t kMaxHostSpeechRequestBytes = 40 * 1024 * 1024;
inline constexpr size_t kMaxHostSpeechResponseBytes = 64 * 1024 * 1024;

enum class HostSpeechOperation { kStatus, kTranscribe, kSynthesize };

inline constexpr auto kHostSpeechOperations = std::to_array({
    HostSpeechOperation::kStatus,
    HostSpeechOperation::kTranscribe,
    HostSpeechOperation::kSynthesize,
});

constexpr size_t HostSpeechSlot(HostSpeechOperation operation) {
  return static_cast<size_t>(operation);
}

inline const char* HostSpeechOperationName(HostSpeechOperation operation) {
  switch (operation) {
    case HostSpeechOperation::kStatus:
      return "status";
    case HostSpeechOperation::kTranscribe:
      return "transcribe";
    case HostSpeechOperation::kSynthesize:
      return "synthesize";
  }
}

inline std::optional<HostSpeechOperation> ParseHostSpeechOperation(
    std::string_view name) {
  if (name == "status") {
    return HostSpeechOperation::kStatus;
  }
  if (name == "transcribe") {
    return HostSpeechOperation::kTranscribe;
  }
  if (name == "synthesize") {
    return HostSpeechOperation::kSynthesize;
  }
  return std::nullopt;
}

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_HOST_SPEECH_PROTOCOL_H_
