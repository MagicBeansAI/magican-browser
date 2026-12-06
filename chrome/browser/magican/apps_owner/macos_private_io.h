// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PRIVATE_IO_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PRIVATE_IO_H_

#include <stddef.h>

#include <memory>
#include <optional>
#include <string_view>

#include "base/files/scoped_file.h"
#include "base/functional/callback_helpers.h"
#include "base/time/time.h"
#include "base/values.h"

namespace magican::apps_owner {

class OwnerStore;
struct MacosActionAuthority;

// One typed request's private CUA connection and physical lease. Call on a
// blocking worker with base sync primitives permitted. Destruction settles the
// daemon or transfers the still-held lease to the exit waiter.
class MacosPrivateIo {
 public:
  ~MacosPrivateIo();

  static std::unique_ptr<MacosPrivateIo> Start(
      const OwnerStore& owner,
      const MacosActionAuthority& authority,
      base::TimeTicks deadline,
      int wake_fd,
      int cancel_fd,
      base::ScopedClosureRunner on_settled);

  // These arguments come from the verifier and live owner preflights.
  std::optional<base::DictValue> Call(std::string_view verb,
                                      base::DictValue args,
                                      size_t byte_limit);

 private:
  struct Settlement;
  static void Settle(std::unique_ptr<Settlement> state);

  MacosPrivateIo(std::unique_ptr<Settlement> settlement,
                 base::ScopedFD socket,
                 base::TimeTicks deadline,
                 int wake_fd,
                 int cancel_fd);

  std::unique_ptr<Settlement> settlement_;
  base::ScopedFD socket_;
  base::TimeTicks deadline_;
  int wake_fd_;
  int cancel_fd_;
};

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_MACOS_PRIVATE_IO_H_
