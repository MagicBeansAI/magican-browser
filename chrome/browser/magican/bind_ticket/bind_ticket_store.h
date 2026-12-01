// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_BIND_TICKET_BIND_TICKET_STORE_H_
#define CHROME_BROWSER_MAGICAN_BIND_TICKET_BIND_TICKET_STORE_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "base/sequence_checker.h"
#include "base/time/time.h"

namespace magican {

// One-time tickets that carry the user's consent from the side panel to
// Magican.bindTab (contract v1 §4.6, amendment 7; C1, 1 Dec 03:50). The
// panel coordinator mints one on a trusted user activation in the panel for
// the window's active tab; Magician passes it back in bindTab, which
// consumes it. A ticket is 128 random bits as 32 lowercase hex characters,
// single use, valid for kLifetime, and bound to one tab id and one profile.
// Never logged. UI thread.
class BindTicketStore {
 public:
  static constexpr base::TimeDelta kLifetime = base::Seconds(60);
  // Oldest tickets are dropped beyond this many outstanding.
  static constexpr size_t kMaxOutstanding = 16;
  static constexpr size_t kTicketLength = 32;

  BindTicketStore();
  BindTicketStore(const BindTicketStore&) = delete;
  BindTicketStore& operator=(const BindTicketStore&) = delete;
  ~BindTicketStore();

  // A new ticket for `tab_id` in the profile identified by `profile_key`
  // (the Profile's address; compared, never dereferenced).
  std::string Mint(int tab_id, const void* profile_key, base::TimeTicks now);

  // True at most once per ticket: it was minted for `tab_id` and
  // `profile_key`, is unused and unexpired. A presented ticket that matches
  // a stored one is removed whatever the outcome, so it cannot be retried.
  bool Consume(std::string_view ticket,
               int tab_id,
               const void* profile_key,
               base::TimeTicks now);

  // Forgets `ticket`, if stored (the active tab changed before it was used).
  void Revoke(std::string_view ticket);

  size_t outstanding_for_testing() const { return entries_.size(); }

 private:
  struct Entry {
    std::string ticket;
    int tab_id;
    uintptr_t profile_key;
    base::TimeTicks minted;
  };

  void Purge(base::TimeTicks now);
  // Index of the stored entry equal to `ticket` (constant-time compare per
  // entry), or entries_.size().
  size_t Find(std::string_view ticket) const;

  std::vector<Entry> entries_;
  SEQUENCE_CHECKER(sequence_checker_);
};

// The browser's one store. UI thread.
BindTicketStore& GetBindTicketStore();

}  // namespace magican

#endif  // CHROME_BROWSER_MAGICAN_BIND_TICKET_BIND_TICKET_STORE_H_
