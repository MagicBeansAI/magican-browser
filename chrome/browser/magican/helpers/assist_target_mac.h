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

// Window identity, then one focused element. The role check and the text
// read use that same element. A missing role is not verified. Browser and
// Finder stop before the element. Does not launch Finder.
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

// Previous clipboard. StageAndPaste posts Command-V to `bound.pid` only
// after the retained element is still focused and the change count is
// still the one clearContents returned. Restore writes the snapshot back
// only while that count still matches. A posted key is not proof of
// insertion. One transaction at a time, including across surface release.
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

  // True while a ticket still owns the pasteboard transaction. A new
  // surface must wait even though its own ticket count is zero.
  static bool TransactionOutstanding();

 private:
  struct Storage;
  explicit PasteboardTicket(std::unique_ptr<Storage> storage);

  std::unique_ptr<Storage> storage_;
  // Set only on the ticket StageAndPaste returns. The destructor ends
  // the transaction. A move clears it on the source.
  bool ends_transaction_ = false;
};

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_TARGET_MAC_H_
