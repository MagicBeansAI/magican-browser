// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/default_socket_policy.h"

#include "base/command_line.h"
#include "base/logging.h"
#include "chrome/common/chrome_paths_internal.h"
#include "content/public/common/content_switches.h"

namespace magican::automation {

namespace {

// As embedder_support::kHeadless; spelled here to keep this target small.
constexpr char kHeadlessSwitch[] = "headless";

}  // namespace

DefaultSocketSkip GetDefaultSocketSkip(const base::CommandLine& command_line,
                                       bool using_default_user_data_dir) {
  if (command_line.HasSwitch(switches::kTestType)) {
    return DefaultSocketSkip::kTestType;
  }
  if (!using_default_user_data_dir) {
    return DefaultSocketSkip::kNonDefaultUserDataDir;
  }
  if (command_line.HasSwitch(switches::kEnableAutomation)) {
    return DefaultSocketSkip::kEnableAutomation;
  }
  if (command_line.HasSwitch(switches::kRemoteDebuggingPort) ||
      command_line.HasSwitch(switches::kRemoteDebuggingPipe)) {
    return DefaultSocketSkip::kRemoteDebugging;
  }
  if (command_line.HasSwitch(kHeadlessSwitch)) {
    return DefaultSocketSkip::kHeadless;
  }
  return DefaultSocketSkip::kNone;
}

bool ShouldBindAutomationSocket(const base::CommandLine& command_line,
                                bool using_default_user_data_dir) {
  return command_line.HasSwitch(kAutomationSocketSwitch) ||
         GetDefaultSocketSkip(command_line, using_default_user_data_dir) ==
             DefaultSocketSkip::kNone;
}

bool UsingDefaultUserDataDir() {
  return chrome::IsUsingDefaultDataDirectory().value_or(false);
}

bool ShouldSkipDefaultSockets() {
  const DefaultSocketSkip skip = GetDefaultSocketSkip(
      *base::CommandLine::ForCurrentProcess(), UsingDefaultUserDataDir());
  if (skip == DefaultSocketSkip::kNone) {
    return false;
  }
  LOG(WARNING) << "magican: not binding the per-user sockets in "
                  "<data_root>/run for this launch (reason "
               << static_cast<int>(skip) << ")";
  return true;
}

}  // namespace magican::automation
