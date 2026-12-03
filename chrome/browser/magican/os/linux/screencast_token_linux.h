// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LINUX_SCREENCAST_TOKEN_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_LINUX_SCREENCAST_TOKEN_LINUX_H_

#include <optional>
#include <string>
#include <string_view>

// The ScreenCast portal restore token from the setup consent (P7-linux L8,
// plans/work/out/design-C1impl-p7-linux.md §1). With it, a Wayland capture
// restores the user's chosen screen without the portal's picker.
//
// Kept in one 0600 file in the browser's user-data directory, beside Local
// State, so a capture worker reads it without a hop to the UI thread. The
// token is bound to this app's portal identity; a same-user process that can
// read the file is already trusted to the level of the profile.
//
// Every function blocks on file I/O: call on a MayBlock worker. They are
// serialized process-wide.
namespace magican::os {

// True for the portal's token shape: 1 to 512 printable ASCII bytes. Pure.
bool IsPlausibleRestoreToken(std::string_view token);

// nullopt when no plausible token is stored.
std::optional<std::string> LoadScreenCastRestoreToken();

// Replaces the stored token. An empty token removes it. False when the
// token is implausible or the file could not be written or removed.
bool SaveScreenCastRestoreToken(std::string_view token);

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LINUX_SCREENCAST_TOKEN_LINUX_H_
