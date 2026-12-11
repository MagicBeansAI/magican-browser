// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/assist_target_mac.h"

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>

#include <unistd.h>

#include <atomic>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/apple/bridging.h"
#include "base/apple/foundation_util.h"
#include "base/no_destructor.h"
#include "base/strings/string_util.h"
#include "base/synchronization/lock.h"
#include "base/strings/stringprintf.h"
#include "base/strings/sys_string_conversions.h"

namespace magican::helpers {
namespace {

// ANSI V. Command-V is the paste the focused app already binds.
constexpr CGKeyCode kPasteKey = 9;

struct FlaggedString {
  bool verified = false;
  std::string value;
};

// A missing attribute is a verified empty value. Any other error is not.
FlaggedString ReadFlagged(AXUIElementRef element, CFStringRef name) {
  FlaggedString out;
  if (!element) {
    return out;
  }
  CFTypeRef raw = nullptr;
  const AXError error = AXUIElementCopyAttributeValue(element, name, &raw);
  if (error == kAXErrorNoValue || error == kAXErrorAttributeUnsupported) {
    out.verified = true;
    return out;
  }
  if (error != kAXErrorSuccess || !raw) {
    if (raw) {
      CFRelease(raw);
    }
    return out;
  }
  if (CFStringRef string = base::apple::CFCast<CFStringRef>(raw)) {
    out.verified = true;
    out.value = base::SysCFStringRefToUTF8(string);
  }
  CFRelease(raw);
  return out;
}

std::string ReadString(AXUIElementRef element, CFStringRef name) {
  return ReadFlagged(element, name).value;
}

AXUIElementRef CopyAttribute(AXUIElementRef element, CFStringRef name) {
  if (!element) {
    return nullptr;
  }
  CFTypeRef value = nullptr;
  const AXError error = AXUIElementCopyAttributeValue(element, name, &value);
  if (!value) {
    return nullptr;
  }
  if (error != kAXErrorSuccess ||
      CFGetTypeID(value) != AXUIElementGetTypeID()) {
    CFRelease(value);
    return nullptr;
  }
  auto child = static_cast<AXUIElementRef>(value);
  pid_t pid = 0;
  // Check the reference's owning PID before sending it any AX requests.
  if (AXUIElementGetPid(child, &pid) != kAXErrorSuccess || pid <= 0 ||
      pid == getpid()) {
    CFRelease(value);
    return nullptr;
  }
  return child;
}

struct FrontElements {
  AXUIElementRef app = nullptr;
  pid_t pid = 0;
};

FrontElements FocusedApp() {
  const pid_t pid =
      NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
  if (pid <= 0 || pid == getpid() || !AXIsProcessTrusted()) {
    return {};
  }
  // An app-scoped reference stays bound to this external PID if the helper
  // comes forward between the frontmost check and the first AX attribute read.
  AXUIElementRef app = AXUIElementCreateApplication(pid);
  return app ? FrontElements{app, pid} : FrontElements{};
}

}  // namespace

namespace {

std::string FrameKey(AXUIElementRef element) {
  if (!element) {
    return std::string();
  }
  const FlaggedString ident = ReadFlagged(element, kAXIdentifierAttribute);
  if (ident.verified && !ident.value.empty()) {
    return "id:" + ident.value;
  }
  CFTypeRef position = nullptr;
  CFTypeRef size = nullptr;
  const AXError position_error =
      AXUIElementCopyAttributeValue(element, kAXPositionAttribute, &position);
  const AXError size_error =
      AXUIElementCopyAttributeValue(element, kAXSizeAttribute, &size);
  CGPoint point = {};
  CGSize box = {};
  const bool framed =
      position_error == kAXErrorSuccess && size_error == kAXErrorSuccess &&
      position && size && CFGetTypeID(position) == AXValueGetTypeID() &&
      CFGetTypeID(size) == AXValueGetTypeID() &&
      AXValueGetValue(static_cast<AXValueRef>(position), kAXValueTypeCGPoint,
                      &point) &&
      AXValueGetValue(static_cast<AXValueRef>(size), kAXValueTypeCGSize, &box);
  if (position) {
    CFRelease(position);
  }
  if (size) {
    CFRelease(size);
  }
  if (!framed) {
    return std::string();
  }
  return base::StringPrintf("frame:%.0f,%.0f,%.0f,%.0f", point.x, point.y,
                            box.width, box.height);
}

bool ValueSettable(AXUIElementRef element) {
  if (!element) {
    return false;
  }
  Boolean settable = false;
  const AXError error =
      AXUIElementIsAttributeSettable(element, kAXValueAttribute, &settable);
  return error == kAXErrorSuccess && settable;
}

void FillIdentity(FrontApp& front, const FrontElements& focused) {
  front.pid = focused.pid;
  if (focused.pid > 0) {
    NSRunningApplication* running = [NSRunningApplication
        runningApplicationWithProcessIdentifier:focused.pid];
    front.bundle_id = base::SysNSStringToUTF8(running.bundleIdentifier);
    front.app = base::SysNSStringToUTF8(running.localizedName);
  }
  const std::string ax_title = ReadString(focused.app, kAXTitleAttribute);
  if (!ax_title.empty()) {
    front.app = ax_title;
  }
}

void FillWindow(FrontApp& front, AXUIElementRef app) {
  AXUIElementRef window = CopyAttribute(app, kAXFocusedWindowAttribute);
  const FlaggedString title = ReadFlagged(window, kAXTitleAttribute);
  if (title.verified) {
    front.window_title = title.value;
  }
  front.window_key = FrameKey(window);
  if (window) {
    CFRelease(window);
  }
}

// Caller releases the element once. Role, key, and text all use it.
// A missing role is not verified. An absent subrole is a verified empty.
AXUIElementRef FillElement(FrontApp& front, AXUIElementRef app) {
  AXUIElementRef element = CopyAttribute(app, kAXFocusedUIElementAttribute);
  const FlaggedString role = ReadFlagged(element, kAXRoleAttribute);
  const FlaggedString subrole = ReadFlagged(element, kAXSubroleAttribute);
  const bool role_ok = role.verified && !role.value.empty();
  front.security_verified = element && role_ok && subrole.verified;
  if (front.security_verified) {
    front.role = role.value;
    front.subrole = subrole.value;
    front.writable = ValueSettable(element);
    front.editable = front.role == "AXTextField" ||
                     front.role == "AXTextArea" || front.role == "AXComboBox";
    const FlaggedString ident = ReadFlagged(element, kAXIdentifierAttribute);
    // An unverified identifier is not an empty one. An empty identifier is
    // not unique inside the window, so the frame has to tell the fields apart.
    if (ident.verified && !front.role.empty()) {
      const std::string place =
          ident.value.empty() ? FrameKey(element) : std::string();
      if (!ident.value.empty() || !place.empty()) {
        front.element_key = base::StringPrintf(
            "%s|%s|%s|%d|%s", front.role.c_str(), front.subrole.c_str(),
            ident.value.c_str(), front.writable ? 1 : 0, place.c_str());
      }
    }
  }
  return element;
}

void ReadElementText(FrontApp& front, AXUIElementRef element) {
  if (!element || !front.security_verified ||
      IsSecureTextRole(front.role, front.subrole)) {
    return;
  }
  const FlaggedString selected =
      ReadFlagged(element, kAXSelectedTextAttribute);
  if (!selected.verified) {
    front.security_verified = false;
    front.text.clear();
    return;
  }
  front.text = selected.value;
  front.has_selection = !front.text.empty();
  if (front.text.empty()) {
    const FlaggedString value = ReadFlagged(element, kAXValueAttribute);
    if (!value.verified) {
      front.security_verified = false;
      return;
    }
    front.text = value.value;
  }
}

struct PasteElementSlot {
  base::Lock lock;
  AXUIElementRef element = nullptr;
  int token = 0;
};

PasteElementSlot& PasteElement() {
  static base::NoDestructor<PasteElementSlot> slot;
  return *slot;
}

std::atomic<int> g_paste_transactions{0};

bool TryBeginPasteTransaction() {
  int expected = 0;
  return g_paste_transactions.compare_exchange_strong(expected, 1);
}

void EndPasteTransaction() {
  g_paste_transactions.fetch_sub(1);
}

// Keeps one element. A matching element keeps its token. A paste that
// already owns the board does not let a later read replace it.
int BindPasteElement(AXUIElementRef element) {
  if (!element) {
    return 0;
  }
  PasteElementSlot& slot = PasteElement();
  base::AutoLock lock(slot.lock);
  if (slot.element && CFEqual(slot.element, element)) {
    return slot.token;
  }
  if (g_paste_transactions.load() != 0) {
    return 0;
  }
  if (slot.element) {
    CFRelease(slot.element);
    slot.element = nullptr;
  }
  if (slot.token == std::numeric_limits<int>::max()) {
    slot.token = 0;
    return 0;
  }
  slot.element = element;
  CFRetain(slot.element);
  slot.token += 1;
  return slot.token;
}

// AX read stays outside the slot lock. The caller checks the clipboard
// after this returns.
bool BoundElementIsFocused(int token) {
  if (token <= 0) {
    return false;
  }
  AXUIElementRef held = nullptr;
  {
    PasteElementSlot& slot = PasteElement();
    base::AutoLock lock(slot.lock);
    if (!slot.element || slot.token != token) {
      return false;
    }
    held = slot.element;
    CFRetain(held);
  }
  FrontElements focused = FocusedApp();
  AXUIElementRef live = nullptr;
  if (focused.app) {
    live = CopyAttribute(focused.app, kAXFocusedUIElementAttribute);
    CFRelease(focused.app);
  }
  const bool same = live && CFEqual(held, live);
  if (live) {
    CFRelease(live);
  }
  CFRelease(held);
  return same;
}

}  // namespace

std::optional<FrontApp> ReadFrontIdentity() {
  FrontElements focused = FocusedApp();
  if (!focused.app) {
    return std::nullopt;
  }
  FrontApp front;
  FillIdentity(front, focused);
  CFRelease(focused.app);
  return front;
}

void CollectHotkeyTarget(FrontApp& front) {
  FrontElements focused = FocusedApp();
  if (!focused.app || focused.pid != front.pid) {
    front.security_verified = false;
    front.window_key.clear();
    if (focused.app) {
      CFRelease(focused.app);
    }
    return;
  }
  FillWindow(front, focused.app);
  if (front.bundle_id == kBrowserBundleId ||
      front.bundle_id == kFinderBundleId ||
      front.bundle_id == kHelperBundleId) {
    CFRelease(focused.app);
    return;
  }
  AXUIElementRef element = FillElement(front, focused.app);
  ReadElementText(front, element);
  if (element && front.security_verified && front.writable &&
      !front.element_key.empty() &&
      !IsSecureTextRole(front.role, front.subrole)) {
    front.element_token = BindPasteElement(element);
  }
  if (element) {
    CFRelease(element);
  }
  CFRelease(focused.app);
}

std::optional<FrontApp> ReadInsertionFocus() {
  FrontElements focused = FocusedApp();
  if (!focused.app) {
    return std::nullopt;
  }
  FrontApp front;
  FillIdentity(front, focused);
  FillWindow(front, focused.app);
  AXUIElementRef element = FillElement(front, focused.app);
  if (element) {
    CFRelease(element);
  }
  CFRelease(focused.app);
  return front;
}

std::optional<FrontApp> ReadChipFrontmost(const ChipPolicy& policy) {
  // Off and hotkey-only never copy selected text or the field value.
  if (!policy.enabled || policy.explicit_hotkey_only) {
    return std::nullopt;
  }
  std::optional<FrontApp> front = ReadFrontIdentity();
  if (!front) {
    return std::nullopt;
  }
  if (front->pid == getpid() || front->bundle_id == kBrowserBundleId ||
      front->bundle_id == kHelperBundleId) {
    return front;
  }
  // An excluded app is known from its name. Stop before the text copy.
  if (!ChipReadsFocusedText(policy, front->app)) {
    return front;
  }
  CollectHotkeyTarget(*front);
  return front;
}

std::vector<std::string> ReadFinderSelection() {
  // The signed Automation checkpoint is still outstanding. Launching
  // osascript here would ask for a permission this helper is not configured
  // to hold, so the selection stays unavailable.
  return {};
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
  NSInteger owned_change_count = 0;
  bool owns_board = false;

  static Storage Capture() {
    Storage saved;
    NSPasteboard* board = NSPasteboard.generalPasteboard;
    for (NSPasteboardItem* item in board.pasteboardItems) {
      PasteItem entry;
      for (NSPasteboardType type in item.types) {
        NSData* data = [item dataForType:type];
        if (!data) {
          continue;
        }
        const base::span<const uint8_t> bytes =
            base::apple::NSDataToSpan(data);
        entry.chunks.push_back(
            {base::SysNSStringToUTF8(type),
             std::vector<uint8_t>(bytes.begin(), bytes.end())});
      }
      saved.items.push_back(std::move(entry));
    }
    return saved;
  }

  void WriteSnapshot() const {
    NSPasteboard* board = NSPasteboard.generalPasteboard;
    [board clearContents];
    NSMutableArray<NSPasteboardItem*>* copies = [NSMutableArray array];
    for (const PasteItem& entry : items) {
      if (entry.chunks.empty()) {
        continue;
      }
      NSPasteboardItem* item = [[NSPasteboardItem alloc] init];
      for (const PasteChunk& chunk : entry.chunks) {
        NSData* data = [NSData dataWithBytes:chunk.bytes.data()
                                      length:chunk.bytes.size()];
        [item setData:data forType:base::SysUTF8ToNSString(chunk.type)];
      }
      [copies addObject:item];
    }
    if (copies.count > 0) {
      [board writeObjects:copies];
    }
  }

  bool RestoreIfOwned() {
    if (!owns_board) {
      return false;
    }
    NSPasteboard* board = NSPasteboard.generalPasteboard;
    if (board.changeCount != owned_change_count) {
      owns_board = false;
      return false;
    }
    WriteSnapshot();
    owns_board = false;
    return true;
  }
};

bool PostPasteKey(pid_t pid,
                  NSInteger owned_change_count,
                  int element_token) {
  if (pid <= 0 || element_token <= 0) {
    return false;
  }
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
  // Identity is the last Accessibility read. The change count is read
  // after it, and Command-V is posted only while that count still matches.
  if (!BoundElementIsFocused(element_token)) {
    CFRelease(up);
    CFRelease(down);
    CFRelease(source);
    return false;
  }
  NSPasteboard* board = NSPasteboard.generalPasteboard;
  if (board.changeCount != owned_change_count) {
    CFRelease(up);
    CFRelease(down);
    CFRelease(source);
    return false;
  }
  CGEventPostToPid(pid, down);
  CGEventPostToPid(pid, up);
  CFRelease(up);
  CFRelease(down);
  CFRelease(source);
  return true;
}

PasteboardTicket::PasteboardTicket(std::unique_ptr<Storage> storage)
    : storage_(std::move(storage)) {}

PasteboardTicket::PasteboardTicket(PasteboardTicket&& other) noexcept
    : storage_(std::move(other.storage_)),
      ends_transaction_(other.ends_transaction_) {
  other.ends_transaction_ = false;
}

PasteboardTicket& PasteboardTicket::operator=(
    PasteboardTicket&& other) noexcept {
  if (this != &other) {
    Restore();
    if (ends_transaction_) {
      ends_transaction_ = false;
      EndPasteTransaction();
    }
    storage_ = std::move(other.storage_);
    ends_transaction_ = other.ends_transaction_;
    other.ends_transaction_ = false;
  }
  return *this;
}

PasteboardTicket::~PasteboardTicket() {
  Restore();
  if (ends_transaction_) {
    ends_transaction_ = false;
    EndPasteTransaction();
  }
}

void PasteboardTicket::Restore() {
  if (!storage_) {
    return;
  }
  storage_->RestoreIfOwned();
  storage_.reset();
}

std::optional<PasteboardTicket> PasteboardTicket::StageAndPaste(
    std::string_view text,
    const InsertionTarget& bound) {
  if (bound.pid <= 0 || !bound.writable || bound.element_token <= 0) {
    return std::nullopt;
  }
  NSString* staged = base::SysUTF8ToNSString(text);
  if (staged.length == 0) {
    return std::nullopt;
  }
  if (!TryBeginPasteTransaction()) {
    return std::nullopt;
  }
  struct TransactionHold {
    bool held = true;
    ~TransactionHold() {
      if (held) {
        EndPasteTransaction();
      }
    }
    void HandOff() { held = false; }
  } hold;
  auto saved = std::make_unique<Storage>(Storage::Capture());
  NSPasteboard* board = NSPasteboard.generalPasteboard;
  // clearContents returns this paste's ownership identity. A later
  // changeCount belongs to someone else: do not record it or restore
  // over that owner. writeObjects reports success on its own.
  const NSInteger owned = [board clearContents];
  if (board.changeCount != owned) {
    return std::nullopt;
  }
  const BOOL wrote = [board writeObjects:@[staged]];
  if (board.changeCount != owned) {
    return std::nullopt;
  }
  if (!wrote) {
    saved->WriteSnapshot();
    return std::nullopt;
  }
  saved->owned_change_count = owned;
  saved->owns_board = true;
  const std::optional<FrontApp> front = ReadInsertionFocus();
  if (!front || !InsertionTargetMatches(*front, bound)) {
    saved->RestoreIfOwned();
    return std::nullopt;
  }
  if (!PostPasteKey(static_cast<pid_t>(bound.pid), owned,
                    bound.element_token)) {
    saved->RestoreIfOwned();
    return std::nullopt;
  }
  PasteboardTicket ticket(std::move(saved));
  ticket.ends_transaction_ = true;
  hold.HandOff();
  return ticket;
}

bool PasteboardTicket::TransactionOutstanding() {
  return g_paste_transactions.load() != 0;
}

}  // namespace magican::helpers
