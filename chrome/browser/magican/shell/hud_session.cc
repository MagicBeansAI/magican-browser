// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/hud_session.h"

#include <string>
#include <string_view>

#include "base/check.h"
#include "base/logging.h"
#include "base/strings/string_util.h"

namespace magican::shell {

namespace {

constexpr size_t kHudTokenMaxBytes = 128;
constexpr size_t kOverlayLogMaxBytes = 400;

bool IsTokenChar(unsigned char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
         (c >= '0' && c <= '9') || c == '.' || c == '_' || c == ':' ||
         c == '-';
}

// Tokens are 1..128 bytes of [A-Za-z0-9._:-]. An empty session id is
// allowed only where the caller says so.
bool IsHudToken(std::string_view text, bool allow_empty) {
  if (text.empty()) {
    return allow_empty;
  }
  if (text.size() > kHudTokenMaxBytes) {
    return false;
  }
  for (unsigned char c : text) {
    if (!IsTokenChar(c)) {
      return false;
    }
  }
  return true;
}

}  // namespace

HudScope HudScope::Desktop() {
  HudScope scope;
  scope.thread_id = "desktop-general";
  return scope;
}

HudWindowAcquisition::~HudWindowAcquisition() = default;

StubHudWindowAcquisition::StubHudWindowAcquisition() = default;
StubHudWindowAcquisition::~StubHudWindowAcquisition() = default;

bool StubHudWindowAcquisition::Acquire(const HudPresentation& presentation) {
  ++acquire_count_;
  last_ = presentation;
  return false;
}

void StubHudWindowAcquisition::Release() {
  ++release_count_;
}

HudSession::HudSession(HudWindowAcquisition* acquisition)
    : acquisition_(acquisition) {
  CHECK(acquisition_);
}

HudSession::~HudSession() {
  // A session destroyed while shown still releases the signed window.
  Hide();
}

HudResult HudSession::Show(const HudScope& scope) {
  if (!IsHudToken(scope.thread_id, /*allow_empty=*/false) ||
      !IsHudToken(scope.session_id, /*allow_empty=*/true)) {
    return HudResult::kRefused;
  }
  if (visible_) {
    if (thread_id_ != scope.thread_id || session_id_ != scope.session_id) {
      return HudResult::kScopeMismatch;
    }
    Present();
    return HudResult::kOk;
  }
  visible_ = true;
  expanded_ = false;
  file_picker_open_ = false;
  thread_id_ = scope.thread_id;
  session_id_ = scope.session_id;
  selected_execution_id_.clear();
  Present();
  return HudResult::kOk;
}

HudResult HudSession::Hide() {
  if (!visible_) {
    return HudResult::kOk;
  }
  visible_ = false;
  expanded_ = false;
  file_picker_open_ = false;
  window_acquired_ = false;
  thread_id_.clear();
  session_id_.clear();
  selected_execution_id_.clear();
  acquisition_->Release();
  return HudResult::kOk;
}

HudResult HudSession::RequireScope(const HudScope& scope) const {
  if (!IsHudToken(scope.thread_id, /*allow_empty=*/false) ||
      !IsHudToken(scope.session_id, /*allow_empty=*/true)) {
    return HudResult::kRefused;
  }
  if (!visible_) {
    return HudResult::kRefused;
  }
  if (thread_id_ != scope.thread_id || session_id_ != scope.session_id) {
    return HudResult::kScopeMismatch;
  }
  return HudResult::kOk;
}

HudResult HudSession::SetExpanded(const HudScope& scope, bool expanded) {
  const HudResult gate = RequireScope(scope);
  if (gate != HudResult::kOk) {
    return gate;
  }
  if (expanded_ == expanded) {
    return HudResult::kOk;
  }
  expanded_ = expanded;
  Present();
  return HudResult::kOk;
}

HudResult HudSession::SetFilePickerOpen(const HudScope& scope, bool open) {
  const HudResult gate = RequireScope(scope);
  if (gate != HudResult::kOk) {
    return gate;
  }
  file_picker_open_ = open;
  return HudResult::kOk;
}

HudResult HudSession::SelectExecution(const HudScope& scope,
                                      std::string execution_id) {
  const HudResult gate = RequireScope(scope);
  if (gate != HudResult::kOk) {
    return gate;
  }
  if (execution_id.empty()) {
    selected_execution_id_.clear();
    return HudResult::kOk;
  }
  if (!IsHudToken(execution_id, /*allow_empty=*/false)) {
    return HudResult::kRefused;
  }
  selected_execution_id_ = std::move(execution_id);
  return HudResult::kOk;
}

std::string HudSession::OverlayLog(std::string_view message) {
  const std::string_view trimmed =
      base::TrimWhitespaceASCII(message, base::TRIM_ALL);
  if (trimmed.empty()) {
    return std::string();
  }
  const std::string line(base::TruncateUTF8ToByteSize(trimmed,
                                                      kOverlayLogMaxBytes));
  last_overlay_log_ = line;
  LOG(INFO) << "overlay page: " << line;
  return line;
}

HudState HudSession::state() const {
  HudState state;
  state.visible = visible_;
  state.expanded = expanded_;
  state.file_picker_open = file_picker_open_;
  state.window_acquired = window_acquired_;
  state.thread_id = thread_id_;
  state.session_id = session_id_;
  state.selected_execution_id = selected_execution_id_;
  return state;
}

void HudSession::Present() {
  HudPresentation presentation;
  presentation.visible = visible_;
  presentation.expanded = expanded_;
  presentation.file_picker_open = file_picker_open_;
  presentation.thread_id = thread_id_;
  presentation.session_id = session_id_;
  presentation.selected_execution_id = selected_execution_id_;
  window_acquired_ = acquisition_->Acquire(presentation);
}

}  // namespace magican::shell
