// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_imessage_query.h"

#include <poll.h>
#include <sqlite3.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <string>
#include <utility>

#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/no_destructor.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/credential/credential_mac.h"

namespace magican::host {
namespace {

constexpr int kMaxSqlBytes = 32 * 1024;
constexpr size_t kMaxResultBytes = 2 * 1024 * 1024;
constexpr size_t kMaxRows = 1000;

RouteReply Error(std::string_view message) {
  base::DictValue error;
  error.Set("ok", false);
  error.Set("error", message);
  return {400, "Bad Request", base::WriteJson(error).value_or("{}")};
}

int Authorize(void*,
              int action,
              const char* first_arg,
              const char* second_arg,
              const char* database,
              const char*) {
  switch (action) {
    case SQLITE_SELECT:
    case SQLITE_RECURSIVE:
      return SQLITE_OK;
    case SQLITE_READ:
      return !database || std::string_view(database) == "main" ? SQLITE_OK
                                                               : SQLITE_DENY;
    case SQLITE_FUNCTION: {
      const auto name = base::ToLowerASCII(second_arg ? second_arg : "");
      return name == "load_extension" || name == "readfile" ||
                     name == "writefile"
                 ? SQLITE_DENY
                 : SQLITE_OK;
    }
    case SQLITE_PRAGMA: {
      const auto name = base::ToLowerASCII(first_arg ? first_arg : "");
      return name == "table_info" || name == "table_xinfo" ||
                     name == "index_info" || name == "index_list" ||
                     name == "foreign_key_list"
                 ? SQLITE_OK
                 : SQLITE_DENY;
    }
    default:
      return SQLITE_DENY;
  }
}

struct QueryBudget {
  base::TimeTicks deadline;
  int wake_fd;

  bool Expired() const {
    pollfd wake = {wake_fd, POLLIN, 0};
    return base::TimeTicks::Now() >= deadline ||
           (wake_fd >= 0 && HANDLE_EINTR(poll(&wake, 1, 0)) != 0);
  }

  bool WaitForLock() const {
    const auto remaining = deadline - base::TimeTicks::Now();
    if (!remaining.is_positive()) {
      return false;
    }
    pollfd wake = {wake_fd, POLLIN, 0};
    const int milliseconds = static_cast<int>(
        std::min(remaining, base::Milliseconds(50)).InMillisecondsRoundedUp());
    return poll(&wake, 1, milliseconds) == 0 && !Expired();
  }
};

std::string EncodeColumn(sqlite3_stmt* statement, int i) {
  switch (sqlite3_column_type(statement, i)) {
    case SQLITE_INTEGER:
      // Messages timestamps are often outside the exact JSON double range.
      return base::NumberToString(sqlite3_column_int64(statement, i));
    case SQLITE_FLOAT: {
      const auto value = sqlite3_column_double(statement, i);
      return std::isfinite(value) ? base::NumberToString(value) : "null";
    }
    case SQLITE_TEXT: {
      const auto* text = sqlite3_column_text(statement, i);
      if (!text) {
        return "null";
      }
      const std::string_view bytes(reinterpret_cast<const char*>(text),
                                   sqlite3_column_bytes(statement, i));
      return base::WriteJson(base::UTF16ToUTF8(base::UTF8ToUTF16(bytes)))
          .value_or("null");
    }
    case SQLITE_BLOB: {
      const auto* data =
          static_cast<const char*>(sqlite3_column_blob(statement, i));
      const auto length =
          static_cast<size_t>(sqlite3_column_bytes(statement, i));
      const auto bytes =
          data ? std::string_view(data, length) : std::string_view();
      return base::WriteJson(base::StrCat({"0x", base::HexEncodeLower(bytes)}))
          .value_or("null");
    }
    default:
      return "null";
  }
}

base::unexpected<os::OsFailure> QueryError(std::string_view message) {
  return base::unexpected(os::OsFailure{os::OsError::kFailed, message});
}

os::OsResult<std::string> ReadRows(sqlite3* db,
                                   const std::string& sql,
                                   QueryBudget& budget) {
  sqlite3_stmt* raw = nullptr;
  const char* tail = nullptr;
  const auto prepared = sqlite3_prepare_v3(db, sql.c_str(), -1,
                                           SQLITE_PREPARE_NO_VTAB, &raw, &tail);
  std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(
      raw, &sqlite3_finalize);
  if (prepared != SQLITE_OK || !statement ||
      !base::TrimWhitespaceASCII(tail ? tail : "", base::TRIM_ALL).empty() ||
      sqlite3_bind_parameter_count(raw) || !sqlite3_stmt_readonly(raw)) {
    return QueryError("Messages query must be a single read-only statement");
  }
  const int columns = sqlite3_column_count(raw);
  if (columns <= 0) {
    return QueryError("Messages queries must return read-only rows");
  }
  base::ListValue names;
  for (int i = 0; i < columns; ++i) {
    const char* name = sqlite3_column_name(raw, i);
    names.Append(name ? name : "");
  }
  auto encoded_names = base::WriteJson(names);
  if (!encoded_names) {
    return QueryError("Cannot encode Messages column names");
  }
  std::string response =
      base::StrCat({R"({"columns":)", *encoded_names, R"(,"rows":[)"});
  size_t rows = 0;
  int step;
  while ((step = sqlite3_step(raw)) == SQLITE_ROW) {
    if (rows == kMaxRows || budget.Expired()) {
      return QueryError("Messages query exceeded its row or time limit");
    }
    response.append(rows++ == 0 ? "[" : ",[");
    for (int i = 0; i < columns; ++i) {
      std::string value = EncodeColumn(raw, i);
      if (response.size() + value.size() + 5 > kMaxResultBytes) {
        return QueryError("Messages result exceeds 2 MiB");
      }
      if (i != 0) {
        response.push_back(',');
      }
      response.append(value);
    }
    response.push_back(']');
  }
  if (step != SQLITE_DONE || budget.Expired()) {
    return QueryError("Messages query stopped or exceeded its deadline");
  }
  response.append("]}");
  return response;
}

class MacMessagesData final : public os::LocalData {
 public:
  os::OsAvailability Availability() const override {
    return os::OsAvailability::kSupported;
  }

