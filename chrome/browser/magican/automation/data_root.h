// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_DATA_ROOT_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_DATA_ROOT_H_

#include <optional>
#include <string>

#include "base/files/file_path.h"

namespace magican::automation {

// Contract v1 §1.2 (C1 decision K12): the data root Magician's daemon uses
// when it has no configured storage_path, from the browser's own
// environment. MAGICIAN_ROOT_DIR, then MAGICIAN_STORAGE_PATH, trimmed, if
// non-empty (runtime_root_env, magician workspace.rs:364); otherwise
// `home`/MagicianNotes (default_magician_notes_root, workspace.rs:429).
// Empty when neither applies. P1-menus and P1-quick reuse it for
// run/host-gateway.token.
base::FilePath DefaultDataRoot(const std::optional<std::string>& root_dir,
                               const std::optional<std::string>& storage_path,
                               const base::FilePath& home);

// <data_root>/run/browser.sock (contract v1 §1.1); empty for an empty root.
base::FilePath SocketPathIn(const base::FilePath& data_root);

}  // namespace magican::automation

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_DATA_ROOT_H_
