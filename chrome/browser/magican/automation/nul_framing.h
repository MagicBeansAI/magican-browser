// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_NUL_FRAMING_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_NUL_FRAMING_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "base/containers/span.h"

namespace magican::automation {

// Largest message a client may send (spec §4.4: 16 MiB, matching the
// frame_size the magicutor proxy accepted).
inline constexpr size_t kMaxInboundMessageBytes = 16 * 1024 * 1024;

// Largest message the browser sends. Bigger responses become an error
// (spec §4.4).
inline constexpr size_t kMaxOutboundMessageBytes = 64 * 1024 * 1024;

// Splits a byte stream into NUL-terminated messages: the JSON mode of
// --remote-debugging-pipe (content/browser/devtools/devtools_pipe_handler.cc,
// PipeReaderASCIIZ). That reader sits in an anonymous namespace inside
// content/browser, so it is copied here rather than linked.
class NulFrameReader {
 public:
  enum class Result {
    kOk,
    // A message grew past the limit without a terminating NUL. The caller
    // closes the connection; the reader must not be used again.
    kOverflow,
  };

  explicit NulFrameReader(size_t max_message_bytes = kMaxInboundMessageBytes);
  NulFrameReader(const NulFrameReader&) = delete;
  NulFrameReader& operator=(const NulFrameReader&) = delete;
  ~NulFrameReader();

  // Appends `bytes` and moves every complete message into `messages`, in
  // order, without its NUL. Bytes after the last NUL are kept for the next
  // call.
  Result Append(base::span<const uint8_t> bytes,
                std::vector<std::string>& messages);

  size_t buffered_bytes() const { return pending_.size(); }

 private:
  const size_t max_message_bytes_;
  std::string pending_;
};

// Returns `message` followed by one NUL byte, ready to write.
std::string FrameMessage(std::string_view message);

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_NUL_FRAMING_H_
