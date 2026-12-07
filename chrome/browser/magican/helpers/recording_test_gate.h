// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_RECORDING_TEST_GATE_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_RECORDING_TEST_GATE_H_

#include <string>
#include <string_view>

namespace magican::helpers {

// What a runtime ready or error means for the open recording test.
enum class RecordingTestEvent {
  kUnrelated,
  kReady,
  kFailed,
  kCancelled,
};

// One browser recording test correlated with the voice runtime.
// Queuing stop or cancel does not settle it. A runtime event settles it
// only when that event's recording_id is this test's id. A second cancel,
// after the first was queued and its event has not arrived, tells the
// caller to retire the runtime before settling.
class RecordingTestAttempt {
 public:
  void Begin(std::string test_id) {
    id_ = std::move(test_id);
    cancel_queued_ = false;
  }

  // False when cancel was already queued, or no test is open. The caller
  // then retires the runtime so a late event cannot be consumed.
  bool NoteCancel() {
    if (id_.empty() || cancel_queued_) {
      return false;
    }
    cancel_queued_ = true;
    return true;
  }

  void Settle() {
    id_.clear();
    cancel_queued_ = false;
  }

  bool open() const { return !id_.empty(); }
  bool cancel_queued() const { return cancel_queued_; }
  const std::string& id() const { return id_; }

  // `recording_id` is the runtime event's id. A missing or different id
  // does not settle this test.
  RecordingTestEvent Observe(std::string_view event,
                             const std::string* recording_id) const {
    if (id_.empty() || !recording_id || *recording_id != id_) {
      return RecordingTestEvent::kUnrelated;
    }
    if (event != "voice.recording.ready" && event != "voice.error") {
      return RecordingTestEvent::kUnrelated;
    }
    if (cancel_queued_) {
      return RecordingTestEvent::kCancelled;
    }
    if (event == "voice.recording.ready") {
      return RecordingTestEvent::kReady;
    }
    return RecordingTestEvent::kFailed;
  }

 private:
  std::string id_;
  bool cancel_queued_ = false;
};

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_RECORDING_TEST_GATE_H_
