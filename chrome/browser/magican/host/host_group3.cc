// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_group3.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/base64.h"
#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/files/scoped_temp_dir.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/no_destructor.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversion_utils.h"
#include "base/strings/utf_string_conversions.h"
#include "base/synchronization/lock.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/host/host_imessage_query.h"
#include "chrome/browser/magican/host/host_route_process.h"
#include "chrome/browser/magican/os/capture.h"

namespace magican::host {
namespace {

constexpr size_t kMaxCaptureBytes = 32 * 1024 * 1024;
constexpr size_t kMaxReceiptsBytes = 4 * 1024 * 1024;
constexpr char kRemindersJxa[] = R"(
function run(argv) {
  const due = new Date(argv[2]);
  if (!Number.isFinite(due.getTime())) throw new Error("invalid reminder date");
  const app = Application("Reminders");
  const lists = app.lists();
  if (!lists.length) throw new Error("Reminders has no writable list");
  let list;
  try { list = app.defaultList(); } catch (_) { list = lists[0]; }
  if (!list) list = lists[0];
  const reminder = app.Reminder({
    name: argv[0], body: argv[1], dueDate: due, remindMeDate: due
  });
  list.reminders.push(reminder);
  app.activate();
  return reminder.id();
}
)";

RouteReply Fail(std::string_view message) {
  base::DictValue error;
  error.Set("ok", false);
  error.Set("error", message);
  return {500, "Internal Server Error", base::WriteJson(error).value_or("{}")};
}

RouteReply Json(const base::DictValue& dict) {
  auto json = base::WriteJson(dict);
  return json ? RouteReply{.body = std::move(*json)}
              : Fail("Could not encode host reply");
}

bool FitsField(const std::string* value, size_t limit, bool required) {
  if (!value || value->find('\0') != std::string::npos ||
      (required && base::TrimWhitespaceASCII(*value, base::TRIM_ALL).empty())) {
    return false;
  }
  const auto count = base::CountUnicodeCharacters(*value, limit + 1);
  return count && *count <= limit;
}

std::string CleanText(const std::string& bytes) {
  // Match the legacy lossy conversion for subprocess output.
  return base::IsStringUTF8(bytes)
             ? bytes
             : base::UTF16ToUTF8(base::UTF8ToUTF16(bytes));
}

RouteReply AppleScript(std::string_view body, int wake_fd) {
  const auto request = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  const auto* source = request ? request->FindString("source") : nullptr;
  if (!source || source->find('\0') != std::string::npos ||
      base::TrimWhitespaceASCII(*source, base::TRIM_ALL).empty()) {
    return Fail("Invalid AppleScript source");
  }
  const auto* language = request->FindString("language");
  const auto seconds = request->FindInt("timeout_secs");
  if ((request->Find("language") && !language &&
       !request->Find("language")->is_none()) ||
      (request->Find("timeout_secs") &&
       !request->Find("timeout_secs")->is_none() &&
       (!seconds || *seconds < 0))) {
    return Fail("Invalid AppleScript options");
  }
  base::ScopedTempDir temporary;
  if (!temporary.CreateUniqueTempDir()) {
    return Fail("Could not prepare AppleScript source");
  }
  const auto file = temporary.GetPath().AppendASCII("source");
  if (!base::WriteFile(file, *source)) {
    return Fail("Could not prepare AppleScript source");
  }
  base::CommandLine command(base::FilePath("/usr/bin/osascript"));
  if (language) {
    const auto name = base::TrimWhitespaceASCII(*language, base::TRIM_ALL);
    if (base::EqualsCaseInsensitiveASCII(name, "javascript") ||
        base::EqualsCaseInsensitiveASCII(name, "jxa")) {
      command.AppendArg("-l");
      command.AppendArg("JavaScript");
    }
  }
  command.AppendArgPath(file);
  auto result = RunHostCommand(
      command, base::Seconds(std::clamp(seconds.value_or(30), 1, 120)),
      wake_fd);
  if (!result) {
    return Fail(result.error());
  }
  base::DictValue reply;
  reply.Set("stdout", CleanText(result->stdout_text));
  reply.Set("stderr", CleanText(result->stderr_text));
  reply.Set("exit_code", result->exit_code);
  return Json(reply);
}

bool ValidRegion(std::string_view region) {
  const auto numbers = base::SplitStringPiece(
      region, ",", base::TRIM_WHITESPACE, base::SPLIT_WANT_ALL);
  if (numbers.size() != 4) {
    return false;
  }
  for (size_t i = 0; i < numbers.size(); ++i) {
    int number = 0;
    if (!base::StringToInt(numbers[i], &number) || (i >= 2 && number <= 0)) {
      return false;
    }
  }
  return true;
}

class MacScreenCapture final : public os::Capture {
 public:
  os::OsAvailability Availability() const override {
    return os::OsAvailability::kSupported;
  }

