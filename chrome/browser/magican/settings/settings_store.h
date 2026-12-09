// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETTINGS_SETTINGS_STORE_H_
#define CHROME_BROWSER_MAGICAN_SETTINGS_SETTINGS_STORE_H_

#include <stdint.h>

#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/synchronization/lock.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/settings/settings_document.h"

namespace magican::settings {

// The `os` word for this build: "macos" on macOS, "linux" on Linux (not
// ChromeOS), and empty elsewhere, which the path helpers below refuse.
std::string_view CurrentOsName();

// `os` is "macos" or "linux". Empty when `home` is empty or `os` is neither.
// macOS: ~/Library/Application Support/dev.magician.desktop/config/magician.toml
// Linux: ~/.config/magician/config/magician.toml
base::FilePath ConfigPathForHome(const base::FilePath& home,
                                 std::string_view os);

// <support dir>/run/settings.sock. Same support dir as ConfigPathForHome.
base::FilePath SettingsSocketForHome(const base::FilePath& home,
                                     std::string_view os);

// A missing file (POSIX ENOENT) is an empty document, not an error. ENOTDIR
// is kIo: a parent component is not a directory, which is not an absent
// file. A file over the cap is kTooLarge. A short read is kIo and the bytes
// are not returned. On POSIX the open never blocks, and anything but a
// regular file (a FIFO, device or directory) is kIo. Blocking: call off the
// UI thread.
base::expected<std::string, DocumentError> ReadConfigFile(
    const base::FilePath& path);

// Temp file is `magician.toml.tmp` beside `path`, then rename. The toml is
// not chmod'd. Parent directories are created. False on any IO failure, and
// the temp file is removed.
bool WriteConfigFile(const base::FilePath& path, std::string_view document);

// Advances when a successful browser settings write changes the route.
uint64_t EngineRouteRevision();

class EngineRouteObserver {
 public:
  virtual void OnEngineRouteChanged(uint64_t revision) = 0;

 protected:
  virtual ~EngineRouteObserver() = default;
};

// Invokes the observer on the sequence that registered it.
void AddEngineRouteObserver(EngineRouteObserver* observer);
void RemoveEngineRouteObserver(EngineRouteObserver* observer);

// Serialize in-process updates with the settings socket's writer.
base::Lock& SettingsWriteLock();
bool SaveOrbSettingsPatch(const base::FilePath& path,
                          const OrbSettingsPatch& patch);

// Takes SettingsWriteLock() for the read, apply and write.
base::expected<DocumentResult, DocumentError> SetDocument(
    const base::FilePath& path,
    std::string_view proposed,
    const base::FilePath& installed_speech_helper);

// SetDocument for a caller that already holds SettingsWriteLock() (the
// same lock as ConfigFileLock()) across its own read and the write, as
// the runtime lifecycle's setup and restart_with_new_config do. base::Lock
// is not recursive, so such a caller must not use SetDocument.
base::expected<DocumentResult, DocumentError> SetDocumentLocked(
    const base::FilePath& path,
    std::string_view proposed,
    const base::FilePath& installed_speech_helper);

// The one lock every in-process writer of magician.toml holds across its
// read, apply and write, so the file keeps a single writer: the settings
// socket, the Settings WebUI, the native Orb and the runtime lifecycle's
// setup (P2-02). It is SettingsWriteLock() under the runtime's name (one
// transaction lock since the Edge pipe merge). Not held while a socket is
// read.
base::Lock& ConfigFileLock();

// <exe dir>/magician-macos-speech-helper.bin when it exists, else empty: the
// only non-empty `macos_speech_helper_bin` SetDocument accepts. Blocking.
base::FilePath InstalledSpeechHelper();

}  // namespace magican::settings

#endif  // CHROME_BROWSER_MAGICAN_SETTINGS_SETTINGS_STORE_H_
