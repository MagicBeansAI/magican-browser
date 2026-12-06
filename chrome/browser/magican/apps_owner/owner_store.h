// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_APPS_OWNER_OWNER_STORE_H_
#define CHROME_BROWSER_MAGICAN_APPS_OWNER_OWNER_STORE_H_

#include <stddef.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
#include "base/time/time.h"
#include "base/types/expected.h"

namespace magican::apps_owner {

enum class StoreError {
  kInvalid,
  kUnavailable,
  kWrongOwner,
  kBusy,
};

inline constexpr char kOwnerDirectory[] = "app-owners";
inline constexpr char kOwnerMarker[] = "active-owner";
inline constexpr char kOwnerLock[] = "owner.lock";
inline constexpr char kCuaIoLock[] = "cua-io.lock";
inline constexpr char kMacosReplayJournal[] = "macos-action-replay.json";

// All descendant operations use the verified parent descriptor. Reads
// distinguish a missing leaf from invalid or unreadable state.
class StateDirectory {
 public:
  ~StateDirectory();
  StateDirectory(StateDirectory&&);
  StateDirectory& operator=(StateDirectory&&);

  static base::expected<StateDirectory, StoreError> OpenAppData(
      const base::FilePath& path);
  // The fixed macOS root shared by the legacy AX and typed Apps owners.
  static base::expected<StateDirectory, StoreError> OpenDesktopAppData();
  static base::expected<StateDirectory, StoreError> OpenAndroidBootstrapSocketDirectory();
  base::expected<base::ScopedFD, StoreError> LockAndroidBootstrapSocket() const;
  base::expected<StateDirectory, StoreError> Duplicate() const;
  base::expected<StateDirectory, StoreError> OpenPrivateChild(
      std::string_view name,
      bool create = false) const;
  base::expected<std::optional<std::string>, StoreError> Read(
      std::string_view name,
      size_t limit) const;
  base::expected<void, StoreError> Replace(std::string_view name,
                                           std::string_view bytes,
                                           size_t limit) const;
  base::expected<base::FilePath, StoreError> CanonicalPath() const;
  bool Sync() const;

  // Call on the app-owners directory. This lock protects physical desktop
  // I/O independently of the selected typed Apps owner. Waiters in this
  // process take turns in arrival order.
  base::expected<base::ScopedFD, StoreError> AcquireCuaIoLease(
      base::TimeTicks deadline,
      int wake_fd,
      int cancel_fd = -1) const;

 private:
  friend class OwnerStore;
  explicit StateDirectory(base::ScopedFD directory);
  base::expected<StateDirectory, StoreError> OpenChild(
      std::string_view name,
      bool create,
      bool private_directory) const;
  base::expected<base::ScopedFD, StoreError> TryExclusiveLock(
      std::string_view name) const;

  base::ScopedFD directory_;
};

// Resolve the coordination directory shared by the legacy and typed owners.
base::expected<StateDirectory, StoreError> OpenDesktopCuaCoordination();

// The marker is operator-owned. A browser lease is usable only after the
// marker has been checked while holding the same lock as Desktop.
class OwnerStore {
 public:
  ~OwnerStore();
  OwnerStore(OwnerStore&&);
  OwnerStore& operator=(OwnerStore&&) = delete;

  static base::expected<OwnerStore, StoreError> OpenForBrowser(
      const base::FilePath& app_data);
  static base::expected<OwnerStore, StoreError> OpenForBrowser();

  // A child owner keeps the same open-file-description lock alive.
  base::ScopedFD HoldLease() const;
  // Held only for physical desktop work, and shared with Desktop's legacy
  // AX, Edge and typed actions. The Apps process lease has a longer lifetime.
  base::expected<base::ScopedFD, StoreError> AcquireCuaIoLease(
      base::TimeTicks deadline,
      int wake_fd,
      int cancel_fd = -1) const;
  const StateDirectory& app_data() const { return app_data_; }
  const StateDirectory& coordination() const { return coordination_; }

 private:
  static base::expected<OwnerStore, StoreError> OpenForBrowser(
      StateDirectory app_data);
  OwnerStore(base::ScopedFD lock,
             StateDirectory app_data,
             StateDirectory coordination);

  base::ScopedFD lock_;
  StateDirectory app_data_;
  StateDirectory coordination_;
};

}  // namespace magican::apps_owner

#endif  // CHROME_BROWSER_MAGICAN_APPS_OWNER_OWNER_STORE_H_
