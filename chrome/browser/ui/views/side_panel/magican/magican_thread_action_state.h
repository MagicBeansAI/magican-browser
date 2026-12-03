// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_VIEWS_SIDE_PANEL_MAGICAN_MAGICAN_THREAD_ACTION_STATE_H_
#define CHROME_BROWSER_UI_VIEWS_SIDE_PANEL_MAGICAN_MAGICAN_THREAD_ACTION_STATE_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace magican {

// The coordinator owns the source capture separately. Losing it cannot
// invalidate the submitted text or the one permitted opening navigation.
class ThreadActionState {
 public:
  ThreadActionState();
  ~ThreadActionState();

  bool Submit(std::string prompt) {
    if (prompt.empty() || prompt.size() > 16384 || prompt_) {
      return false;
    }
    prompt_ = std::move(prompt);
    return true;
  }

  void SetSampling(bool sampling) { sampling_ = sampling; }
  bool sampling() const { return sampling_; }
  bool available() const { return prompt_.has_value() && !sampling_; }

  std::optional<std::string> TakePrompt() {
    return available() ? std::exchange(prompt_, std::nullopt) : std::nullopt;
  }

  void StartOpeningThread() { opening_thread_ = true; }
  bool NeedsOpeningNavigation() const {
    return opening_thread_ && !opening_navigation_;
  }

  bool KeepForNavigation(int64_t id, bool is_thread_open) {
    if (NeedsOpeningNavigation() && is_thread_open) {
      opening_navigation_ = id;
      return true;
    }
    return false;
  }

  bool WasFailedOpeningNavigation(int64_t id, bool is_thread_commit) const {
    return opening_navigation_ == id && !is_thread_commit;
  }

 private:
  std::optional<std::string> prompt_;
  bool sampling_ = false;
  bool opening_thread_ = false;
  std::optional<int64_t> opening_navigation_;
};

inline bool MatchesThreadPurpose(const std::optional<std::string>& confirmed_id,
                                 std::string_view confirmed_scope,
                                 const std::optional<std::string>& id,
                                 std::string_view scope) {
  return confirmed_id == id && confirmed_scope == scope;
}

}  // namespace magican

#endif  // CHROME_BROWSER_UI_VIEWS_SIDE_PANEL_MAGICAN_MAGICAN_THREAD_ACTION_STATE_H_
