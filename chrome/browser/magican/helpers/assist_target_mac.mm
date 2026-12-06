// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/assist_target_mac.h"

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/apple/bridging.h"
#include "base/apple/foundation_util.h"
#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/posix/eintr_wrapper.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/strings/sys_string_conversions.h"
#include "base/time/time.h"

namespace magican::helpers {
namespace {

constexpr base::TimeDelta kFinderTimeout = base::Milliseconds(600);
constexpr size_t kMaxFinderRead = 50 * 2048;
constexpr char kFinderScript[] =
    "tell application \"Finder\"\n"
    "set sel to selection as alias list\n"
    "set out to \"\"\n"
    "repeat with f in sel\n"
    "set out to out & (POSIX path of f) & linefeed\n"
    "end repeat\n"
    "return out\n"
    "end tell";

// ANSI V. Command-V is the paste the focused app already binds.
constexpr CGKeyCode kPasteKey = 9;

std::string StringAttribute(AXUIElementRef element, CFStringRef name) {
  if (!element) {
    return std::string();
  }
  CFTypeRef value = nullptr;
  const AXError error = AXUIElementCopyAttributeValue(element, name, &value);
  if (error != kAXErrorSuccess || !value) {
    return std::string();
  }
  std::string text;
  if (CFStringRef string = base::apple::CFCast<CFStringRef>(value)) {
    text = base::SysCFStringRefToUTF8(string);
  }
  CFRelease(value);
  return text;
}

AXUIElementRef CopyAttribute(AXUIElementRef element, CFStringRef name) {
  if (!element) {
    return nullptr;
  }
  CFTypeRef value = nullptr;
  const AXError error = AXUIElementCopyAttributeValue(element, name, &value);
  if (error != kAXErrorSuccess || !value) {
    return nullptr;
  }
  if (CFGetTypeID(value) != AXUIElementGetTypeID()) {
    CFRelease(value);
    return nullptr;
  }
  return static_cast<AXUIElementRef>(value);
}

struct FrontElements {
  AXUIElementRef app = nullptr;
  pid_t pid = 0;
};

FrontElements FocusedApp() {
  FrontElements focused;
  if (!AXIsProcessTrusted()) {
    return focused;
  }
  AXUIElementRef system = AXUIElementCreateSystemWide();
  focused.app = CopyAttribute(system, kAXFocusedApplicationAttribute);
  CFRelease(system);
  if (focused.app) {
    AXUIElementGetPid(focused.app, &focused.pid);
  }
  return focused;
}

}  // namespace

std::optional<FrontNames> ReadFrontNames() {
  FrontElements focused = FocusedApp();
  if (!focused.app) {
    return std::nullopt;
  }
  FrontNames names;
  names.app = StringAttribute(focused.app, kAXTitleAttribute);
  if (names.app.empty() && focused.pid > 0) {
    NSRunningApplication* running = [NSRunningApplication
        runningApplicationWithProcessIdentifier:focused.pid];
    names.app = base::SysNSStringToUTF8(running.localizedName);
  }
  AXUIElementRef window =
      CopyAttribute(focused.app, kAXFocusedWindowAttribute);
  names.window_title = StringAttribute(window, kAXTitleAttribute);
  if (window) {
    CFRelease(window);
  }
  AXUIElementRef element =
      CopyAttribute(focused.app, kAXFocusedUIElementAttribute);
  names.role = StringAttribute(element, kAXRoleAttribute);
  names.subrole = StringAttribute(element, kAXSubroleAttribute);
  if (element) {
    CFRelease(element);
  }
  CFRelease(focused.app);
  return names;
}

std::optional<FrontApp> ReadFrontmostApp() {
  FrontElements focused = FocusedApp();
  if (!focused.app) {
    return std::nullopt;
  }
  FrontApp front;
  if (focused.pid > 0) {
    NSRunningApplication* running = [NSRunningApplication
        runningApplicationWithProcessIdentifier:focused.pid];
    front.bundle_id = base::SysNSStringToUTF8(running.bundleIdentifier);
    front.app = base::SysNSStringToUTF8(running.localizedName);
  }
  const std::string ax_title = StringAttribute(focused.app, kAXTitleAttribute);
  if (!ax_title.empty()) {
    front.app = ax_title;
  }
  AXUIElementRef window =
      CopyAttribute(focused.app, kAXFocusedWindowAttribute);
  front.window_title = StringAttribute(window, kAXTitleAttribute);
  if (window) {
    CFRelease(window);
  }
  // The browser probe owns page text. Do not scrape that element.
  if (front.bundle_id != kBrowserBundleId &&
      front.bundle_id != kHelperBundleId) {
    AXUIElementRef element =
        CopyAttribute(focused.app, kAXFocusedUIElementAttribute);
    front.role = StringAttribute(element, kAXRoleAttribute);
    front.subrole = StringAttribute(element, kAXSubroleAttribute);
    if (element && !IsSecureTextRole(front.role, front.subrole)) {
      front.text = StringAttribute(element, kAXSelectedTextAttribute);
      front.has_selection = !front.text.empty();
      if (front.text.empty()) {
        front.text = StringAttribute(element, kAXValueAttribute);
      }
      front.editable = front.role == "AXTextField" ||
                       front.role == "AXTextArea" ||
                       front.role == "AXComboBox";
    }
    if (element) {
      CFRelease(element);
    }
  }
  CFRelease(focused.app);
  return front;
}

std::optional<FrontApp> ReadChipFrontmost() {
  FrontElements focused = FocusedApp();
  if (!focused.app) {
    return std::nullopt;
  }
  FrontApp front;
  if (focused.pid > 0) {
    NSRunningApplication* running = [NSRunningApplication
        runningApplicationWithProcessIdentifier:focused.pid];
    front.bundle_id = base::SysNSStringToUTF8(running.bundleIdentifier);
    front.app = base::SysNSStringToUTF8(running.localizedName);
  }
  const bool skip = focused.pid == getpid() ||
                    front.bundle_id == kBrowserBundleId ||
                    front.bundle_id == kHelperBundleId;
  CFRelease(focused.app);
  if (skip) {
    return front;
  }
  return ReadFrontmostApp();
}

std::vector<std::string> ReadFinderSelection() {
  int pipe_fds[2] = {-1, -1};
  if (pipe(pipe_fds) != 0) {
    return {};
  }
  base::LaunchOptions options;
  options.fds_to_remap.emplace_back(pipe_fds[1], STDOUT_FILENO);
  base::CommandLine command(base::FilePath("/usr/bin/osascript"));
  command.AppendArg("-e");
  command.AppendArg(kFinderScript);
  base::Process process = base::LaunchProcess(command, options);
  IGNORE_EINTR(close(pipe_fds[1]));
  const int read_fd = pipe_fds[0];
  if (!process.IsValid()) {
    IGNORE_EINTR(close(read_fd));
    return {};
  }
  // Read while the script runs. Waiting first deadlocks once the pipe fills.
  const int flags = fcntl(read_fd, F_GETFL, 0);
  if (flags >= 0) {
    fcntl(read_fd, F_SETFL, flags | O_NONBLOCK);
  }
  std::string output;
  const base::TimeTicks deadline = base::TimeTicks::Now() + kFinderTimeout;
  while (output.size() < kMaxFinderRead) {
    const base::TimeDelta remain = deadline - base::TimeTicks::Now();
    if (!remain.is_positive()) {
      break;
    }
    pollfd ready;
    ready.fd = read_fd;
    ready.events = POLLIN;
    ready.revents = 0;
    int timeout_ms = static_cast<int>(remain.InMilliseconds());
    if (timeout_ms < 1) {
      timeout_ms = 1;
    }
    const int polled = HANDLE_EINTR(poll(&ready, 1, timeout_ms));
    if (polled <= 0) {
      break;
    }
    char buffer[512];
    const ssize_t n = HANDLE_EINTR(read(read_fd, buffer, sizeof(buffer)));
    if (n < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        continue;
      }
      break;
    }
    if (n == 0) {
      break;
    }
    const size_t room = kMaxFinderRead - output.size();
    size_t take = static_cast<size_t>(n);
    if (take > room) {
      take = room;
    }
    output.append(buffer, take);
    if (take < static_cast<size_t>(n)) {
      break;
    }
  }
  IGNORE_EINTR(close(read_fd));
  const bool capped = output.size() >= kMaxFinderRead;
  const base::TimeDelta left = deadline - base::TimeTicks::Now();
  int exit_code = 1;
  const bool finished = process.WaitForExitWithTimeout(
      left.is_positive() ? left : base::TimeDelta(), &exit_code);
  if (!finished) {
    process.Terminate(0, true);
    return {};
  }
  if (exit_code != 0 && !capped) {
    return {};
  }
  return ParseFinderSelection(output);
}

