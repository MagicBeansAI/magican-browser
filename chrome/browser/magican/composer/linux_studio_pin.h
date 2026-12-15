// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_COMPOSER_LINUX_STUDIO_PIN_H_
#define CHROME_BROWSER_MAGICAN_COMPOSER_LINUX_STUDIO_PIN_H_

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include "base/functional/callback_forward.h"
#include "base/unguessable_token.h"
#include "base/values.h"
#include "chrome/browser/magican/startup/startup_types.h"

class BrowserWindowInterface;
namespace content {
class RenderFrameHost;
}

namespace magican::composer {

struct LinuxStudioAdmission {
  std::array<uint8_t, 32> bearer_tag;
  uint64_t route_revision;
  bool operator==(const LinuxStudioAdmission&) const = default;
};

bool IsLinuxStudioSelector(std::string_view value);
bool IsLinuxStudioDiffSelector(std::string_view value);

// Worker-only. Obtains an origin-bound tag, then verifies a project against
// the same credential after the UI matches that tag to its live grant.
std::optional<LinuxStudioAdmission> ReadLinuxStudioAdmission();
bool VerifyLinuxStudioProject(const LinuxStudioAdmission& admission,
                              const startup::Scope& scope,
                              std::string_view project,
                              std::string_view task,
                              bool show_preview);

// UI-only, after a successful verified read and a fresh document/scope check.
bool OpenLinuxStudioPin(BrowserWindowInterface& source,
                        const LinuxStudioAdmission& admission,
                        const startup::Scope& scope,
                        std::string_view project,
                        std::string_view task,
                        bool show_preview);

// A Workspace pin is window-local and uses the exact verified child key.
bool OpenLinuxWorkspaceStudioPin(BrowserWindowInterface& source,
                                 const base::UnguessableToken& workspace_key,
                                 std::string_view project,
                                 std::string_view task,
                                 bool show_preview,
                                 std::string_view diff_request,
                                 std::string_view terminal_thread,
                                 std::string_view terminal_session);

// Dispatch only from the native Studio settings document. A current pinned
// project is required before the worker can issue a revalidated frame.
void ReadLinuxStudioPreview(content::RenderFrameHost& frame,
                            std::string project,
                            base::OnceCallback<void(base::DictValue)> reply);

}  // namespace magican::composer

#endif  // CHROME_BROWSER_MAGICAN_COMPOSER_LINUX_STUDIO_PIN_H_
