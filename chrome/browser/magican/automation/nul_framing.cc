// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/nul_framing.h"

#include <algorithm>

namespace magican::automation {

NulFrameReader::NulFrameReader(size_t max_message_bytes)
    : max_message_bytes_(max_message_bytes) {}

NulFrameReader::~NulFrameReader() = default;

NulFrameReader::Result NulFrameReader::Append(
    base::span<const uint8_t> bytes,
    std::vector<std::string>& messages) {
  for (uint8_t byte : bytes) {
    if (byte == 0u) {
      messages.push_back(std::move(pending_));
      pending_.clear();
      continue;
    }
    if (pending_.size() >= max_message_bytes_) {
      pending_.clear();
      return Result::kOverflow;
    }
    pending_.push_back(static_cast<char>(byte));
  }
  return Result::kOk;
}

std::string FrameMessage(std::string_view message) {
  std::string framed;
  framed.reserve(message.size() + 1);
  framed.append(message);
  framed.push_back('\0');
  return framed;
}

}  // namespace magican::automation
