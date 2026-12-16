// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_STARTUP_LINUX_WORKSPACE_WINDOW_SESSION_H_
#define CHROME_BROWSER_MAGICAN_STARTUP_LINUX_WORKSPACE_WINDOW_SESSION_H_

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/functional/callback_forward.h"
#include "base/unguessable_token.h"
#include "chrome/browser/magican/credential/credential_request.h"
#include "chrome/browser/magican/startup/startup_custody.h"
#include "chrome/browser/magican/startup/startup_queue.h"

class BrowserWindowInterface;

namespace magican::startup {

// Reads the fixed principal Look preference through the exact authenticated
// window session. Tagged windows never fall back to Personal credentials.
bool ReadLinuxPrincipalLook(
    BrowserWindowInterface& window,
    base::OnceCallback<void(std::optional<std::string>)> reply);

bool StartLinuxPersonalTapeBranch(
    BrowserWindowInterface& window,
    uint64_t route_revision,
    std::string_view execution,
    std::string_view observation,
    std::string body,
    scoped_refptr<CustodyLiveness> source,
    base::OnceCallback<void(std::optional<credential::InboundHttp>)> reply);

// Native lifetime of a restored Linux Workspace's independent engine session.
// The saved reference is only a selector. The parent's live startup grant and
// the engine's authenticated child receipt establish the binding.
class LinuxWorkspaceWindowSession {
 public:
  static std::unique_ptr<LinuxWorkspaceWindowSession> Restore(
      BrowserWindowInterface& window,
      base::RepeatingClosure on_binding_changed);

  // Captures only the exact project preview proof endpoint. Each worker
  // call still checks the live child and the route before and after IO.
  using StudioPreviewReader =
      base::RepeatingCallback<std::optional<credential::InboundHttp>()>;
  static StudioPreviewReader BindStudioPreviewReader(
      const BrowserWindowInterface& window,
      std::string_view project);

  // Both endpoints are bound at capture to one installation and app route.
  // false reads launch metadata; true reads the corresponding result view.
  using InstalledAppReader =
      base::RepeatingCallback<std::optional<credential::InboundHttp>(bool)>;
  static InstalledAppReader BindInstalledAppReader(
      const BrowserWindowInterface& window,
      std::string_view installation,
      std::string_view app_route,
      scoped_refptr<CustodyLiveness> document);

  // Only the browser can resolve the live child for this exact window. The
  // native key is a reply fence and is never returned to the renderer.
  static std::optional<base::UnguessableToken> CurrentKey(
      const BrowserWindowInterface& window);
  static WorkspaceQueueTransport BindStartupQueueTransport(
      const BrowserWindowInterface& window,
      const base::UnguessableToken& expected_key);
  static bool StartRead(
      const BrowserWindowInterface& window,
      std::string path,
      base::OnceCallback<void(std::optional<credential::InboundHttp>)> reply);

  // The Composer supplies the run it resolved from its selected tab.
  // This endpoint uses the window child only and cannot broker other v3 URLs.
  static bool ReadTapePanel(
      const BrowserWindowInterface& window,
      std::string_view execution,
      base::OnceCallback<void(std::optional<credential::InboundHttp>)> reply);

  // Only fixed Tape page/frame reads and Keep writes emitted by the native
  // Tape broker. The expected key names the Workspace child that saw the run.
  static bool StartTapeBrokerRequest(
      const BrowserWindowInterface& window,
      base::UnguessableToken expected_key,
      std::string path,
      std::string body,
      scoped_refptr<CustodyLiveness> source,
      base::OnceCallback<void(std::optional<credential::InboundHttp>)> reply);

  static bool StartTapeBranch(
      const BrowserWindowInterface& window,
      std::string_view execution,
      std::string_view observation,
      std::string body,
      scoped_refptr<CustodyLiveness> source,
      base::OnceCallback<void(std::optional<credential::InboundHttp>)> reply);

  // The caller pins the activating Personal Settings document. The browser
  // checks the selected row against the parent engine before profiling it.
  static void OpenDedicatedWindow(
      BrowserWindowInterface& source,
      std::string workspace,
      std::string sign_in_set,
      std::string generation,
      base::RepeatingCallback<bool()> source_current,
      base::OnceCallback<void(bool)> reply);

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
