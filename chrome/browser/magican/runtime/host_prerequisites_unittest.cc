// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/host_prerequisites.h"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

// Files that exist, all executable. An install adds its formula's files.
class FakeHostTools : public HostTools {
 public:
  FakeHostTools();
  ~FakeHostTools() override;

  bool IsFile(const base::FilePath& path) override {
    return files.contains(path.value());
  }
  bool IsExecutable(const base::FilePath& path) override {
    return IsFile(path);
  }
  std::optional<std::string> PathEnv() override { return path_env; }
  ToolResult InstallFormula(const base::FilePath& brew,
                            std::string_view formula) override {
    installs.emplace_back(formula);
    ToolResult result;
    result.launched = true;
    result.exit_code = fail ? 1 : 0;
    result.err = fail ? "Error: no bottle\nmore" : "";
    for (const std::string& file : provides[std::string(formula)]) {
      files.insert(file);
    }
    return result;
  }

  std::set<std::string> files;
  std::optional<std::string> path_env = "relative:/usr/bin:/bin";
  std::map<std::string, std::vector<std::string>> provides;
  std::vector<std::string> installs;
  bool fail = false;
};

FakeHostTools::FakeHostTools() = default;
FakeHostTools::~FakeHostTools() = default;

std::vector<std::string> Ids(const std::vector<HostPrerequisite>& list) {
  std::vector<std::string> ids;
  for (const HostPrerequisite& prerequisite : list) {
    ids.emplace_back(prerequisite.id);
  }
  return ids;
}

TEST(MagicanHostPrerequisites, ProfilesAreTheMacOsCatalog) {
  EXPECT_EQ(Ids(HostPrerequisitesFor(SetupPlacement::kManagedContainer)),
            (std::vector<std::string>{"homebrew", "python3"}));
  EXPECT_EQ(Ids(HostPrerequisitesFor(SetupPlacement::kNativeInstall)),
            (std::vector<std::string>{"homebrew", "python3", "node", "uv",
                                      "ripgrep"}));
  EXPECT_TRUE(HostPrerequisitesFor(SetupPlacement::kExistingLocal).empty());
  EXPECT_TRUE(HostPrerequisitesFor(SetupPlacement::kRemote).empty());
}

TEST(MagicanHostPrerequisites, BinariesComeFromPathOrHomebrew) {
  FakeHostTools tools;
  EXPECT_FALSE(HostBinaryExists(tools, "brew"));
  tools.files.insert("/usr/local/bin/brew");
  EXPECT_EQ(FindBrewPath(tools).value(), "/usr/local/bin/brew");
  tools.files.insert("/opt/homebrew/bin/brew");
  EXPECT_EQ(FindBrewPath(tools).value(), "/opt/homebrew/bin/brew");

  EXPECT_FALSE(HostBinaryExists(tools, "python3"));
  tools.files.insert("/bin/python3");
  EXPECT_EQ(FindProgramOnPath(tools, "python3").value(), "/bin/python3");
  EXPECT_TRUE(HostBinaryExists(tools, "python3"));
  // Relative PATH entries are skipped.
  tools.files.insert("relative/uv");
  EXPECT_FALSE(HostBinaryExists(tools, "uv"));
  tools.files.insert("/opt/homebrew/bin/uv");
  EXPECT_TRUE(HostBinaryExists(tools, "uv"));
  EXPECT_TRUE(FindProgramOnPath(tools, "/bin/python3").empty());
}

TEST(MagicanHostPrerequisites, PlanMarksWhatIsInstalled) {
  FakeHostTools tools;
  tools.files = {"/opt/homebrew/bin/brew", "/usr/bin/node"};
  const std::vector<HostPrerequisitePlanItem> plan =
      HostPrerequisitePlan(tools, SetupPlacement::kNativeInstall);
  ASSERT_EQ(plan.size(), 5u);
  EXPECT_TRUE(plan[0].installed);
  EXPECT_FALSE(plan[1].installed);
  // node needs npm too.
  EXPECT_EQ(plan[2].label, "Node.js and npm");
  EXPECT_FALSE(plan[2].installed);
}

TEST(MagicanHostPrerequisites, InstallsMissingFormulasInOrder) {
  FakeHostTools tools;
  tools.files = {"/opt/homebrew/bin/brew", "/bin/python3"};
  tools.provides["node"] = {"/opt/homebrew/bin/node", "/opt/homebrew/bin/npm"};
  tools.provides["uv"] = {"/opt/homebrew/bin/uv"};
  tools.provides["ripgrep"] = {"/opt/homebrew/bin/rg"};
  std::vector<std::pair<double, std::string>> steps;
  const auto result = InstallHostPrerequisites(
      tools, SetupPlacement::kNativeInstall,
      [&steps](double progress, std::string_view message) {
        steps.emplace_back(progress, std::string(message));
      });
  ASSERT_TRUE(result.has_value()) << result.error();
  EXPECT_EQ(tools.installs,
            (std::vector<std::string>{"node", "uv", "ripgrep"}));
  ASSERT_EQ(steps.size(), 3u);
  EXPECT_DOUBLE_EQ(steps[0].first, 0.06 + 2.0 / 5.0 * 0.08);
  EXPECT_EQ(steps[0].second, "Installing Node.js and npm…");

  // Nothing missing: no install and no progress.
  steps.clear();
  ASSERT_TRUE(InstallHostPrerequisites(tools, SetupPlacement::kNativeInstall,
                                       [&steps](double p, std::string_view m) {
                                         steps.emplace_back(p, std::string(m));
                                       })
                  .has_value());
  EXPECT_TRUE(steps.empty());
}

TEST(MagicanHostPrerequisites, InstallFailuresSayWhich) {
  auto ignore = [](double, std::string_view) {};
  FakeHostTools no_brew;
  EXPECT_EQ(InstallHostPrerequisites(no_brew, SetupPlacement::kManagedContainer,
                                     ignore)
                .error(),
            kHomebrewRequired);

  FakeHostTools failing;
  failing.files = {"/opt/homebrew/bin/brew"};
  failing.fail = true;
  EXPECT_EQ(InstallHostPrerequisites(failing, SetupPlacement::kManagedContainer,
                                     ignore)
                .error(),
            "Could not install Python 3: Error: no bottle");

  FakeHostTools partial;
  partial.files = {"/opt/homebrew/bin/brew"};
  EXPECT_EQ(InstallHostPrerequisites(partial, SetupPlacement::kManagedContainer,
                                     ignore)
                .error(),
            "Python 3 installation completed, but these programs are still "
            "unavailable: python3");
}

}  // namespace
}  // namespace magican::runtime