namespace {

struct PasteChunk {
  std::string type;
  std::vector<uint8_t> bytes;
};

struct PasteItem {
  std::vector<PasteChunk> chunks;
};

}  // namespace

struct PasteboardTicket::Storage {
  std::vector<PasteItem> items;
};

namespace {

Storage SnapshotPasteboard() {
  Storage saved;
  NSPasteboard* board = NSPasteboard.generalPasteboard;
  for (NSPasteboardItem* item in board.pasteboardItems) {
    PasteItem entry;
    for (NSPasteboardType type in item.types) {
      NSData* data = [item dataForType:type];
      if (!data) {
        continue;
      }
      const auto* bytes = static_cast<const uint8_t*>(data.bytes);
      entry.chunks.push_back(
          {base::SysNSStringToUTF8(type),
           std::vector<uint8_t>(bytes, bytes + data.length)});
    }
    saved.items.push_back(std::move(entry));
  }
  return saved;
}

void WritePasteboard(const Storage& saved) {
  NSPasteboard* board = NSPasteboard.generalPasteboard;
  [board clearContents];
  NSMutableArray<NSPasteboardItem*>* items = [NSMutableArray array];
  for (const PasteItem& entry : saved.items) {
    if (entry.chunks.empty()) {
      continue;
    }
    NSPasteboardItem* item = [[NSPasteboardItem alloc] init];
    for (const PasteChunk& chunk : entry.chunks) {
      NSData* data = [NSData dataWithBytes:chunk.bytes.data()
                                    length:chunk.bytes.size()];
      [item setData:data forType:base::SysUTF8ToNSString(chunk.type)];
    }
    [items addObject:item];
  }
  if (items.count > 0) {
    [board writeObjects:items];
  }
}

bool PostPasteKey() {
  CGEventSourceRef source =
      CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
  if (!source) {
    return false;
  }
  CGEventRef down = CGEventCreateKeyboardEvent(source, kPasteKey, true);
  CGEventRef up = CGEventCreateKeyboardEvent(source, kPasteKey, false);
  if (!down || !up) {
    if (down) {
      CFRelease(down);
    }
    if (up) {
      CFRelease(up);
    }
    CFRelease(source);
    return false;
  }
  CGEventSetFlags(down, kCGEventFlagMaskCommand);
  CGEventSetFlags(up, kCGEventFlagMaskCommand);
  CGEventPost(kCGHIDEventTap, down);
  CGEventPost(kCGHIDEventTap, up);
  CFRelease(up);
  CFRelease(down);
  CFRelease(source);
  return true;
}

}  // namespace

