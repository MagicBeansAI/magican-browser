// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETTINGS_SETTINGS_SERVER_H_
#define CHROME_BROWSER_MAGICAN_SETTINGS_SETTINGS_SERVER_H_

#include <atomic>
#include <memory>

#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
#include "base/synchronization/lock.h"
#include "base/threading/simple_thread.h"

namespace magican::settings {

// Same-uid unix socket for the settings document. One request per connection:
// a length-prefixed JSON frame and no trailing bytes. The peer's uid is
// checked before any byte is read. There is no code-signature check, so
// Tauri can connect. POSIX only. Not the host-gateway listener.
class SettingsServer : public base::DelegateSimpleThread::Delegate {
 public:
  static std::unique_ptr<SettingsServer> Start(
      const base::FilePath& socket_path,
      const base::FilePath& config_path);

  SettingsServer(const SettingsServer&) = delete;
  SettingsServer& operator=(const SettingsServer&) = delete;
  ~SettingsServer() override;

 private:
  SettingsServer(base::FilePath socket_path, base::FilePath config_path);

  bool Listen();
  void Run() override;
  void Serve(base::ScopedFD client);

  const base::FilePath socket_path_;
  const base::FilePath config_path_;
  base::ScopedFD listen_fd_;
  bool bound_ = false;
  std::atomic<bool> stop_{false};
  // Held across the file read, apply, and write. Not held while the
  // socket is read.
  base::Lock lock_;
  std::unique_ptr<base::DelegateSimpleThread> thread_;
};

}  // namespace magican::settings

#endif  // CHROME_BROWSER_MAGICAN_SETTINGS_SETTINGS_SERVER_H_
