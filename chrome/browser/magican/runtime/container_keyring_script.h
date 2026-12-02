// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_KEYRING_SCRIPT_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_KEYRING_SCRIPT_H_

namespace magican::runtime {

// The managed container's keyring provisioner, which Tauri embeds with
// include_str! and runs as `python3 -c <script> ...` (container/keyring.rs:
// 10-11,66-112): magician's scripts/prepare-container-keyring.py at
// meetable_bot ef2b2b765 (blob 228a40cec695f727bd2b2c32a4cf3182fe367879),
// shared with the installer. It creates or validates the private custody
// bundle outside the data folder, checks an existing container's mounts and
// the image's access, and prints only paths and launch arguments; the unlock
// secret never enters argv, the environment, logs or its output.
//
// One line differs. main()'s
//   migration_source = "macos-keychain" if sys.platform == "darwin" else None
// is
//   migration_source = None  # Magican Browser: no macOS Keychain migration.
// so the script never runs `security find-generic-password` or
// `security dump-keychain` from the browser. A data folder that would need
// that migration (system state and no custody bundle yet, or a migration
// left pending) is refused by the script's own checks before anything
// changes, and the browser says to create the container once with Magican
// Desktop (container_keyring.h). The browser's own keychain access is G2's
// and names other services only (credential_policy.h).
//
// When magician changes the script, this copy must be regenerated from it
// and the line above changed again.
extern const char kContainerKeyringProvisioner[];

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_KEYRING_SCRIPT_H_
