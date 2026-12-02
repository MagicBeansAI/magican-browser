// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/data_root.h"

#include <string_view>

#include "base/strings/string_util.h"

namespace magican::automation {

namespace {

// The value without surrounding whitespace, if any is left (Rust's
// str::trim, workspace.rs:368).
std::optional<std::string> Trimmed(const std::optional<std::string>& value) {
  if (!value) {
    return std::nullopt;
  }
  std::string_view trimmed = base::TrimWhitespaceASCII(*value, base::TRIM_ALL);
  if (trimmed.empty()) {
    return std::nullopt;
  }
  return std::string(trimmed);
}

}  // namespace

base::FilePath DefaultDataRoot(const std::optional<std::string>& root_dir,
                               const std::optional<std::string>& storage_path,
                               const base::FilePath& home) {
  if (std::optional<std::string> root = Trimmed(root_dir)) {
    return base::FilePath(*root);
  }
  if (std::optional<std::string> root = Trimmed(storage_path)) {
    return base::FilePath(*root);
  }
  if (home.empty()) {
    return base::FilePath();
  }
  return home.Append("MagicianNotes");
}

base::FilePath SocketPathIn(const base::FilePath& data_root) {
  if (data_root.empty()) {
    return base::FilePath();
  }
  return data_root.Append("run").Append("browser.sock");
}

}  // namespace magican::automation
