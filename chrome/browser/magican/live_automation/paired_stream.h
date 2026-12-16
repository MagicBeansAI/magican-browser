// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_PAIRED_STREAM_H_
#define CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_PAIRED_STREAM_H_

#include <optional>
#include <string>

namespace magican::live_automation {

// One inherited socket from the test supervisor. No listener or path lookup.
// The owner pumps at most one bounded read per UI turn. Any failed write
// retires both directions, including a possibly sent frame prefix.
class PairedStream {
 public:
  explicit PairedStream(int borrowed_fd);
  ~PairedStream();
  PairedStream(const PairedStream&) = delete;
  PairedStream& operator=(const PairedStream&) = delete;

  bool open() const { return fd_ >= 0; }
  void Close();
  bool Send(std::string frame);
  bool Quiet() const;
  std::optional<std::string> Read();

 private:
  static constexpr size_t kLimit = 4096;
  int fd_ = -1;
  std::string pending_;
};

}  // namespace magican::live_automation
#endif  // CHROME_BROWSER_MAGICAN_LIVE_AUTOMATION_PAIRED_STREAM_H_
