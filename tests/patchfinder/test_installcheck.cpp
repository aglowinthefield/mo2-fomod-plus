#include "../../patchfinder/lib/InstallCheck.h"

#include <gtest/gtest.h>

namespace {
// Nexus page 10 has a main file (1) and a patches file (2).
DownloadRecord mainFile(bool installed = true)
{
  return { "Midwood Isle-10-1-0.7z", 10, 1, "Midwood Isle", 1, installed, false };
}
DownloadRecord patchesFile()
{
  return { "Midwood Isle Patches-10-1-0.7z", 10, 2, "Midwood Isle Patches", 3, true, false };
}
} // namespace

TEST(InstallCheck, ModWithFilesOfTwoDifferentNexusFilesIsMerged)
{
  const std::vector<InstalledMod> mods { { "Midwood Isle", "Midwood Isle Patches-10-1-0.7z", { { 10, 1 }, { 10, 2 } } } };
  const auto issues = findInstallIssues(mods, { mainFile(), patchesFile() });
  ASSERT_EQ(issues.size(), 1);
  EXPECT_EQ(issues[0].kind, InstallIssueKind::Merged);
  EXPECT_EQ(issues[0].modName, "Midwood Isle");
  EXPECT_EQ(issues[0].files, (std::vector<std::string> { "Midwood Isle", "Midwood Isle Patches" }));
}

TEST(InstallCheck, ModThatReplacedAnotherFileOfItsPageIsReported)
{
  // The patches archive was installed over the main mod with "Replace": MO2 lists only the patches file.
  const std::vector<InstalledMod> mods { { "Midwood Isle", "Midwood Isle Patches-10-1-0.7z", { { 10, 2 } } } };
  const auto issues = findInstallIssues(mods, { mainFile(), patchesFile() });
  ASSERT_EQ(issues.size(), 1);
  EXPECT_EQ(issues[0].kind, InstallIssueKind::Replaced);
  EXPECT_EQ(issues[0].modName, "Midwood Isle");
  EXPECT_EQ(issues[0].files, (std::vector<std::string> { "Midwood Isle", "Midwood Isle Patches" }));
  EXPECT_EQ(issues[0].archives,
      (std::vector<std::string> { "Midwood Isle-10-1-0.7z", "Midwood Isle Patches-10-1-0.7z" }));
}

TEST(InstallCheck, CorrectSetupsAreNotReported)
{
  // Each file in its own mod.
  const std::vector<InstalledMod> apart { { "Midwood Isle", "Midwood Isle-10-1-0.7z", { { 10, 1 } } },
    { "Midwood Isle Patches", "Midwood Isle Patches-10-1-0.7z", { { 10, 2 } } } };
  EXPECT_TRUE(findInstallIssues(apart, { mainFile(), patchesFile() }).empty());

  // An update of the same Nexus file (same file name) that replaced the older version.
  DownloadRecord newer { "Midwood Isle-10-1-1.7z", 10, 3, "Midwood Isle", 1, true, false };
  const std::vector<InstalledMod> updated { { "Midwood Isle", "Midwood Isle-10-1-1.7z", { { 10, 3 } } } };
  EXPECT_TRUE(findInstallIssues(updated, { mainFile(), newer }).empty());

  // An "Update" file (Nexus category 2) merged into the main file, as its author intends.
  DownloadRecord update { "Midwood Isle Hotfix-10-1-2.7z", 10, 4, "Midwood Isle Hotfix", 2, true, false };
  const std::vector<InstalledMod> merged { { "Midwood Isle", "Midwood Isle Hotfix-10-1-2.7z", { { 10, 1 }, { 10, 4 } } } };
  EXPECT_TRUE(findInstallIssues(merged, { mainFile(), update }).empty());

  // A download that MO2 marks as not installed, or that was removed with its mod.
  const std::vector<InstalledMod> onlyPatches { { "Patches", "Midwood Isle Patches-10-1-0.7z", { { 10, 2 } } } };
  EXPECT_TRUE(findInstallIssues(onlyPatches, { mainFile(false), patchesFile() }).empty());
  auto uninstalled        = mainFile();
  uninstalled.uninstalled = true;
  EXPECT_TRUE(findInstallIssues(onlyPatches, { uninstalled, patchesFile() }).empty());
}

TEST(InstallCheck, IssueKeyChangesWithTheFilesOfTheMod)
{
  const std::vector<InstalledMod> mods { { "Midwood Isle", "", { { 10, 1 }, { 10, 2 } } } };
  const auto first = findInstallIssues(mods, { mainFile(), patchesFile() });
  DownloadRecord third { "Extra-10-1-0.7z", 10, 5, "Extra", 3, true, false };
  const std::vector<InstalledMod> more { { "Midwood Isle", "", { { 10, 1 }, { 10, 2 }, { 10, 5 } } } };
  const auto second = findInstallIssues(more, { mainFile(), patchesFile(), third });
  ASSERT_EQ(first.size(), 1);
  ASSERT_EQ(second.size(), 1);
  EXPECT_NE(first[0].key, second[0].key);
}
