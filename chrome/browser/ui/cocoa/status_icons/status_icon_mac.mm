// Copyright 2012 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/cocoa/status_icons/status_icon_mac.h"

#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#include <Foundation/Foundation.h>

#include <cfloat>
#include <objc/message.h>
#include <objc/runtime.h>

#include "base/check.h"
#include "base/feature_list.h"
#include "base/mac/mac_util.h"
#include "base/memory/raw_ptr.h"
#include "base/strings/sys_string_conversions.h"
#include "chrome/browser/status_icons/status_tray.h"
#include "chrome/browser/ui/cocoa/status_icons/status_icons_features.h"
#include "ui/gfx/image/image.h"
#include "ui/gfx/image/image_skia.h"
#import "ui/menus/cocoa/menu_controller.h"
#include "ui/message_center/public/cpp/notifier_id.h"

static const char kStatusItemControllerKey = 0;
static const char kCompletionBadgeKey = 0;
static const char kAttentionBadgeKey = 0;

// This class bridges between the Objective-C API for status items and the C++
// classes integrating with Chromium. Owned by the NSStatusBarButton as an
// associated object with the key &kStatusItemControllerKey.
@interface StatusItemController : NSObject
// Designated initializer.
- (instancetype)initWithStatusIconMac:(StatusIconMac*)icon
                   forStatusBarButton:(NSStatusBarButton*)button;

// Returns the StatusItemController that is responsible for the specified
// `button`.
+ (instancetype)controllerForButton:(NSStatusBarButton*)button;

// Clears all internal state.
- (void)reset;

// Handles left mouse clicks. Takes a single parameter so that it can be the
// "action" of a "target/action" pair.
- (void)handleClick:(id)sender;
@end

@implementation StatusItemController {
  raw_ptr<StatusIconMac> _statusIcon;  // weak
}

+ (void)initialize {
  // Ensure any future possible subclasses don't cause this to be called more
  // than once.
  if (self != [StatusItemController class]) {
    return;
  }

  // NSStatusBarButton implements -rightMouseDown: by spinning its own event
  // loop. What that practically means, though, is that the status bar item
  // stays highlighted even after the mouse-up, and a subsequent
  // right-mouse-down unhighlights the button but doesn't trigger an action.
  // This is an issue in Cocoa known by the community; see posts such as:
  //
  // https://www.jessesquires.com/blog/2019/08/16/workaround-highlight-bug-nsstatusitem/
  // https://stackoverflow.com/questions/59635971/show-nsmenu-only-on-nsstatusbarbutton-right-click
  //
  // The standard workaround in these posts is to trigger the desired UI action
  // with the right-mouse-up rather than the right-mouse-down. While that's the
  // simplest workaround, that's not desirable.
  //
  // One might consider subclassing NSStatusBarButton to override
  // -rightMouseDown: and then use that subclass instead. Unfortunately, that
  // proposal is thwarted because the `button` property of NSStatusItem is
  // read-only.
  //
  // Therefore, swizzle the -[NSStatusBarButton rightMouseDown:] method to gain
  // control and achieve the desired behavior.
  IMP imp = imp_implementationWithBlock(^(id object_self, NSEvent* event) {
    StatusItemController* controller =
        [StatusItemController controllerForButton:object_self];
    [controller handleClick:nil isRightButton:YES];
  });

  class_replaceMethod([NSStatusBarButton class], @selector(rightMouseDown:),
                      imp, nullptr);
}

- (instancetype)initWithStatusIconMac:(StatusIconMac*)icon
                   forStatusBarButton:(NSStatusBarButton*)button {
  objc_setAssociatedObject(button, &kStatusItemControllerKey, self,
                           OBJC_ASSOCIATION_RETAIN);

  _statusIcon = icon;

  [NSWorkspace.sharedWorkspace.notificationCenter
      addObserver:self
         selector:@selector(accessibilityDisplayChanged:)
             name:NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification
           object:nil];

  // Hide the status bar icon when transitioning into fullscreen and show it
  // after leaving fullscreen. This is a workaround for a macOS 26.x-only bug
  // where entering fullscreen with a visible status bar icon can cause an
  // _NSFullScreenTransitionOverlayWindow to remain visible after exiting from
  // fullscreen (crbug.com/494614152).
  //
  // Displaying the icon any earlier (e.g., on NSWindowWillExitFullScreen) may
  // also trigger this bug, so the icon isn't shown until fullscreen is exited.
  if (base::FeatureList::IsEnabled(features::kHideStatusIconMacInFullscreen)) {
    if (@available(macOS 26, *)) {
      if (!@available(macOS 27, *)) {
        [NSNotificationCenter.defaultCenter
            addObserver:self
               selector:@selector(windowWillEnterFullScreen:)
                   name:NSWindowWillEnterFullScreenNotification
                 object:nil];
        [NSNotificationCenter.defaultCenter
            addObserver:self
               selector:@selector(windowDidExitFullScreen:)
                   name:NSWindowDidExitFullScreenNotification
                 object:nil];
      }
    }
  }
  return self;
}

