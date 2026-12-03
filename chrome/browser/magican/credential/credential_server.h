// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_SERVER_H_
#define CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_SERVER_H_

#include <memory>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
#include "base/threading/thread.h"
#include "chrome/browser/magican/credential/credential_request.h"

namespace magican::credential {

// Same-uid unix socket. One request per connection: a length-prefixed JSON
// frame and no trailing bytes. Before any byte is read, the peer must be
// this user and must pass the live audit-token signature check for
// Magician, Desktop, or the desktop helper. An unsigned browser fails
// closed. A refused peer is closed with no reply. There is no developer
// escape. Not the settings socket and not the host-gateway listener.
// macOS and Linux. On Linux (P7-linux L5) the peer must instead be running
// Magician's root-owned /opt/magician/bin/magician, checked by the shared
// Linux peer verifier (common/linux_peer_verifier.h); a host that cannot
// verify peers keeps the socket off, and the typed Apps operations admit no
// one.

// Signing identifiers admitted on this socket. This is not lane Z's
// automation list: `agent-browser` is absent.
std::vector<std::string> AdmittedCredentialPeerIdentifiers();

// Typed Apps operations have their own signed-peer gate. The native daemon
// and Desktop may call them during coexistence. The helper stays outside it.
std::vector<std::string> AdmittedAppsPeerIdentifiers();
//
// The accept loop waits on poll() of the listen socket and a wake pipe.
// An authorize frame is handed to one worker so a Keychain or Secret
// Service dialog does not stall fetch or status. shutdown() on a listening
// socket does not unblock accept() on macOS, so the destructor closes the
// wake pipe instead.
// The accept thread is joined on the pool, not on the UI thread. It
// stops the authorize worker before it returns.
class CredentialServer {
 public:
  static std::unique_ptr<CredentialServer> Start(
      const base::FilePath& socket_path,
      std::unique_ptr<SessionSource> sessions,
      std::unique_ptr<FetchTransport> transport,
      std::unique_ptr<TccStatusSource> tcc,
      AppsOwnerHandler apps_owner = {});

  CredentialServer(const CredentialServer&) = delete;
  CredentialServer& operator=(const CredentialServer&) = delete;
  ~CredentialServer();

 private:
  explicit CredentialServer(base::FilePath socket_path);

  bool Listen();

  const base::FilePath socket_path_;
  // Moved into the accept thread once Start has posted the loop. Closed
  // here only when the thread never started.
  base::ScopedFD listen_fd_;
  base::ScopedFD wake_write_;
  bool bound_ = false;
  std::unique_ptr<base::Thread> thread_;
};

}  // namespace magican::credential

#endif  // CHROME_BROWSER_MAGICAN_CREDENTIAL_CREDENTIAL_SERVER_H_
