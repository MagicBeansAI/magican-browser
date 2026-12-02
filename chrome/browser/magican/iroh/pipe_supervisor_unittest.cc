// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/iroh/pipe_supervisor.h"

#include "base/test/mock_callback.h"
#include "base/test/task_environment.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::iroh {
namespace {

TEST(PipeSupervisorTest, StopAnswersPendingIdentityExactlyOnce) {
  base::test::TaskEnvironment tasks(
      base::test::TaskEnvironment::ThreadPoolExecutionMode::QUEUED);
  base::MockOnceCallback<void(std::string, std::string)> reply;
  PipeSupervisor supervisor;
  EXPECT_CALL(reply, Run("", "helper_cancelled")).Times(1);
  supervisor.GetIdentity(/*provision=*/true, reply.Get());
  supervisor.Stop();
  supervisor.Stop();
  tasks.RunUntilIdle();
}

TEST(PipeSupervisorTest, DestructionAnswersPendingIdentityExactlyOnce) {
  base::test::TaskEnvironment tasks(
      base::test::TaskEnvironment::ThreadPoolExecutionMode::QUEUED);
  base::MockOnceCallback<void(std::string, std::string)> reply;
  EXPECT_CALL(reply, Run("", "helper_cancelled")).Times(1);
  {
    PipeSupervisor supervisor;
    supervisor.GetIdentity(/*provision=*/false, reply.Get());
  }
  tasks.RunUntilIdle();
}

}  // namespace
}  // namespace magican::iroh