+ (instancetype)controllerForButton:(NSStatusBarButton*)button {
  return objc_getAssociatedObject(button, &kStatusItemControllerKey);
}

- (void)reset {
  [NSNotificationCenter.defaultCenter removeObserver:self];
  [NSWorkspace.sharedWorkspace.notificationCenter removeObserver:self];
  _statusIcon = nullptr;
}

- (void)dealloc {
  [NSNotificationCenter.defaultCenter removeObserver:self];
  [NSWorkspace.sharedWorkspace.notificationCenter removeObserver:self];
}

- (void)accessibilityDisplayChanged:(NSNotification*)notification {
  if (_statusIcon) {
    _statusIcon->ApplyBadgeMotion(
        NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion);
  }
}

- (void)handleClick:(id)sender {
  [self handleClick:sender isRightButton:NO];
}

- (void)handleClick:(id)sender isRightButton:(BOOL)isRightButton {
  CHECK(_statusIcon);

  if (!_statusIcon->HasStatusIconMenu()) {
    // If there is no menu at all, just dispatch the click.
    _statusIcon->DispatchClickEvent();
  } else if (_statusIcon->open_menu_with_secondary_click()) {
    // Otherwise, there is a menu. For "open menu with a secondary click", plain
    // left-clicks are dispatched normally, and secondary clicks open the menu.
    NSEvent* event = NSApp.currentEvent;
    BOOL secondary_click =
        isRightButton || (event.type == NSEventTypeLeftMouseDown &&
                          event.modifierFlags & NSEventModifierFlagControl);
    if (secondary_click) {
      _statusIcon->OpenContextMenu();
    } else if (event.type == NSEventTypeLeftMouseDown) {
      _statusIcon->DispatchClickEvent();
    }
  }
  // There is no "else" here. If there is a menu, but it's not opened with a
  // secondary click, it is set as the menu property on the item and code flow
  // never gets here.
}

- (void)windowWillEnterFullScreen:(NSNotification*)notification {
  if (_statusIcon) {
    _statusIcon->SetVisible(false);
  }
}

- (void)windowDidExitFullScreen:(NSNotification*)notification {
  if (_statusIcon) {
    _statusIcon->SetVisible(true);
  }
}

@end

StatusIconMac::StatusIconMac() = default;

StatusIconMac::~StatusIconMac() {
  // If there is a status item, remove it from the status bar.
  if (item_) {
    // The controller has a raw_ptr to this object, so clear the pointer.
    // (Because it's not guaranteed that the association is the sole/last
    // reference to the controller, clearing the association is not sufficient.)
    StatusItemController* controller =
        [StatusItemController controllerForButton:item_.button];
    [controller reset];
    [NSStatusBar.systemStatusBar removeStatusItem:item_];
  }
}

NSStatusItem* StatusIconMac::item() {
  if (!item_) {
    item_ = [NSStatusBar.systemStatusBar
        statusItemWithLength:NSSquareStatusItemLength];
    NSStatusBarButton* item_button = item_.button;
    item_button.enabled = YES;
    NSButtonCell* item_button_cell = item_button.cell;
    item_button_cell.highlightsBy =
        NSContentsCellMask | NSChangeBackgroundCellMask;

    StatusItemController* controller =
        [[StatusItemController alloc] initWithStatusIconMac:this
                                         forStatusBarButton:item_button];
    item_button.target = controller;
    item_button.action = @selector(handleClick:);
  }
  return item_;
}

