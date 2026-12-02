// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/read_coalescer.h"

#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/values.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

using Coalescer = ReadCoalescer<base::Value>;

// Records each answer as "<who>:<value>".
Coalescer::Callback Record(std::vector<std::string>* answers, std::string who) {
  return base::BindOnce(
      [](std::vector<std::string>* answers, std::string who,
         base::Value value) {
        answers->push_back(who + ":" + value.GetString());
      },
      answers, std::move(who));
}

TEST(MagicanReadCoalescer, OnlyTheFirstCallerStartsARead) {
  Coalescer reads;
  std::vector<std::string> answers;
  EXPECT_FALSE(reads.in_flight());
  EXPECT_TRUE(reads.Join(Record(&answers, "a")));
  EXPECT_TRUE(reads.in_flight());
  EXPECT_FALSE(reads.Join(Record(&answers, "b")));
  EXPECT_FALSE(reads.Join(Record(&answers, "c")));
  EXPECT_TRUE(answers.empty());

  reads.Finish(base::Value("one"));
  EXPECT_EQ(answers, (std::vector<std::string>{"a:one", "b:one", "c:one"}));
  EXPECT_FALSE(reads.in_flight());

  // The next caller starts a new read.
  EXPECT_TRUE(reads.Join(Record(&answers, "d")));
  reads.Finish(base::Value("two"));
  EXPECT_EQ(answers.back(), "d:two");
  EXPECT_FALSE(reads.in_flight());
}

TEST(MagicanReadCoalescer, AbandonDropsTheWaitersAndEndsTheRead) {
  Coalescer reads;
  std::vector<std::string> answers;
  EXPECT_TRUE(reads.Join(Record(&answers, "a")));
  EXPECT_FALSE(reads.Join(Record(&answers, "b")));
  reads.Abandon();
  EXPECT_FALSE(reads.in_flight());
  EXPECT_TRUE(answers.empty());
  EXPECT_TRUE(reads.Join(Record(&answers, "c")));
}

TEST(MagicanReadCoalescer, FinishWithNoWaiterAnswersNoOne) {
  Coalescer reads;
  reads.Finish(base::Value("late"));
  EXPECT_FALSE(reads.in_flight());
}

// A caller that asks again from its answer starts a new read; the old
// answer is not given to it.
TEST(MagicanReadCoalescer, JoiningFromAnAnswerStartsANewRead) {
  Coalescer reads;
  std::vector<std::string> answers;
  bool started_again = false;
  EXPECT_TRUE(reads.Join(base::BindOnce(
      [](Coalescer* reads, std::vector<std::string>* answers,
         bool* started_again, base::Value value) {
        answers->push_back("a:" + value.GetString());
        *started_again = reads->Join(Record(answers, "again"));
      },
      &reads, &answers, &started_again)));
  reads.Finish(base::Value("one"));
  EXPECT_TRUE(started_again);
  EXPECT_EQ(answers, (std::vector<std::string>{"a:one"}));
  EXPECT_TRUE(reads.in_flight());
  reads.Finish(base::Value("two"));
  EXPECT_EQ(answers, (std::vector<std::string>{"a:one", "again:two"}));
}

}  // namespace
}  // namespace magican::runtime
