// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/host_relay_session.h"

#include <unistd.h>

#include <optional>
#include <string>

#include "base/base64.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/files/scoped_temp_dir.h"
#include "base/posix/eintr_wrapper.h"
#include "base/test/bind.h"
#include "base/time/time.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

// Stands in for `docker`: checks the argv, plays the worker's side of one
// forbidden request, records the answer, then waits to be killed.
constexpr char kFakeCli[] =
    "#!/bin/sh\n"
    "[ \"$1\" = exec ] && [ \"$2\" = --interactive ] && [ \"$3\" = box ] &&\n"
    "  [ \"$4\" = /usr/bin/python3 ] && [ \"$5\" = -u ] && [ \"$6\" = -c ] ||\n"
    "  exit 3\n"
    "echo '{\"ready\":1}'\n"
    "echo '{\"method\":\"POST\",\"path\":\"/host/apps/x\",\"body\":\"\"}'\n"
    "IFS= read -r answer\n"
    "printf '%s\\n' \"$answer\" > \"$(dirname \"$0\")/answer.tmp\"\n"
    "mv \"$(dirname \"$0\")/answer.tmp\" \"$(dirname \"$0\")/answer\"\n"
    "exec sleep 30\n";

constexpr char kForbidden[] =
    R"({"error":"route not available through container relay"})";

TEST(MagicanHostRelaySession, AnswersTheWorkerAndStopsOnWake) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath cli = dir.GetPath().Append("docker");
  const base::FilePath answer = dir.GetPath().Append("answer");
  ASSERT_TRUE(base::WriteFile(cli, kFakeCli));
  ASSERT_TRUE(base::SetPosixFilePermissions(cli, 0700));

  int wake[2] = {-1, -1};
  ASSERT_EQ(pipe(wake), 0);
  base::ScopedFD wake_read(wake[0]);
  base::ScopedFD wake_write(wake[1]);

  int targets = 0;
  const RelayTargetCallback target =
      base::BindLambdaForTesting([&]() -> std::optional<RelayTarget> {
        ++targets;
        // The 2 s recheck inside the session: once the answer is back,
        // wake the loop as browser shutdown does.
        if (base::PathExists(answer)) {
          const char byte = 0;
          EXPECT_EQ(HANDLE_EINTR(write(wake_write.get(), &byte, 1)), 1);
        }
        return RelayTarget(cli, "box");
      });

  const base::TimeTicks start = base::TimeTicks::Now();
  RunHostRelayLoop(wake_read.get(), target);
  EXPECT_LT(base::TimeTicks::Now() - start, base::Seconds(30));
  EXPECT_GE(targets, 2);

  std::string written;
  ASSERT_TRUE(base::ReadFileToString(answer, &written));
  EXPECT_EQ(written, "{\"status\":403,\"body\":\"" +
                         base::Base64Encode(kForbidden) + "\"}\n");
}

TEST(MagicanHostRelaySession, NoTargetIdlesUntilWoken) {
  int wake[2] = {-1, -1};
  ASSERT_EQ(pipe(wake), 0);
  base::ScopedFD wake_read(wake[0]);
  base::ScopedFD wake_write(wake[1]);
  int targets = 0;
  const RelayTargetCallback target =
      base::BindLambdaForTesting([&]() -> std::optional<RelayTarget> {
        ++targets;
        // Hang up the wake pipe: the loop must stop, not spin.
        wake_write.reset();
        return std::nullopt;
      });
  RunHostRelayLoop(wake_read.get(), target);
  EXPECT_EQ(targets, 1);
}

}  // namespace
}  // namespace magican::runtime
