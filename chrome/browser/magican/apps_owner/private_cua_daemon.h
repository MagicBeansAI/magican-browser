// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_PRIVATE_CUA_DAEMON_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_PRIVATE_CUA_DAEMON_H_

#include <Security/Security.h>

#include <memory>
#include <string_view>

#include "base/apple/scoped_cftyperef.h"
#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
#include "base/process/process.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/apps_owner/owner_store.h"

namespace magican::apps_owner {

// One browser-owned embedded daemon. Hold it on the typed owner's blocking
// sequence while it is in service. A new selection needs a fresh Start.
class PrivateCuaDaemon {
 public:
  ~PrivateCuaDaemon();

  static base::expected<std::unique_ptr<PrivateCuaDaemon>, StoreError> Start(
      const OwnerStore& owner,
      const base::FilePath& staged_executable,
      std::string_view approved_digest,
      base::TimeTicks permit_deadline,
      int wake_fd,
      int cancel_fd = -1);

  // Authenticate the connected live child and return that same socket.
  base::ScopedFD ConnectVerified() const;
  const base::FilePath& socket_path() const { return socket_; }

  // On the owner's blocking sequence with base sync primitives permitted,
  // close the lifetime pipe and prove the child exited. Keep the desktop
  // I/O lease on timeout and retry on the same owner.
  bool StopAndWait(base::TimeTicks deadline);

 private:
  static bool PeerMatches(int fd,
                          base::ProcessId child,
                          SecRequirementRef requirement,
                          CFDataRef cdhash);

  PrivateCuaDaemon(base::ScopedFD lease,
                   base::Process process,
                   base::ScopedFD liveness,
                   base::FilePath socket,
                   base::apple::ScopedCFTypeRef<SecRequirementRef> requirement,
                   base::apple::ScopedCFTypeRef<CFDataRef> cdhash);

  base::ScopedFD lease_;
  base::Process process_;
  base::ScopedFD liveness_;
  base::FilePath socket_;
  base::apple::ScopedCFTypeRef<SecRequirementRef> requirement_;
  base::apple::ScopedCFTypeRef<CFDataRef> cdhash_;
};

namespace internal {

enum class CuaChildState { kRunning, kExited, kUncertain };

// Classifies a waitpid(child, ..., WNOHANG) result without consulting a
// second process lookup. Only reaping the exact child proves terminal exit.
CuaChildState ClassifyCuaChildWait(base::ProcessId child,
                                  base::ProcessId waited,
                                  int status);

}  // namespace internal

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_PRIVATE_CUA_DAEMON_H_
