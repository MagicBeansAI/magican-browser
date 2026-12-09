// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/uninstall_plan.h"

#include <CoreFoundation/CoreFoundation.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <initializer_list>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "base/apple/foundation_util.h"
#include "base/apple/scoped_cftyperef.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/posix/eintr_wrapper.h"
#include "base/posix/safe_strerror.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/strings/sys_string_conversions.h"
#include "base/threading/scoped_blocking_call.h"
#include "chrome/browser/magican/common/private_run_dir.h"
#include "chrome/browser/magican/runtime/native_service.h"

namespace magican::runtime {
namespace {

// config.rs:913,916.
constexpr char kQuitMarkerFile[] = "desktop-app.quit";
// A run/ folder holds owner markers, locks and sockets (lifecycle_owner.h,
// settings_store.h; the runtime root's host-gateway and edge markers).
constexpr char kRunFolder[] = "run";
// Deeper than any real data folder; a tree past it stops with an error.
constexpr int kMaxTreeDepth = 256;
// The symlinks one route to a runtime root's run/ may pass, as the kernel's
// MAXSYMLINKS (32 on macOS, 40 on Linux); past it the route is not followed.
constexpr int kMaxRouteLinks = 40;
constexpr char kUnresolvedRouteError[] =
    "the path to a runtime folder's run/ has symbolic links that cannot be "
    "followed to the end, so no folder is cleaned";

struct DirCloser {
  void operator()(DIR* dir) const { closedir(dir); }
};

std::string ErrnoText(int error) {
  return base::safe_strerror(error);
}

bool IsAppBundleName(std::string_view name) {
  return name.size() > 4 &&
         base::EndsWith(name, ".app", base::CompareCase::INSENSITIVE_ASCII);
}

// "run" in any case: APFS is case-insensitive by default, so "RUN" may be
// the same folder (self s5 r1 m1).
bool IsRunFolderName(std::string_view name) {
  return base::EqualsCaseInsensitiveASCII(name, kRunFolder);
}

// lstat; false when it fails.
bool LinkStat(const base::FilePath& path, struct stat* info) {
  return lstat(path.value().c_str(), info) == 0;
}

// Absolute and free of "." and ".." components.
bool IsPlainAbsolute(const base::FilePath& path) {
  if (path.empty() || !path.IsAbsolute() || path.ReferencesParent()) {
    return false;
  }
  for (const std::string& part : path.GetComponents()) {
    if (part == ".") {
      return false;
    }
  }
  return true;
}

// A file's identity, which no spelling of its path changes: not a case
// alias on a case-insensitive volume, a symlinked parent or a "./".
struct FileId {
  dev_t device = 0;
  ino_t inode = 0;
  bool operator==(const FileId&) const = default;
};

// lstat's identity of `path`; nullopt when it cannot be read.
std::optional<FileId> IdOf(const base::FilePath& path) {
  struct stat info = {};
  if (!LinkStat(path, &info)) {
    return std::nullopt;
  }
  return FileId{info.st_dev, info.st_ino};
}

// The identities, read now, of every protected path and every runtime
// root's run/ folder that exists (X1 r2 I5).
std::vector<FileId> ProtectedIds(const UninstallRoots& roots) {
  std::vector<FileId> ids;
  for (const std::vector<base::FilePath>* paths :
       {&roots.protected_paths, &roots.runtime_run_dirs}) {
    for (const base::FilePath& path : *paths) {
      if (const std::optional<FileId> id = IdOf(path);
          id && !std::ranges::contains(ids, *id)) {
        ids.push_back(*id);
      }
    }
  }
  return ids;
}

// Follows `path` as the kernel resolves it, one component and one symlink
// at a time, and adds to `ids` the identity of every symlink it passes:
// those named in `path` and those met only inside a link's target, such as
// B in A -> B -> <real folder> (X3 I5). False when the route cannot be
// followed to its end: more than kMaxRouteLinks links (a loop, say), or a
// component or link that cannot be read. A missing component ends the
// route, as nothing below it exists. Blocking.
bool AddRouteLinkIds(const base::FilePath& path, std::vector<FileId>& ids) {
  // What is left to resolve, the next component last.
  std::vector<std::string> pending;
  const std::vector<std::string> parts = path.GetComponents();
  pending.assign(parts.rbegin(), parts.rend());
  // Resolved so far: no symlink in it, so its DirName is its real parent.
  base::FilePath at;
  int links = 0;
  while (!pending.empty()) {
    const std::string part = std::move(pending.back());
    pending.pop_back();
    if (part == base::FilePath::kCurrentDirectory) {
      continue;
    }
    if (part == base::FilePath::kParentDirectory) {
      at = at.DirName();
      continue;
    }
    const base::FilePath next =
        at.empty() ? base::FilePath(part) : at.Append(part);
    struct stat info = {};
    if (!LinkStat(next, &info)) {
      return errno == ENOENT || errno == ENOTDIR;
    }
    if (!S_ISLNK(info.st_mode)) {
      at = next;
      continue;
    }
    const FileId id{info.st_dev, info.st_ino};
    if (!std::ranges::contains(ids, id)) {
      ids.push_back(id);
    }
    base::FilePath target;
    if (++links > kMaxRouteLinks || !base::ReadSymbolicLink(next, &target) ||
        target.empty()) {
      return false;
    }
    // An absolute target starts again at "/"; a relative one at the link's
    // folder, which `at` still is.
    if (target.IsAbsolute()) {
      at = base::FilePath();
    }
    const std::vector<std::string> target_parts = target.GetComponents();
    pending.insert(pending.end(), target_parts.rbegin(), target_parts.rend());
  }
  return true;
}

// Adds to `ids` the identity of every symlink on the route to each runtime
// root's run/ folder, as given and canonical (self x1r2 m2, X3 I5): every
// hop of every chain. A tree keeps them, so the run/ it keeps stays
// reachable at that path: with the root at `<data>/link/root`, unlinking
// `<data>/link`, or a second link `<data>/link` points to, would leave the
// real run/ (owner markers, locks, settings.sock) where nothing points, and
// a reseed would make a fresh, empty root in its place. A recorded data
// folder that is itself such a link is refused (IsOnARuntimeRoute). False
// when a route cannot be followed to its end.
bool AddRuntimeRootLinkIds(const UninstallRoots& roots,
                           std::vector<FileId>& ids) {
  bool resolved = true;
  for (const base::FilePath& run : roots.runtime_run_dirs) {
    if (!AddRouteLinkIds(run, ids)) {
      resolved = false;
    }
  }
  return resolved;
}

// Whether the symlink whose lstat is `info` lies on a runtime root's route:
// the root itself or any hop of its link chain (C1, 2 Dec 15:30). True as
// well when a route cannot be followed to its end, since it could pass
// through this link (fail closed). Blocking.
bool IsOnARuntimeRoute(const struct stat& info, const UninstallRoots& roots) {
  std::vector<FileId> route_links;
  return !AddRuntimeRootLinkIds(roots, route_links) ||
         std::ranges::contains(route_links, FileId{info.st_dev, info.st_ino});
}

// A protected path, inside or holding one; a runtime root's run/ folder or
// inside one; an app bundle or inside one; a run/ folder or something
// directly in one.
bool IsNeverDeleted(const base::FilePath& canonical,
                    const UninstallRoots& roots) {
  for (const base::FilePath& kept : roots.protected_paths) {
    if (canonical == kept || canonical.IsParent(kept) ||
        kept.IsParent(canonical)) {
      return true;
    }
  }
  // A folder that holds a runtime's run/ may go: the tree keeps the run/
  // (EmptyDirectory). The run/ itself and what is in it may not.
  for (const base::FilePath& run : roots.runtime_run_dirs) {
    if (canonical == run || run.IsParent(canonical)) {
      return true;
    }
  }
  // The same by identity, for a spelling the comparisons above miss: the
  // path or one of its ancestors is a protected path or a runtime's run/.
  const std::vector<FileId> ids = ProtectedIds(roots);
  for (base::FilePath at = canonical;; at = at.DirName()) {
    if (const std::optional<FileId> id = IdOf(at);
        id && std::ranges::contains(ids, *id)) {
      return true;
    }
    if (at == at.DirName()) {
      break;
    }
  }
  for (const std::string& part : canonical.GetComponents()) {
    if (IsAppBundleName(part)) {
      return true;
    }
  }
  return IsRunFolderName(canonical.BaseName().value()) ||
         IsRunFolderName(canonical.DirName().BaseName().value());
}

// The location of `path` itself: its canonical parent and its name. Empty
// when the parent cannot be resolved.
base::FilePath LocationOf(const base::FilePath& path) {
  const base::FilePath parent = base::MakeAbsoluteFilePath(path.DirName());
  return parent.empty() ? parent : parent.Append(path.BaseName());
}

// The names in the directory `dir_fd` but "." and "..". nullopt, with
// errno set, when it cannot be read.
std::optional<std::vector<std::string>> ListNames(int dir_fd) {
  const int copy = HANDLE_EINTR(dup(dir_fd));
  if (copy < 0) {
    return std::nullopt;
  }
  // fdopendir owns `copy` once it succeeds.
  const std::unique_ptr<DIR, DirCloser> dir(fdopendir(copy));
  if (!dir) {
    const int error = errno;
    IGNORE_EINTR(close(copy));
    errno = error;
    return std::nullopt;
  }
  std::vector<std::string> names;
  while (true) {
    errno = 0;
    const dirent* const entry = readdir(dir.get());
    if (!entry) {
      break;
    }
    const std::string_view name = entry->d_name;
    if (name != "." && name != "..") {
      names.emplace_back(name);
    }
  }
  if (errno != 0) {
    return std::nullopt;
  }
  return names;
}

struct TreeState {
  dev_t device = 0;
  // ProtectedIds and AddRuntimeRootLinkIds: kept wherever the tree meets
  // one, at any depth (X1 r2 I5, self x1r2 m2).
  std::vector<FileId> keep;
  int kept = 0;
  std::string error;
};

// Removes what the directory `dir_fd` holds, but what a tree never loses
// (DeletionKind::kTree). True when nothing is left in it. Stops at the
// first failure, recorded in `state`.
bool EmptyDirectory(int dir_fd, bool top, int depth, TreeState& state) {
  if (depth > kMaxTreeDepth) {
    state.error = "the folder is nested too deeply";
    return false;
  }
  const std::optional<std::vector<std::string>> names = ListNames(dir_fd);
  if (!names) {
    state.error = ErrnoText(errno);
    return false;
  }
  bool emptied = true;
  for (const std::string& name : *names) {
    struct stat info = {};
    if (fstatat(dir_fd, name.c_str(), &info, AT_SYMLINK_NOFOLLOW) != 0) {
      if (errno == ENOENT) {
        continue;
      }
      state.error = ErrnoText(errno);
      return false;
    }
    // A runtime root's run/ inside the tree, such as a registered root
    // under a recorded data folder, a symlink on a runtime root's path, or
    // any other protected path.
    if (std::ranges::contains(state.keep, FileId{info.st_dev, info.st_ino})) {
      ++state.kept;
      emptied = false;
      continue;
    }
    if (!S_ISDIR(info.st_mode)) {
      // A file, or a symlink, which is unlinked and never followed.
      if (unlinkat(dir_fd, name.c_str(), 0) != 0 && errno != ENOENT) {
        state.error = ErrnoText(errno);
        return false;
      }
      continue;
    }
    if ((top && IsRunFolderName(name)) || IsAppBundleName(name) ||
        info.st_dev != state.device) {
      ++state.kept;
      emptied = false;
      continue;
    }
    base::ScopedFD child(
        HANDLE_EINTR(openat(dir_fd, name.c_str(),
                            O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)));
    if (!child.is_valid()) {
      state.error = ErrnoText(errno);
      return false;
    }
    const bool child_emptied =
        EmptyDirectory(child.get(), /*top=*/false, depth + 1, state);
    if (!state.error.empty()) {
      return false;
    }
    child.reset();
    if (!child_emptied) {
      emptied = false;
      continue;
    }
    if (unlinkat(dir_fd, name.c_str(), AT_REMOVEDIR) != 0 && errno != ENOENT) {
      state.error = ErrnoText(errno);
      return false;
    }
  }
  return emptied;
}

DeletionResult Failure(int error) {
  DeletionResult result;
  result.not_found = error == ENOENT;
  result.error = ErrnoText(error);
  return result;
}

DeletionResult DeleteTree(const base::FilePath& path,
                          const UninstallRoots& roots) {
  const base::ScopedFD parent(HANDLE_EINTR(open(
      path.DirName().value().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)));
  if (!parent.is_valid()) {
    return Failure(errno);
  }
  const std::string name = path.BaseName().value();
  base::ScopedFD root(
      HANDLE_EINTR(openat(parent.get(), name.c_str(),
                          O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)));
  struct stat info = {};
  if (!root.is_valid() || fstat(root.get(), &info) != 0) {
    return Failure(errno);
  }
  TreeState state;
  state.device = info.st_dev;
  // Read right before the walk.
  state.keep = ProtectedIds(roots);
  if (!AddRuntimeRootLinkIds(roots, state.keep)) {
    // A link on that route could be anywhere, this tree included, and
    // unlinking it would cut the root off from its run/ (X3 I5). Nothing
    // is cleaned rather than risk it.
    DeletionResult refused;
    refused.error = kUnresolvedRouteError;
    return refused;
  }
  const bool emptied = EmptyDirectory(root.get(), /*top=*/true, 0, state);
  root.reset();
  DeletionResult result;
  result.kept = state.kept;
  if (!state.error.empty()) {
    result.error = std::move(state.error);
    return result;
  }
  if (emptied && unlinkat(parent.get(), name.c_str(), AT_REMOVEDIR) != 0 &&
      errno != ENOENT) {
    result.error = ErrnoText(errno);
    return result;
  }
  result.ok = true;
  return result;
}

// Unlinks `target.path` itself. A kLink must still be a symlink, and a
// kFile must not be a directory, when it is unlinked. A linked data folder
// must also still be the link that was checked (unlink_only_if_unchanged):
// the entry the open parent holds under that name, by lstat identity, so
// neither a swapped link nor a swapped parent folder is unlinked.
DeletionResult DeleteEntry(const DeletionTarget& target) {
  const base::FilePath& path = target.path;
  const base::ScopedFD parent(HANDLE_EINTR(open(
      path.DirName().value().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)));
  if (!parent.is_valid()) {
    return Failure(errno);
  }
  const std::string name = path.BaseName().value();
  struct stat info = {};
  if (fstatat(parent.get(), name.c_str(), &info, AT_SYMLINK_NOFOLLOW) != 0) {
    return Failure(errno);
  }
  if (target.kind == DeletionKind::kLink && !S_ISLNK(info.st_mode)) {
    DeletionResult result;
    result.error = "it is no longer a symbolic link";
    return result;
  }
  if (target.unlink_only_if_unchanged &&
      (target.kind != DeletionKind::kLink ||
       LinkIdentity{.device = static_cast<uint64_t>(info.st_dev),
                    .inode = static_cast<uint64_t>(info.st_ino)} !=
           target.checked_link)) {
    DeletionResult result;
    result.error = kLinkChangedError;
    return result;
  }
  if (S_ISDIR(info.st_mode)) {
    return Failure(EISDIR);
  }
  if (unlinkat(parent.get(), name.c_str(), 0) != 0) {
    return Failure(errno);
  }
  DeletionResult result;
  result.ok = true;
  return result;
}

}  // namespace

base::expected<std::vector<UninstallStep>, std::string>
UninstallPlan(std::string_view mode, bool native, bool native_service_ours) {
  using enum UninstallStep;
  if (mode == kUninstallToolsAndData) {
    return std::vector<UninstallStep>{
        kStopRemoveContainer,  kRemoveImage,      kRemoveLaunchAgent,
        kRemoveInstalledTools, kRemoveQuitMarker, kRemoveDataDirs,
        kRemoveManifest};
  }
  if (mode == kUninstallOnlyTools) {
    return std::vector<UninstallStep>{kStopRemoveContainer, kRemoveImage,
                                      kRemoveLaunchAgent, kRemoveInstalledTools,
                                      kRemoveQuitMarker};
  }
  if (mode == kUninstallOnlyData && native && native_service_ours) {
    return std::vector<UninstallStep>{kStopRemoveContainer, kStopNativeService,
                                      kRemoveDataDirs, kReseedAndStartNative};
  }
  if (mode == kUninstallOnlyData && native) {
    return std::vector<UninstallStep>{
        kStopRemoveContainer, kWarnForeignNativeService, kRemoveDataDirs};
  }
  if (mode == kUninstallOnlyData) {
    return std::vector<UninstallStep>{kStopRemoveContainer, kRemoveDataDirs};
  }
  return base::unexpected(
      base::StrCat({"Unknown cleanup mode \"", mode,
                    "\". Expected: tools-and-data, only-tools, only-data"}));
}

bool UninstallModeRemovesData(std::string_view mode) {
  return mode == kUninstallToolsAndData || mode == kUninstallOnlyData;
}

std::optional<UninstallRequest> ParseUninstallArgs(const base::Value* args) {
  if (!args || !args->is_dict()) {
    return std::nullopt;
  }
  UninstallRequest request;
  const base::DictValue& dict = args->GetDict();
  const std::string* mode = dict.FindString("mode");
  if (!mode || (*mode != kUninstallToolsAndData &&
                *mode != kUninstallOnlyTools && *mode != kUninstallOnlyData)) {
    return std::nullopt;
  }
  request.mode = *mode;
  for (const auto [key, value] : dict) {
    if (key == "mode") {
      continue;
    }
    if (key == "confirmation") {
      if (!value.is_string() ||
          value.GetString().size() > kMaxConfirmationBytes) {
        return std::nullopt;
      }
      request.confirmation = value.GetString();
      continue;
    }
    if (key != "approvedDataPaths") {
      return std::nullopt;
    }
    const base::ListValue* paths = value.GetIfList();
    if (!paths || paths->size() > kMaxApprovedDataPaths) {
      return std::nullopt;
    }
    std::vector<std::string> approved;
    for (const base::Value& path : *paths) {
      // A folder the browser shows is never empty and never holds a NUL.
      if (!path.is_string() || path.GetString().empty() ||
          path.GetString().size() > kMaxDataPathBytes ||
          path.GetString().find('\0') != std::string::npos) {
        return std::nullopt;
      }
      approved.push_back(path.GetString());
    }
    request.approved_data_paths = std::move(approved);
  }
  return request;
}

bool RootWasRemoved(const base::FilePath& root,
                    const std::optional<base::FilePath>& canonical_root,
                    const std::vector<base::FilePath>& removed) {
  for (const base::FilePath& dir : removed) {
    // Path::starts_with: the directory itself or anything inside it.
    if (root == dir || dir.IsParent(root) ||
        (canonical_root &&
         (*canonical_root == dir || dir.IsParent(*canonical_root)))) {
      return true;
    }
  }
  return false;
}

bool IsStrictlyUnder(const base::FilePath& path, const base::FilePath& base) {
  return !base.empty() && base.IsParent(path);
}

base::FilePath DesktopQuitMarkerPath(
    const std::optional<std::string>& env_override,
    const base::FilePath& support_dir) {
  if (env_override) {
    const std::string_view value =
        base::TrimWhitespaceASCII(*env_override, base::TRIM_ALL);
    if (!value.empty()) {
      return base::FilePath(value);
    }
  }
  return support_dir.empty() ? support_dir
                             : support_dir.AppendASCII(kQuitMarkerFile);
}

base::FilePath LegacyLaunchAgentPlistPath(const base::FilePath& home) {
  return home.empty() ? home
                      : home.Append("Library")
                            .Append("LaunchAgents")
                            .AppendASCII("dev.magician.desktop.plist");
}

std::optional<base::FilePath> RuntimeRootFromPlist(std::string_view plist) {
  constexpr std::string_view kKey = "<key>MAGICIAN_ROOT_DIR</key>";
  constexpr std::string_view kOpen = "<string>";
  constexpr std::string_view kClose = "</string>";
  const size_t key = plist.find(kKey);
  if (key == std::string_view::npos) {
    return std::nullopt;
  }
  std::string_view rest = base::TrimWhitespaceASCII(
      plist.substr(key + kKey.size()), base::TRIM_LEADING);
  if (!rest.starts_with(kOpen)) {
    return std::nullopt;
  }
  rest.remove_prefix(kOpen.size());
  const size_t close = rest.find(kClose);
  if (close == std::string_view::npos || close == 0) {
    return std::nullopt;
  }
  return base::FilePath(XmlUnescape(rest.substr(0, close)));
}

std::optional<base::FilePath> PrivateRunDirFromPlist(std::string_view plist) {
  base::apple::ScopedCFTypeRef<CFDataRef> bytes(CFDataCreate(
      kCFAllocatorDefault, reinterpret_cast<const UInt8*>(plist.data()),
      static_cast<CFIndex>(plist.size())));
  if (!bytes) {
    return std::nullopt;
  }
  base::apple::ScopedCFTypeRef<CFPropertyListRef> document(
      CFPropertyListCreateWithData(kCFAllocatorDefault, bytes.get(),
                                   kCFPropertyListImmutable, nullptr, nullptr));
  const auto top = base::apple::CFCast<CFDictionaryRef>(document.get());
  if (!top) {
    return std::nullopt;
  }
  const auto environment = base::apple::GetValueFromDictionary<CFDictionaryRef>(
      top, CFSTR("EnvironmentVariables"));
  if (!environment) {
    return std::nullopt;
  }
  const auto value = base::apple::GetValueFromDictionary<CFStringRef>(
      environment, CFSTR("MAGICIAN_RUN_DIR"));
  if (!value) {
    return std::nullopt;
  }
  const std::string utf8 = base::SysCFStringRefToUTF8(value);
  if (utf8.find('\0') != std::string::npos) {
    return std::nullopt;
  }
  const base::FilePath path(utf8);
  // The registered path must meet the IPC path contract. Protect both the
  // configured pathname and its resolved identity even if it is now offline.
  if (!PrivateRunSocketPath(path, "decision-engine.sock").has_value()) {
    return std::nullopt;
  }
  return path;
}

void ProtectUninstallPath(const base::FilePath& path, UninstallRoots* roots) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (!path.IsAbsolute()) {
    return;
  }
  roots->protected_paths.push_back(path);
  const base::FilePath canonical = base::MakeAbsoluteFilePath(path);
  if (!canonical.empty() && canonical != path) {
    roots->protected_paths.push_back(canonical);
  }
}

