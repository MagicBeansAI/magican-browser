// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_AUTOMATION_SERVER_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_AUTOMATION_SERVER_H_

#include <map>
#include <memory>

#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "chrome/browser/magican/automation/client_identity.h"

namespace base {
class Thread;
}  // namespace base

namespace magican::automation {

class AutomationHost;
class PeerVerifier;

// Serves browser.sock (plans/work/contract-browser-sock.md): an owner-only
// unix socket carrying NUL-framed JSON CDP, one AutomationSession per
// connection. Accepting, reading and writing block on their own threads, as
// --remote-debugging-pipe does (devtools_pipe_handler.cc); sessions run on
// the UI thread. POSIX only.
class AutomationServer {
 public:
  // Binds `socket_path` and starts accepting. Each same-uid peer must also
  // pass `verifier` before its first byte is read. Null on failure (logged).
  static std::unique_ptr<AutomationServer> Start(
      const base::FilePath& socket_path,
      AutomationHost* host,
      std::unique_ptr<PeerVerifier> verifier);

  // Whether something already accepts connections on `socket_path`: the
  // "another browser serves" case in which Start() fails. Blocking connect(2)
  // on a local socket; UI thread is fine, as Start() itself probes the same
  // way.
  static bool IsServed(const base::FilePath& socket_path);

  AutomationServer(const AutomationServer&) = delete;
  AutomationServer& operator=(const AutomationServer&) = delete;
  // Stops accepting, closes every connection and removes the socket file.
  ~AutomationServer();

  // Gap 5: a connection the browser opens to itself, for the Edge worker in
  // this process. The server keeps one end of a new unix socket pair as a
  // connection whose peer is PeerIdentity::Internal(role): the role is
  // assigned here, never claimed. It then runs the same framing, session
  // and lane-token rules as a socket connection. Returns the other end, or
  // an invalid descriptor on failure or for InternalRole::kNone. Public
  // admission and the peer checks are not involved. UI thread.
  base::ScopedFD OpenPrivateEndpoint(InternalRole role);

  // P5-headless (Opus r1 A): serves `fd`, the browser's end of the socket
  // pair its supervisor passed at spawn (kControlFdSwitch), as a connection
  // whose peer is PeerIdentity::SupervisorChannel(). `fd` must already be a
  // connected unix stream socket. `on_closed` runs (posted, once) when that
  // connection closes, unless the server is being destroyed: no other
  // control connection can follow it. Returns false if the connection can't
  // start. UI thread.
  bool AdoptSupervisorChannel(base::ScopedFD fd, base::OnceClosure on_closed);

 private:
  class Connection;
  class Acceptor;

  AutomationServer(base::FilePath socket_path, AutomationHost* host);

  void OnAccepted(base::ScopedFD fd, PeerIdentity peer);
  void OnConnectionClosed(Connection* connection);

  const base::FilePath socket_path_;
  const raw_ptr<AutomationHost> host_;
  std::unique_ptr<Acceptor> acceptor_;
  std::map<Connection*, std::unique_ptr<Connection>> connections_;
  // The supervisor's channel while it is open, and what runs when it closes.
  raw_ptr<Connection> supervisor_connection_ = nullptr;
  base::OnceClosure on_supervisor_closed_;
  base::WeakPtrFactory<AutomationServer> weak_factory_{this};
};

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_AUTOMATION_SERVER_H_
