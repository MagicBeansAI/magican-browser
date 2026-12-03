// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/screenshot_portal_linux.h"

#include <fcntl.h>
#include <stdint.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "base/posix/eintr_wrapper.h"
#include "base/rand_util.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/synchronization/lock.h"
#include "base/synchronization/waitable_event.h"
#include "base/thread_annotations.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/os/linux/private_bus_linux.h"
#include "dbus/message.h"
#include "dbus/object_path.h"
#include "net/base/filename_util.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "third_party/skia/include/core/SkRect.h"
#include "ui/gfx/codec/png_codec.h"
#include "url/gurl.h"

namespace magican::os {

namespace {

constexpr char kBusDaemonName[] = "org.freedesktop.DBus";
constexpr char kBusDaemonPath[] = "/org/freedesktop/DBus";
constexpr char kBusDaemonInterface[] = "org.freedesktop.DBus";
constexpr char kPeerInterface[] = "org.freedesktop.DBus.Peer";
constexpr char kPortalName[] = "org.freedesktop.portal.Desktop";
constexpr char kPortalPath[] = "/org/freedesktop/portal/desktop";
constexpr char kRequestPathPrefix[] =
    "/org/freedesktop/portal/desktop/request/";
constexpr char kScreenshotInterface[] = "org.freedesktop.portal.Screenshot";
constexpr char kRequestInterface[] = "org.freedesktop.portal.Request";
constexpr char kResponseSignal[] = "Response";
constexpr base::TimeDelta kCallTimeout = base::Seconds(10);
// The first non-interactive screenshot may wait on the portal's one-time
// "allow screenshots" question.
constexpr base::TimeDelta kResponseLimit = base::Seconds(30);
constexpr int64_t kMaxScreenshotBytes = 64 * 1024 * 1024;

constexpr OsFailure kUnavailable{OsError::kUnavailable,
                                 "The screenshot portal is unavailable"};
constexpr OsFailure kRefused{OsError::kPermissionDenied,
                             "The screenshot was refused"};
constexpr OsFailure kRegionOutside{OsError::kInvalidArgument,
                                   "The region is outside the captured screen"};

bool IsPathElementChar(char c) {
  return base::IsAsciiAlphaNumeric(c) || c == '_';
}

// The portal's unique bus name: signals are matched on their sender.
std::optional<std::string> CurrentPortalOwner(PrivateSessionBus& bus) {
  auto call =
      std::make_unique<dbus::MethodCall>(kBusDaemonInterface, "GetNameOwner");
  dbus::MessageWriter writer(call.get());
  writer.AppendString(kPortalName);
  BusCallOutcome outcome =
      bus.Call(kBusDaemonName, dbus::ObjectPath(kBusDaemonPath),
               std::move(call), kCallTimeout);
  if (!outcome.response) {
    return std::nullopt;
  }
  dbus::MessageReader reader(outcome.response.get());
  std::string owner;
  if (!reader.PopString(&owner) || !owner.starts_with(':')) {
    return std::nullopt;
  }
  return owner;
}

// The portal's owner, starting the portal first when it is D-Bus activated
// and not yet running: a screenshot is an explicit request.
std::optional<std::string> PortalOwner(PrivateSessionBus& bus) {
  if (std::optional<std::string> owner = CurrentPortalOwner(bus)) {
    return owner;
  }
  // Any method call to the well-known name activates it; Peer.Ping does
  // nothing else.
  bus.Call(kPortalName, dbus::ObjectPath(kPortalPath),
           std::make_unique<dbus::MethodCall>(kPeerInterface, "Ping"),
           kCallTimeout);
  return CurrentPortalOwner(bus);
}

// The Request's Response signal, written on the bus sequence and read by
// the waiting worker.
class PortalResponse : public base::RefCountedThreadSafe<PortalResponse> {
 public:
  PortalResponse() = default;
  PortalResponse(const PortalResponse&) = delete;
  PortalResponse& operator=(const PortalResponse&) = delete;

  void Publish(uint32_t code, std::string uri) {
    {
      base::AutoLock guard(lock_);
      if (code_) {
        return;
      }
      code_ = code;
      uri_ = std::move(uri);
    }
    done_.Signal();
  }

