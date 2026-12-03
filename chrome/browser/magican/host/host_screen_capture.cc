// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_screen_capture.h"

#include <poll.h>

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/base64.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/synchronization/lock.h"
#include "base/synchronization/waitable_event.h"
#include "base/thread_annotations.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/host/host_route_process.h"
#include "chrome/browser/magican/os/capture.h"

namespace magican::host {
namespace {

constexpr size_t kMaxCaptureBytes = 32 * 1024 * 1024;
// Under the gateway's 130-second response deadline, above every in-process
// capture budget (os/linux/capture_linux.cc).
constexpr auto kInProcessLimit = base::Seconds(60);
constexpr auto kWakePoll = base::Milliseconds(100);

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

// The in-process reply, published on the adapter's thread and read by the
// gateway worker. The worker may stop waiting; the capture still finishes.
class CaptureSlot : public base::RefCountedThreadSafe<CaptureSlot> {
 public:
  CaptureSlot() = default;
  CaptureSlot(const CaptureSlot&) = delete;
  CaptureSlot& operator=(const CaptureSlot&) = delete;

  void Publish(os::OsResult<os::ScreenCapture> result) {
    {
      base::AutoLock guard(lock_);
      result_ = std::move(result);
    }
    done_.Signal();
  }

  bool TimedWait(base::TimeDelta limit) { return done_.TimedWait(limit); }

  os::OsResult<os::ScreenCapture> Take() {
    base::AutoLock guard(lock_);
    return std::move(*result_);
  }

 private:
  friend class base::RefCountedThreadSafe<CaptureSlot>;
  ~CaptureSlot() = default;

  base::Lock lock_;
  std::optional<os::OsResult<os::ScreenCapture>> result_ GUARDED_BY(lock_);
  base::WaitableEvent done_{base::WaitableEvent::ResetPolicy::MANUAL,
                            base::WaitableEvent::InitialState::NOT_SIGNALED};
};

bool WakeClosed(int wake_fd) {
  if (wake_fd < 0) {
    return false;
  }
  pollfd wake = {wake_fd, POLLIN, 0};
  return HANDLE_EINTR(poll(&wake, 1, 0)) != 0;
}

RouteReply CaptureInProcess(const os::Capture& capture,
                            std::optional<int> display,
                            std::string_view region,
                            int wake_fd) {
  auto slot = base::MakeRefCounted<CaptureSlot>();
  capture.CaptureScreen(display, region,
                        base::BindOnce(&CaptureSlot::Publish, slot));
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const auto deadline = base::TimeTicks::Now() + kInProcessLimit;
  while (!slot->TimedWait(
      std::min(kWakePoll, deadline - base::TimeTicks::Now()))) {
    if (base::TimeTicks::Now() >= deadline || WakeClosed(wake_fd)) {
      return Fail("Screen capture unavailable");
    }
  }
  os::OsResult<os::ScreenCapture> result = slot->Take();
  if (!result.has_value()) {
    const os::OsFailure& failure = result.error();
    const std::string_view message =
        failure.detail.empty() ? "Screen capture unavailable" : failure.detail;
    if (failure.code == os::OsError::kUnsupported) {
      base::DictValue error;
      error.Set("ok", false);
      error.Set("error", message);
      return {501, "Not Implemented", base::WriteJson(error).value_or("{}")};
    }
    return Fail(message);
  }
  if (result->png.empty() || result->png.size() > kMaxCaptureBytes) {
    return Fail("Screen capture was empty or oversized");
  }
  base::DictValue reply;
  reply.Set("image_b64", base::Base64Encode(result->png));
  reply.Set("content_type", "image/png");
  reply.Set("width", result->width);
  reply.Set("height", result->height);
  return Json(reply);
}

}  // namespace

RouteReply ScreenCaptureRoute(const os::Capture& capture,
                              std::string_view body,
                              int wake_fd) {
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
  const auto command = capture.ScreenCommand(output, display, region);
  if (!command) {
    if (command.error().code == os::OsError::kUnsupported) {
      return CaptureInProcess(capture, display, region, wake_fd);
    }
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

}  // namespace magican::host
