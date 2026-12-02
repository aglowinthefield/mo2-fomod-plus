#include "FOMODData/InstallTarget.h"

#include <gtest/gtest.h>

TEST(InstallTarget, SameNexusFileIsTheSameFile)
{
  EXPECT_EQ(compareFiles({ 5, "Midwood Isle", "" }, { 5, "Something else", "" }), SameFile::Yes);
}

TEST(InstallTarget, NewerVersionOfTheSameFileIsTheSameFile)
{
  // Version numbers in the names do not count.
  EXPECT_EQ(compareFiles({ 1, "Midwood Isle 1.2", "" }, { 3, "Midwood Isle v1.3", "" }), SameFile::Yes);
  // Equal FOMOD names are enough when the Nexus file names differ.
  EXPECT_EQ(compareFiles({ 1, "Main File", "Midwood Isle" }, { 3, "Main", "Midwood Isle" }), SameFile::Yes);
}

TEST(InstallTarget, OtherFileOfThePageIsNotTheSameFile)
{
  EXPECT_EQ(compareFiles({ 1, "Midwood Isle", "Midwood Isle" }, { 2, "Midwood Isle Patches", "Midwood Isle Patches" }),
      SameFile::No);
  EXPECT_EQ(compareFiles({ 0, "", "Midwood Isle" }, { 0, "", "Midwood Isle Patches" }), SameFile::No);
}

TEST(InstallTarget, NothingToCompareIsUnknown)
{
  EXPECT_EQ(compareFiles({ 0, "", "" }, { 2, "Midwood Isle Patches", "Patches" }), SameFile::Unknown);
  EXPECT_EQ(compareFiles({ 0, "Midwood Isle", "" }, { 0, "", "Patches" }), SameFile::Unknown);
}

TEST(InstallTarget, NameForAnotherFileOfThePage)
{
  // The Nexus file name, with the page name in front when it does not have it.
  EXPECT_EQ(nameForNewMod({ 2, "Midwood Isle Patches", "X" }, "Midwood Isle"), "Midwood Isle Patches");
  EXPECT_EQ(nameForNewMod({ 2, "Patches", "X" }, "Midwood Isle"), "Midwood Isle - Patches");
  // Without a Nexus file name: the FOMOD name.
  EXPECT_EQ(nameForNewMod({ 0, "", "Midwood Isle Patches" }, "Midwood Isle"), "Midwood Isle Patches");
  EXPECT_EQ(nameForNewMod({ 0, "", "" }, "Midwood Isle"), "");
}
