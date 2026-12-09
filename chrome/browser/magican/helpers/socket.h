// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_SOCKET_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_SOCKET_H_

#include <sys/types.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
#include "base/files/scoped_temp_dir.h"
#include "base/time/time.h"
#include "chrome/browser/magican/helpers/wire.h"

namespace magican::helpers {

inline constexpr base::TimeDelta kHandshakeTimeout = base::Seconds(5);

struct Listener {
  base::ScopedFD owner_lock;
  base::ScopedTempDir directory;
  base::FilePath socket_path;
  base::ScopedFD socket;
};

struct SpeechFiles {
  base::ScopedFD request;
  base::ScopedFD response;
};

// One listener per login user's temporary directory. Call on a blocking
// sequence. The private, per-launch socket path is removed with the listener.
std::unique_ptr<Listener> CreateListener(
    std::string_view directory_name = "magican-helper");

// Local signing preflight for explaining an unavailable helper. Real IPC
// still verifies both protocol peers against the signed process requirement.
bool HasSignedHelperPeerIdentity();

// Closing the browser end cancels the attempt and wakes its worker.
bool ControlClosed(int control_fd);

base::ScopedFD AcceptPeer(const Listener& listener,
                          pid_t pid,
                          int cancel_fd,
                          base::TimeTicks deadline,
                          std::string_view signing_id = kHelperSigningId);
base::ScopedFD ConnectToBrowser(const base::FilePath& path,
                                pid_t pid,
                                base::TimeTicks deadline);

// Transfers a reference to the locked file description after mutual peer
// authentication. The helper holds it until the process exits, even if its
// browser dies. The descriptor is carried before the JSON handshake.
bool ShareOwnerLock(int peer_fd,
                    int owner_fd,
                    int cancel_fd,
                    base::TimeTicks deadline);
base::ScopedFD ReceiveOwnerLock(int peer_fd, base::TimeTicks deadline);
bool ShareHelperDescriptors(int peer_fd,
                            const std::vector<int>& descriptors,
                            int cancel_fd,
                            base::TimeTicks deadline);

// Requires a peer admitted by AcceptPeer or ConnectToBrowser. A failed read or
// write ends the channel. cancel_fd is borrowed for the Channel's lifetime.
class Channel {
 public:
  explicit Channel(base::ScopedFD socket, int cancel_fd = -1);
  ~Channel();

  bool Send(const Message& message, base::TimeTicks deadline);
  // Work arriving on work_fd interrupts an idle read without discarding
  // partial frame bytes. The caller owns and drains that descriptor.
  std::optional<Message> Receive(base::TimeTicks deadline,
                                 bool* idle = nullptr,
                                 int work_fd = -1);
  // Only between the acknowledged speech.prepare and the next JSON frame.
  bool SendSpeechFiles(int request, int response, base::TimeTicks deadline);
  std::optional<SpeechFiles> ReceiveSpeechFiles(base::TimeTicks deadline);
  void DetachCancellation();

 private:
  base::ScopedFD socket_;
  int cancel_fd_;
  std::string pending_;
};

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_SOCKET_H_