  // nullopt when no response arrived within `limit`.
  std::optional<std::pair<uint32_t, std::string>> Wait(base::TimeDelta limit) {
    if (!done_.TimedWait(limit)) {
      return std::nullopt;
    }
    base::AutoLock guard(lock_);
    return std::make_pair(*code_, uri_);
  }

 private:
  friend class base::RefCountedThreadSafe<PortalResponse>;
  ~PortalResponse() = default;

  base::Lock lock_;
  std::optional<uint32_t> code_ GUARDED_BY(lock_);
  std::string uri_ GUARDED_BY(lock_);
  base::WaitableEvent done_{base::WaitableEvent::ResetPolicy::MANUAL,
                            base::WaitableEvent::InitialState::NOT_SIGNALED};
};

// Request.Response(u response, a{sv} results). Runs on the bus sequence.
void OnResponse(scoped_refptr<PortalResponse> response, dbus::Signal* signal) {
  dbus::MessageReader reader(signal);
  uint32_t code = 2;
  std::string uri;
  dbus::MessageReader results(nullptr);
  if (reader.PopUint32(&code) && reader.PopArray(&results)) {
    while (results.HasMoreData()) {
      dbus::MessageReader entry(nullptr);
      std::string key;
      if (!results.PopDictEntry(&entry) || !entry.PopString(&key)) {
        break;
      }
      if (key == "uri") {
        entry.PopVariantOfString(&uri);
      }
    }
  } else {
    code = 2;
  }
  response->Publish(code, std::move(uri));
}

void AppendOption(dbus::MessageWriter& options,
                  const std::string& key,
                  const std::string* string_value,
                  const bool* bool_value) {
  dbus::MessageWriter entry(nullptr);
  options.OpenDictEntry(&entry);
  entry.AppendString(key);
  if (string_value) {
    entry.AppendVariantOfString(*string_value);
  } else {
    entry.AppendVariantOfBool(*bool_value);
  }
  options.CloseContainer(&entry);
}

// Reads the portal's file, then deletes it. Only a regular file owned by
// this user is read or deleted; a symlink is never followed.
std::optional<std::vector<uint8_t>> ReadAndDelete(const base::FilePath& path) {
  base::ScopedFD fd(HANDLE_EINTR(
      open(path.value().c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW)));
  struct stat info = {};
  if (!fd.is_valid() || fstat(fd.get(), &info) != 0 || !S_ISREG(info.st_mode) ||
      info.st_uid != geteuid()) {
    return std::nullopt;
  }
  // Ours: the portal wrote it for this request. Delete it whatever follows.
  unlink(path.value().c_str());
  if (info.st_size <= 0 || info.st_size > kMaxScreenshotBytes) {
    return std::nullopt;
  }
  std::vector<uint8_t> bytes(static_cast<size_t>(info.st_size));
  base::File file(std::move(fd));
  if (!file.ReadAndCheck(0, bytes)) {
    return std::nullopt;
  }
  return bytes;
}

OsResult<ScreenCapture> Encode(std::vector<uint8_t> png,
                               const std::optional<PixelRect>& region) {
  const SkBitmap bitmap = gfx::PNGCodec::Decode(png);
  if (bitmap.isNull() || bitmap.width() <= 0 || bitmap.height() <= 0) {
    return base::unexpected(kUnavailable);
  }
  ScreenCapture capture;
  if (!region) {
    // Already a PNG of the whole desktop: pass the portal's bytes through.
    capture.png = std::move(png);
    capture.width = bitmap.width();
    capture.height = bitmap.height();
    return capture;
  }
  const std::optional<PixelRect> crop =
      CropForRegion(0, 0, bitmap.width(), bitmap.height(), region);
  if (!crop) {
    return base::unexpected(kRegionOutside);
  }
  SkBitmap subset;
  if (!bitmap.extractSubset(
          &subset,
          SkIRect::MakeXYWH(crop->x, crop->y, crop->width, crop->height))) {
    return base::unexpected(kUnavailable);
  }
  std::optional<std::vector<uint8_t>> cropped =
      gfx::PNGCodec::EncodeBGRASkBitmap(subset,
                                        /*discard_transparency=*/true);
  if (!cropped || cropped->empty()) {
    return base::unexpected(kUnavailable);
  }
  capture.png = std::move(*cropped);
  capture.width = crop->width;
  capture.height = crop->height;
  return capture;
}

}  // namespace

std::string PortalRequestPath(std::string_view unique_name,
                              std::string_view handle_token) {
  if (unique_name.size() < 2 || unique_name.front() != ':' ||
      handle_token.empty() ||
      !std::ranges::all_of(handle_token, &IsPathElementChar)) {
    return std::string();
  }
  std::string sender(unique_name.substr(1));
  for (char& c : sender) {
    if (c == '.') {
      c = '_';
    } else if (!IsPathElementChar(c)) {
      return std::string();
    }
  }
  return base::StrCat({kRequestPathPrefix, sender, "/", handle_token});
}

OsResult<ScreenCapture> TakePortalScreenshot(
    const std::optional<PixelRect>& region) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  std::unique_ptr<PrivateSessionBus> bus = PrivateSessionBus::Connect();
  if (!bus) {
    return base::unexpected(kUnavailable);
  }
  const std::string handle_token =
      base::StrCat({"magican", base::NumberToString(base::RandUint64())});
  const std::string expected_path =
      PortalRequestPath(bus->ConnectionName(), handle_token);
  if (expected_path.empty()) {
    return base::unexpected(kUnavailable);
  }

