// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_LINUX_WORKSPACE_WINDOW_SESSION_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_LINUX_WORKSPACE_WINDOW_SESSION_H_

#include <memory>

#include "base/functional/callback_forward.h"

class BrowserWindowInterface;

namespace magican::startup {

// Native lifetime of a restored Linux Workspace's independent engine session.
// The saved reference is only a selector. The parent's live startup grant and
// the engine's authenticated child receipt establish the binding.
class LinuxWorkspaceWindowSession {
 public:
  static std::unique_ptr<LinuxWorkspaceWindowSession> Restore(
      BrowserWindowInterface& window,
      base::RepeatingClosure on_binding_changed);

  ~LinuxWorkspaceWindowSession();
  LinuxWorkspaceWindowSession(const LinuxWorkspaceWindowSession&) = delete;
  LinuxWorkspaceWindowSession& operator=(const LinuxWorkspaceWindowSession&) =
      delete;

 private:
  class State;
  explicit LinuxWorkspaceWindowSession(std::unique_ptr<State> state);

  std::unique_ptr<State> state_;
};

}  // namespace magican::startup

#endif  // CHROME_BROWSER_MAGICAN_STARTUP_LINUX_WORKSPACE_WINDOW_SESSION_H_
