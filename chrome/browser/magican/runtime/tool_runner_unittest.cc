// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/tool_runner.h"

#include "base/files/file_path.h"
#include "base/time/time.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

constexpr char kShell[] = "/bin/sh";

TEST(MagicanToolRunner, ReadsStdoutAndStderrApartWithTheExitCode) {
  const ToolResult result =
      RunTool(base::FilePath(kShell), {"-c", "echo out; echo err 1>&2; exit 3"},
              base::Seconds(30));
  EXPECT_TRUE(result.launched);
  EXPECT_FALSE(result.timed_out);
  EXPECT_EQ(result.exit_code, 3);
  EXPECT_EQ(result.out, "out\n");
  EXPECT_EQ(result.err, "err\n");
  EXPECT_FALSE(result.success());
  EXPECT_EQ(FirstErrorLine(result), "err");
}

TEST(MagicanToolRunner, DashArgumentsStayArguments) {
  const ToolResult result =
      RunTool(base::FilePath(kShell), {"-c", "echo \"$1\"", "sh", "-k"},
              base::Seconds(30));
  EXPECT_TRUE(result.success());
  EXPECT_EQ(result.out, "-k\n");
}

TEST(MagicanToolRunner, TheWatchdogKillsAHungChild) {
  const base::TimeTicks start = base::TimeTicks::Now();
  const ToolResult result =
      RunTool(base::FilePath("/bin/sleep"), {"30"}, base::Milliseconds(200));
  EXPECT_TRUE(result.launched);
  EXPECT_TRUE(result.timed_out);
  EXPECT_FALSE(result.success());
  EXPECT_LT(base::TimeTicks::Now() - start, base::Seconds(20));
}

TEST(MagicanToolRunner, OutputIsCapped) {
  const ToolResult result =
      RunTool(base::FilePath(kShell), {"-c", "yes | head -c 100000"},
              base::Seconds(30), /*max_output=*/10);
  EXPECT_TRUE(result.success());
  EXPECT_EQ(result.out, "y\ny\ny\ny\ny\n");
}

TEST(MagicanToolRunner, OnlyAbsoluteProgramsRun) {
  EXPECT_FALSE(
      RunTool(base::FilePath("sh"), {"-c", "true"}, base::Seconds(5)).launched);
  EXPECT_FALSE(
      RunTool(base::FilePath(), {"-c", "true"}, base::Seconds(5)).launched);
}

TEST(MagicanToolRunner, FirstLineSkipsBlankLines) {
  EXPECT_EQ(FirstLine("\n  \r\n  first  \nsecond"), "first");
  EXPECT_EQ(FirstLine(""), "");
  ToolResult stdout_only;
  stdout_only.out = "\nfrom stdout\n";
  EXPECT_EQ(FirstErrorLine(stdout_only), "from stdout");
}

}  // namespace
}  // namespace magican::runtime
