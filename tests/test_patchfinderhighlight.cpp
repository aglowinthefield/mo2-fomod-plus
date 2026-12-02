#include "PatchFinderHighlight.h"

#include <gtest/gtest.h>

TEST(PatchFinderHighlight, RoundTripsThroughJson)
{
  PatchFinderHighlight highlight;
  highlight.archive = "C:/Downloads/Mod-123.7z";
  highlight.options = { { "Patches", "Compatibility", "Immersive Armors", "All masters of its plugin are installed." } };
  const auto parsed = PatchFinderHighlight::fromJson(highlight.toJson());
  ASSERT_TRUE(parsed.has_value());
  EXPECT_EQ(parsed->archive, highlight.archive);
  ASSERT_EQ(parsed->options.size(), 1);
  EXPECT_EQ(parsed->options[0].step, "Patches");
  EXPECT_EQ(parsed->options[0].group, "Compatibility");
  EXPECT_EQ(parsed->options[0].name, "Immersive Armors");
  EXPECT_EQ(parsed->options[0].reason, "All masters of its plugin are installed.");
}

TEST(PatchFinderHighlight, InvalidTextGivesNothing)
{
  EXPECT_FALSE(PatchFinderHighlight::fromJson("").has_value());
  EXPECT_FALSE(PatchFinderHighlight::fromJson("not json").has_value());
  EXPECT_FALSE(PatchFinderHighlight::fromJson("[]").has_value());
}

TEST(PatchFinderHighlight, ArchiveCompareIgnoresCaseAndSlashes)
{
  PatchFinderHighlight highlight;
  highlight.archive = "C:/Downloads/Mod-123.7z";
  EXPECT_TRUE(highlight.isForArchive("c:\\downloads\\MOD-123.7z"));
  EXPECT_FALSE(highlight.isForArchive("C:/Downloads/Other.7z"));
  EXPECT_FALSE(PatchFinderHighlight {}.isForArchive(""));
}

TEST(PatchFinderHighlight, FindsTheOptionByStepGroupAndName)
{
  PatchFinderHighlight highlight;
  highlight.options = { { "Patches", "Compatibility", "Immersive Armors", "why" } };
  ASSERT_NE(highlight.find("Patches", "Compatibility", "Immersive Armors"), nullptr);
  EXPECT_EQ(highlight.find("Patches", "Compatibility", "Immersive Armors")->reason, "why");
  EXPECT_EQ(highlight.find("Other step", "Compatibility", "Immersive Armors"), nullptr);
}