void StatusIconMac::SetImage(const gfx::ImageSkia& image) {
  if (!image.isNull()) {
    NSImage* ns_image = gfx::Image(image).AsNSImage();
    if (ns_image) {
      item().button.image = ns_image;
    }
  }
}

void StatusIconMac::SetToolTip(const std::u16string& tool_tip) {
  item().button.toolTip = base::SysUTF16ToNSString(tool_tip);
}

void StatusIconMac::DisplayBalloon(
    const gfx::ImageSkia& icon,
    const std::u16string& title,
    const std::u16string& contents,
    const message_center::NotifierId& notifier_id) {
  notification_.DisplayBalloon(ui::ImageModel::FromImageSkia(icon), title,
                               contents, notifier_id);
}

void StatusIconMac::SetOpenMenuWithSecondaryClick(
    bool open_menu_with_secondary_click) {
  open_menu_with_secondary_click_ = open_menu_with_secondary_click;
  [item().button
      sendActionOn:(NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown)];
}

void StatusIconMac::SetImageTemplate(bool is_template) {
  [item().button.image setTemplate:is_template];
}

void StatusIconMac::SetTitle(const std::u16string& title) {
  NSStatusItem* status_item = item();
  NSStatusBarButton* button = status_item.button;
  if (title.empty()) {
    // An empty string, not nil, reliably removes text already drawn.
    button.title = @"";
    if (has_title_) {
      has_title_ = false;
      button.imagePosition = untitled_image_position_;
      status_item.length = NSSquareStatusItemLength;
    }
    return;
  }
  if (!has_title_) {
    has_title_ = true;
    untitled_image_position_ = button.imagePosition;
  }
  // A square item has no room for text: size it to the image and the title.
  status_item.length = NSVariableStatusItemLength;
  button.imagePosition = NSImageLeft;
  button.title = base::SysUTF16ToNSString(title);
}