  os::OsResult<os::Command> ScreenCommand(
      const base::FilePath& output,
      std::optional<int> display,
      std::string_view region) const override {
    base::CommandLine command(base::FilePath("/usr/sbin/screencapture"));
    command.AppendArg("-x");
    if (display) {
      command.AppendArg("-D");
      command.AppendArg(base::NumberToString(*display));
    }
    if (!region.empty()) {
      command.AppendArg("-R");
      command.AppendArg(std::string(region));
    }
    command.AppendArgPath(output);
    return os::Command{std::move(command), base::Seconds(15)};
  }
};

RouteReply CaptureScreen(std::string_view body, int wake_fd) {
  auto request = body.empty()
                     ? std::optional<base::DictValue>(std::in_place)
                     : base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  if (!request) {
    return Fail("Invalid screen capture payload");
  }
  const auto display = request->FindInt("display");
  const auto* region_value = request->FindString("region");
  const auto* display_value = request->Find("display");
  const auto* window_value = request->Find("window");
  if ((display_value && !display_value->is_none() &&
       (!display || *display < 0)) ||
      (request->Find("region") && !request->Find("region")->is_none() &&
       !region_value) ||
      (window_value && !window_value->is_bool())) {
    return Fail("Invalid screen capture options");
  }
  const std::string_view region =
      region_value ? base::TrimWhitespaceASCII(*region_value, base::TRIM_ALL)
                   : std::string_view();
  if (!region.empty() && !ValidRegion(region)) {
    return Fail("Invalid screen capture region");
  }
  base::ScopedTempDir temporary;
  if (!temporary.CreateUniqueTempDir()) {
    return Fail("Could not prepare screen capture");
  }
  const auto output = temporary.GetPath().AppendASCII("screen.png");
  const auto command =
      MacScreenCapture().ScreenCommand(output, display, region);
  if (!command) {
    return Fail("Screen capture unavailable");
  }
  const auto result = RunHostCommand(command->argv, command->timeout, wake_fd);
  if (!result || result->exit_code != 0) {
    return Fail("Screen capture unavailable");
  }
  std::string pixels;
  if (!base::ReadFileToStringWithMaxSize(output, &pixels, kMaxCaptureBytes) ||
      pixels.empty()) {
    return Fail("Screen capture was empty or oversized");
  }
  base::DictValue reply;
  reply.Set("image_b64", base::Base64Encode(pixels));
  reply.Set("content_type", "image/png");
  reply.Set("width", base::Value());
  reply.Set("height", base::Value());
  return Json(reply);
}

RouteReply ReminderResult(std::string_view id, bool replayed) {
  base::DictValue reply;
  reply.Set("reminder_id", id);
  reply.Set("provider", "apple_reminders_macos");
  reply.Set("app_opened", true);
  reply.Set("replayed", replayed);
  return Json(reply);
}

RouteReply CreateReminder(std::string_view body, int wake_fd) {
  const auto request = base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  if (!request) {
    return Fail("Invalid Apple Reminders payload");
  }
  const auto* key = request->FindString("idempotency_key");
  const auto* title = request->FindString("title");
  const auto* notes = request->FindString("notes");
  const auto* date = request->FindString("at");
  const auto* zone = request->Find("timezone");
  if (!FitsField(key, 512, true) || !FitsField(title, 200, true) ||
      !FitsField(notes, 4000, false) || !FitsField(date, 80, true) ||
      (zone && !zone->is_none() &&
       !FitsField(request->FindString("timezone"), 80, false))) {
    return Fail("Invalid Apple Reminders fields");
  }

  const auto home = base::GetHomeDir();
  if (!home.IsAbsolute()) {
    return Fail("Reminder receipt directory unavailable");
  }
  // Reuse the Desktop receipt store across the operator's owner restart.
  const auto receipts_path = home.AppendASCII(
      "Library/Application Support/ai.magicbeans.magican.desktop/"
      "apple-reminder-receipts.json");
  static base::NoDestructor<base::Lock> receipt_lock;
  base::AutoLock lock(*receipt_lock);
  if (!base::CreateDirectory(receipts_path.DirName())) {
    return Fail("Reminder receipt directory unavailable");
  }
  base::DictValue receipts;
  if (base::PathExists(receipts_path)) {
    std::string contents;
    if (!base::ReadFileToStringWithMaxSize(receipts_path, &contents,
                                           kMaxReceiptsBytes)) {
      return Fail("Could not read reminder receipts");
    }
    auto existing = base::JSONReader::ReadDict(contents, base::JSON_PARSE_RFC);
    if (!existing) {
      return Fail("Could not decode reminder receipts");
    }
    receipts = std::move(*existing);
  }
  const auto trimmed_key = base::TrimWhitespaceASCII(*key, base::TRIM_ALL);
  if (const auto* id = receipts.FindString(trimmed_key)) {
    base::CommandLine open(base::FilePath("/usr/bin/open"));
    open.AppendArg("-a");
    open.AppendArg("Reminders");
    const auto opened = RunHostCommand(open, base::Seconds(10), wake_fd);
    return opened && opened->exit_code == 0 ? ReminderResult(*id, true)
                                            : Fail("Could not open Reminders");
  }

  const auto command =
      MakeReminderCommand(base::TrimWhitespaceASCII(*title, base::TRIM_ALL),
                          base::TrimWhitespaceASCII(*notes, base::TRIM_ALL),
                          base::TrimWhitespaceASCII(*date, base::TRIM_ALL));
  const auto result = RunHostCommand(command, base::Seconds(20), wake_fd);
  if (!result || result->exit_code != 0 ||
      !base::IsStringUTF8(result->stdout_text)) {
    return Fail("Reminders automation unavailable");
  }
  const auto id =
      base::TrimWhitespaceASCII(result->stdout_text, base::TRIM_ALL);
  if (id.empty()) {
    return Fail("Reminders returned no identifier");
  }
  receipts.Set(trimmed_key, id);
  const auto encoded = base::WriteJson(receipts);
  if (!encoded || encoded->size() > kMaxReceiptsBytes ||
      !base::ImportantFileWriter::WriteFileAtomically(receipts_path,
                                                      *encoded)) {
    return Fail("Could not save reminder receipt");
  }
  return ReminderResult(id, false);
}

}  // namespace

