// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_AUTOMATION_SERVER_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_AUTOMATION_SERVER_H_

#include <map>
#include <memory>

#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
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

  AutomationServer(const AutomationServer&) = delete;
  AutomationServer& operator=(const AutomationServer&) = delete;
  // Stops accepting, closes every connection and removes the socket file.
  ~AutomationServer();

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
  base::WeakPtrFactory<AutomationServer> weak_factory_{this};
};

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_AUTOMATION_SERVER_H_