  os::OsResult<os::PermissionGrant> MessagesAccess() const override {
    const std::string access = credential::ReadMacFullDiskAccess();
    if (access == "granted") {
      return os::PermissionGrant::kGranted;
    }
    if (access == "missing") {
      return os::PermissionGrant::kMissing;
    }
    return os::PermissionGrant::kUnknown;
  }

  os::OsResult<std::string> QueryMessages(std::string_view sql,
                                          base::TimeDelta timeout,
                                          int wake_fd) const override;
};

os::OsResult<std::string> MacMessagesData::QueryMessages(
    std::string_view sql,
    base::TimeDelta timeout,
    int wake_fd) const {
  static std::atomic<int> active{0};
  const int count = active.fetch_add(1, std::memory_order_relaxed);
  base::ScopedClosureRunner release(
      base::BindOnce([] { active.fetch_sub(1, std::memory_order_relaxed); }));
  if (count >= 2) {
    return QueryError("Messages query capacity exhausted");
  }

  const auto home = base::GetHomeDir();
  if (!home.IsAbsolute()) {
    return QueryError("Host home directory unavailable");
  }
  QueryBudget budget{base::TimeTicks::Now() + timeout, wake_fd};
  if (budget.Expired()) {
    return QueryError("Messages query stopped or exceeded its deadline");
  }
  // Only this explicitly admitted query reaches the fixed data file.
  const auto path = home.AppendASCII("Library/Messages/chat.db");
  sqlite3* raw = nullptr;
  const int opened = sqlite3_open_v2(
      path.value().c_str(), &raw,
      SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX | SQLITE_OPEN_NOFOLLOW,
      nullptr);
  std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(raw, &sqlite3_close);
  if (opened != SQLITE_OK) {
    return QueryError(
        "Cannot read the host Messages database; grant Full Disk "
        "Access to Magican and ensure Messages is configured");
  }
  if (sqlite3_db_config(raw, SQLITE_DBCONFIG_TRUSTED_SCHEMA, 0, nullptr) !=
          SQLITE_OK ||
      sqlite3_db_config(raw, SQLITE_DBCONFIG_DEFENSIVE, 1, nullptr) !=
          SQLITE_OK ||
      sqlite3_busy_handler(
          raw,
          [](void* opaque, int) {
            return static_cast<QueryBudget*>(opaque)->WaitForLock() ? 1 : 0;
          },
          &budget) != SQLITE_OK) {
    return QueryError("Cannot configure the read-only Messages connection");
  }
  sqlite3_progress_handler(
      raw, 1000,
      [](void* opaque) {
        return static_cast<QueryBudget*>(opaque)->Expired() ? 1 : 0;
      },
      &budget);
  if (sqlite3_exec(raw, "PRAGMA query_only=ON; PRAGMA temp_store=MEMORY;",
                   nullptr, nullptr, nullptr) != SQLITE_OK ||
      sqlite3_set_authorizer(raw, &Authorize, nullptr) != SQLITE_OK) {
    return QueryError("Cannot enable read-only Messages queries");
  }
  sqlite3_limit(raw, SQLITE_LIMIT_LENGTH, 256 * 1024);
  sqlite3_limit(raw, SQLITE_LIMIT_SQL_LENGTH, kMaxSqlBytes);
  sqlite3_limit(raw, SQLITE_LIMIT_COLUMN, 128);
  sqlite3_limit(raw, SQLITE_LIMIT_ATTACHED, 0);
  sqlite3_limit(raw, SQLITE_LIMIT_WORKER_THREADS, 0);
  sqlite3_limit(raw, SQLITE_LIMIT_COMPOUND_SELECT, 32);
  return ReadRows(raw, std::string(sql), budget);
}

}  // namespace

const os::LocalData& BrowserMessagesData() {
  static const base::NoDestructor<MacMessagesData> messages;
  return *messages;
}

RouteReply RunMessagesQuery(std::string_view body, int wake_fd) {
  const auto request = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  const auto* sql = request ? request->FindString("sql") : nullptr;
  if (!sql || sql->size() > kMaxSqlBytes ||
      sql->find('\0') != std::string::npos ||
      base::TrimWhitespaceASCII(*sql, base::TRIM_ALL).empty()) {
    return Error("Messages SQL must contain 1..32768 bytes");
  }
  const auto seconds = request->FindInt("timeout_secs");
  if (request->size() != (seconds ? 2u : 1u) || (seconds && *seconds < 0)) {
    return Error("Invalid Messages query options");
  }

  const auto timeout = base::Seconds(std::clamp(seconds.value_or(10), 1, 30));
  auto result = BrowserMessagesData().QueryMessages(*sql, timeout, wake_fd);
  return result ? RouteReply{.body = std::move(*result)}
                : Error(result.error().detail);
}

}  // namespace magican::host
