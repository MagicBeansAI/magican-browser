// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_HOST_RELAY_SESSION_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_HOST_RELAY_SESSION_H_

#include <optional>
#include <string>

#include "base/files/file_path.h"
#include "base/functional/callback.h"

namespace magican::runtime {

// Where a relay session runs: the container CLI and the container, and
// the runtime root whose run/host-gateway.token holds the active gateway
// owner's host token (X1 r1 I1).
struct RelayTarget {
  RelayTarget();
  RelayTarget(base::FilePath program,
              std::string container_name,
              base::FilePath runtime_root = base::FilePath());
  RelayTarget(const RelayTarget&);
  RelayTarget& operator=(const RelayTarget&);
  ~RelayTarget();

  base::FilePath program;
  std::string container_name;
  base::FilePath runtime_root;
};

// The relay to run now, or nullopt for none. Called on the relay thread
// every 5 s, and every 2 s while a session runs. Blocking.
using RelayTargetCallback =
    base::RepeatingCallback<std::optional<RelayTarget>()>;

// Tauri's monitor() (container_host_relay.rs:170-205) on the calling
// thread, until `wake_fd` is readable or hangs up. A session runs
// `<program> exec --interactive <name> /usr/bin/python3 -u -c <worker>`
// with stdin and stdout piped and stderr to /dev/null, waits 20 s for the
// worker's ready line, then answers its requests one at a time through
// 127.0.0.1:3017 (130 s each, 15 s to write the answer back), with the
// owner's host token read from `runtime_root` for each guarded route.
// Every wait polls the wake pipe and, every 2 s, the target: a wake or a
// changed target ends the session, which closes the exec's stdin and kills
// it. A failed session is retried after 5 s. Bodies and tokens are never
// logged. Blocking; for a dedicated thread with base sync primitives.
void RunHostRelayLoop(int wake_fd, const RelayTargetCallback& target);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_HOST_RELAY_SESSION_H_
