// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/screencast_token_linux.h"

#include <algorithm>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/no_destructor.h"
#include "base/path_service.h"
#include "base/strings/string_util.h"
#include "base/synchronization/lock.h"
#include "base/threading/scoped_blocking_call.h"
#include "chrome/common/chrome_paths.h"

namespace magican::os {

namespace {

constexpr char kTokenFile[] = "Magican ScreenCast Token";
constexpr size_t kMaxTokenBytes = 512;

base::Lock& TokenLock() {
  static base::NoDestructor<base::Lock> lock;
  return *lock;
}

std::optional<base::FilePath> TokenPath() {
  base::FilePath user_data;
  if (!base::PathService::Get(chrome::DIR_USER_DATA, &user_data) ||
      !user_data.IsAbsolute()) {
    return std::nullopt;
  }
  return user_data.Append(kTokenFile);
}

}  // namespace

bool IsPlausibleRestoreToken(std::string_view token) {
  return !token.empty() && token.size() <= kMaxTokenBytes &&
         std::ranges::all_of(token, [](char c) {
           return base::IsAsciiPrintable(c) && c != ' ';
         });
}

std::optional<std::string> LoadScreenCastRestoreToken() {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  base::AutoLock guard(TokenLock());
  const std::optional<base::FilePath> path = TokenPath();
  std::string token;
  if (!path ||
      !base::ReadFileToStringWithMaxSize(*path, &token, kMaxTokenBytes) ||
      !IsPlausibleRestoreToken(token)) {
    return std::nullopt;
  }
  return token;
}

bool SaveScreenCastRestoreToken(std::string_view token) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  base::AutoLock guard(TokenLock());
  const std::optional<base::FilePath> path = TokenPath();
  if (!path) {
    return false;
  }
  if (token.empty()) {
    return base::DeleteFile(*path);
  }
  if (!IsPlausibleRestoreToken(token)) {
    return false;
  }
  // The writer stages a 0600 temporary file in the same directory and
  // renames it into place.
  return base::ImportantFileWriter::WriteFileAtomically(*path, token);
}

}  // namespace magican::os