base::CommandLine MakeReminderCommand(std::string_view title,
                                      std::string_view notes,
                                      std::string_view date) {
  // Append arguments in order so each osascript option keeps its operand and
  // all caller data stays beyond the end of options.
  base::CommandLine command(base::FilePath("/usr/bin/osascript"));
  command.AppendArg("-l");
  command.AppendArg("JavaScript");
  command.AppendArg("-e");
  command.AppendArg(kRemindersJxa);
  command.AppendArg("--");
  command.AppendArg(title);
  command.AppendArg(notes);
  command.AppendArg(date);
  return command;
}

RouteReply MessagesStatusReply(std::string_view full_disk_access) {
  if (full_disk_access == "granted") {
    return RouteReply{.body = R"({"readable":true})"};
  }
  if (full_disk_access == "missing") {
    return RouteReply{.body = R"({"readable":false})"};
  }
  return RouteReply{.body = R"({"readable":null})"};
}

std::optional<RouteReply> ReplyForHostGroup3(std::string_view method,
                                             std::string_view path,
                                             std::string_view body,
                                             int wake_fd) {
  if (method == "GET" && path == "/host/imessage/status") {
    // Full Disk Access belongs to the process that will perform the query.
    const auto grant = BrowserMessagesData().MessagesAccess();
    if (grant == os::PermissionGrant::kGranted) {
      return MessagesStatusReply("granted");
    }
    if (grant == os::PermissionGrant::kMissing) {
      return MessagesStatusReply("missing");
    }
    return MessagesStatusReply("unknown");
  }
  if (method != "POST") {
    return std::nullopt;
  }
  if (path == "/host/reminders/create") {
    return CreateReminder(body, wake_fd);
  }
  if (path == "/host/screen/capture") {
    return CaptureScreen(body, wake_fd);
  }
  if (path == "/host/applescript") {
    return AppleScript(body, wake_fd);
  }
  if (path == "/host/imessage/query") {
    return RunMessagesQuery(body, wake_fd);
  }
  return std::nullopt;
}

}  // namespace magican::host
