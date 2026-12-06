// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SHELL_HUD_SESSION_H_
#define CHROME_BROWSER_MAGICAN_SHELL_HUD_SESSION_H_

#include <string>
#include <string_view>

#include "base/memory/raw_ptr.h"
#include "chrome/browser/magican/shell/hud_window.h"

namespace magican::shell {

// Why a HUD command stopped. A bad token is a refusal. A live session
// that the caller does not match is a scope mismatch, and the session
// stays as it was.
enum class HudResult {
  kOk,
  kRefused,
  kScopeMismatch,
};

// Browser-owned HUD state. `window_acquired` is the signed overlay from
// lane H, which the stub never grants. `visible` is the browser wanting
// the HUD shown, including in the quick box.
struct HudState {
  bool visible = false;
  bool expanded = false;
  bool file_picker_open = false;
  bool window_acquired = false;
  std::string thread_id;
  std::string session_id;
  std::string selected_execution_id;
};

// The shell's HUD session (lane U1). UI thread only. The quick box calls
// Show, Hide, and the file-picker setter. The page has no JS bridge.
// Expand, overlay log, and execution selection are the browser's command
// surface; nothing in this slice sends them to the helper. The helper's
// older hide and expand commands stay until the Assist rebase.
class HudSession {
 public:
  // `acquisition` is not owned and must outlive this session.
  explicit HudSession(HudWindowAcquisition* acquisition);
  HudSession(const HudSession&) = delete;
  HudSession& operator=(const HudSession&) = delete;
  ~HudSession();

  // Binds `scope` when the HUD is hidden. The same scope while it is
  // showing presents again and keeps expand, the file picker, and the
  // selection. A different thread or session does not.
  HudResult Show(const HudScope& scope);
  // Dismisses whatever is showing. No scope check.
  HudResult Hide();
  HudResult SetExpanded(const HudScope& scope, bool expanded);
  // Does not acquire a window. An open picker holds the quick box up.
  HudResult SetFilePickerOpen(const HudScope& scope, bool open);
  // Empty clears. A well-formed id is stored and not fetched.
  HudResult SelectExecution(const HudScope& scope, std::string execution_id);

  // Trims, drops an empty line, and keeps at most 400 UTF-8 bytes.
  // Returns the logged line, or empty when the line was dropped.
  std::string OverlayLog(std::string_view message);

  HudState state() const;
  bool file_picker_open() const { return file_picker_open_; }
  const std::string& last_overlay_log() const { return last_overlay_log_; }

 private:
  HudResult RequireScope(const HudScope& scope) const;
  void Present();

  const raw_ptr<HudWindowAcquisition> acquisition_;
  bool visible_ = false;
  bool expanded_ = false;
  bool file_picker_open_ = false;
  bool window_acquired_ = false;
  std::string thread_id_;
  std::string session_id_;
  std::string selected_execution_id_;
  std::string last_overlay_log_;
};

}  // namespace magican::shell

#endif  // CHROME_BROWSER_MAGICAN_SHELL_HUD_SESSION_H_