void StatusIconMac::SetCompletionBadge(bool visible, double duration, bool spring) {
  const bool animate =
      duration > 0 &&
      !NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
  NSStatusBarButton* button = item().button;
  CALayer* badge = objc_getAssociatedObject(button, &kCompletionBadgeKey);
  if (!visible) {
    [badge removeAllAnimations];
    [badge removeFromSuperlayer];
    objc_setAssociatedObject(button, &kCompletionBadgeKey, nil,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return;
  }
  if (badge) {
    if (!animate) {
      [badge removeAnimationForKey:@"magicanCompletionPop"];
    }
    return;
  }
  button.wantsLayer = YES;
  badge = [CALayer layer];
  badge.bounds = CGRectMake(0, 0, 7, 7);
  badge.position = CGPointMake(NSWidth(button.bounds) - 4, NSHeight(button.bounds) - 4);
  badge.autoresizingMask = kCALayerMinXMargin | kCALayerMinYMargin;
  badge.cornerRadius = 3.5;
  badge.zPosition = 1000;
  badge.backgroundColor = [NSColor colorWithSRGBRed:90.0 / 255.0
                                               green:169.0 / 255.0
                                                blue:1.0 alpha:1.0].CGColor;
  [button.layer addSublayer:badge];
  objc_setAssociatedObject(button, &kCompletionBadgeKey, badge,
                           OBJC_ASSOCIATION_RETAIN_NONATOMIC);
  if (animate) {
    CABasicAnimation* pop = [CABasicAnimation animationWithKeyPath:@"transform.scale"];
    pop.fromValue = @0;
    pop.toValue = @1;
    pop.timingFunction = spring
        ? [CAMediaTimingFunction functionWithControlPoints:0.34 :1.56 :0.64 :1]
        : [CAMediaTimingFunction functionWithControlPoints:0.22 :1 :0.36 :1];
    pop.duration = duration;
    [badge addAnimation:pop forKey:@"magicanCompletionPop"];
  }
}

// Approval counts and notch Needs-you activity own this amber marker. Keep
// its animation when a count is refreshed; clearing both or switching to
// Still retires the pulse immediately.
void StatusIconMac::SetAttentionBadge(bool visible, bool animated) {
  attention_animation_requested_ = visible && animated;
  NSStatusBarButton* button = item().button;
  CALayer* badge = objc_getAssociatedObject(button, &kAttentionBadgeKey);
  if (!visible) {
    [badge removeAllAnimations];
    [badge removeFromSuperlayer];
    objc_setAssociatedObject(button, &kAttentionBadgeKey, nil,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return;
  }
  if (!badge) {
    button.wantsLayer = YES;
    badge = [CALayer layer];
    badge.bounds = CGRectMake(0, 0, 7, 7);
    badge.position = CGPointMake(NSWidth(button.bounds) - 4,
                                 NSHeight(button.bounds) - 4);
    badge.autoresizingMask = kCALayerMinXMargin | kCALayerMinYMargin;
    badge.cornerRadius = 3.5;
    badge.zPosition = 1000;
    // theme::kDriverNeedsYou.hue, the fixed needs-you driver colour.
    badge.backgroundColor = [NSColor colorWithSRGBRed:245.0 / 255.0
                                                 green:165.0 / 255.0
                                                  blue:36.0 / 255.0
                                                 alpha:1.0].CGColor;
    [button.layer addSublayer:badge];
    objc_setAssociatedObject(button, &kAttentionBadgeKey, badge,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
  }
  ApplyBadgeMotion(
      NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion);
}

void StatusIconMac::ApplyBadgeMotion(bool reduced_motion) {
  if (!item_) {
    return;
  }
  NSStatusBarButton* button = item_.button;
  if (reduced_motion) {
    CALayer* completion = objc_getAssociatedObject(button, &kCompletionBadgeKey);
    [completion removeAnimationForKey:@"magicanCompletionPop"];
  }
  CALayer* badge = objc_getAssociatedObject(button, &kAttentionBadgeKey);
  if (!badge) {
    return;
  }
  if (reduced_motion || !attention_animation_requested_) {
    [badge removeAllAnimations];
    return;
  }
  if ([badge animationForKey:@"magicanAttentionSlow"]) {
    return;
  }
  CABasicAnimation* pulse = [CABasicAnimation animationWithKeyPath:@"opacity"];
  pulse.fromValue = @1;
  pulse.toValue = @0.45;
  pulse.duration = 0.8;
  pulse.autoreverses = YES;
  pulse.repeatCount = 12.5;
  [badge addAnimation:pulse forKey:@"magicanAttentionFast"];
  CAKeyframeAnimation* slow = [CAKeyframeAnimation animationWithKeyPath:@"opacity"];
  slow.values = @[ @1, @0.45, @1, @1 ];
  slow.keyTimes = @[ @0, @0.125, @0.25, @1 ];
  slow.duration = 6.4;
  slow.repeatCount = FLT_MAX;
  slow.beginTime = [badge convertTime:CACurrentMediaTime() fromLayer:nil] + 20.0;
  [badge addAnimation:slow forKey:@"magicanAttentionSlow"];
}

void StatusIconMac::SetVisible(bool visible) {
  if (item_) {
    item_.visible = visible;
  }
}

void StatusIconMac::OnMenuStateChanged() {
  // Recreate menu to reflect changes to the menu model.
  CreateMenu(menu_model_);
}

bool StatusIconMac::HasStatusIconMenu() {
  return open_menu_with_secondary_click_ ? menu_model_ : menu_ != nil;
}

void StatusIconMac::OpenContextMenu() {
  if (!menu_model_ || !open_menu_with_secondary_click_) {
    return;
  }
  CreateMenu(menu_model_);
  NSStatusItem* status_item = item();
  [status_item.button performClick:nil];
  status_item.menu = nil;
}

void StatusIconMac::UpdatePlatformContextMenu(StatusIconMenuModel* model) {
  if (!model) {
    observation_.Reset();
    menu_model_ = nullptr;
    item_.menu = nil;
    menu_ = nil;
  } else if (open_menu_with_secondary_click_) {
    menu_model_ = model;
  } else {
    if (model != menu_model_) {
      observation_.Reset();
      observation_.Observe(model);
      menu_model_ = model;
    }
    CreateMenu(model);
  }
}

void StatusIconMac::CreateMenu(ui::MenuModel* model) {
  CHECK(model, base::NotFatalUntil::M162);
  menu_ = [[MenuControllerCocoa alloc] initWithModel:model
                                       isContextMenu:NO
                                            delegate:nil];
  item().menu = menu_.menu;
}
