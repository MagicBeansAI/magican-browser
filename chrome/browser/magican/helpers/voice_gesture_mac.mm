// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/voice_gesture_mac.h"

#import <ApplicationServices/ApplicationServices.h>
#include <IOKit/hidsystem/IOLLEvent.h>

#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/ptr_util.h"

namespace magican::helpers {
namespace {

constexpr int kLeftOptionKey = 58;
constexpr int kRightOptionKey = 61;
constexpr auto kHoldTime = base::Milliseconds(420);

}  // namespace

std::unique_ptr<VoiceGestureTap> VoiceGestureTap::Create(
    bool right_option,
    base::RepeatingCallback<void(VoiceGesture)> emit) {
  if (!AXIsProcessTrusted()) {
    return nullptr;
  }
  auto tap =
      base::WrapUnique(new VoiceGestureTap(right_option, std::move(emit)));
  tap->tap_.reset(CGEventTapCreate(
      kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault,
      CGEventMaskBit(kCGEventFlagsChanged) | CGEventMaskBit(kCGEventKeyDown),
      &VoiceGestureTap::Event, tap.get()));
  if (!tap->tap_) {
    return nullptr;
  }
  tap->source_.reset(
      CFMachPortCreateRunLoopSource(kCFAllocatorDefault, tap->tap_.get(), 0));
  if (!tap->source_) {
    return nullptr;
  }
  CFRunLoopAddSource(CFRunLoopGetMain(), tap->source_.get(),
                     kCFRunLoopCommonModes);
  CGEventTapEnable(tap->tap_.get(), true);
  return tap;
}

VoiceGestureTap::VoiceGestureTap(
    bool right_option,
    base::RepeatingCallback<void(VoiceGesture)> emit)
    : right_option_(right_option), emit_(std::move(emit)) {}

VoiceGestureTap::~VoiceGestureTap() {
  if (source_) {
    CFRunLoopRemoveSource(CFRunLoopGetMain(), source_.get(),
                          kCFRunLoopCommonModes);
  }
  if (tap_) {
    CFMachPortInvalidate(tap_.get());
  }
}

CGEventRef VoiceGestureTap::Event(CGEventTapProxy proxy,
                                  CGEventType type,
                                  CGEventRef event,
                                  void* context) {
  static_cast<VoiceGestureTap*>(context)->HandleEvent(type, event);
  return event;
}

bool VoiceGestureTap::IsActive() const {
  return tap_ && !recording_ && AXIsProcessTrusted() &&
         CGEventTapIsEnabled(tap_.get());
}

void VoiceGestureTap::SetRecording(bool recording) {
  if (recording_ == recording) {
    return;
  }
  recording_ = recording;
  Cancel();
  if (tap_) {
    CGEventTapEnable(tap_.get(), !recording && AXIsProcessTrusted());
  }
}

void VoiceGestureTap::HandleEvent(CGEventType type, CGEventRef event) {
  if (recording_) {
    return;
  }
  if (type == kCGEventTapDisabledByTimeout ||
      type == kCGEventTapDisabledByUserInput) {
    Cancel();
    CGEventTapEnable(tap_.get(), true);
    return;
  }
  if (type == kCGEventKeyDown) {
    Cancel();
    return;
  }
  if (type != kCGEventFlagsChanged) {
    return;
  }
  const auto key = CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode);
  const auto flags = CGEventGetFlags(event);
  const bool chord =
      (flags & (kCGEventFlagMaskCommand | kCGEventFlagMaskControl |
                kCGEventFlagMaskShift)) != 0;
  if (chord || key != (right_option_ ? kRightOptionKey : kLeftOptionKey)) {
    Cancel();
    return;
  }
  const auto mask = right_option_ ? NX_DEVICERALTKEYMASK : NX_DEVICELALTKEYMASK;
  const bool down = (flags & mask) != 0;
  if (down == down_) {
    return;
  }
  down_ = down;
  if (down_) {
    hold_.Start(FROM_HERE, kHoldTime, this, &VoiceGestureTap::OnHold);
  } else {
    hold_.Stop();
    if (std::exchange(engaged_, false)) {
      emit_.Run(VoiceGesture::kHoldRelease);
    }
  }
}

void VoiceGestureTap::OnHold() {
  if (down_) {
    engaged_ = true;
    emit_.Run(VoiceGesture::kHoldStart);
  }
}

void VoiceGestureTap::Cancel() {
  hold_.Stop();
  down_ = false;
  if (std::exchange(engaged_, false)) {
    emit_.Run(VoiceGesture::kCancel);
  }
}

}  // namespace magican::helpers
