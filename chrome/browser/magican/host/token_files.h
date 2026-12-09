// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HOST_TOKEN_FILES_H_
#define CHROME_BROWSER_MAGICAN_HOST_TOKEN_FILES_H_

#include "build/build_config.h"

#if BUILDFLAG(IS_MAC)
#include <sys/mount.h>
#else
#include <sys/vfs.h>
#endif

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/functional/function_ref.h"
#include "base/types/expected.h"

namespace magican::host {

struct GatewayTokens {
  std::string host;
  std::string messages;
};

base::FilePath ResolveGatewayRuntimeRoot();

// `root_dir` is MAGICIAN_ROOT_DIR and `storage_path` is MAGICIAN_STORAGE_PATH.
// A non-empty env value wins, root dir first, before home is considered.
// Otherwise an absolute settings runtime root wins over
// `<home>/MagicianNotes`. An empty home with no env root yields an empty
// path, and the settings value is not consulted.
base::FilePath GatewayRuntimeRootFrom(std::string_view root_dir,
                                      std::string_view storage_path,
                                      std::string_view settings_runtime_root,
                                      const base::FilePath& home);

bool BrowserOwnsHostGateway(const base::FilePath& root);
bool BrowserOwnsHostGatewayAt(const base::FilePath& root,
                              const base::FilePath& private_run_dir);
base::FilePath GatewayOwnerMarkerPath(const base::FilePath& root);
std::optional<std::string> ReadGatewayToken(const base::FilePath& root);

// True only while this process is inside the :3017 accept loop after a
// successful bind. The owner file does not set this. Local Assist opens
// have to read it; a marker alone is not a listener.
bool HostGatewayServing();
// Zero while stopped; a distinct token for each serving lifetime.
uint64_t HostGatewayServingGeneration();
void SetHostGatewayServing(bool serving);

enum class TokenPublishError { kUnavailable, kOwnershipIgnored };

// Call only once the public listener has bound successfully. The statfs
// callback is injectable to exercise mount policy without remounting a disk.
base::expected<GatewayTokens, TokenPublishError> PublishGatewayTokens(
    const base::FilePath& run_path,
    base::FunctionRef<int(int, struct statfs*)> stat_volume = &fstatfs);

}  // namespace magican::host

#endif  // CHROME_BROWSER_MAGICAN_HOST_TOKEN_FILES_H_
