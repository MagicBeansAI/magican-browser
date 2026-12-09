// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings/settings_store.h"

#include <stdint.h>

#include <array>
#include <atomic>

#include "base/base_paths.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/location.h"
#include "base/no_destructor.h"
#include "base/observer_list_threadsafe.h"
#include "base/path_service.h"
#include "base/threading/scoped_blocking_call.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_POSIX)
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "base/files/scoped_file.h"
#include "base/posix/eintr_wrapper.h"
#endif

namespace magican::settings {

namespace {

std::atomic<uint64_t> engine_route_revision{0};

base::ObserverListThreadSafe<EngineRouteObserver>& EngineRouteObservers() {
  static base::NoDestructor<
      scoped_refptr<base::ObserverListThreadSafe<EngineRouteObserver>>>
      observers(base::MakeRefCounted<
                base::ObserverListThreadSafe<EngineRouteObserver>>());
  return **observers;
}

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
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
#if BUILDFLAG(IS_POSIX)
  // O_NONBLOCK: a FIFO or device at this path must not stall the reader (the
  // keep-awake watcher, the gateway, browser shutdown). Only a regular file
  // is a settings document.
  base::ScopedFD fd(HANDLE_EINTR(open(
      path.value().c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOCTTY)));
  if (!fd.is_valid()) {
    // ENOENT is an absent file: callers keep their default. ENOTDIR means a
    // parent is not a directory (a file where the config directory should
    // be). That is not absent. Treating it as empty made the keep-awake
    // poll apply prevent_sleep's default and hold the display (X1 r2 I2).
    if (errno == ENOENT) {
      return std::string();
    }
    return base::unexpected(DocumentError::kIo);
  }
  struct stat info;
  if (fstat(fd.get(), &info) != 0 || !S_ISREG(info.st_mode)) {
    return base::unexpected(DocumentError::kIo);
  }
  if (info.st_size < 0 ||
      static_cast<uint64_t>(info.st_size) > kMaxSettingsDocumentBytes) {
    return base::unexpected(DocumentError::kTooLarge);
  }
  std::string contents;
  std::array<char, 16 * 1024> buffer;
  for (;;) {
    const ssize_t n =
        HANDLE_EINTR(read(fd.get(), buffer.data(), buffer.size()));
    if (n < 0) {
      return base::unexpected(DocumentError::kIo);
    }
    if (n == 0) {
      return contents;
    }
    // The file can grow after fstat: keep the cap on what is read.
    if (contents.size() + static_cast<size_t>(n) > kMaxSettingsDocumentBytes) {
      return base::unexpected(DocumentError::kTooLarge);
    }
    contents.append(buffer.data(), static_cast<size_t>(n));
  }
#else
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
#endif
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
  bool engine_changed = false;
  if (path.BaseName().MaybeAsASCII() == "magician.toml") {
    auto previous = ReadConfigFile(path);
    engine_changed = !previous || ReadSettingsEngineUrl(*previous) !=
                                      ReadSettingsEngineUrl(document);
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
  if (engine_changed) {
    const uint64_t revision = engine_route_revision.fetch_add(1u) + 1u;
    EngineRouteObservers().Notify(
        FROM_HERE, &EngineRouteObserver::OnEngineRouteChanged, revision);
  }
  return true;
}

uint64_t EngineRouteRevision() {
  return engine_route_revision.load();
}

void AddEngineRouteObserver(EngineRouteObserver* observer) {
  EngineRouteObservers().AddObserver(observer);
}

void RemoveEngineRouteObserver(EngineRouteObserver* observer) {
  EngineRouteObservers().RemoveObserver(observer);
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
