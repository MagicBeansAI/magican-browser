// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings/settings_store.h"

#include "base/base_paths.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/no_destructor.h"
#include "base/path_service.h"
#include "build/build_config.h"

namespace magican::settings {

namespace {

base::FilePath SupportDir(const base::FilePath& home, std::string_view os) {
  if (home.empty()) {
    return base::FilePath();
  }
  if (os == "macos") {
    return home.Append("Library")
        .Append("Application Support")
        .Append("dev.magician.desktop");
  }
  if (os == "linux") {
    return home.Append(".config").Append("magician");
  }
  return base::FilePath();
}

}  // namespace

std::string_view CurrentOsName() {
#if BUILDFLAG(IS_MAC)
  return "macos";
#elif BUILDFLAG(IS_LINUX)
  return "linux";
#else
  return {};
#endif
}

base::FilePath ConfigPathForHome(const base::FilePath& home,
                                 std::string_view os) {
  const base::FilePath support = SupportDir(home, os);
  if (support.empty()) {
    return base::FilePath();
  }
  return support.Append("config").Append("magician.toml");
}

base::FilePath SettingsSocketForHome(const base::FilePath& home,
                                     std::string_view os) {
  const base::FilePath support = SupportDir(home, os);
  if (support.empty()) {
    return base::FilePath();
  }
  return support.Append("run").Append("settings.sock");
}

base::expected<std::string, DocumentError> ReadConfigFile(
    const base::FilePath& path) {
  if (!base::PathExists(path)) {
    return std::string();
  }
  std::string contents;
  if (!base::ReadFileToStringWithMaxSize(path, &contents,
                                         kMaxSettingsDocumentBytes)) {
    if (contents.size() >= kMaxSettingsDocumentBytes) {
      return base::unexpected(DocumentError::kTooLarge);
    }
    return base::unexpected(DocumentError::kIo);
  }
  return contents;
}

bool WriteConfigFile(const base::FilePath& path, std::string_view document) {
  if (document.size() > kMaxSettingsDocumentBytes) {
    return false;
  }
  const base::FilePath dir = path.DirName();
  if (dir.empty() || !base::CreateDirectory(dir)) {
    return false;
  }
  // "toml.tmp" replaces the "toml" extension, so the temp name is
  // magician.toml.tmp, matching the Rust `with_extension("toml.tmp")`.
  const base::FilePath tmp = path.ReplaceExtension("toml.tmp");
  if (tmp.empty()) {
    return false;
  }
  // A symlink at the temp name is removed, not followed.
  if (!base::DeleteFile(tmp)) {
    return false;
  }
  if (!base::WriteFile(tmp, document)) {
    base::DeleteFile(tmp);
    return false;
  }
  base::File::Error error = base::File::FILE_OK;
  if (!base::ReplaceFile(tmp, path, &error)) {
    base::DeleteFile(tmp);
    return false;
  }
  return true;
}

base::Lock& SettingsWriteLock() {
  static base::NoDestructor<base::Lock> lock;
  return *lock;
}

bool SaveOrbSettingsPatch(const base::FilePath& path,
                          const OrbSettingsPatch& patch) {
  base::AutoLock lock(SettingsWriteLock());
  auto current = ReadConfigFile(path);
  auto updated =
      current ? ApplyOrbSettingsPatch(*current, patch) : std::nullopt;
  return updated && (*current == *updated || WriteConfigFile(path, *updated));
}

base::expected<DocumentResult, DocumentError> SetDocument(
    const base::FilePath& path,
    std::string_view proposed,
    const base::FilePath& installed_speech_helper) {
  base::AutoLock lock(SettingsWriteLock());
  return SetDocumentLocked(path, proposed, installed_speech_helper);
}

base::expected<DocumentResult, DocumentError> SetDocumentLocked(
    const base::FilePath& path,
    std::string_view proposed,
    const base::FilePath& installed_speech_helper) {
  SettingsWriteLock().AssertAcquired();
  base::expected<std::string, DocumentError> current = ReadConfigFile(path);
  if (!current.has_value()) {
    return base::unexpected(current.error());
  }
  base::expected<DocumentResult, DocumentError> applied =
      ApplySetSettings(*current, proposed, installed_speech_helper);
  if (!applied.has_value()) {
    return base::unexpected(applied.error());
  }
  if (!WriteConfigFile(path, applied->document)) {
    return base::unexpected(DocumentError::kIo);
  }
  return applied;
}

base::Lock& ConfigFileLock() {
  return SettingsWriteLock();
}

base::FilePath InstalledSpeechHelper() {
  base::FilePath exe_dir;
  if (!base::PathService::Get(base::DIR_EXE, &exe_dir)) {
    return base::FilePath();
  }
  base::FilePath helper = exe_dir.Append("magician-macos-speech-helper.bin");
  if (!base::PathExists(helper)) {
    return base::FilePath();
  }
  return helper;
}

}  // namespace magican::settings