PasteboardTicket::PasteboardTicket(std::unique_ptr<Storage> storage)
    : storage_(std::move(storage)) {}

PasteboardTicket::PasteboardTicket(PasteboardTicket&& other) noexcept =
    default;

PasteboardTicket& PasteboardTicket::operator=(
    PasteboardTicket&& other) noexcept {
  if (this != &other) {
    Restore();
    storage_ = std::move(other.storage_);
  }
  return *this;
}

PasteboardTicket::~PasteboardTicket() {
  Restore();
}

void PasteboardTicket::Restore() {
  if (!storage_) {
    return;
  }
  WritePasteboard(*storage_);
  storage_.reset();
}

std::optional<PasteboardTicket> PasteboardTicket::StageAndPaste(
    std::string_view text) {
  NSString* staged = base::SysUTF8ToNSString(text);
  if (staged.length == 0) {
    return std::nullopt;
  }
  auto saved = std::make_unique<Storage>(SnapshotPasteboard());
  NSPasteboard* board = NSPasteboard.generalPasteboard;
  [board clearContents];
  if (![board setString:staged forType:NSPasteboardTypeString]) {
    WritePasteboard(*saved);
    return std::nullopt;
  }
  if (!PostPasteKey()) {
    WritePasteboard(*saved);
    return std::nullopt;
  }
  return PasteboardTicket(std::move(saved));
}

}  // namespace magican::helpers
