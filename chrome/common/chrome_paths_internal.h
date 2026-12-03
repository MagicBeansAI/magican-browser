// Copyright 2012 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_COMMON_CHROME_PATHS_INTERNAL_H_
#define CHROME_COMMON_CHROME_PATHS_INTERNAL_H_

#include <optional>
#include <string>

#include "build/build_config.h"

#if BUILDFLAG(IS_MAC)
#if defined(__OBJC__)
@class NSBundle;
#endif
#endif

namespace base {
class FilePath;
}

namespace chrome {

// Get the path to the user's data directory, regardless of whether
// DIR_USER_DATA has been overridden by a command-line option.
bool GetDefaultUserDataDirectory(base::FilePath* result);

// Returns true if the current user data directory is the default user data
// directory. Returns `std::nullopt` if this could not be determined e.g. API
// calls failed.
std::optional<bool> IsUsingDefaultDataDirectory();

// Overrides whether or not the `IsUsingDefaultDataDirectory` API returns a fake
// value for testing. Set to `std::nullopt` to restore the default behavior.
void SetUsingDefaultUserDataDirectoryForTesting(std::optional<bool> is_default);

#if BUILDFLAG(IS_WIN)
// Get the path to the roaming user's data directory, regardless of whether
// DIR_ROAMING_USER_DATA has been overridden by a command-line option.
bool GetDefaultRoamingUserDataDirectory(base::FilePath* result);
#endif

// Get the path to the user's cache directory.  This is normally the
// same as the profile directory, but on Linux it can also be
// $XDG_CACHE_HOME and on Mac it can be under ~/Library/Caches.
// Note that the Chrome cache directories are actually subdirectories
// of this directory, with names like "Cache" and "Media Cache".
// This will always fill in |result| with a directory, sometimes
// just |profile_dir|.
void GetUserCacheDirectory(const base::FilePath& profile_dir, base::FilePath* result);

// Get the path to the user's documents directory.
bool GetUserDocumentsDirectory(base::FilePath* result);

#if BUILDFLAG(IS_WIN) || BUILDFLAG(IS_LINUX) || BUILDFLAG(IS_CHROMEOS)
// Gets the path to a safe default download directory for a user.
bool GetUserDownloadsDirectorySafe(base::FilePath* result);
#endif

// Get the path to the user's downloads directory.
bool GetUserDownloadsDirectory(base::FilePath* result);

// Gets the path to the user's music directory.
bool GetUserMusicDirectory(base::FilePath* result);

// Gets the path to the user's pictures directory.
bool GetUserPicturesDirectory(base::FilePath* result);

// Gets the path to the user's videos directory.
bool GetUserVideosDirectory(base::FilePath* result);

#if BUILDFLAG(IS_MAC)

// Most of the application is further contained within the framework, which
// resides in the Frameworks directory of the top-level Contents folder. The
// framework is versioned with the full product version. This function returns
// the full path to the versioned sub-directory of the framework, i.e.:
// Chromium.app/Contents/Frameworks/Chromium Framework.framework/Versions/X.
base::FilePath GetFrameworkBundlePath();

// Magican (T5; C1, 4 Dec 05:50): the fenced headless browser runs from
// Magican.app/Contents/Helpers/Magican Fenced Browser.app, whose Info.plist
// sets this key to true. It is a browser process (no --type) but LSUIElement,
// so base::apple::IsBackgroundOnlyProcess() is true for it as for a child
// helper; this tells the two apart.
inline constexpr char kMagicanFencedBrowserInfoKey[] = "MagicanFencedBrowser";
bool IsMagicanFencedBrowserBundle();

// GetFrameworkBundlePath() from the running bundle's Contents directory:
// - the main app: Contents/Frameworks/<framework>/Versions/<version>;
// - a child helper (`background_only`), inside the versioned framework's
//   Helpers: up three to the versioned framework directory;
// - the fenced browser (`fenced`), in the outer app's Contents/Helpers: up
//   three to the outer Contents, then as the main app.
base::FilePath FrameworkBundlePathForContents(const base::FilePath& contents,
                                              bool background_only,
                                              bool fenced);

// Get the local library directory.
bool GetLocalLibraryDirectory(base::FilePath* result);

// Get the global Application Support directory (under /Library/).
bool GetGlobalApplicationSupportDirectory(base::FilePath* result);

#endif  // BUILDFLAG(IS_MAC)

// Checks if the |process_type| has the rights to access the profile.
bool ProcessNeedsProfileDir(const std::string& process_type);

}  // namespace chrome

#endif  // CHROME_COMMON_CHROME_PATHS_INTERNAL_H_
