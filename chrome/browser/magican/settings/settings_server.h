// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETTINGS_SETTINGS_SERVER_H_
#define CHROME_BROWSER_MAGICAN_SETTINGS_SETTINGS_SERVER_H_

#include <memory>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
#include "base/threading/thread.h"

namespace magican::settings {

// Blocking Band 1 transaction shared by the listener and trusted WebUI.
std::string HandleSettingsServiceRequest(const base::FilePath& config_path,
                                         std::string_view payload);

// Same-uid unix socket for the settings document. One request per connection:
// a length-prefixed JSON frame and no trailing bytes. The peer's uid is
// checked before any byte is read. There is no code-signature check, so
// Tauri can connect. POSIX only. Not the host-gateway listener.
//
// The accept loop waits on poll() of the listen socket and a wake pipe.
// shutdown() on a listening socket does not unblock accept() on macOS, so
// the destructor writes the pipe instead. The thread is joined on the pool,
// not on the UI thread.
class SettingsServer {
 public:
  static std::unique_ptr<SettingsServer> Start(
      const base::FilePath& socket_path,
      const base::FilePath& config_path);

  SettingsServer(const SettingsServer&) = delete;
  SettingsServer& operator=(const SettingsServer&) = delete;
  ~SettingsServer();

 private:
  SettingsServer(base::FilePath socket_path, base::FilePath config_path);

  bool Listen();

  const base::FilePath socket_path_;
  const base::FilePath config_path_;
  // Moved into the accept thread once Start has posted the loop. Closed
  // here only when the thread never started.
  base::ScopedFD listen_fd_;
  base::ScopedFD wake_write_;
  bool bound_ = false;
  std::unique_ptr<base::Thread> thread_;
};

}  // namespace magican::settings

#endif  // CHROME_BROWSER_MAGICAN_SETTINGS_SETTINGS_SERVER_H_
