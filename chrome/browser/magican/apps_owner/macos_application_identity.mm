// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/macos_application_identity.h"

#import <AppKit/AppKit.h>

#include <fcntl.h>
#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <utility>

#include "base/apple/foundation_util.h"
#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/numerics/byte_conversions.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/strcat.h"
#include "base/strings/sys_string_conversions.h"
#include "chrome/browser/magican/credential/credential_policy.h"

namespace magican::apps_owner {
namespace {

void BeginField(credential::Blake3Hasher& hash,
                std::string_view name,
                uint64_t length) {
  hash.Update(base::U64ToLittleEndian(name.size()));
  hash.Update(base::as_byte_span(name));
  hash.Update(base::U64ToLittleEndian(length));
}

void HashText(credential::Blake3Hasher& hash,
              std::string_view name,
              std::string_view text) {
  BeginField(hash, name, text.size());
  hash.Update(base::as_byte_span(text));
}

bool SameFile(const struct stat& first, const struct stat& second) {
  return first.st_dev == second.st_dev && first.st_ino == second.st_ino &&
         first.st_size == second.st_size &&
         first.st_mtimespec.tv_sec == second.st_mtimespec.tv_sec &&
         first.st_mtimespec.tv_nsec == second.st_mtimespec.tv_nsec;
}

bool HashFile(credential::Blake3Hasher& hash,
              std::string_view label,
              const base::FilePath& bundle,
              const base::FilePath& path,
              uint64_t limit) {
  struct stat observed = {};
  if (HANDLE_EINTR(lstat(path.value().c_str(), &observed)) != 0 ||
      !S_ISREG(observed.st_mode) || observed.st_size <= 0 ||
      static_cast<uint64_t>(observed.st_size) > limit) {
    return false;
  }
  const auto resolved = base::MakeAbsoluteFilePath(path);
  if (!bundle.IsParent(resolved)) {
    return false;
  }
  base::ScopedFD fd(HANDLE_EINTR(open(
      resolved.value().c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)));
  struct stat opened = {};
  if (!fd.is_valid() || HANDLE_EINTR(fstat(fd.get(), &opened)) != 0 ||
      !SameFile(observed, opened)) {
    return false;
  }
  uint64_t remaining = static_cast<uint64_t>(opened.st_size);
  BeginField(hash, label, remaining);
  base::File file(std::move(fd));
  std::array<uint8_t, 64 * 1024> buffer;
  auto bytes = base::span(buffer);
  while (remaining > 0) {
    const auto read = file.ReadAtCurrentPos(bytes.first(
        static_cast<size_t>(std::min<uint64_t>(remaining, bytes.size()))));
    if (!read || !*read) {
      return false;
    }
    hash.Update(bytes.first(*read));
    remaining -= *read;
  }
  struct stat after = {};
  return HANDLE_EINTR(lstat(path.value().c_str(), &after)) == 0 &&
         SameFile(opened, after);
}

}  // namespace

std::optional<std::string> ReadMacosApplicationIdentity(
    std::string_view bundle_id,
    std::optional<int> process_id) {
  @autoreleasepool {
    NSString* identifier = base::SysUTF8ToNSString(bundle_id);
    NSURL* bundle_url = nil;
    NSURL* executable_url = nil;
    if (process_id) {
      NSRunningApplication* app =
          [NSRunningApplication runningApplicationWithProcessIdentifier:
                                    *process_id];
      if (!app || app.terminated ||
          ![app.bundleIdentifier isEqualToString:identifier]) {
        return std::nullopt;
      }
      bundle_url = app.bundleURL;
      executable_url = app.executableURL;
    } else {
      bundle_url = [[NSWorkspace sharedWorkspace]
          URLForApplicationWithBundleIdentifier:identifier];
      NSBundle* app = bundle_url ? [NSBundle bundleWithURL:bundle_url] : nil;
      if (![app.bundleIdentifier isEqualToString:identifier]) {
        return std::nullopt;
      }
      bundle_url = app.bundleURL;
      executable_url = app.executableURL;
    }
    if (!bundle_url || !executable_url) {
      return std::nullopt;
    }
    const auto bundle = base::MakeAbsoluteFilePath(
        base::apple::NSURLToFilePath(bundle_url));
    const auto executable = base::apple::NSURLToFilePath(executable_url);
    if (!bundle.IsAbsolute() || !executable.IsAbsolute()) {
      return std::nullopt;
    }

    using namespace std::literals;
    credential::Blake3Hasher hash;
    HashText(hash, "domain", "magician.app-macos-identity.v1\0"sv);
    HashText(hash, "bundle_id", bundle_id);
    HashText(hash, "canonical_bundle_path", bundle.value());
    if (!HashFile(hash, "info_plist", bundle,
                  bundle.AppendASCII("Contents/Info.plist"), 4 * 1024 * 1024) ||
        !HashFile(hash, "code_resources", bundle,
                  bundle.AppendASCII("Contents/_CodeSignature/CodeResources"),
                  32 * 1024 * 1024) ||
        !HashFile(hash, "executable", bundle, executable, 512 * 1024 * 1024)) {
      return std::nullopt;
    }
    return base::StrCat({"blake3:", hash.FinalHex()});
  }
}

}  // namespace magican::apps_owner
