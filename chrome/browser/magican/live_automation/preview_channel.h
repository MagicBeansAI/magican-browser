// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_PREVIEW_CHANNEL_H_
#define CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_PREVIEW_CHANNEL_H_

#include <string>
#include <string_view>

#include "chrome/browser/magican/live_automation/decision_preview.h"

namespace magican::live_automation {

// In-memory payload boundary. The caller provides authenticated endpoint
// identities and a fresh session from setup. No socket or input authority.
class PreviewChannel {
 public:
  using Scope = DecisionPreview::Scope;
  using TimePoint = DecisionPreview::TimePoint;
  using Result = DecisionPreview::Result;

  PreviewChannel(Scope owner, uint64_t report_id, TimePoint deadline,
                 std::string_view negotiated, std::string_view session);
  bool admitted() const { return !session_.empty(); }
  DecisionPreview& preview() { return preview_; }
  // Send immediately to this verified recipient. Never queue across sessions.
  std::optional<std::string> Next(Scope current, Scope recipient, TimePoint now);
  Result Receive(Scope current, Scope sender, TimePoint now,
                 std::string_view bytes);

 private:
  Result Malformed();
  const Scope owner_;
  std::string session_;
  DecisionPreview preview_;
  uint64_t cancelled_ = 0;
};

}  // namespace magican::live_automation

#endif  // CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_PREVIEW_CHANNEL_H_
