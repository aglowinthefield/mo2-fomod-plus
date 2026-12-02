#include "FOMODData/OptionFiles.h"

#include <gtest/gtest.h>

namespace {
FileFacts fakeFacts(const std::string& file)
{
  if (file == "ccbgssse001-fish.esm")
    return { FileState::Active, "Creation Club" };
  if (file == "Immersive Armors.esp")
    return { FileState::Inactive, "Immersive Armors" };
  return { FileState::NotInstalled, "" };
}

bool contains(const std::string& text, const std::string& part)
{
  return text.find(part) != std::string::npos;
}
} // namespace

TEST(OptionFiles, CreationClubNamesAreKnownByTheirPattern)
{
  EXPECT_TRUE(isCreationClubName("ccBGSSSE001-Fish.esm"));
  EXPECT_TRUE(isCreationClubName("cckrtsse001_altar.esl"));
  EXPECT_TRUE(isCreationClubName("ccBGSFO4001-PipBoy(Black).esl"));
  EXPECT_FALSE(isCreationClubName("ccor.esp"));
  EXPECT_FALSE(isCreationClubName("Immersive Armors.esp"));
}

TEST(OptionFiles, ConditionFilesAreListedOnceWithTheirWantedState)
{
  StoredDependencies nested { "And", { { "data\\ccbgssse001-fish.esm", "Active" } }, {}, {} };
  StoredDependencies top { "Or", { { "ccBGSSSE001-Fish.esm", "Active" }, { "Immersive Armors.esp", "Inactive" } },
    {}, { nested } };
  const FomodOption option("Fishing", "", {}, "", "", SelectionState::Available, { { "Recommended", top } });

  const auto files = conditionFiles(option);
  ASSERT_EQ(files.size(), 2);
  EXPECT_EQ(files[0].file, "ccBGSSSE001-Fish.esm");
  EXPECT_EQ(files[0].state, "Active");
  EXPECT_EQ(files[0].path, "ccBGSSSE001-Fish.esm");
  EXPECT_EQ(files[1].file, "Immersive Armors.esp");
}

TEST(OptionFiles, HtmlNamesEachMasterAndConditionFileWithItsSource)
{
  const FomodOption option("Fishing", "patch.esp", { "ccbgssse001-fish.esm" }, "", "", SelectionState::Available,
      { { "Recommended", { "And", { { "Immersive Armors.esp", "Active" } }, {}, {} } } });

  const auto html = optionFilesHtml(option, fakeFacts);
  EXPECT_TRUE(contains(html, "patch.esp"));
  EXPECT_TRUE(contains(html, "ccbgssse001-fish.esm</b> - Creation Club - active"));
  EXPECT_TRUE(contains(html, "Immersive Armors.esp</b> - Immersive Armors - inactive (the condition checks for: active)"));
}

TEST(OptionFiles, HtmlIsEmptyForAnOptionWithoutFiles)
{
  EXPECT_TRUE(optionFilesHtml(FomodOption("Readme", "", {}, "", ""), fakeFacts).empty());
}

TEST(OptionFiles, HtmlSaysWhenAPluginNeedsOnlyBaseGameMasters)
{
  const auto html = optionFilesHtml(FomodOption("Main", "main.esp", {}, "", ""), fakeFacts);
  EXPECT_TRUE(contains(html, "main.esp"));
  EXPECT_TRUE(contains(html, "only base game masters"));
}

TEST(OptionFiles, HtmlEscapesFileNames)
{
  const auto html = optionFilesHtml(FomodOption("X", "a<b>.esp", {}, "", ""), fakeFacts);
  EXPECT_TRUE(contains(html, "a&lt;b&gt;.esp"));
}

TEST(OptionFiles, AFileThatThisInstallAddsIsYellowAndMeetsAnActiveCondition)
{
  const FomodOption option("Patch", "patch.esp", { "Base Plugin.esp" }, "", "", SelectionState::Available,
      { { "Recommended", { "And", { { "Base Plugin.esp", "Active" }, { "textures\\x.dds", "Active" } }, {}, {} } } });

  const auto html = optionFilesHtml(option, fakeFacts, { "base plugin.esp", "textures/x.dds" });
  EXPECT_TRUE(contains(html, "<span style=\"color:" + std::string(OptionFilesDetail::INSTALLING_COLOR)
      + "\"><b>Base Plugin.esp</b> - installing with this FOMOD</span>"));
  EXPECT_TRUE(contains(html, "<b>x.dds</b> - installing with this FOMOD"));
  EXPECT_FALSE(contains(html, "the condition checks for"));
}

TEST(OptionFiles, AFileThatIsNotInstalledIsRed)
{
  const auto html = optionFilesHtml(FomodOption("Patch", "patch.esp", { "Gone.esm" }, "", ""), fakeFacts);
  EXPECT_TRUE(contains(html, "<span style=\"color:" + std::string(OptionFilesDetail::MISSING_COLOR)
      + "\"><b>Gone.esm</b> - not installed</span>"));
}

TEST(OptionFiles, AnActiveFileStaysActiveWhenThisInstallAddsItAgain)
{
  const auto html = optionFilesHtml(
      FomodOption("Fishing", "patch.esp", { "ccbgssse001-fish.esm" }, "", ""), fakeFacts, { "ccbgssse001-fish.esm" });
  EXPECT_TRUE(contains(html, "ccbgssse001-fish.esm</b> - Creation Club - active"));
}
