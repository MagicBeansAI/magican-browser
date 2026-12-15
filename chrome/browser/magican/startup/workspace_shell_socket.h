// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_WORKSPACE_SHELL_SOCKET_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_WORKSPACE_SHELL_SOCKET_H_

#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/functional/callback_forward.h"

class GURL;

namespace magican::startup {

class WorkspaceWindowSession;

// A browser-sequence, native-only shell invalidation socket. The caller keeps
// the window/document fence and validates every reply before acknowledging it.
class WorkspaceShellSocket {
 public:
  using ReadReply = base::OnceCallback<void(std::optional<std::string>)>;
  ~WorkspaceShellSocket();

  WorkspaceShellSocket(const WorkspaceShellSocket&) = delete;
  WorkspaceShellSocket& operator=(const WorkspaceShellSocket&) = delete;

  // An empty acknowledgement reads the first frame. Later reads acknowledge
  // the exact last cursor. Only one read may be pending.
  void Read(std::string acknowledgement, ReadReply reply);

 private:
  friend class WorkspaceWindowSession;
  class Connection;

  static std::unique_ptr<WorkspaceShellSocket> Open(const GURL& engine,
                                                    std::string_view bearer,
                                                    std::string_view cursor);
  explicit WorkspaceShellSocket(std::unique_ptr<Connection> connection);

  const std::unique_ptr<Connection> connection_;
};

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_WORKSPACE_SHELL_SOCKET_H_