  const std::optional<std::string> owner = PortalOwner(*bus);
  if (!owner) {
    return base::unexpected(kUnavailable);
  }

  // Subscribe before the call, so a fast response is not lost. Only the
  // portal's own Response on this request's path counts.
  auto response = base::MakeRefCounted<PortalResponse>();
  if (!bus->WatchSignal(*owner, dbus::ObjectPath(expected_path),
                        kRequestInterface, kResponseSignal,
                        base::BindRepeating(&OnResponse, response))) {
    return base::unexpected(kUnavailable);
  }

  auto call =
      std::make_unique<dbus::MethodCall>(kScreenshotInterface, "Screenshot");
  dbus::MessageWriter writer(call.get());
  writer.AppendString("");  // No parent window.
  dbus::MessageWriter options(nullptr);
  writer.OpenArray("{sv}", &options);
  const bool interactive = false;
  AppendOption(options, "handle_token", &handle_token, nullptr);
  AppendOption(options, "interactive", nullptr, &interactive);
  writer.CloseContainer(&options);
  BusCallOutcome outcome = bus->Call(kPortalName, dbus::ObjectPath(kPortalPath),
                                     std::move(call), kCallTimeout);
  if (!outcome.response) {
    return base::unexpected(kUnavailable);
  }
  dbus::MessageReader reader(outcome.response.get());
  dbus::ObjectPath handle;
  if (!reader.PopObjectPath(&handle) || !handle.IsValid()) {
    return base::unexpected(kUnavailable);
  }
  // A portal older than 0.9 ignores handle_token. Listen on the path it
  // returned instead; a response that already went by is then lost, and
  // the wait below times out.
  if (handle.value() != expected_path) {
    bus->StopWatchingSignal();
    if (!bus->WatchSignal(*owner, handle, kRequestInterface, kResponseSignal,
                          base::BindRepeating(&OnResponse, response))) {
      return base::unexpected(kUnavailable);
    }
  }

  const auto answer = response->Wait(kResponseLimit);
  bus->StopWatchingSignal();
  if (!answer) {
    return base::unexpected(kUnavailable);
  }
  const auto& [code, uri] = *answer;
  if (code == 1) {
    return base::unexpected(kRefused);
  }
  base::FilePath path;
  if (code != 0 || !net::FileURLToFilePath(GURL(uri), &path) ||
      !path.IsAbsolute()) {
    return base::unexpected(kUnavailable);
  }
  std::optional<std::vector<uint8_t>> png = ReadAndDelete(path);
  if (!png) {
    return base::unexpected(kUnavailable);
  }
  return Encode(std::move(*png), region);
}

}  // namespace magican::os
