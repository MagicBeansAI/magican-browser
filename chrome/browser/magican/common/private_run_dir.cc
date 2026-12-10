// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/common/private_run_dir.h"

#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdint.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <string>
#include <utility>

#include "base/containers/span.h"
#include "base/environment.h"
#include "base/files/file_util.h"
#include "base/no_destructor.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/threading/scoped_blocking_call.h"
#include "build/build_config.h"
#include "crypto/hash.h"
#include "third_party/tomlplusplus/parser.h"

#if BUILDFLAG(IS_MAC)
#include <sys/mount.h>
#else
#include <sys/vfs.h>
#endif

namespace magican {
namespace {

constexpr int kDirectoryFlags =
    O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
constexpr size_t kMaxBootstrapBytes = 1024 * 1024;
constexpr size_t kSocketPathBytes = BUILDFLAG(IS_MAC) ? 103 : 104;

bool NormalizedAbsolutePath(const base::FilePath& path) {
  const std::string_view value = path.value();
  if (value.size() <= 1 || !value.starts_with('/') ||
      value.find_first_of(std::string_view("\r\n\0", 3)) !=
          std::string_view::npos) {
    return false;
  }
  for (std::string_view part : base::SplitStringPiece(
           value.substr(1), "/", base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL)) {
    if (part.empty() || part == "." || part == "..") {
      return false;
    }
  }
  return true;
}

RunDirError OpenError(int error) {
  if (error == ENOENT) {
    return RunDirError::kMissing;
  }
  return error == ELOOP || error == ENOTDIR ? RunDirError::kInvalid
                                          : RunDirError::kUnavailable;
}

bool OwnershipEnforced(int fd) {
  struct statfs volume = {};
  if (fstatfs(fd, &volume) != 0) {
    return false;
  }
#if BUILDFLAG(IS_MAC)
  return (volume.f_flags & (MNT_LOCAL | MNT_IGNORE_OWNERSHIP)) == MNT_LOCAL;
#else
  // Local filesystems with Unix ownership. Keep in sync with runtime-core.
  switch (static_cast<uint32_t>(volume.f_type)) {
    case 0xef53:      // ext
    case 0x58465342:  // XFS
    case 0x9123683e:  // Btrfs
    case 0xf2f52010:  // F2FS
    case 0x2fc12fc1:  // ZFS
    case 0x01021994:  // tmpfs
    case 0x858458f6:  // ramfs
    case 0x794c7630:  // overlay
    case 0x3153464a:  // JFS
    case 0x52654973:  // ReiserFS
    case 0x24051905:  // UBIFS
    case 0x73717368:  // squashfs
    case 0xf15f:      // eCryptfs
      return true;
    default:
      return false;
  }
#endif
}

base::expected<base::ScopedFD, RunDirError> Walk(const base::FilePath& path,
                                                RunDirMode mode) {
  if (!NormalizedAbsolutePath(path)) {
    return base::unexpected(RunDirError::kInvalid);
  }
  base::ScopedFD dir(HANDLE_EINTR(open("/", kDirectoryFlags)));
  if (!dir.is_valid()) {
    return base::unexpected(OpenError(errno));
  }
  for (std::string_view part : base::SplitStringPiece(
           std::string_view(path.value()).substr(1), "/",
           base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL)) {
    struct stat parent = {};
    if (fstat(dir.get(), &parent) != 0 ||
        (parent.st_uid != geteuid() && parent.st_uid != 0) ||
        ((parent.st_mode & 0022) != 0 &&
         !(parent.st_uid == 0 && (parent.st_mode & S_ISVTX) != 0))) {
      return base::unexpected(RunDirError::kInvalid);
    }
    const std::string name(part);
    base::ScopedFD child(
        HANDLE_EINTR(openat(dir.get(), name.c_str(), kDirectoryFlags)));
    if (!child.is_valid() && errno == ENOENT &&
        mode == RunDirMode::kCreate) {
      if (!OwnershipEnforced(dir.get())) {
        return base::unexpected(RunDirError::kInvalid);
      }
      if (HANDLE_EINTR(mkdirat(dir.get(), name.c_str(), 0700)) != 0 &&
          errno != EEXIST) {
        return base::unexpected(OpenError(errno));
      }
      child.reset(
          HANDLE_EINTR(openat(dir.get(), name.c_str(), kDirectoryFlags)));
    }
    if (!child.is_valid()) {
      return base::unexpected(OpenError(errno));
    }
    dir = std::move(child);
  }
  return dir;
}

base::FilePath LocalHome(base::Environment& env) {
  if (auto home = env.GetVar("HOME"); home && !home->empty()) {
    return base::FilePath(*home);
  }
  std::array<char, 16 * 1024> buffer;
  passwd entry = {};
  passwd* found = nullptr;
  if (getpwuid_r(geteuid(), &entry, buffer.data(), buffer.size(), &found) != 0 ||
      !found || !found->pw_dir) {
    return {};
  }
  return base::FilePath(found->pw_dir);
}

base::expected<std::optional<std::string>, RunDirError> BootstrapOverride(
    const base::FilePath& home) {
#if BUILDFLAG(IS_MAC)
  constexpr char kBootstrapConfigDir[] =
      "Library/Application Support/dev.magician.desktop/config";
#else
  constexpr char kBootstrapConfigDir[] = ".config/magician/config";
#endif
  const base::FilePath path = home.Append(kBootstrapConfigDir);
  auto dir = Walk(path, RunDirMode::kExisting);
  if (!dir.has_value()) {
    if (dir.error() == RunDirError::kMissing) {
      return std::nullopt;
    }
    return base::unexpected(dir.error());
  }
  base::ScopedFD file(HANDLE_EINTR(
      openat(dir->get(), "magician.toml",
             O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK)));
  if (!file.is_valid()) {
    if (errno == ENOENT) {
      return std::nullopt;
    }
    return base::unexpected(OpenError(errno));
  }
  struct stat info = {};
  if (fstat(file.get(), &info) != 0 || !S_ISREG(info.st_mode) ||
      info.st_uid != geteuid() || (info.st_mode & 0022) != 0 ||
      info.st_size < 0 ||
      static_cast<uint64_t>(info.st_size) > kMaxBootstrapBytes) {
    return base::unexpected(RunDirError::kInvalid);
  }
  std::string data(static_cast<size_t>(info.st_size), '\0');
  if (!base::ReadFromFD(file.get(), base::span(data))) {
    return base::unexpected(RunDirError::kUnavailable);
  }
  char extra;
  if (HANDLE_EINTR(read(file.get(), &extra, 1)) != 0) {
    return base::unexpected(RunDirError::kUnavailable);
  }
  return ParsePrivateRunDirectoryBootstrap(data);
}

base::expected<base::FilePath, RunDirError> SelectCurrent() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  auto env = base::Environment::Create();
  if (const auto explicit_path = env->GetVar("MAGICIAN_RUN_DIR")) {
    return ResolvePrivateRunDirectory(BUILDFLAG(IS_MAC), {}, *explicit_path,
                                      std::nullopt, {});
  }
  const base::FilePath home = LocalHome(*env);
  auto configured = BootstrapOverride(home);
  if (!configured.has_value()) {
    return base::unexpected(configured.error());
  }
  base::FilePath xdg_base;
#if BUILDFLAG(IS_LINUX)
  if (const auto xdg = env->GetVar("XDG_RUNTIME_DIR")) {
    base::FilePath candidate(*xdg);
    if (OpenPrivateRunDirectory(candidate).has_value()) {
      xdg_base = std::move(candidate);
    }
  }
#endif
  return ResolvePrivateRunDirectory(BUILDFLAG(IS_MAC), home, std::nullopt,
                                    configured.value(), xdg_base);
}

}  // namespace

