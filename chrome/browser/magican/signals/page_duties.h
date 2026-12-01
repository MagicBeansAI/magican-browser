// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SIGNALS_PAGE_DUTIES_H_
#define CHROME_BROWSER_MAGICAN_SIGNALS_PAGE_DUTIES_H_

namespace magican::signals {

// The duties one bound document serves, as its PageSignalsHost checks them:
// the ones its scripts started with, less any that an extension took over
// since. No //content, so unit tests build it alone. UI thread.
class PageDuties {
 public:
  PageDuties(bool ambient, bool whatsapp);
  PageDuties(const PageDuties&) = delete;
  PageDuties& operator=(const PageDuties&) = delete;
  ~PageDuties();

  bool ambient() const { return ambient_; }
  bool whatsapp() const { return whatsapp_; }
  bool any() const { return ambient_ || whatsapp_; }

  // An enabled extension now declares the content script of each duty
  // marked dormant. That duty stops for this document: its script keeps
  // running until the page navigates, but nothing it reports is taken and
  // nothing is applied to it. The other duty keeps its script and
  // endpoints. A duty that stopped does not restart on the same document
  // (no late injection, design-P1signals §2).
  void StandDown(bool ambient_dormant, bool whatsapp_dormant);

 private:
  bool ambient_;
  bool whatsapp_;
};

}  // namespace magican::signals

#endif  // CHROME_BROWSER_MAGICAN_SIGNALS_PAGE_DUTIES_H_
