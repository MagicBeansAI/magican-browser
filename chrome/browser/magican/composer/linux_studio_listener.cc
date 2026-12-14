// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/composer/linux_studio_listener.h"

#include <sys/stat.h>
#include <unistd.h>

#include <string_view>
#include <utility>

#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/process/process.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "chrome/browser/magican/common/linux_peer_verifier.h"

namespace magican::composer {
namespace {

constexpr size_t kMaxTableBytes = 4 * 1024 * 1024;
constexpr size_t kMaxSockets = 16;
constexpr size_t kMaxProcesses = 8192;
constexpr size_t kMaxDescriptors = 4096;

bool OwnsSockets(const base::FilePath& process,
                 const std::set<std::string>& sockets) {
  base::FileEnumerator entries(process.AppendASCII("fd"), false,
                               base::FileEnumerator::FILES |
                                   base::FileEnumerator::DIRECTORIES |
                                   base::FileEnumerator::SHOW_SYM_LINKS);
  auto missing = sockets;
  size_t count = 0;
  for (auto entry = entries.Next(); !entry.empty(); entry = entries.Next()) {
    if (++count > kMaxDescriptors) {
      return false;
    }
    base::FilePath link;
    if (!base::ReadSymbolicLink(entry, &link)) {
      continue;
    }
    std::string_view value = link.value();
    if (value.starts_with("socket:[") && value.ends_with(']')) {
      missing.erase(std::string(value.substr(8, value.size() - 9)));
      if (missing.empty()) {
        return true;
      }
    }
  }
  return false;
}

bool RunsAdmittedEngine(const base::FilePath& process,
                        const linux_peer::FileId& expected) {
  struct stat owner = {};
  struct stat executable = {};
  return stat(process.value().c_str(), &owner) == 0 &&
         owner.st_uid == geteuid() &&
         stat(process.AppendASCII("exe").value().c_str(), &executable) == 0 &&
         linux_peer::FileId{static_cast<uint64_t>(executable.st_dev),
                            static_cast<uint64_t>(executable.st_ino)} ==
             expected;
}

}  // namespace

std::optional<std::set<std::string>> ReadLinuxListenerSockets(uint16_t port) {
  std::set<std::string> sockets;
  for (const char* path : {"/proc/self/net/tcp", "/proc/self/net/tcp6"}) {
    std::string contents;
    if (!base::ReadFileToStringWithMaxSize(base::FilePath(path), &contents,
                                           kMaxTableBytes) ||
        !contents.ends_with('\n')) {
      return std::nullopt;
    }
    const auto lines = base::SplitStringPiece(
        contents, "\n", base::KEEP_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
    for (size_t index = 1; index < lines.size(); ++index) {
      const auto fields =
          base::SplitStringPiece(lines[index], " \t", base::TRIM_WHITESPACE,
                                 base::SPLIT_WANT_NONEMPTY);
      if (fields.size() < 10) {
        return std::nullopt;
      }
      if (fields[3] != "0A") {
        continue;
      }
      const size_t colon = fields[1].rfind(':');
      uint32_t listener_port = 0;
      if (colon == std::string_view::npos ||
          !base::HexStringToUInt(fields[1].substr(colon + 1), &listener_port)) {
        return std::nullopt;
      }
      if (listener_port != port) {
        continue;
      }
      uint64_t inode = 0;
      if (!base::StringToUint64(fields[9], &inode) || inode == 0 ||
          !sockets.emplace(fields[9]).second || sockets.size() > kMaxSockets) {
        return std::nullopt;
      }
    }
  }
  return sockets.empty() ? std::nullopt
                         : std::make_optional(std::move(sockets));
}

std::optional<LinuxEngineListener> ReadLinuxEngineListener(uint16_t port) {
  std::string ptrace_scope;
  if (!base::ReadFileToStringWithMaxSize(
          base::FilePath("/proc/sys/kernel/yama/ptrace_scope"), &ptrace_scope,
          16) ||
      !linux_peer::PtraceScopeIsRestricted(ptrace_scope)) {
    return std::nullopt;
  }
  const auto sockets = ReadLinuxListenerSockets(port);
  const auto expected =
      linux_peer::TrustedBinaryId(linux_peer::kMagicianBinary.path);
  if (!sockets || !expected) {
    return std::nullopt;
  }
  base::FileEnumerator processes(base::FilePath("/proc"), false,
                                 base::FileEnumerator::DIRECTORIES);
  std::optional<LinuxEngineListener> owner;
  size_t count = 0;
  for (auto path = processes.Next(); !path.empty(); path = processes.Next()) {
    if (++count > kMaxProcesses) {
      return std::nullopt;
    }
    int pid = 0;
    if (!base::StringToInt(path.BaseName().value(), &pid) || pid <= 1 ||
        !RunsAdmittedEngine(path, *expected)) {
      continue;
    }
    auto process = base::Process::Open(pid);
    if (!process.IsValid()) {
      continue;
    }
    const auto start = process.CreationTime();
    if (start.is_null() || !OwnsSockets(path, *sockets) ||
        linux_peer::EvaluateProcess(linux_peer::ReadProcessFacts(
            path.value())) != linux_peer::ProcessVerdict::kAdmitted ||
        !RunsAdmittedEngine(path, *expected) ||
        process.CreationTime() != start) {
      continue;
    }
    if (owner) {
      return std::nullopt;
    }
    owner = LinuxEngineListener{pid, start, *sockets};
  }
  return ReadLinuxListenerSockets(port) == sockets ? std::move(owner)
                                                   : std::nullopt;
}

}  // namespace magican::composer
