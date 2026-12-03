// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/bind_ticket/bind_ticket_store.h"

#include <array>
#include <utility>

#include "base/containers/span.h"
#include "base/no_destructor.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "crypto/random.h"
#include "crypto/secure_util.h"

namespace magican {

namespace {

bool IsWellFormed(std::string_view ticket) {
  if (ticket.size() != BindTicketStore::kTicketLength) {
    return false;
  }
  for (char c : ticket) {
    if (!base::IsAsciiDigit(c) && !(c >= 'a' && c <= 'f')) {
      return false;
    }
  }
  return true;
}

}  // namespace

BindTicketStore::BindTicketStore() = default;
BindTicketStore::~BindTicketStore() = default;

std::string BindTicketStore::Mint(int tab_id,
                                  const void* profile_key,
                                  BindTicketDocument document,
                                  base::TimeTicks now) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Purge(now);
  if (entries_.size() >= kMaxOutstanding) {
    return std::string();
  }
  const std::array<uint8_t, kTicketLength / 2> bytes =
      crypto::RandBytesAsArray<kTicketLength / 2>();
  std::string ticket = base::HexEncodeLower(bytes);
  entries_.push_back(Entry{ticket, tab_id,
                           reinterpret_cast<uintptr_t>(profile_key),
                           std::move(document), now});
  return ticket;
}

bool BindTicketStore::Consume(std::string_view ticket,
                              int tab_id,
                              const void* profile_key,
                              const BindTicketDocument& document,
                              base::TimeTicks now) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Purge(now);
  if (!IsWellFormed(ticket)) {
    return false;
  }
  const size_t index = Find(ticket);
  if (index == entries_.size()) {
    return false;
  }
  const Entry entry = std::move(entries_[index]);
  entries_.erase(entries_.begin() + static_cast<ptrdiff_t>(index));
  // A document with no committing navigation (an initial empty document)
  // never matches.
  return entry.tab_id == tab_id &&
         entry.profile_key == reinterpret_cast<uintptr_t>(profile_key) &&
         entry.document.navigation_id != 0 && entry.document == document;
}

void BindTicketStore::Revoke(std::string_view ticket) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!IsWellFormed(ticket)) {
    return;
  }
  const size_t index = Find(ticket);
  if (index != entries_.size()) {
    entries_.erase(entries_.begin() + static_cast<ptrdiff_t>(index));
  }
}

void BindTicketStore::RevokeTab(int tab_id, const void* profile_key) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  std::erase_if(entries_, [tab_id, profile_key](const Entry& entry) {
    return entry.tab_id == tab_id &&
           entry.profile_key == reinterpret_cast<uintptr_t>(profile_key);
  });
}

void BindTicketStore::Purge(base::TimeTicks now) {
  std::erase_if(entries_, [now](const Entry& entry) {
    return now - entry.minted > kLifetime;
  });
}

size_t BindTicketStore::Find(std::string_view ticket) const {
  size_t found = entries_.size();
  for (size_t i = 0; i < entries_.size(); ++i) {
    if (crypto::SecureMemEqual(base::as_byte_span(entries_[i].ticket),
                               base::as_byte_span(ticket))) {
      found = i;
    }
  }
  return found;
}

BindTicketStore& GetBindTicketStore() {
  static base::NoDestructor<BindTicketStore> store;
  return *store;
}

}  // namespace magican
