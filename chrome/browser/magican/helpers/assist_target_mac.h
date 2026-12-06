// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_TARGET_MAC_H_
#define CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_TARGET_MAC_H_

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "chrome/browser/magican/helpers/assist_target.h"

namespace magican::helpers {

// Process, bundle, and application name. No window and no focused element.
std::optional<FrontApp> ReadFrontIdentity();

// Window identity, then a security read, then text. Browser and Finder stop
// before the focused element. Text is read only after the role read
// verifies that the element is not secure. Does not launch Finder.
void CollectHotkeyTarget(FrontApp& front);

// Identity, window, and focused element, including a failed security read.
// No selected text and no value.
std::optional<FrontApp> ReadInsertionFocus();

// The chip poll. A disabled chip and hotkey-only return before any read.
// This process, the browser, the helper, and an excluded app return
// before the focused-text copy.
std::optional<FrontApp> ReadChipFrontmost(const ChipPolicy& policy);

// Finder Automation stays off the hotkey until the signed permission
// checkpoint. The helper has no Apple Events usage string or entitlement.
// This helper does not request Accessibility at startup.
std::vector<std::string> ReadFinderSelection();

// Previous clipboard. StageAndPaste posts Command-V to `bound.pid` only.
// Restore writes the snapshot back only while the pasteboard change count
// still matches the staged item. A posted key is not proof of insertion.
class PasteboardTicket {
 public:
  PasteboardTicket(PasteboardTicket&& other) noexcept;
  PasteboardTicket& operator=(PasteboardTicket&& other) noexcept;
  PasteboardTicket(const PasteboardTicket&) = delete;
  PasteboardTicket& operator=(const PasteboardTicket&) = delete;
  ~PasteboardTicket();

  // Empty text does not touch the pasteboard. A failed stage restores
  // only when this ticket still owns the board it just cleared.
  static std::optional<PasteboardTicket> StageAndPaste(
      std::string_view text,
      const InsertionTarget& bound);

  void Restore();

 private:
  struct Storage;
  explicit PasteboardTicket(std::unique_ptr<Storage> storage);

  std::unique_ptr<Storage> storage_;
};

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_TARGET_MAC_H_