base::expected<std::optional<std::string>, RunDirError>
ParsePrivateRunDirectoryBootstrap(std::string_view document) {
  if (document.size() > kMaxBootstrapBytes ||
      document.starts_with("\xef\xbb\xbf")) {
    return base::unexpected(RunDirError::kInvalid);
  }
  const auto parsed = toml::parse(document);
  if (!parsed) {
    return base::unexpected(RunDirError::kInvalid);
  }
  const auto* general = parsed.table().get("general");
  if (!general) {
    return std::nullopt;
  }
  const auto* table = general->as_table();
  if (!table) {
    return base::unexpected(RunDirError::kInvalid);
  }
  const auto* entry = table->get("run_dir");
  if (!entry) {
    return std::nullopt;
  }
  const auto* value = entry->as_string();
  if (!value || value->get().find('\0') != std::string::npos) {
    return base::unexpected(RunDirError::kInvalid);
  }
  return value->get();
}

base::expected<base::FilePath, RunDirError> ResolvePrivateRunDirectory(
    bool is_mac,
    const base::FilePath& home,
    std::optional<std::string_view> environment,
    std::optional<std::string_view> configured,
    const base::FilePath& xdg_base) {
  base::FilePath path;
  if (environment || configured) {
    path = base::FilePath(environment ? *environment : *configured);
  } else if (is_mac) {
    path = home.Append("Library/Application Support/Magican/run");
  } else if (!xdg_base.empty()) {
    path = xdg_base.Append("magican");
  } else {
    path = home.Append(".local/state/magican/run");
  }
  const size_t limit = is_mac ? 103 : 104;
  constexpr std::string_view kLongestSocket = "/decision-engine.sock";
  if (!NormalizedAbsolutePath(path) ||
      path.value().size() > limit - kLongestSocket.size()) {
    return base::unexpected(RunDirError::kInvalid);
  }
  return path;
}

base::expected<base::FilePath, RunDirError> GetPrivateRunDirectory() {
  static const base::NoDestructor<base::expected<base::FilePath, RunDirError>>
      resolved(SelectCurrent());
  return *resolved;
}

base::expected<base::ScopedFD, RunDirError> OpenPrivateRunDirectory(
    const base::FilePath& path,
    RunDirMode mode) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  auto dir = Walk(path, mode);
  if (!dir.has_value()) {
    return base::unexpected(dir.error());
  }
  struct stat info = {};
  if (fstat(dir->get(), &info) != 0 || info.st_uid != geteuid() ||
      (info.st_mode & 07777) != 0700 || !OwnershipEnforced(dir->get())) {
    return base::unexpected(RunDirError::kInvalid);
  }
  return dir;
}

base::expected<base::FilePath, RunDirError> PrivateRunSocketPath(
    const base::FilePath& directory,
    std::string_view relative_name) {
  if (relative_name.empty() || relative_name.starts_with('/')) {
    return base::unexpected(RunDirError::kInvalid);
  }
  const base::FilePath path = directory.Append(relative_name);
  if (!NormalizedAbsolutePath(path) || path.value().size() > kSocketPathBytes) {
    return base::unexpected(RunDirError::kInvalid);
  }
  return path;
}

std::string ScopedRuntimeOwnerMarker(const base::FilePath& root,
                                     std::string_view leaf) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (!root.IsAbsolute()) {
    return {};
  }
  const auto canonical = base::MakeAbsoluteFilePath(root);
  if (canonical.empty() || !base::DirectoryExists(canonical)) {
    return {};
  }
  return base::StrCat(
      {leaf, ".",
       base::HexEncodeLower(crypto::hash::Sha256(canonical.value()))});
}

}  // namespace magican
