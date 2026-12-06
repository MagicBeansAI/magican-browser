// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/token_files.h"

#include <fcntl.h>
#include <pwd.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/containers/span.h"
#include "base/environment.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/cstring_view.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/string_view_util.h"
#include "base/strings/utf_string_conversions.h"
#include "build/build_config.h"
#include "chrome/browser/magican/settings/settings_document.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "crypto/random.h"

namespace magican::host {
namespace {

base::FilePath HomeDirectory(base::Environment& env) {
  if (const auto value = env.GetVar("HOME"); value && !value->empty()) {
    const base::FilePath home(*value);
    if (home.IsAbsolute()) {
      return home;
    }
  }
  // Unlike base::GetHomeDir(), this never falls back to a temporary directory.
  std::array<char, 16 * 1024> buffer;
  passwd record = {};
  passwd* result = nullptr;
  if (getpwuid_r(getuid(), &record, buffer.data(), buffer.size(), &result) !=
          0 ||
      !result || !record.pw_dir) {
    return {};
  }
  const base::FilePath home(record.pw_dir);
  return home.IsAbsolute() ? home : base::FilePath();
}

std::string TrimRoot(std::string_view raw) {
  if (!base::IsStringUTF8(raw)) {
    return {};
  }
  const std::u16string utf16 = base::UTF8ToUTF16(raw);
  return base::UTF16ToUTF8(base::TrimWhitespace(utf16, base::TRIM_ALL));
}

base::expected<void, TokenPublishError> CheckVolume(
    int dir,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  struct statfs volume = {};
  if (stat_volume(dir, &volume) != 0) {
    return base::unexpected(TokenPublishError::kUnavailable);
  }
#if BUILDFLAG(IS_MAC)
  if (volume.f_flags & MNT_IGNORE_OWNERSHIP) {
    return base::unexpected(TokenPublishError::kOwnershipIgnored);
  }
#endif
  // Linux has no mount flag that marks ownership as ignored, so the run
  // directory's owner and mode check in PublishGatewayTokens is the guard.
  return {};
}

std::optional<std::string> StageToken(int directory, std::string_view token) {
  std::string name = base::StrCat(
      {".host-token-", base::HexEncodeLower(crypto::RandBytesAsArray<16>())});
  base::ScopedFD fd(HANDLE_EINTR(
      openat(directory, name.c_str(),
             O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600)));
  if (!fd.is_valid()) {
    return std::nullopt;
  }
  base::File file(std::move(fd));
  if (fchmod(file.GetPlatformFile(), S_IRUSR | S_IWUSR) != 0 ||
      !file.WriteAtCurrentPosAndCheck(base::as_byte_span(token))) {
    unlinkat(directory, name.c_str(), 0);
    return std::nullopt;
  }
  return name;
}

std::string EnvRoot(base::Environment& env, base::cstring_view key) {
  const auto value = env.GetVar(key);
  return value ? TrimRoot(*value) : std::string();
}

}  // namespace

base::FilePath GatewayRuntimeRootFrom(std::string_view root_dir,
                                      std::string_view storage_path,
                                      std::string_view settings_runtime_root,
                                      const base::FilePath& home) {
  if (const std::string root = TrimRoot(root_dir); !root.empty()) {
    return base::FilePath(root);
  }
  if (const std::string root = TrimRoot(storage_path); !root.empty()) {
    return base::FilePath(root);
  }
  if (home.empty()) {
    return {};
  }
  if (const std::string root = TrimRoot(settings_runtime_root);
      !root.empty()) {
    const base::FilePath settings(root);
    if (settings.IsAbsolute()) {
      return settings;
    }
  }
  return home.AppendASCII("MagicianNotes");
}

base::FilePath ResolveGatewayRuntimeRoot() {
  std::unique_ptr<base::Environment> env = base::Environment::Create();
  const std::string root_dir = EnvRoot(*env, "MAGICIAN_ROOT_DIR");
  const std::string storage_path = EnvRoot(*env, "MAGICIAN_STORAGE_PATH");
  // An env root wins before home or the settings file is read.
  if (!root_dir.empty() || !storage_path.empty()) {
    return GatewayRuntimeRootFrom(root_dir, storage_path, "", {});
  }
  const base::FilePath home = HomeDirectory(*env);
  if (home.empty()) {
    return {};
  }
  std::string settings_root;
  if (const auto config = settings::ReadConfigFile(
          settings::ConfigPathForHome(home, settings::CurrentOsName()));
      config.has_value()) {
    settings_root = settings::ReadRuntimeRoot(*config);
  }
  return GatewayRuntimeRootFrom("", "", settings_root, home);
}

namespace {

// One writer owns the listener. The low bit is the serving state and the
// other bits distinguish consecutive serving lifetimes.
std::atomic<uint64_t>& GatewayServingState() {
  static std::atomic<uint64_t> state{0};
  return state;
}

}  // namespace

uint64_t HostGatewayServingGeneration() {
  const auto state = GatewayServingState().load(std::memory_order_acquire);
  return (state & 1u) ? state : 0;
}

bool HostGatewayServing() {
  return HostGatewayServingGeneration() != 0;
}

void SetHostGatewayServing(bool serving) {
  auto& state = GatewayServingState();
  if (static_cast<bool>(state.load(std::memory_order_relaxed) & 1u) !=
      serving) {
    state.fetch_add(1, std::memory_order_release);
  }
}

bool BrowserOwnsHostGateway(const base::FilePath& root) {
  if (root.empty()) {
    return false;
  }
  const base::FilePath path = root.AppendASCII("run/host-gateway.owner");
  base::ScopedFD fd(HANDLE_EINTR(open(
      path.value().c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)));
  struct stat info = {};
  if (!fd.is_valid() || fstat(fd.get(), &info) != 0 || !S_ISREG(info.st_mode) ||
      info.st_size < 7 || info.st_size > 9) {
    return false;
  }
  std::array<char, 10> buffer;
  const ssize_t n = HANDLE_EINTR(read(fd.get(), buffer.data(), buffer.size()));
  if (n != info.st_size) {
    return false;
  }
  const std::string_view line =
      base::as_string_view(base::span(buffer).first(static_cast<size_t>(n)));
  return line == "browser" || line == "browser\n" || line == "browser\r\n";
}

base::expected<GatewayTokens, TokenPublishError> PublishGatewayTokens(
    const base::FilePath& root,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  base::ScopedFD root_fd(HANDLE_EINTR(
      open(root.value().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)));
  if (!root_fd.is_valid()) {
    return base::unexpected(TokenPublishError::kUnavailable);
  }
  if (auto result = CheckVolume(root_fd.get(), stat_volume); !result) {
    return base::unexpected(result.error());
  }
  base::ScopedFD dir(HANDLE_EINTR(openat(
      root_fd.get(), "run", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW)));
  if (!dir.is_valid()) {
    return base::unexpected(TokenPublishError::kUnavailable);
  }
  if (auto result = CheckVolume(dir.get(), stat_volume); !result) {
    return base::unexpected(result.error());
  }
  // Validate the same directory descriptor used to publish the tokens.
  struct stat info = {};
  if (fstat(dir.get(), &info) != 0 || info.st_uid != geteuid() ||
      (info.st_mode & (S_IWGRP | S_IWOTH)) != 0) {
    return base::unexpected(TokenPublishError::kUnavailable);
  }

  GatewayTokens tokens{base::HexEncodeLower(crypto::RandBytesAsArray<32>()),
                       base::HexEncodeLower(crypto::RandBytesAsArray<32>())};
  auto host_temp = StageToken(dir.get(), tokens.host);
  auto messages_temp = StageToken(dir.get(), tokens.messages);
  // Stage both values before publishing either. Each rename is atomic.
  if (host_temp && messages_temp &&
      renameat(dir.get(), messages_temp->c_str(), dir.get(),
               "host-imessage.token") == 0 &&
      renameat(dir.get(), host_temp->c_str(), dir.get(),
               "host-gateway.token") == 0) {
    return tokens;
  }
  if (host_temp) {
    unlinkat(dir.get(), host_temp->c_str(), 0);
  }
  if (messages_temp) {
    unlinkat(dir.get(), messages_temp->c_str(), 0);
  }
  return base::unexpected(TokenPublishError::kUnavailable);
}

}  // namespace magican::host
