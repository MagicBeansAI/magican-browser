// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/common/linux_peer_rules.h"

#include <algorithm>
#include <array>

namespace magican::linux_peer {

namespace {

// S_IWGRP | S_IWOTH, spelled out so this file needs no <sys/stat.h>.
constexpr uint32_t kGroupOrOtherWrite = 0020 | 0002;

constexpr std::array<std::string_view, 3> kLoaderOverrides = {
    "LD_PRELOAD", "LD_LIBRARY_PATH", "LD_AUDIT"};

}  // namespace

bool IsTrustedNode(const NodeInfo& node, bool is_last) {
  if (node.is_symlink || node.uid != 0 ||
      (node.permissions & kGroupOrOtherWrite) != 0) {
    return false;
  }
  return is_last ? node.is_regular_file : node.is_directory;
}

std::vector<std::string> PathPrefixes(std::string_view path) {
  if (path.size() < 2 || path.front() != '/' || path.back() == '/') {
    return {};
  }
  std::vector<std::string> prefixes = {"/"};
  size_t start = 1;
  while (start <= path.size()) {
    size_t end = path.find('/', start);
    if (end == std::string_view::npos) {
      end = path.size();
    }
    const std::string_view component = path.substr(start, end - start);
    if (component.empty() || component == "." || component == "..") {
      return {};
    }
    prefixes.emplace_back(path.substr(0, end));
    start = end + 1;
  }
  return prefixes;
}

bool EnvironHasLoaderOverride(std::string_view block) {
  while (!block.empty()) {
    const size_t end = std::min(block.find('\0'), block.size());
    const std::string_view entry = block.substr(0, end);
    const std::string_view name = entry.substr(0, entry.find('='));
    if (std::ranges::find(kLoaderOverrides, name) != kLoaderOverrides.end()) {
      return true;
    }
    block.remove_prefix(std::min(end + 1, block.size()));
  }
  return false;
}

bool PtraceScopeIsRestricted(std::string_view contents) {
  if (contents.ends_with('\n')) {
    contents.remove_suffix(1);
  }
  return contents == "1" || contents == "2" || contents == "3";
}

std::optional<std::string_view> MatchAdmitted(
    const FileId& executable,
    base::span<const AdmittedBinary> admitted,
    const std::vector<std::optional<FileId>>& trusted_ids) {
  const size_t count = std::min(trusted_ids.size(), admitted.size());
  for (size_t i = 0; i < count; ++i) {
    if (trusted_ids[i] && *trusted_ids[i] == executable) {
      return admitted[i].signing_identifier;
    }
  }
  return std::nullopt;
}

ProcessVerdict EvaluateProcess(const ProcessFacts& facts) {
  if (!facts.same_mount_namespace || !facts.same_user_namespace) {
    return ProcessVerdict::kNoNamespace;
  }
  if (!*facts.same_mount_namespace || !*facts.same_user_namespace) {
    return ProcessVerdict::kOtherNamespace;
  }
  if (!facts.environ_block || EnvironHasLoaderOverride(*facts.environ_block)) {
    return ProcessVerdict::kLoaderOverride;
  }
  return ProcessVerdict::kAdmitted;
}

}  // namespace magican::linux_peer