UninstallRoots::UninstallRoots() = default;
UninstallRoots::UninstallRoots(const UninstallRoots&) = default;
UninstallRoots& UninstallRoots::operator=(const UninstallRoots&) = default;
UninstallRoots::~UninstallRoots() = default;

UninstallRoots UninstallRootsFor(
    const base::FilePath& home,
    const base::FilePath& support_dir,
    const base::FilePath& browser_bundle,
    std::optional<base::FilePath> private_run_dir_for_testing) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  UninstallRoots roots;
  if (!home.empty() && home.IsAbsolute()) {
    // h.canonicalize().unwrap_or(h).
    const base::FilePath canonical = base::MakeAbsoluteFilePath(home);
    roots.home = canonical.empty() ? home : canonical;
  }
  const auto protect = [&roots](const base::FilePath& path) {
    ProtectUninstallPath(path, &roots);
  };
  if (!support_dir.empty()) {
    protect(support_dir.Append(kRunFolder));
    protect(support_dir.Append("app-owners"));
    // The support dir resolved first, for when run/ does not exist yet.
    const base::FilePath canonical_support =
        base::MakeAbsoluteFilePath(support_dir);
    if (!canonical_support.empty()) {
      protect(canonical_support.Append(kRunFolder));
      protect(canonical_support.Append("app-owners"));
    }
  }
  protect(private_run_dir_for_testing
              ? *private_run_dir_for_testing
              : GetPrivateRunDirectory().value_or(base::FilePath()));
  protect(browser_bundle);
  return roots;
}

