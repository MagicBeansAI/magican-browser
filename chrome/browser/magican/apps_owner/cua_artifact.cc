// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/cua_artifact.h"

#include <Security/Security.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdint.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "base/apple/foundation_util.h"
#include "base/apple/scoped_cftyperef.h"
#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/numerics/byte_conversions.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/strcat.h"
#include "chrome/browser/magican/credential/credential_policy.h"

namespace magican::apps_owner {
namespace {

using namespace std::literals;

constexpr char kArtifactDirectory[] = "app-macos-cua-owner-v2";
constexpr auto kArtifactPrefix = "cua-owner-v3-"sv;
constexpr size_t kMaxEntries = 256;
constexpr uint64_t kMaxExecutableBytes = 128 * 1024 * 1024;
constexpr uint64_t kMaxArtifactBytes = 256 * 1024 * 1024;
constexpr auto kBoundDomain =
    "magician.app-macos-cua-executable-identity.v3\0"sv;
constexpr int kReadFlags = O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC;

struct Entry {
  base::FilePath relative;
  struct stat info;
};

bool ReadOnlyUserEntry(const struct stat& info) {
  const bool regular =
      S_ISREG(info.st_mode) && info.st_nlink == 1 && (info.st_mode & 0200) == 0;
  return info.st_uid == geteuid() && (info.st_mode & 0077) == 0 &&
         (regular || S_ISDIR(info.st_mode));
}

bool SameFile(const struct stat& first, const struct stat& second) {
  return first.st_dev == second.st_dev && first.st_ino == second.st_ino &&
         first.st_uid == second.st_uid && first.st_gid == second.st_gid &&
         first.st_mode == second.st_mode && first.st_size == second.st_size &&
         first.st_mtimespec.tv_sec == second.st_mtimespec.tv_sec &&
         first.st_mtimespec.tv_nsec == second.st_mtimespec.tv_nsec;
}

bool ValidStageName(std::string_view name) {
  return name.starts_with(kArtifactPrefix) &&
         name.size() == kArtifactPrefix.size() + 64 &&
         std::ranges::all_of(name.substr(kArtifactPrefix.size()), [](char c) {
           return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
         });
}

std::optional<base::FilePath> ArtifactFor(const base::FilePath& path,
                                          const base::FilePath& stage) {
  const auto macos = path.DirName();
  const auto contents = macos.DirName();
  const auto bundle = contents.DirName();
  if (macos.BaseName().value() == "MacOS" &&
      contents.BaseName().value() == "Contents" &&
      bundle.Extension() == ".app" && bundle.DirName() == stage) {
    return bundle;
  }
  return path.DirName() == stage ? std::optional(path) : std::nullopt;
}

std::optional<std::vector<Entry>> ListArtifact(
    const base::FilePath& root,
    const base::FilePath& base_path,
    bool staged = true) {
  std::vector<base::FilePath> pending{root};
  std::vector<Entry> entries;
  uint64_t total_bytes = 0;
  while (!pending.empty()) {
    auto path = std::move(pending.back());
    pending.pop_back();
    struct stat info = {};
    base::FilePath relative;
    if (HANDLE_EINTR(lstat(path.value().c_str(), &info)) != 0 ||
        (staged ? !ReadOnlyUserEntry(info)
                : (!S_ISDIR(info.st_mode) && !S_ISREG(info.st_mode))) ||
        !base_path.AppendRelativePath(path, &relative) || relative.empty() ||
        entries.size() >= kMaxEntries) {
      return std::nullopt;
    }
    if (S_ISDIR(info.st_mode)) {
      base::FileEnumerator files(
          path, /*recursive=*/false,
          base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES |
              base::FileEnumerator::SHOW_SYM_LINKS,
          base::FilePath::StringType(),
          base::FileEnumerator::FolderSearchPolicy::MATCH_ONLY,
          base::FileEnumerator::ErrorPolicy::STOP_ENUMERATION);
      for (auto child = files.Next(); !child.empty(); child = files.Next()) {
        if (pending.size() + entries.size() >= kMaxEntries - 1) {
          return std::nullopt;
        }
        pending.push_back(std::move(child));
      }
      if (files.GetError() != base::File::FILE_OK) {
        return std::nullopt;
      }
    } else {
      if (info.st_size < 0 || static_cast<uint64_t>(info.st_size) >
                                  kMaxArtifactBytes - total_bytes) {
        return std::nullopt;
      }
      total_bytes += static_cast<uint64_t>(info.st_size);
    }
    entries.push_back({std::move(relative), info});
  }
  std::ranges::sort(entries, [](const Entry& left, const Entry& right) {
    return left.relative.value() < right.relative.value();
  });
  return entries;
}

void HashField(credential::Blake3Hasher& hasher,
               std::string_view label,
               base::span<const uint8_t> bytes) {
  hasher.Update(base::U64ToLittleEndian(label.size()));
  hasher.Update(base::as_byte_span(label));
  hasher.Update(base::U64ToLittleEndian(bytes.size()));
  hasher.Update(bytes);
}

void HashBoundHeader(credential::Blake3Hasher& hasher,
                     std::string_view canonical_path,
                     std::string_view executable,
                     const internal::CuaExecutableIdentity& identity) {
  HashField(hasher, "domain", base::as_byte_span(kBoundDomain));
  HashField(hasher, "canonical_path", base::as_byte_span(canonical_path));
  HashField(hasher, "device", base::U64ToLittleEndian(identity.device));
  HashField(hasher, "inode", base::U64ToLittleEndian(identity.inode));
  HashField(hasher, "mode", base::U32ToLittleEndian(identity.mode));
  HashField(hasher, "owner", base::U32ToLittleEndian(identity.owner));
  HashField(hasher, "group", base::U32ToLittleEndian(identity.group));
  HashField(hasher, "executable", base::as_byte_span(executable));
}

void HashEntry(credential::Blake3Hasher& hasher,
               std::string_view relative_path,
               uint32_t mode) {
  const std::string_view kind = S_ISDIR(mode)   ? "directory"
                                : (mode & 0111) ? "executable-file"
                                                : "file";
  HashField(hasher, "entry", base::as_byte_span(relative_path));
  HashField(hasher, "kind", base::as_byte_span(kind));
}

bool HashFile(credential::Blake3Hasher& hasher,
              const base::FilePath& path,
              const struct stat& observed,
              base::span<uint8_t> buffer) {
  base::ScopedFD fd(HANDLE_EINTR(open(path.value().c_str(), kReadFlags)));
  struct stat before = {};
  struct statfs volume = {};
  if (!fd.is_valid() || HANDLE_EINTR(fstat(fd.get(), &before)) != 0 ||
      HANDLE_EINTR(fstatfs(fd.get(), &volume)) != 0 ||
      (volume.f_flags & MNT_IGNORE_OWNERSHIP) || !SameFile(observed, before)) {
    return false;
  }
  base::File file(std::move(fd));
  uint64_t remaining = static_cast<uint64_t>(before.st_size);
  hasher.Update(base::U64ToLittleEndian(remaining));
  while (remaining > 0) {
    const auto count =
        static_cast<size_t>(std::min<uint64_t>(remaining, buffer.size()));
    const auto read = file.ReadAtCurrentPos(buffer.first(count));
    if (!read || *read == 0) {
      return false;
    }
    hasher.Update(buffer.first(*read));
    remaining -= *read;
  }
  struct stat after = {};
  return HANDLE_EINTR(fstat(file.GetPlatformFile(), &after)) == 0 &&
         SameFile(before, after);
}

std::optional<std::string> BoundDigest(const std::vector<Entry>& entries,
                                       const base::FilePath& stage,
                                       const base::FilePath& executable) {
  base::FilePath relative;
  struct stat identity = {};
  if (!stage.AppendRelativePath(executable, &relative) ||
      HANDLE_EINTR(lstat(executable.value().c_str(), &identity)) != 0 ||
      !ReadOnlyUserEntry(identity) || !S_ISREG(identity.st_mode) ||
      !(identity.st_mode & 0100) || identity.st_size <= 0 ||
      static_cast<uint64_t>(identity.st_size) > kMaxExecutableBytes) {
    return std::nullopt;
  }

  credential::Blake3Hasher hash;
  HashBoundHeader(hash, executable.value(), relative.value(),
                  {.device = static_cast<uint64_t>(identity.st_dev),
                   .inode = static_cast<uint64_t>(identity.st_ino),
                   .mode = static_cast<uint32_t>(identity.st_mode),
                   .owner = static_cast<uint32_t>(identity.st_uid),
                   .group = static_cast<uint32_t>(identity.st_gid)});

  std::array<uint8_t, 64 * 1024> buffer;
  bool executable_seen = false;
  for (const auto& entry : entries) {
    HashEntry(hash, entry.relative.value(),
              static_cast<uint32_t>(entry.info.st_mode));
    if (entry.relative == relative) {
      executable_seen = SameFile(identity, entry.info);
    }
    if (!S_ISDIR(entry.info.st_mode) &&
        !HashFile(hash, stage.Append(entry.relative), entry.info, buffer)) {
      return std::nullopt;
    }
  }
  if (!executable_seen) {
    return std::nullopt;
  }
  return base::StrCat({"blake3:", hash.FinalHex()});
}

bool SignedCode(const base::FilePath& artifact) {
  const auto url = base::apple::FilePathToCFURL(artifact);
  base::apple::ScopedCFTypeRef<SecStaticCodeRef> code;
  const auto flags = static_cast<SecCSFlags>(kSecCSStrictValidate) |
                     static_cast<SecCSFlags>(kSecCSNoNetworkAccess);
  return url &&
         SecStaticCodeCreateWithPath(url.get(), kSecCSDefaultFlags,
                                     code.InitializeInto()) == errSecSuccess &&
         SecStaticCodeCheckValidity(code.get(), flags, nullptr) == errSecSuccess;
}

std::optional<std::string> ContentDigest(const std::vector<Entry>& entries,
                                          const base::FilePath& directory,
                                          const base::FilePath& executable) {
  credential::Blake3Hasher hash;
  HashField(hash, "domain", base::as_byte_span(
      "magician.app-macos-cua-artifact-content.v3\0"sv));
  HashField(hash, "executable", base::as_byte_span(executable.value()));
  std::array<uint8_t, 64 * 1024> buffer;
  for (const auto& entry : entries) {
    HashEntry(hash, entry.relative.value(), static_cast<uint32_t>(entry.info.st_mode));
    if (!S_ISDIR(entry.info.st_mode) &&
        !HashFile(hash, directory.Append(entry.relative), entry.info, buffer)) {
      return std::nullopt;
    }
  }
  return hash.FinalHex();
}

bool CopyStageEntry(const Entry& entry,
                    const base::FilePath& from,
                    const base::FilePath& to) {
  if (S_ISDIR(entry.info.st_mode)) {
    return HANDLE_EINTR(mkdir(to.value().c_str(), 0700)) == 0;
  }
  base::ScopedFD input(HANDLE_EINTR(open(from.value().c_str(), kReadFlags)));
  struct stat opened = {};
  if (!input.is_valid() || HANDLE_EINTR(fstat(input.get(), &opened)) != 0 ||
      !SameFile(entry.info, opened)) {
    return false;
  }
  base::ScopedFD output(HANDLE_EINTR(open(
      to.value().c_str(), O_WRONLY | O_NOFOLLOW | O_CLOEXEC | O_CREAT | O_EXCL,
      0600)));
  if (!output.is_valid()) {
    return false;
  }
  base::File source(std::move(input));
  base::File destination(std::move(output));
  std::array<uint8_t, 64 * 1024> buffer;
  uint64_t remaining = static_cast<uint64_t>(opened.st_size);
  while (remaining > 0) {
    const auto read = source.ReadAtCurrentPos(base::span(buffer).first(
        static_cast<size_t>(std::min<uint64_t>(remaining, buffer.size()))));
    if (!read || *read == 0 ||
        !destination.WriteAtCurrentPosAndCheck(base::span(buffer).first(*read))) {
      return false;
    }
    remaining -= *read;
  }
  struct stat after = {};
  const auto permissions =
      static_cast<mode_t>((opened.st_mode & 0111) ? 0500 : 0400);
  const int fd = destination.GetPlatformFile();
  return HANDLE_EINTR(fstat(source.GetPlatformFile(), &after)) == 0 &&
         SameFile(opened, after) && HANDLE_EINTR(fchmod(fd, permissions)) == 0 &&
         HANDLE_EINTR(fcntl(fd, F_FULLFSYNC)) == 0;
}

}  // namespace

std::string internal::BoundCuaArtifactDigestForTesting(
    std::string_view canonical_path,
    std::string_view executable,
    const CuaExecutableIdentity& identity,
    base::span<const CuaArtifactFixtureEntry> entries) {
  credential::Blake3Hasher hash;
  HashBoundHeader(hash, canonical_path, executable, identity);
  for (const auto& entry : entries) {
    HashEntry(hash, entry.relative_path, entry.mode);
    if (!S_ISDIR(entry.mode)) {
      hash.Update(base::U64ToLittleEndian(entry.contents.size()));
      hash.Update(base::as_byte_span(entry.contents));
    }
  }
  return base::StrCat({"blake3:", hash.FinalHex()});
}

base::expected<VerifiedCuaArtifact, StoreError> VerifyCuaArtifact(
    const OwnerStore& owner,
    const base::FilePath& executable,
    std::string_view expected_digest) {
  const auto artifacts = owner.app_data().OpenPrivateChild(kArtifactDirectory);
  if (!artifacts) {
    return base::unexpected(artifacts.error());
  }
  const auto root = artifacts->CanonicalPath();
  base::FilePath relative;
  if (!root || !root->AppendRelativePath(executable, &relative)) {
    return base::unexpected(StoreError::kInvalid);
  }
  const auto components = relative.GetComponents();
  if (components.size() < 2 || !ValidStageName(components.front())) {
    return base::unexpected(StoreError::kInvalid);
  }
  const auto stage = artifacts->OpenPrivateChild(components.front());
  if (!stage) {
    return base::unexpected(stage.error());
  }
  const auto canonical_stage = stage->CanonicalPath();
  if (!canonical_stage ||
      *canonical_stage != root->Append(components.front())) {
    return base::unexpected(StoreError::kInvalid);
  }
  const auto artifact = ArtifactFor(executable, *canonical_stage);
  if (!artifact) {
    return base::unexpected(StoreError::kInvalid);
  }
  const auto entries = ListArtifact(*artifact, *canonical_stage);
  if (!entries) {
    return base::unexpected(StoreError::kInvalid);
  }
  const auto digest = BoundDigest(*entries, *canonical_stage, executable);
  if (!digest || *digest != expected_digest) {
    return base::unexpected(StoreError::kInvalid);
  }
  return VerifiedCuaArtifact{executable, *artifact};
}

base::expected<StagedCuaArtifact, StoreError> StageCuaArtifact(
    const OwnerStore& owner,
    const base::FilePath& source) {
  if (!source.IsAbsolute() || source.ReferencesParent() ||
      source.value().contains('\0') ||
      base::MakeAbsoluteFilePath(source) != source) {
    return base::unexpected(StoreError::kInvalid);
  }
  const auto app = source.DirName().DirName().DirName();
  const auto parent = app.DirName();
  const auto artifact = ArtifactFor(source, parent);
  if (!artifact || *artifact != app ||
      source.BaseName().value() != "cua-driver" || !SignedCode(app)) {
    return base::unexpected(StoreError::kInvalid);
  }
  base::FilePath relative;
  if (!parent.AppendRelativePath(source, &relative)) {
    return base::unexpected(StoreError::kInvalid);
  }
  const auto entries = ListArtifact(app, parent, /*staged=*/false);
  const auto digest =
      entries ? ContentDigest(*entries, parent, relative) : std::nullopt;
  const auto artifacts =
      owner.app_data().OpenPrivateChild(kArtifactDirectory, /*create=*/true);
  const auto root = artifacts ? artifacts->CanonicalPath().value_or(base::FilePath())
                              : base::FilePath();
  if (!digest || root.empty()) {
    return base::unexpected(StoreError::kUnavailable);
  }
  const auto stage_name = base::StrCat({kArtifactPrefix, *digest});
  const auto path = root.AppendASCII(stage_name);
  auto stage = artifacts->OpenPrivateChild(stage_name);
  if (!stage) {
    base::ScopedTempDir temporary;
    if (!temporary.CreateUniqueTempDirUnderPath(root)) {
      return base::unexpected(StoreError::kUnavailable);
    }
    for (const auto& entry : *entries) {
      if (!CopyStageEntry(entry, parent.Append(entry.relative),
                          temporary.GetPath().Append(entry.relative))) {
        return base::unexpected(StoreError::kUnavailable);
      }
    }
    if (renamex_np(temporary.GetPath().value().c_str(), path.value().c_str(),
                   RENAME_EXCL) == 0) {
      std::ignore = temporary.Take();
    } else if (errno != EEXIST) {
      return base::unexpected(StoreError::kUnavailable);
    }
    stage = artifacts->OpenPrivateChild(stage_name);
  }
  if (!stage || stage->CanonicalPath().value_or(base::FilePath()) != path ||
      !artifacts->Sync()) {
    return base::unexpected(StoreError::kInvalid);
  }
  const auto executable = path.Append(relative);
  const auto staged_app = path.Append(app.BaseName());
  const auto staged = ListArtifact(staged_app, path);
  if (!staged || ContentDigest(*staged, path, relative) != digest || !SignedCode(staged_app)) {
    return base::unexpected(StoreError::kInvalid);
  }
  const auto bound = BoundDigest(*staged, path, executable);
  if (!bound) {
    return base::unexpected(StoreError::kInvalid);
  }
  return StagedCuaArtifact{executable, *bound};
}

}  // namespace magican::apps_owner
