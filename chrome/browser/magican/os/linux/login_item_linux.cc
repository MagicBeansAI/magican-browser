// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/login_item_linux.h"

#include <string>
#include <string_view>

#include "base/no_destructor.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/threading/scoped_blocking_call.h"
#include "chrome/common/auto_start_linux.h"

namespace magican::os {

namespace {

constexpr std::string_view kDesktopEntryGroup = "[Desktop Entry]";

bool IsTrue(std::string_view value) {
  return base::EqualsCaseInsensitiveASCII(value, "true");
}

bool IsFalse(std::string_view value) {
  return base::EqualsCaseInsensitiveASCII(value, "false");
}

}  // namespace

bool AutostartEntryEnabled(std::string_view contents) {
  bool in_entry = false;
  bool has_entry = false;
  for (std::string_view line :
       base::SplitStringPiece(contents, "\n", base::TRIM_WHITESPACE,
                              base::SPLIT_WANT_NONEMPTY)) {
    if (line.front() == '#') {
      continue;
    }
    if (line.front() == '[') {
      in_entry = line == kDesktopEntryGroup;
      has_entry = has_entry || in_entry;
      continue;
    }
    if (!in_entry) {
      continue;
    }
    const size_t equals = line.find('=');
    if (equals == std::string_view::npos) {
      continue;
    }
    const std::string_view key =
        base::TrimWhitespaceASCII(line.substr(0, equals), base::TRIM_ALL);
    const std::string_view value =
        base::TrimWhitespaceASCII(line.substr(equals + 1), base::TRIM_ALL);
    if ((key == "Hidden" && IsTrue(value)) ||
        (key == "X-GNOME-Autostart-enabled" && IsFalse(value))) {
      return false;
    }
  }
  return has_entry;
}

OsAvailability LinuxLoginItem::Availability() const {
  return OsAvailability::kSupported;
}

OsResult<bool> LinuxLoginItem::Enabled() const {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  std::string contents;
  if (!AutoStart::GetAutostartFileContents(kAutostartFileName, &contents)) {
    return false;
  }
  return AutostartEntryEnabled(contents);
}

const LoginItem& BrowserLoginItem() {
  static const base::NoDestructor<LinuxLoginItem> item;
  return *item;
}

}  // namespace magican::os
