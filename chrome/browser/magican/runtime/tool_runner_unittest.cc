// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/tool_runner.h"

#include <errno.h>
#include <signal.h>
#include <sys/types.h>

#include <string>

#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/threading/platform_thread.h"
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

TEST(MagicanToolRunner, RunsInTheGivenDirectoryWithAddedEnvironment) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  ToolOptions options;
  options.current_directory = dir.GetPath();
  options.environment["MAGICAN_TOOL_RUNNER_TEST"] = "set";
  const ToolResult result =
      RunToolWith(base::FilePath(kShell),
                  {"-c", "pwd -P; echo \"$MAGICAN_TOOL_RUNNER_TEST\""},
                  base::Seconds(30), options);
  ASSERT_TRUE(result.success());
  const base::FilePath real = base::MakeAbsoluteFilePath(dir.GetPath());
  EXPECT_EQ(result.out, real.value() + "\nset\n");
}

TEST(MagicanToolRunner, LoggedToolAppendsBothStreamsAndBeats) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath log = dir.GetPath().AppendASCII("run.log");
  ASSERT_TRUE(base::WriteFile(log, "before\n"));
  base::File file(log, base::File::FLAG_OPEN | base::File::FLAG_APPEND);
  ASSERT_TRUE(file.IsValid());
  int beats = 0;
  const ToolResult result = RunLoggedTool(
      base::FilePath(kShell), {"-c", "echo out; echo err 1>&2; exit 4"},
      base::Seconds(30), ToolOptions(), file.GetPlatformFile(),
      base::Seconds(10), [&beats](base::TimeDelta) { ++beats; });
  file.Close();
  EXPECT_TRUE(result.launched);
  EXPECT_FALSE(result.timed_out);
  EXPECT_EQ(result.exit_code, 4);
  EXPECT_TRUE(result.out.empty());
  // One beat at once, as tokio's first interval tick.
  EXPECT_EQ(beats, 1);
  std::string contents;
  ASSERT_TRUE(base::ReadFileToString(log, &contents));
  EXPECT_EQ(contents, "before\nout\nerr\n");
}

TEST(MagicanToolRunner, LoggedToolKillsItsWholeGroupAfterTheTimeout) {
  base::ScopedTempDir dir;
  ASSERT_TRUE(dir.CreateUniqueTempDir());
  const base::FilePath log = dir.GetPath().AppendASCII("run.log");
  base::File file(log, base::File::FLAG_CREATE | base::File::FLAG_APPEND);
  ASSERT_TRUE(file.IsValid());
  const base::TimeTicks start = base::TimeTicks::Now();
  int beats = 0;
  // The child shell starts a grandchild in the same group and waits on it.
  const ToolResult result = RunLoggedTool(
      base::FilePath(kShell), {"-c", "/bin/sleep 30 & wait"},
      base::Milliseconds(300), ToolOptions(), file.GetPlatformFile(),
      base::Milliseconds(100), [&beats](base::TimeDelta) { ++beats; });
  EXPECT_TRUE(result.launched);
  EXPECT_TRUE(result.timed_out);
  EXPECT_GE(beats, 2);
  EXPECT_LT(base::TimeTicks::Now() - start, base::Seconds(20));
}

// True once `pid` is gone. A killed orphan is reaped by launchd, which
// adopts it, so this waits up to ten seconds.
bool GoneSoon(pid_t pid) {
  for (int i = 0; i < 200; ++i) {
    if (kill(pid, 0) != 0 && errno == ESRCH) {
      return true;
    }
    base::PlatformThread::Sleep(base::Milliseconds(50));
  }
  return false;
}

TEST(MagicanToolRunner, AGroupedToolLosesItsWholeGroupAfterTheTimeout) {
  ToolOptions options;
  options.new_process_group = true;
  // The grandchild keeps stdout open, so the run lasts until the timeout,
  // which leaves a loaded bot time to start it and print its pid (self r1
  // m3).
  const ToolResult result = RunToolWith(base::FilePath(kShell),
                                        {"-c", "/bin/sleep 30 & echo $!; wait"},
                                        base::Seconds(3), options);
  EXPECT_TRUE(result.launched);
  EXPECT_TRUE(result.timed_out);
  int grandchild = 0;
  ASSERT_TRUE(base::StringToInt(
      base::TrimWhitespaceASCII(result.out, base::TRIM_ALL), &grandchild));
  ASSERT_GT(grandchild, 1);
  EXPECT_TRUE(GoneSoon(static_cast<pid_t>(grandchild)));
}

}  // namespace
}  // namespace magican::runtime