void ProtectRuntimeRoot(const base::FilePath& root, UninstallRoots* roots) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (root.empty() || !root.IsAbsolute()) {
    return;
  }
  const auto add = [roots](const base::FilePath& run) {
    if (!std::ranges::contains(roots->runtime_run_dirs, run)) {
      roots->runtime_run_dirs.push_back(run);
    }
  };
  add(root.Append(kRunFolder));
  // The root resolved, for when run/ does not exist yet.
  const base::FilePath canonical = base::MakeAbsoluteFilePath(root);
  if (!canonical.empty()) {
    add(canonical.Append(kRunFolder));
  }
}

std::string_view DeletionRefusalReason(DeletionRefusal refusal) {
  switch (refusal) {
    case DeletionRefusal::kNothingThere:
      return "(it does not exist)";
    case DeletionRefusal::kDotDot:
      return "(path contains \"..\")";
    case DeletionRefusal::kOutsideRoots:
      return "(not under home directory)";
    case DeletionRefusal::kNeverDeleted:
      return "(Magican never deletes owner markers, locks, sockets or app "
             "bundles)";
    case DeletionRefusal::kLinkOnRuntimeRoute:
      return "(it is a symbolic link on the path to a runtime folder)";
  }
  return "(it does not exist)";
}

base::expected<DeletionTarget, DeletionRefusal> ResolveDataDir(
    std::string_view dir,
    const UninstallRoots& roots) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  // Without trailing separators: lstat follows a final symlink when the
  // path ends in "/", so "<link>/" would read as its target's tree (self
  // s5 r1 I1). A final "." does the same; IsPlainAbsolute refuses it below.
  const base::FilePath path = base::FilePath(dir).StripTrailingSeparators();
  struct stat info = {};
  // Tauri canonicalizes first and skips quietly what does not resolve: a
  // missing folder, a dangling link, "~/..." (cleanup.rs:322-328).
  if (!path.IsAbsolute() || !LinkStat(path, &info) ||
      base::MakeAbsoluteFilePath(path).empty()) {
    return base::unexpected(DeletionRefusal::kNothingThere);
  }
  // Belt-and-braces after canonicalize, by text (cleanup.rs:330-337).
  if (dir.find("..") != std::string_view::npos) {
    return base::unexpected(DeletionRefusal::kDotDot);
  }
  // A "." component, which would also make lstat look through a link.
  if (!IsPlainAbsolute(path)) {
    return base::unexpected(DeletionRefusal::kOutsideRoots);
  }
  DeletionTarget target;
  if (S_ISLNK(info.st_mode)) {
    // The link goes, never its target, and only while it is still the
    // link checked here (self c1-1530 r1 m4).
    target.kind = DeletionKind::kLink;
    target.path = LocationOf(path);
    target.unlink_only_if_unchanged = true;
    target.checked_link = {.device = static_cast<uint64_t>(info.st_dev),
                           .inode = static_cast<uint64_t>(info.st_ino)};
  } else {
    target.kind = DeletionKind::kTree;
    target.path = base::MakeAbsoluteFilePath(path);
  }
  if (target.path.empty()) {
    return base::unexpected(DeletionRefusal::kNothingThere);
  }
  if (!IsStrictlyUnder(target.path, roots.home)) {
    return base::unexpected(DeletionRefusal::kOutsideRoots);
  }
  if (IsNeverDeleted(target.path, roots)) {
    return base::unexpected(DeletionRefusal::kNeverDeleted);
  }
  // Unlinking a link on a runtime root's route would leave that root's
  // run/ (owner markers, locks, settings.sock) where nothing points, and an
  // only-data reseed would make a fresh root in its place. Refused, never
  // unlinked. Other links keep the link rule above.
  if (target.kind == DeletionKind::kLink && IsOnARuntimeRoute(info, roots)) {
    return base::unexpected(DeletionRefusal::kLinkOnRuntimeRoute);
  }
  return target;
}

