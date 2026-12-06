// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_DROP_SPEECH_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_DROP_SPEECH_H_

#include <atomic>
#include <optional>
#include <string>

#include "base/functional/callback.h"
#include "base/memory/ref_counted.h"
#include "base/time/time.h"
#include "chrome/browser/magican/helpers/wire.h"

namespace magican::helpers {

class DropSpeechQueue;

// One browser-owned hold. The signed helper worker reads the intent and
// delivers its one terminal result back to the document that started it.
class DropSpeechCapture : public base::RefCountedThreadSafe<DropSpeechCapture> {
 public:
  using Reply = base::OnceCallback<void(std::string)>;
  enum class Intent { kHeld, kReleased, kCancelled };

  void Release();
  void Cancel();

 private:
  friend class base::RefCountedThreadSafe<DropSpeechCapture>;
  friend class DropSpeechQueue;
  friend class DropSpeechWorker;
  DropSpeechCapture(base::RepeatingClosure wake, Reply reply);
  ~DropSpeechCapture();

  std::atomic<Intent> intent_{Intent::kHeld};
  const base::RepeatingClosure wake_;
  Reply reply_;
};

// UI sequence. Connects only to a currently authenticated, idle helper
// supervisor. The callback always runs on the caller's sequence.
scoped_refptr<DropSpeechCapture> BeginDropSpeech(
    DropSpeechCapture::Reply reply);

// Lives on one authenticated supervisor worker. Each hold owns a fresh
// speech lease, and the worker never retries a hold across disconnection.
class DropSpeechWorker {
 public:
  using Request =
      base::RepeatingCallback<std::optional<Message>(std::string,
                                                     base::DictValue)>;

  explicit DropSpeechWorker(base::RepeatingClosure wake);
  ~DropSpeechWorker();
  bool Poll(const Request& request);
  void OnEvent(const Message& message);
  bool active() const { return !!capture_; }
  // True once this hold has voice.acquire. The checkpoint yields first.
  bool holds_lease() const { return !lease_.empty(); }
  // A document hold is waiting and this worker has not taken it yet.
  bool queued();

 private:
  enum class Phase { kIdle, kRecording, kTranscribing };
  bool Finish(const Request& request);

  const scoped_refptr<DropSpeechQueue> queue_;
  scoped_refptr<DropSpeechCapture> capture_;
  Phase phase_ = Phase::kIdle;
  std::string lease_;
  std::optional<std::string> transcript_;
  base::TimeTicks deadline_;
};

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_DROP_SPEECH_H_
