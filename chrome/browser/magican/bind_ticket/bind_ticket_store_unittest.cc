// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/bind_ticket/bind_ticket_store.h"

#include <cstdint>
#include <string>

#include "base/time/time.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican {
namespace {

constexpr int kProfileA = 1;
constexpr int kProfileB = 2;

BindTicketDocument Doc(int64_t navigation_id = 7,
                       const char* origin = "https://a.example") {
  return BindTicketDocument{navigation_id, origin};
}

TEST(MagicanBindTicketStoreTest, ATicketBindsItsTabOnce) {
  BindTicketStore store;
  const base::TimeTicks t0 = base::TimeTicks() + base::Seconds(100);
  const std::string ticket = store.Mint(42, &kProfileA, Doc(), t0);
  ASSERT_EQ(BindTicketStore::kTicketLength, ticket.size());
  for (char c : ticket) {
    EXPECT_TRUE((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')) << ticket;
  }
  EXPECT_TRUE(
      store.Consume(ticket, 42, &kProfileA, Doc(), t0 + base::Seconds(1)));
  // Single use.
  EXPECT_FALSE(
      store.Consume(ticket, 42, &kProfileA, Doc(), t0 + base::Seconds(2)));
}

TEST(MagicanBindTicketStoreTest, RefusesAnotherTabProfileOrAnExpiredTicket) {
  BindTicketStore store;
  const base::TimeTicks t0 = base::TimeTicks() + base::Seconds(100);
  // Another tab: refused, and the ticket is gone.
  std::string ticket = store.Mint(42, &kProfileA, Doc(), t0);
  EXPECT_FALSE(store.Consume(ticket, 7, &kProfileA, Doc(), t0));
  EXPECT_FALSE(store.Consume(ticket, 42, &kProfileA, Doc(), t0));
  // Another profile.
  ticket = store.Mint(42, &kProfileA, Doc(), t0);
  EXPECT_FALSE(store.Consume(ticket, 42, &kProfileB, Doc(), t0));
  // Expired.
  ticket = store.Mint(42, &kProfileA, Doc(), t0);
  EXPECT_FALSE(
      store.Consume(ticket, 42, &kProfileA, Doc(),
                    t0 + BindTicketStore::kLifetime + base::Milliseconds(1)));
  // At the limit it still counts.
  ticket = store.Mint(42, &kProfileA, Doc(), t0);
  EXPECT_TRUE(store.Consume(ticket, 42, &kProfileA, Doc(),
                            t0 + BindTicketStore::kLifetime));
}

// C1, 1 Dec 04:25: the ticket is for the document the tab showed at the
// click; once the tab shows another one it no longer binds.
TEST(MagicanBindTicketStoreTest, RefusesAnotherDocument) {
  BindTicketStore store;
  const base::TimeTicks t0 = base::TimeTicks() + base::Seconds(100);
  std::string ticket = store.Mint(42, &kProfileA, Doc(7), t0);
  EXPECT_FALSE(store.Consume(ticket, 42, &kProfileA, Doc(8), t0));
  ticket = store.Mint(42, &kProfileA, Doc(7), t0);
  EXPECT_FALSE(
      store.Consume(ticket, 42, &kProfileA, Doc(7, "https://b.example"), t0));
  // An initial empty document never matches.
  ticket = store.Mint(42, &kProfileA, Doc(0), t0);
  EXPECT_FALSE(store.Consume(ticket, 42, &kProfileA, Doc(0), t0));
  // The same document, after same-document navigations, still binds.
  ticket = store.Mint(42, &kProfileA, Doc(7), t0);
  EXPECT_TRUE(store.Consume(ticket, 42, &kProfileA, Doc(7), t0));
}

TEST(MagicanBindTicketStoreTest, RefusesMalformedRevokedAndUnknownTickets) {
  BindTicketStore store;
  const base::TimeTicks t0 = base::TimeTicks() + base::Seconds(100);
  const std::string ticket = store.Mint(42, &kProfileA, Doc(), t0);
  EXPECT_FALSE(store.Consume("", 42, &kProfileA, Doc(), t0));
  EXPECT_FALSE(store.Consume("ABC", 42, &kProfileA, Doc(), t0));
  std::string upper = ticket;
  for (char& c : upper) {
    if (c >= 'a' && c <= 'f') {
      c = static_cast<char>(c - 'a' + 'A');
    }
  }
  if (upper != ticket) {
    EXPECT_FALSE(store.Consume(upper, 42, &kProfileA, Doc(), t0));
  }
  EXPECT_FALSE(store.Consume(std::string(32, '0'), 42, &kProfileA, Doc(), t0));
  store.Revoke(ticket);
  EXPECT_FALSE(store.Consume(ticket, 42, &kProfileA, Doc(), t0));
}

// swap-X3-C2-bindticket-r1, Important 2: when full, a new mint is refused;
// tickets already handed out stay valid.
TEST(MagicanBindTicketStoreTest, RefusesNewTicketsWhenFull) {
  BindTicketStore store;
  const base::TimeTicks t0 = base::TimeTicks() + base::Seconds(100);
  const std::string first = store.Mint(1, &kProfileA, Doc(), t0);
  for (size_t i = 1; i < BindTicketStore::kMaxOutstanding; ++i) {
    EXPECT_FALSE(store.Mint(2, &kProfileA, Doc(), t0).empty());
  }
  EXPECT_TRUE(store.Mint(3, &kProfileA, Doc(), t0).empty());
  EXPECT_EQ(BindTicketStore::kMaxOutstanding, store.outstanding_for_testing());
  EXPECT_TRUE(store.Consume(first, 1, &kProfileA, Doc(), t0));
  // A slot freed by use or expiry takes a new ticket.
  EXPECT_FALSE(store.Mint(3, &kProfileA, Doc(), t0).empty());
  EXPECT_FALSE(store
                   .Mint(3, &kProfileA, Doc(),
                         t0 + BindTicketStore::kLifetime + base::Seconds(1))
                   .empty());
}

}  // namespace
}  // namespace magican
