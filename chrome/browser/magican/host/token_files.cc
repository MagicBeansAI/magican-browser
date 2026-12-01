// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/token_files.h"

#include <fcntl.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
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
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/string_view_util.h"
#include "base/strings/utf_string_conversions.h"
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

bool StageToken(const base::FilePath& directory,
                std::string_view token,
                base::FilePath* temp) {
  base::File file = base::CreateAndOpenTemporaryFileInDir(directory, temp);
  return file.IsValid() &&
         fchmod(file.GetPlatformFile(), S_IRUSR | S_IWUSR) == 0 &&
         file.WriteAtCurrentPosAndCheck(base::as_byte_span(token));
}

}  // namespace

base::FilePath ResolveGatewayRuntimeRoot() {
  std::unique_ptr<base::Environment> env = base::Environment::Create();
  constexpr base::cstring_view kRootVars[] = {"MAGICIAN_ROOT_DIR",
                                              "MAGICIAN_STORAGE_PATH"};
  for (const base::cstring_view key : kRootVars) {
    if (const auto value = env->GetVar(key); value) {
      std::string root = TrimRoot(*value);
      if (!root.empty()) {
        return base::FilePath(std::move(root));
      }
    }
  }
  const base::FilePath home = HomeDirectory(*env);
  if (home.empty()) {
    return {};
  }
  const auto config =
      settings::ReadConfigFile(settings::ConfigPathForHome(home, "macos"));
  if (config.has_value()) {
    const std::string value = settings::ReadRuntimeRoot(*config);
    const base::FilePath root{TrimRoot(value)};
    if (root.IsAbsolute()) {
      return root;
    }
  }
  return home.AppendASCII("MagicianNotes");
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

std::optional<GatewayTokens> PublishGatewayTokens(const base::FilePath& root) {
  const base::FilePath dir = root.AppendASCII("run");
  // The owner marker normally leaves an existing run directory. Accept the
  // desktop's historical directory mode, but require same-user write access.
  struct stat info = {};
  if (lstat(dir.value().c_str(), &info) != 0 || !S_ISDIR(info.st_mode) ||
      info.st_uid != geteuid() || (info.st_mode & (S_IWGRP | S_IWOTH)) != 0) {
    return std::nullopt;
  }

  GatewayTokens tokens{base::HexEncodeLower(crypto::RandBytesAsArray<32>()),
                       base::HexEncodeLower(crypto::RandBytesAsArray<32>())};
  base::FilePath host_temp;
  base::FilePath messages_temp;
  // Stage both values before publishing either. Each rename is atomic.
  if (StageToken(dir, tokens.host, &host_temp) &&
      StageToken(dir, tokens.messages, &messages_temp) &&
      base::ReplaceFile(messages_temp, dir.AppendASCII("host-imessage.token"),
                        nullptr) &&
      base::ReplaceFile(host_temp, dir.AppendASCII("host-gateway.token"),
                        nullptr)) {
    return tokens;
  }
  if (!host_temp.empty()) {
    base::DeleteFile(host_temp);
  }
  if (!messages_temp.empty()) {
    base::DeleteFile(messages_temp);
  }
  return std::nullopt;
}

}  // namespace magican::host
