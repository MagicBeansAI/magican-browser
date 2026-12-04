// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_HOST_SPEECH_BRIDGE_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_HOST_SPEECH_BRIDGE_H_

#include <atomic>
#include <optional>
#include <string>
#include <string_view>

#include "base/files/file.h"
#include "base/functional/callback.h"
#include "base/memory/ref_counted.h"
#include "base/synchronization/waitable_event.h"
#include "base/time/time.h"
#include "chrome/browser/magican/helpers/host_speech_protocol.h"
#include "chrome/browser/magican/helpers/socket.h"

namespace magican::helpers {

struct HostSpeechReply {
  int status;
  std::string body;
};

class HostSpeechClient;
class HostSpeechQueue;

class HostSpeechWake : public base::RefCountedThreadSafe<HostSpeechWake> {
 public:
  HostSpeechWake();
  int read_fd() const { return read_.get(); }
  void Signal() const;
  void Drain() const;

 private:
  friend class base::RefCountedThreadSafe<HostSpeechWake>;
  ~HostSpeechWake();
  base::ScopedFD read_;
  base::ScopedFD write_;
};

class HostSpeechJob : public base::RefCountedThreadSafe<HostSpeechJob> {
 public:
  HostSpeechJob(HostSpeechOperation operation,
                std::string_view body,
                scoped_refptr<HostSpeechWake> wake);

  // The admitted HTTP worker owns cancellation and reads the reply after Wait.
  void Cancel();
  bool Wait(base::TimeDelta timeout);
  HostSpeechReply TakeReply();
  base::TimeTicks deadline() const { return deadline_; }

 private:
  friend class HostSpeechClient;
  friend class HostSpeechQueue;
  friend class base::RefCountedThreadSafe<HostSpeechJob>;
  ~HostSpeechJob();

  void Complete(HostSpeechReply reply);

  const HostSpeechOperation operation_;
  const scoped_refptr<HostSpeechWake> wake_;
  const base::TimeTicks deadline_;
  std::string body_;
  std::atomic_bool cancelled_{false};
  base::WaitableEvent done_;
  HostSpeechReply reply_{0, {}};
};

// The signed connection has independent, bounded queues for status,
// transcription and synthesis. Callers enforce their own surface and scope.
scoped_refptr<HostSpeechJob> SubmitHostSpeech(HostSpeechOperation operation,
                                              std::string_view body);

// Browser supervisor worker, scoped to one signed connection. Bulk data
// never shares the JSON frame buffer with voice or surface events.
class HostSpeechClient {
 public:
  using Request =
      base::RepeatingCallback<std::optional<Message>(std::string,
                                                     base::DictValue)>;

  HostSpeechClient(HostSpeechOperation operation,
                   scoped_refptr<HostSpeechWake> wake);
  ~HostSpeechClient();
  bool Poll(Channel& channel, const Request& request);
  void Disconnect();
  bool active() const { return active_ != nullptr; }

 private:
  void Finish(HostSpeechReply reply);

  const HostSpeechOperation operation_;
  scoped_refptr<HostSpeechQueue> queue_;
  scoped_refptr<HostSpeechJob> active_;
  base::File response_;
  base::TimeTicks next_poll_;
};

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_HOST_SPEECH_BRIDGE_H_