base::expected<DeletionTarget, DeletionRefusal> ResolveFile(
    const base::FilePath& given,
    const UninstallRoots& roots) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (!IsPlainAbsolute(given)) {
    return base::unexpected(DeletionRefusal::kOutsideRoots);
  }
  // lstat must look at the final component itself (self s5 r1 I1).
  const base::FilePath path = given.StripTrailingSeparators();
  struct stat info = {};
  if (!LinkStat(path, &info)) {
    return base::unexpected(DeletionRefusal::kNothingThere);
  }
  DeletionTarget target;
  target.kind =
      S_ISLNK(info.st_mode) ? DeletionKind::kLink : DeletionKind::kFile;
  target.path = LocationOf(path);
  if (target.path.empty()) {
    return base::unexpected(DeletionRefusal::kNothingThere);
  }
  if (!IsStrictlyUnder(target.path, roots.home)) {
    return base::unexpected(DeletionRefusal::kOutsideRoots);
  }
  if (IsNeverDeleted(target.path, roots)) {
    return base::unexpected(DeletionRefusal::kNeverDeleted);
  }
  return target;
}

base::expected<DeletionTarget, DeletionRefusal> ResolveInstallPrefix(
    const base::FilePath& given,
    const UninstallRoots& roots) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (!IsPlainAbsolute(given)) {
    return base::unexpected(DeletionRefusal::kOutsideRoots);
  }
  // Without trailing separators, so a symlinked prefix written as
  // "<link>/" is the link, never its target's tree (self s5 r1 I1).
  const base::FilePath prefix = given.StripTrailingSeparators();
  struct stat info = {};
  if (!LinkStat(prefix, &info)) {
    return base::unexpected(DeletionRefusal::kNothingThere);
  }
  DeletionTarget target;
  if (S_ISLNK(info.st_mode)) {
    target.kind = DeletionKind::kLink;
    target.path = LocationOf(prefix);
  } else {
    target.kind = DeletionKind::kTree;
    target.path = base::MakeAbsoluteFilePath(prefix);
  }
  if (target.path.empty()) {
    return base::unexpected(DeletionRefusal::kNothingThere);
  }
  const base::FilePath root = target.path.DirName();
  if (target.path == root || roots.home.empty() || target.path == roots.home ||
      target.path.IsParent(roots.home)) {
    return base::unexpected(DeletionRefusal::kOutsideRoots);
  }
  if (IsNeverDeleted(target.path, roots)) {
    return base::unexpected(DeletionRefusal::kNeverDeleted);
  }
  return target;
}

DeletionResult::DeletionResult() = default;
DeletionResult::DeletionResult(const DeletionResult&) = default;
DeletionResult& DeletionResult::operator=(const DeletionResult&) = default;
DeletionResult::~DeletionResult() = default;

DeletionResult Delete(const DeletionTarget& target,
                      const UninstallRoots& roots) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (target.path.empty() || !target.path.IsAbsolute()) {
    return Failure(ENOENT);
  }
  switch (target.kind) {
    case DeletionKind::kTree:
      return DeleteTree(target.path, roots);
    case DeletionKind::kLink:
    case DeletionKind::kFile:
      return DeleteEntry(target);
  }
  return Failure(EINVAL);
}

}  // namespace magican::runtime
