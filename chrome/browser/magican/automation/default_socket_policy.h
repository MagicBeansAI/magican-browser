// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_DEFAULT_SOCKET_POLICY_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_DEFAULT_SOCKET_POLICY_H_

namespace base {
class CommandLine;
}  // namespace base

namespace magican::automation {

// --magican-automation-socket=<path>: serve the restricted automation client
// on the unix socket at <path> instead of <data_root>/run/browser.sock
// (contract v1 §1.1, plans/work/out/contract-browser-sock-v1.md). An explicit
// path is the launcher's choice, so the skip rules below don't apply to it.
inline constexpr char kAutomationSocketSwitch[] = "magican-automation-socket";

// Why this launch must not bind the implicit per-user sockets under
// <data_root>/run (browser.sock, and the settings, credential and host
// gateway sockets), or kNone. Those paths come from $HOME and the Magician
// root variables, never from --user-data-dir, so any second instance would
// otherwise take the endpoint Magician and Tauri dial, and the first binder
// wins (contract v1 §1.1, amended 3 Dec).
enum class DefaultSocketSkip {
  kNone,
  // Test binaries: browser_tests, interactive_ui_tests, ChromeDriver.
  kTestType,
  // A scratch or second profile (--user-data-dir other than the default).
  kNonDefaultUserDataDir,
  // Driven by a third-party controller (Playwright, Puppeteer, WebDriver).
  kEnableAutomation,
  kRemoteDebugging,
  kHeadless,
};

// Pure, for tests. `using_default_user_data_dir` is
// chrome::IsUsingDefaultDataDirectory(), with an unknown answer passed as
// false so the sockets fail closed.
DefaultSocketSkip GetDefaultSocketSkip(const base::CommandLine& command_line,
                                       bool using_default_user_data_dir);

// Whether the automation service may bind browser.sock: always with an
// explicit --magican-automation-socket, otherwise only when
// GetDefaultSocketSkip() is kNone. Pure, for tests.
bool ShouldBindAutomationSocket(const base::CommandLine& command_line,
                                bool using_default_user_data_dir);

// GetDefaultSocketSkip() for this process, logged once per reason. For the
// settings, credential and host gateway sockets, which have no explicit-path
// switch. UI thread, after the user data directory is known.
bool ShouldSkipDefaultSockets();

// The process command line and data directory, for ShouldBindAutomationSocket.
bool UsingDefaultUserDataDir();

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_DEFAULT_SOCKET_POLICY_H_
