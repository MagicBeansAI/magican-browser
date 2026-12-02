// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_PRIVATE_ENDPOINT_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_PRIVATE_ENDPOINT_H_

#include <memory>
#include <string>
#include <string_view>

#include "base/files/scoped_file.h"
#include "base/functional/callback.h"

namespace magican::automation {

// The client end of one of the browser's private endpoints
// (AutomationServer::OpenPrivateEndpoint, Gap 5): NUL-framed JSON, as on
// browser.sock (contract v1 §2). One sequence.
class PrivateEndpoint {
 public:
  using MessageCallback = base::RepeatingCallback<void(std::string)>;

  virtual ~PrivateEndpoint() = default;

  // Delivers each message from the server, without its NUL, in order, and
  // then `closed` once when the connection ends. Both run on the calling
  // sequence, never inside Start or Send. Call once.
  virtual void Start(MessageCallback on_message, base::OnceClosure closed) = 0;
  // Queues one message for the server. False when the endpoint is closed or
  // its outbound queue is over its cap (the endpoint then closes).
  virtual bool Send(std::string_view message) = 0;
};

// Owns `fd`, the client end of a socket pair. Reads on its own thread and
// writes on a pool sequence, as the server's connections do. Destroying it
// lets messages already sent reach the server, then closes the socket.
std::unique_ptr<PrivateEndpoint> CreatePrivateEndpoint(base::ScopedFD fd);

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_PRIVATE_ENDPOINT_H_
