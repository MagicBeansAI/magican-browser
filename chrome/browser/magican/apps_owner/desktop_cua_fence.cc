// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/desktop_cua_fence.h"

#include <libproc.h>
#include <poll.h>
#include <signal.h>
#include <sys/proc_info.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <string_view>
#include <utility>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/posix/eintr_wrapper.h"
#include "base/posix/sysctl.h"
#include "base/strings/string_number_conversions.h"
#include "base/uuid.h"
#include "base/values.h"
#include "chrome/browser/magican/apps_owner/closed_object_json.h"
#include "chrome/browser/magican/apps_owner/cua_daemon_channel.h"

namespace magican::apps_owner {
namespace {

constexpr char kFenceFile[] = "cua-io-pending.json";
constexpr size_t kFenceLimit = 2048;

std::optional<std::string> BootId() {
  auto boot = base::StringSysctlByName("kern.bootsessionuuid");
  if (!boot) {
    return std::nullopt;
  }
  const auto id = base::Uuid::ParseCaseInsensitive(*boot);
  return id.is_valid() ? std::optional(id.AsLowercaseString())
                       : std::nullopt;
}

std::optional<proc_bsdinfo> ProcessInfo(pid_t pid) {
  proc_bsdinfo info = {};
  constexpr int kInfoSize = static_cast<int>(sizeof(info));
  if (proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &info, kInfoSize) != kInfoSize ||
      info.pbi_pid != static_cast<uint32_t>(pid) || info.pbi_start_tvsec == 0) {
    return std::nullopt;
  }
  return info;
}

}  // namespace

std::optional<CuaDaemonGeneration> IdentifyCuaDaemon(
    int connected_socket,
    const base::FilePath& path) {
  uid_t uid = 0;
  gid_t gid = 0;
  pid_t pid = 0;
  socklen_t length = sizeof(pid);
  if (!path.IsAbsolute() ||
      getpeereid(connected_socket, &uid, &gid) != 0 || uid != geteuid() ||
      getsockopt(connected_socket, SOL_LOCAL, LOCAL_PEERPID, &pid, &length) !=
          0 ||
      length != sizeof(pid) || pid <= 1) {
    return std::nullopt;
  }
  const auto info = ProcessInfo(pid);
  auto boot_id = BootId();
  if (!info || info->pbi_uid != uid || !boot_id) {
    return std::nullopt;
  }
  return CuaDaemonGeneration{path, pid, info->pbi_start_tvsec,
                             info->pbi_start_tvusec, std::move(*boot_id)};
}

base::expected<std::optional<CuaDaemonGeneration>, StoreError>
ReadCuaFence(const StateDirectory& coordination) {
  auto data = coordination.Read(kFenceFile, kFenceLimit);
  if (!data.has_value()) {
    return base::unexpected(data.error());
  }
  if (!*data || **data == "{}") {
    return std::nullopt;
  }
  const auto dict = base::JSONReader::ReadDict(**data, base::JSON_PARSE_RFC);
  constexpr auto kFields = std::to_array<std::string_view>(
      {"socket", "pid", "start_seconds", "start_microseconds", "boot_id"});
  std::array<std::string_view, kFields.size()> fields{};
  if (!dict || dict->size() != kFields.size() ||
      !ReadClosedObjectTokens(**data, kFields, fields)) {
    return base::unexpected(StoreError::kInvalid);
  }
  const auto* path = dict->FindString("socket");
  const auto pid = dict->FindInt("pid");
  const auto* seconds = dict->FindString("start_seconds");
  const auto* micros = dict->FindString("start_microseconds");
  const auto* boot = dict->FindString("boot_id");
  uint64_t start_seconds;
  uint64_t start_micros;
  const auto boot_id = boot ? base::Uuid::ParseCaseInsensitive(*boot)
                            : base::Uuid();
  if (!path || path->find('\0') != std::string::npos ||
      !base::FilePath(*path).IsAbsolute() || !pid || *pid <= 1 || !seconds ||
      !base::StringToUint64(*seconds, &start_seconds) || start_seconds == 0 ||
      !micros || !base::StringToUint64(*micros, &start_micros) ||
      start_micros >= 1000000 || !boot_id.is_valid()) {
    return base::unexpected(StoreError::kInvalid);
  }
  return std::optional<CuaDaemonGeneration>(CuaDaemonGeneration{
      base::FilePath(*path), *pid, start_seconds, start_micros, boot_id.AsLowercaseString()});
}

bool RecordCuaFence(const StateDirectory& coordination,
                    const CuaDaemonGeneration& generation) {
  base::DictValue record;
  record.Set("socket", generation.socket.value());
  record.Set("pid", generation.pid);
  record.Set("start_seconds", base::NumberToString(generation.start_seconds));
  record.Set("start_microseconds",
             base::NumberToString(generation.start_microseconds));
  record.Set("boot_id", generation.boot_id);
  const auto json = base::WriteJson(record);
  return json && coordination.Replace(kFenceFile, *json, kFenceLimit);
}

bool ClearCuaFence(const StateDirectory& coordination) {
  return coordination.Replace(kFenceFile, "{}", kFenceLimit).has_value();
}

bool CuaDaemonExited(const CuaDaemonGeneration& expected) {
  const auto boot = BootId();
  if (!boot) {
    return false;
  }
  if (*boot != expected.boot_id) {
    return true;
  }
  const auto current = ProcessInfo(expected.pid);
  if (current) {
    return current->pbi_start_tvsec != expected.start_seconds ||
           current->pbi_start_tvusec != expected.start_microseconds;
  }
  // An unreadable process is distinct from a process known to be absent.
  return kill(expected.pid, 0) != 0 && errno == ESRCH;
}

bool StopFencedCuaDaemon(const CuaDaemonGeneration& expected,
                         base::TimeTicks deadline,
                         int wake_fd) {
  if (CuaDaemonExited(expected)) {
    return true;
  }
  const auto command_deadline =
      std::min(deadline, base::TimeTicks::Now() + base::Seconds(2));
  const auto socket = ConnectCuaDaemon(expected.socket, command_deadline,
                                        wake_fd);
  if (socket.is_valid() &&
      IdentifyCuaDaemon(socket.get(), expected.socket) == expected) {
    base::DictValue request;
    request.Set("method", "shutdown");
    // The shutdown acknowledgement and socket removal can both precede the
    // SDK teardown. Only the process-generation check below clears the fence.
    ExchangeCuaRequest(socket.get(), request, 4096, command_deadline, wake_fd);
  }
  while (!CuaDaemonExited(expected)) {
    const auto remaining = deadline - base::TimeTicks::Now();
    if (!remaining.is_positive()) {
      return false;
    }
    pollfd wake{wake_fd, POLLIN, 0};
    if (HANDLE_EINTR(poll(
            &wake, 1,
            static_cast<int>(
                std::min(remaining, base::Milliseconds(50))
                    .InMillisecondsRoundedUp()))) != 0) {
      return false;
    }
  }
  return true;
}

}  // namespace magican::apps_owner
