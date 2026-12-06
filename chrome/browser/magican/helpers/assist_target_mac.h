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

// nullopt when this process is not Accessibility-trusted. Does not read
// the focused element's text for the browser bundle.
std::optional<FrontApp> ReadFrontmostApp();

// The chip poll. This process and the browser return before any window or
// element query, so a background tick does not touch the web view.
std::optional<FrontApp> ReadChipFrontmost();

// Bounded Finder selection. Empty on denial, timeout, or no selection.
std::vector<std::string> ReadFinderSelection();

// Frontmost app name, window title, and focused role. No element text.
struct FrontNames {
  std::string app;
  std::string window_title;
  std::string role;
  std::string subrole;
};

std::optional<FrontNames> ReadFrontNames();

// Previous clipboard. StageAndPaste synthesizes Command-V and keeps the
// snapshot. Restore runs after the focused app has had time to paste.
// Destroying a ticket restores it.
class PasteboardTicket {
 public:
  PasteboardTicket(PasteboardTicket&& other) noexcept;
  PasteboardTicket& operator=(PasteboardTicket&& other) noexcept;
  PasteboardTicket(const PasteboardTicket&) = delete;
  PasteboardTicket& operator=(const PasteboardTicket&) = delete;
  ~PasteboardTicket();

  // Empty text does not touch the pasteboard. A failed stage restores.
  static std::optional<PasteboardTicket> StageAndPaste(std::string_view text);

  void Restore();

 private:
  struct Storage;
  explicit PasteboardTicket(std::unique_ptr<Storage> storage);

  std::unique_ptr<Storage> storage_;
};

}  // namespace magican::helpers

#endif  // CHROME_BROWSER_MAGICAN_HELPERS_ASSIST_TARGET_MAC_H_
