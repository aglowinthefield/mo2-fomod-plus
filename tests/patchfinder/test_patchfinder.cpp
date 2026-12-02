#include "../../patchfinder/lib/PatchFinder.h"
#include "FOMODData/FomodDB.h"

#include <algorithm>
#include <QTemporaryDir>
#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {
// Readable files with replacement denied exercise the real Windows commit path.
class ReadLockedFile final {
public:
  explicit ReadLockedFile(const QString& path)
      : mHandle(CreateFileW(path.toStdWString().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL, nullptr))
  {
  }
  ~ReadLockedFile()
  {
    if (mHandle != INVALID_HANDLE_VALUE)
      CloseHandle(mHandle);
  }
  [[nodiscard]] bool isOpen() const { return mHandle != INVALID_HANDLE_VALUE; }

private:
  HANDLE mHandle;
};
} // namespace
#endif

class PatchFinderTest : public ::testing::Test {
protected:
  QTemporaryDir mDirectory;
  bool mCaptureFails = false;
  int mCaptures      = 0;
  std::function<bool(int, const std::string&)> mReinstall;
  std::function<void(const std::string&)> mReinstallStamp;
  std::function<bool(FomodDB&)> mRescan;
  PatchFinderInputs::InstalledState mInstalled { { "Master.esm" }, [](const std::string&) { return "Missing"; } };

  void writeDatabase(const nlohmann::json& data)
  {
    std::ofstream(mDirectory.filePath("fomod.db").toStdString()) << data.dump();
  }

  static nlohmann::json database()
  {
    return nlohmann::json::array({ FomodDbEntry(
        42, "Patch collection", { FomodOption("Useful patch", "patch.esp", { "Master.esm" }, "Step", "Group") })
            .toJson() });
  }

  PatchFinder makeFinder()
  {
    PatchFinderInputs inputs;
    inputs.captureInstalled = [this] {
      ++mCaptures;
      if (mCaptureFails)
        throw std::runtime_error("MO2 facts unavailable");
      return mInstalled;
    };
    inputs.reinstall = [this](int id, const std::string& name, const std::string& stamp) {
      if (mReinstallStamp)
        mReinstallStamp(stamp);
      return mReinstall(id, name);
    };
    inputs.rescan    = [this](FomodDB& workspace) { return mRescan(workspace); };
    return PatchFinder(mDirectory.path().toStdString(), std::move(inputs));
  }
};

TEST_F(PatchFinderTest, RefreshPublishesEligibleSuggestions)
{
  writeDatabase(database());
  auto finder = makeFinder();

  const auto result = finder.apply({ PatchActionKind::Refresh });
  const auto view   = finder.view();

  EXPECT_TRUE(result.completed);
  EXPECT_EQ(view.freshness, PatchFreshness::Fresh);
  ASSERT_EQ(view.mods.size(), 1);
  EXPECT_EQ(view.mods[0].displayName, "Patch collection");
  EXPECT_EQ(view.mods[0].options[0].option.name, "Useful patch");
  EXPECT_EQ(view.suggestedCount, 1);
  EXPECT_TRUE(view.canModify);
}

TEST_F(PatchFinderTest, SearchUsesPublishedRowsAndKeepsUnfilteredCounts)
{
  writeDatabase(database());
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  for (const auto& term : { "MASTER", "USEFUL", "PATCH.ESP", "collection" }) {
    EXPECT_EQ(finder.view({ true, term }).mods.size(), 1);
    EXPECT_EQ(finder.view({ false, term }).mods.size(), 1);
  }
  EXPECT_TRUE(finder.view({ true, "unrelated" }).mods.empty());
  EXPECT_TRUE(finder.view({ false, "unrelated" }).mods.empty());
  EXPECT_EQ(finder.view({ true, "unrelated" }).suggestedCount, 1);
  EXPECT_EQ(mCaptures, 1);
}

TEST_F(PatchFinderTest, PreservesSelectionMastersAndInstalledFileEligibility)
{
  std::vector<FomodOption> options { { "Unknown", "unknown.esp", { "Master.esm" }, "", "", SelectionState::Unknown },
    { "Available", "available.esp", { "Master.esm" }, "", "", SelectionState::Available },
    { "Selected", "selected.esp", { "Master.esm" }, "", "", SelectionState::Selected },
    { "Deselected", "deselected.esp", { "Master.esm" }, "", "", SelectionState::Deselected },
    { "Already installed", "dir\\installed.esp", { "Master.esm" }, "", "" },
    { "Missing master", "other.esp", { "Missing.esm" }, "", "" }, { "No masters", "alone.esp", {}, "", "" },
    { "Folder has no plugin signal", "", { "Master.esm" }, "", "" } };
  writeDatabase(nlohmann::json::array({ FomodDbEntry(42, "Collection", options).toJson() }));
  mInstalled.plugins.insert("installed.esp");
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  const auto view = finder.view();
  EXPECT_EQ(view.suggestedCount, 2);
  ASSERT_EQ(view.mods.size(), 1);
  ASSERT_EQ(view.mods[0].options.size(), 2);
  EXPECT_EQ(view.mods[0].options[0].option.name, "Unknown");
  EXPECT_EQ(view.mods[0].options[1].option.name, "Available");
  EXPECT_EQ(finder.view({ false }).mods[0].options.size(), 8);
}

TEST_F(PatchFinderTest, ConditionsAreEvaluatedDuringPublicationNotByQueries)
{
  auto data                             = database();
  data[0]["options"][0]["fileName"]     = "";
  data[0]["options"][0]["masters"]      = nlohmann::json::array();
  data[0]["options"][0]["typePatterns"] = nlohmann::json::array({ { { "type", "Recommended" },
      { "dependencies",
          { { "fileDependencies",
              nlohmann::json::array({ { { "file", "textures/test.dds" }, { "state", "Active" } } }) } } } } });
  data[0]["options"].push_back(data[0]["options"][0]);
  writeDatabase(data);
  std::string state  = "Active";
  int reads          = 0;
  mInstalled.resolve = [&](const std::string&) {
    ++reads;
    return state;
  };
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  state = "Missing";
  EXPECT_EQ(finder.view().suggestedCount, 2);
  EXPECT_EQ(finder.view({ false, "Useful" }).mods[0].options.size(), 2);
  EXPECT_EQ(reads, 1); // One captured lookup, shared by both options.
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view().suggestedCount, 0);
  EXPECT_EQ(reads, 2);
}

TEST_F(PatchFinderTest, DismissalPersistsButDoesNotChangeBrowseEligibility)
{
  writeDatabase(database());
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  const auto handle = finder.view().mods[0].options[0].handle;

  EXPECT_TRUE(finder.apply({ PatchActionKind::Dismiss, handle }).completed);
  EXPECT_EQ(finder.view().suggestedCount, 0);
  EXPECT_TRUE(finder.view().mods.empty());
  const auto browse = finder.view({ false });
  ASSERT_EQ(browse.mods.size(), 1);
  EXPECT_TRUE(browse.mods[0].options[0].suggested);
  EXPECT_TRUE(browse.mods[0].options[0].dismissed);
  EXPECT_EQ(browse.mods[0].options[0].option.selectionState, SelectionState::Unknown);

  auto reopened = makeFinder();
  ASSERT_TRUE(reopened.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_TRUE(reopened.view().mods.empty());
}

TEST_F(PatchFinderTest, DismissalSuccessIsIndependentOfSubsequentRefreshFailure)
{
  writeDatabase(database());
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  const auto handle = finder.view().mods[0].options[0].handle;
  mCaptureFails     = true;

  const auto result = finder.apply({ PatchActionKind::Dismiss, handle });
  EXPECT_TRUE(result.completed);
  EXPECT_FALSE(result.error.empty());
  EXPECT_EQ(finder.view().freshness, PatchFreshness::Stale);
  EXPECT_EQ(finder.view().suggestedCount, 1); // Last complete publication, now read-only.

  mCaptureFails = false;
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_TRUE(finder.view().mods.empty());
}

TEST_F(PatchFinderTest, FailedDismissalReadDoesNotPretendToHideSuggestion)
{
  writeDatabase(database());
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  const auto handle = finder.view().mods[0].options[0].handle;
  // A directory at the destination deterministically prevents publication.
  ASSERT_TRUE(QDir(mDirectory.path()).mkdir("fomod-dismissed.json"));

  EXPECT_FALSE(finder.apply({ PatchActionKind::Dismiss, handle }).completed);
  EXPECT_EQ(finder.view().freshness, PatchFreshness::Stale);
  EXPECT_EQ(finder.view().suggestedCount, 1);
}

TEST_F(PatchFinderTest, ObsoleteAndStaleActionsCannotModifyAnything)
{
  writeDatabase(database());
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  const auto old = finder.view().mods[0].options[0].handle;
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_FALSE(finder.apply({ PatchActionKind::Dismiss, old }).accepted);
  EXPECT_FALSE(finder.apply({ PatchActionKind::Reinstall, old }).accepted);
  const auto current = finder.view().mods[0].options[0].handle;
  mCaptureFails      = true;
  EXPECT_FALSE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_FALSE(finder.apply({ PatchActionKind::Dismiss, current }).accepted);
  EXPECT_FALSE(finder.apply({ PatchActionKind::Reinstall, current }).accepted);
  EXPECT_EQ(mCaptures, 3);
}

TEST_F(PatchFinderTest, ReinstallRefreshesOnceAfterInstallerWritesSelections)
{
  writeDatabase(database());
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  const auto handle = finder.view().mods[0].options[0].handle;
  mReinstall        = [&](int id, const std::string& name) {
    EXPECT_EQ(id, 42);
    EXPECT_EQ(name, "Patch collection");
    auto data                               = database();
    data[0]["options"][0]["selectionState"] = "Selected";
    writeDatabase(data);
    return true;
  };
  const auto result = finder.apply({ PatchActionKind::Reinstall, handle });
  EXPECT_TRUE(result.completed);
  EXPECT_EQ(mCaptures, 2);
  EXPECT_TRUE(finder.view().mods.empty());
  EXPECT_EQ(finder.view({ false }).mods[0].options[0].option.selectionState, SelectionState::Selected);
}

TEST_F(PatchFinderTest, RescanUsesPrivateWorkspaceAndRejectsReentrantActions)
{
  writeDatabase(database());
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  const auto handle = finder.view().mods[0].options[0].handle;
  mRescan           = [&](FomodDB& workspace) {
    workspace.getEntries()[0]->getOptionsMutable().clear();
    EXPECT_EQ(finder.view().suggestedCount, 1);
    EXPECT_FALSE(finder.view().canModify);
    EXPECT_FALSE(finder.view().canRefresh);
    EXPECT_FALSE(finder.apply({ PatchActionKind::Refresh }).accepted);
    EXPECT_FALSE(finder.apply({ PatchActionKind::Dismiss, handle }).accepted);
    return true;
  };
  EXPECT_TRUE(finder.apply({ PatchActionKind::Rescan }).completed);
  EXPECT_TRUE(finder.view().mods.empty());
  EXPECT_EQ(mCaptures, 2);
  auto reopened = makeFinder();
  ASSERT_TRUE(reopened.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_TRUE(reopened.view().mods.empty());
}

TEST_F(PatchFinderTest, CancelledRescanDiscardsWorkspace)
{
  writeDatabase(database());
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  mRescan = [](FomodDB& workspace) {
    workspace.getEntries()[0]->getOptionsMutable().clear();
    return false;
  };
  const auto result = finder.apply({ PatchActionKind::Rescan });
  EXPECT_TRUE(result.accepted);
  EXPECT_FALSE(result.completed);
  EXPECT_EQ(finder.view().suggestedCount, 1);
  EXPECT_EQ(mCaptures, 2);
}

TEST_F(PatchFinderTest, RescanCanRecoverFromCorruptFirstLoad)
{
  writeDatabase(nlohmann::json::object());
  auto finder = makeFinder();
  EXPECT_FALSE(finder.apply({ PatchActionKind::Refresh }).completed);
  mRescan = [](FomodDB& workspace) {
    workspace.addEntry(std::make_shared<FomodDbEntry>(database()[0]));
    return true;
  };
  EXPECT_TRUE(finder.apply({ PatchActionKind::Rescan }).completed);
  EXPECT_EQ(finder.view().freshness, PatchFreshness::Fresh);
  EXPECT_EQ(finder.view().suggestedCount, 1);
}

TEST_F(PatchFinderTest, FailedRescanSaveRetainsLastView)
{
  writeDatabase(database());
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  mRescan = [&](FomodDB& workspace) {
    workspace.getEntries()[0]->getOptionsMutable().clear();
    EXPECT_TRUE(QFile::remove(mDirectory.filePath("fomod.db")));
    EXPECT_TRUE(QDir(mDirectory.path()).mkdir("fomod.db"));
    return true;
  };
  EXPECT_FALSE(finder.apply({ PatchActionKind::Rescan }).completed);
  EXPECT_EQ(finder.view().freshness, PatchFreshness::Stale);
  EXPECT_EQ(finder.view().suggestedCount, 1);
}

TEST_F(PatchFinderTest, MissingDatabaseAfterPublicationIsStaleRatherThanEmpty)
{
  writeDatabase(database());
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  ASSERT_TRUE(QFile::remove(mDirectory.filePath("fomod.db")));
  EXPECT_FALSE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view().freshness, PatchFreshness::Stale);
  EXPECT_EQ(finder.view().suggestedCount, 1);
  EXPECT_FALSE(finder.view().canModify);
}

#ifdef _WIN32
TEST_F(PatchFinderTest, FailedDismissalCommitPreservesReadableFile)
{
  writeDatabase(database());
  const auto path = mDirectory.filePath("fomod-dismissed.json");
  std::ofstream(path.toStdString()) << "[]";
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  const auto handle = finder.view().mods[0].options[0].handle;
  ReadLockedFile lock(path);
  ASSERT_TRUE(lock.isOpen());

  const auto result = finder.apply({ PatchActionKind::Dismiss, handle });
  EXPECT_FALSE(result.completed);
  EXPECT_NE(result.error.find("Cannot save dismissed patches"), std::string::npos);
  QFile file(path);
  ASSERT_TRUE(file.open(QIODevice::ReadOnly));
  EXPECT_EQ(file.readAll(), QByteArray("[]"));
  EXPECT_EQ(finder.view().suggestedCount, 1);
}

TEST_F(PatchFinderTest, FailedRescanCommitPreservesReadableDatabase)
{
  writeDatabase(database());
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  mRescan = [](FomodDB& workspace) {
    workspace.getEntries()[0]->getOptionsMutable().clear();
    return true;
  };
  const auto path = mDirectory.filePath("fomod.db");
  ReadLockedFile lock(path);
  ASSERT_TRUE(lock.isOpen());

  const auto result = finder.apply({ PatchActionKind::Rescan });
  EXPECT_FALSE(result.completed);
  EXPECT_NE(result.error.find("Cannot save FOMOD database"), std::string::npos);
  QFile file(path);
  ASSERT_TRUE(file.open(QIODevice::ReadOnly));
  EXPECT_EQ(file.readAll().toStdString(), database().dump());
  EXPECT_EQ(finder.view().freshness, PatchFreshness::Stale);
  EXPECT_EQ(finder.view().suggestedCount, 1);
}
#endif

TEST_F(PatchFinderTest, MissingFirstUseDatabaseIsNormalEmptyState)
{
  auto finder = makeFinder();
  EXPECT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view().freshness, PatchFreshness::Fresh);
  EXPECT_EQ(finder.view().trackedMods, 0);
  EXPECT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view().freshness, PatchFreshness::Fresh);
}

TEST_F(PatchFinderTest, FailedFirstLoadIsNotReportedAsEmptySuccess)
{
  writeDatabase(nlohmann::json::object());
  auto finder = makeFinder();
  EXPECT_FALSE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view().freshness, PatchFreshness::Unavailable);
  EXPECT_FALSE(finder.view().diagnostic.empty());
  EXPECT_FALSE(finder.view().canModify);
  EXPECT_TRUE(finder.view().canRefresh);
}

TEST_F(PatchFinderTest, MalformedLaterEntryRetainsWholeLastSuccessfulViewAndRecovers)
{
  writeDatabase(database());
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);

  auto broken              = database();
  broken[0]["displayName"] = "Unpublished replacement";
  broken.push_back({ { "modId", "not an integer" } });
  writeDatabase(broken);
  EXPECT_FALSE(finder.apply({ PatchActionKind::Refresh }).completed);
  const auto stale = finder.view();
  EXPECT_EQ(stale.freshness, PatchFreshness::Stale);
  ASSERT_EQ(stale.mods.size(), 1);
  EXPECT_EQ(stale.mods[0].displayName, "Patch collection");
  EXPECT_FALSE(stale.canModify);

  writeDatabase(nlohmann::json::array());
  EXPECT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view().freshness, PatchFreshness::Fresh);
  EXPECT_TRUE(finder.view().mods.empty());
  EXPECT_TRUE(finder.view().diagnostic.empty());
  // A caller-owned projection cannot change after publication of another revision.
  EXPECT_EQ(stale.mods[0].displayName, "Patch collection");
}

TEST_F(PatchFinderTest, FailedInstalledFactsDoNotPublishNewDatabase)
{
  writeDatabase(database());
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  writeDatabase(nlohmann::json::array());
  mCaptureFails = true;
  EXPECT_FALSE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view().freshness, PatchFreshness::Stale);
  EXPECT_EQ(finder.view().suggestedCount, 1);
}

TEST_F(PatchFinderTest, AnyPluginOfAnOptionCanQualifyByItsMasters)
{
  // Only the second plugin of the option depends on the installed master.
  const FomodOption option("Two plugins", "standalone.esp", { "Absent.esm" }, "Step", "Group", SelectionState::Available,
      {}, { { "standalone.esp", { "Absent.esm" } }, { "patch.esp", { "Master.esm" } } });
  writeDatabase(nlohmann::json::array({ FomodDbEntry(42, "Collection", { option }).toJson() }));
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view().suggestedCount, 1);
  EXPECT_EQ(finder.view().mods[0].options[0].reason, SuggestionReason::Masters);

  // An option is treated as installed when any of its plugins is installed.
  mInstalled.plugins.insert("standalone.esp");
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view().suggestedCount, 0);
}

TEST_F(PatchFinderTest, PluginNamesCompareWithoutCase)
{
  writeDatabase(nlohmann::json::array({ FomodDbEntry(
      42, "Collection", { FomodOption("Patch", "Patch.ESP", { "master.ESM" }, "Step", "Group") })
          .toJson() }));
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view().suggestedCount, 1);
  EXPECT_FALSE(finder.view().mods[0].options[0].alreadyInstalled);
  mInstalled.plugins.insert("patch.esp");
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view().suggestedCount, 0);
  EXPECT_TRUE(finder.view({ false }).mods[0].options[0].alreadyInstalled);
}

TEST_F(PatchFinderTest, DeselectedOptionsFormTheirOwnTier)
{
  std::vector<FomodOption> options { { "Off", "off.esp", { "Master.esm" }, "", "", SelectionState::Deselected },
    { "Off, not usable", "nope.esp", { "Missing.esm" }, "", "", SelectionState::Deselected } };
  writeDatabase(nlohmann::json::array({ FomodDbEntry(42, "Collection", options).toJson() }));
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  const auto view = finder.view();
  EXPECT_EQ(view.suggestedCount, 0);
  EXPECT_EQ(view.deselectedCount, 1);
  EXPECT_TRUE(view.mods.empty());

  const auto deselected = finder.view({ true, "", SuggestionTier::Deselected });
  ASSERT_EQ(deselected.mods.size(), 1);
  ASSERT_EQ(deselected.mods[0].options.size(), 1);
  EXPECT_EQ(deselected.mods[0].options[0].option.name, "Off");
  EXPECT_EQ(deselected.mods[0].options[0].tier, SuggestionTier::Deselected);

  // Deselected suggestions can be dismissed like any other suggestion.
  EXPECT_TRUE(finder.apply({ PatchActionKind::Dismiss, deselected.mods[0].options[0].handle }).completed);
  EXPECT_EQ(finder.view().deselectedCount, 0);
}

TEST_F(PatchFinderTest, OptionsWithoutPluginOrConditionMatchInstalledModNames)
{
  std::vector<FomodOption> options { { "Ordinator", "", {}, "", "" }, { "Patch for Immersive Armors", "", {}, "", "" },
    { "Lux", "", {}, "", "" }, // Too short to be distinctive.
    { "Collection extras", "", {}, "", "" }, // Names the FOMOD itself.
    { "Ordinator", "", {}, "", "", SelectionState::Selected }, // Already chosen.
    { "Unrelated thing", "", {}, "", "" } };
  writeDatabase(nlohmann::json::array({ FomodDbEntry(42, "Collection Extras", options).toJson() }));
  mInstalled.modNames = { "Ordinator - Perks of Skyrim", "Immersive Armors", "Lux", "Collection Extras" };
  auto finder         = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);

  EXPECT_EQ(finder.view().suggestedCount, 0);
  const auto possible = finder.view({ true, "", SuggestionTier::Possible });
  EXPECT_EQ(possible.possibleCount, 2);
  ASSERT_EQ(possible.mods.size(), 1);
  ASSERT_EQ(possible.mods[0].options.size(), 2);
  EXPECT_EQ(possible.mods[0].options[0].reason, SuggestionReason::Name);
  EXPECT_EQ(possible.mods[0].options[0].matchedModName, "Ordinator - Perks of Skyrim");
  EXPECT_EQ(possible.mods[0].options[1].matchedModName, "Immersive Armors");
}

TEST_F(PatchFinderTest, NewMarksOptionsThatStartedToQualifySinceTheLastRefresh)
{
  std::vector<FomodOption> options { { "Old", "old.esp", { "Master.esm" }, "", "" },
    { "Unlocked", "unlocked.esp", { "Later.esm" }, "", "" } };
  writeDatabase(nlohmann::json::array({ FomodDbEntry(42, "Collection", options).toJson() }));
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view().newCount, 0); // The first refresh is the baseline.

  mInstalled.plugins.insert("Later.esm");
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  auto query    = PatchQuery {};
  query.newOnly = true;
  const auto fresh = finder.view(query);
  EXPECT_EQ(fresh.newCount, 1);
  ASSERT_EQ(fresh.mods.size(), 1);
  ASSERT_EQ(fresh.mods[0].options.size(), 1);
  EXPECT_EQ(fresh.mods[0].options[0].option.name, "Unlocked");

  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view().newCount, 0);
}

TEST_F(PatchFinderTest, OptionsOfANewlyRecordedFomodAreNotNew)
{
  writeDatabase(nlohmann::json::array());
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  writeDatabase(database()); // The user just went through this FOMOD.
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view().suggestedCount, 1);
  EXPECT_EQ(finder.view().newCount, 0);
}

TEST_F(PatchFinderTest, ReverseLookupFindsOptionsThatNameAPlugin)
{
  StoredTypePattern recommended { "Recommended", { "And", { { "Target.esp", "Active" } }, {}, {} } };
  std::vector<FomodOption> options { { "By master", "a.esp", { "TARGET.esp" }, "", "", SelectionState::Selected },
    { "By condition", "", {}, "", "", SelectionState::Available, { recommended } },
    { "By second plugin", "b.esp", { "Other.esm" }, "", "", SelectionState::Available, {},
        { { "b.esp", { "Other.esm" } }, { "c.esp", { "Target.esp" } } } },
    { "Unrelated", "d.esp", { "Master.esm" }, "", "" } };
  writeDatabase(nlohmann::json::array({ FomodDbEntry(42, "Collection", options).toJson() }));
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);

  auto query              = PatchQuery {};
  query.referencedPlugins = { "target.esp" };
  const auto view         = finder.view(query);
  ASSERT_EQ(view.mods.size(), 1);
  ASSERT_EQ(view.mods[0].options.size(), 3);
  EXPECT_EQ(view.mods[0].options[0].option.name, "By master");
  EXPECT_EQ(view.mods[0].options[1].option.name, "By condition");
  EXPECT_EQ(view.mods[0].options[2].option.name, "By second plugin");
}

TEST_F(PatchFinderTest, SectionsShowEachModOnceInItsHighestSection)
{
  // Condition files: "cond.esp" must be active.
  const std::vector<StoredTypePattern> recommended { { "Recommended",
      StoredDependencies { "And", { { "cond.esp", "Active" } }, {}, {} } } };
  const std::vector<FomodOption> top { { "Ordinator", "", {}, "", "" },
    { "Useful", "useful.esp", { "Master.esm" }, "", "" },
    { "Recommended", "rec.esp", {}, "", "", SelectionState::Available, recommended } };
  const std::vector<FomodOption> masters { { "Immersive Armors", "", {}, "", "" },
    { "Off", "off.esp", { "Master.esm" }, "", "", SelectionState::Deselected } };
  const std::vector<FomodOption> nameOnly { { "Ordinator", "", {}, "", "" } };
  writeDatabase(nlohmann::json::array({ FomodDbEntry(1, "Masters", masters).toJson(),
      FomodDbEntry(2, "Top", top).toJson(), FomodDbEntry(3, "Name only", nameOnly).toJson() }));
  mInstalled.modNames = { "Ordinator - Perks of Skyrim", "Immersive Armors" };
  mInstalled.resolve  = [](const std::string& file) { return file == "cond.esp" ? "Active" : "Missing"; };
  auto finder         = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);

  const auto sections = suggestionSections(finder.view(PatchQuery::allOpenTiers()));
  ASSERT_EQ(sections.size(), 3);
  EXPECT_EQ(sections[0].kind, SuggestionSection::Recommended);
  ASSERT_EQ(sections[0].mods.size(), 1);
  EXPECT_EQ(sections[0].mods[0].displayName, "Top");
  ASSERT_EQ(sections[0].mods[0].options.size(), 3);
  EXPECT_EQ(sections[0].mods[0].options[0].option.name, "Recommended"); // Highest section first.
  EXPECT_EQ(sections[0].mods[0].options[1].option.name, "Useful");
  EXPECT_EQ(sectionOf(sections[0].mods[0].options[2]), SuggestionSection::NameMatched);

  // An option that the user turned off is in the section of its match.
  EXPECT_EQ(sections[1].kind, SuggestionSection::MastersPresent);
  ASSERT_EQ(sections[1].mods.size(), 1);
  EXPECT_EQ(sections[1].mods[0].displayName, "Masters");
  ASSERT_EQ(sections[1].mods[0].options.size(), 2);
  EXPECT_EQ(sections[1].mods[0].options[0].option.name, "Off");
  EXPECT_EQ(sections[1].mods[0].options[0].tier, SuggestionTier::Deselected);

  EXPECT_EQ(sections[2].kind, SuggestionSection::NameMatched);
  ASSERT_EQ(sections[2].mods.size(), 1);
  EXPECT_EQ(sections[2].mods[0].displayName, "Name only");
}

TEST_F(PatchFinderTest, WaitingOptionsSkipTheOwnFomodAndOptionsWithMissingMasters)
{
  StoredTypePattern recommended { "Recommended", { "And", { { "New.esp", "Active" } }, {}, {} } };
  const std::vector<FomodOption> own { { "HIMBO", "himbo patch.esp", { "New.esp", "HIMBO.esp" }, "", "" } };
  const std::vector<FomodOption> other { { "Needs missing", "a.esp", { "New.esp", "Missing.esm" }, "", "" },
    { "Needs activation", "", {}, "", "", SelectionState::Available, { recommended } },
    { "Chosen", "", {}, "", "", SelectionState::Selected, { recommended } } };
  writeDatabase(nlohmann::json::array(
      { FomodDbEntry(7, "New Mod", own).toJson(), FomodDbEntry(8, "Older Mod", other).toJson() }));
  mInstalled.plugins.insert("New.esp");
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);

  const auto view = finder.view(PatchQuery::waitingFor({ "new.esp" }, 7, "New Mod"));
  ASSERT_EQ(view.mods.size(), 1);
  EXPECT_EQ(view.mods[0].displayName, "Older Mod");
  ASSERT_EQ(view.mods[0].options.size(), 1);
  EXPECT_EQ(view.mods[0].options[0].option.name, "Needs activation");

  // The same mod name without a Nexus ID is also the own FOMOD.
  EXPECT_EQ(finder.view(PatchQuery::waitingFor({ "new.esp" }, 0, "older mod")).mods.size(), 0);
}

TEST(FindModForEntry, PrefersTheModWithTheSameArchive)
{
  const std::vector<ModCandidate> mods { { "Midwood Isle", 10, "main.7z|1|1", false },
    { "Midwood Isle Patches", 10, "patches.7z|2|2", true } };
  EXPECT_EQ(findModForEntry(mods, 10, "Whatever", "patches.7z|2|2"), 1);
}

TEST(FindModForEntry, PrefersAModWithFomodChoicesAmongModsWithTheSameNexusId)
{
  // A Nexus page with a main file (installed without FOMOD) and a patches FOMOD. No archive stamp yet.
  const std::vector<ModCandidate> mods { { "Other", 3, "", true }, { "Midwood Isle", 10, "", false },
    { "Midwood Isle - Patch Hub", 10, "", true } };
  EXPECT_EQ(findModForEntry(mods, 10, "Midwood Isle Patches", ""), 2);
}

TEST(FindModForEntry, UsesTheNameWhenTheNexusIdDoesNotDecide)
{
  const std::vector<ModCandidate> mods { { "First FOMOD", 10, "", true }, { "midwood isle patches", 10, "", true } };
  EXPECT_EQ(findModForEntry(mods, 10, "Midwood Isle Patches", ""), 1);
  // Without a Nexus ID, only the name can match.
  EXPECT_EQ(findModForEntry(mods, 0, "Midwood Isle Patches", ""), 1);
  EXPECT_EQ(findModForEntry(mods, 0, "Unknown", ""), std::nullopt);
  EXPECT_EQ(findModForEntry(mods, 99, "Unknown", ""), std::nullopt);
}

TEST_F(PatchFinderTest, ReinstallGetsTheArchiveStampOfTheEntry)
{
  FomodDbEntry entry(42, "Patch collection", { FomodOption("Useful patch", "patch.esp", { "Master.esm" }, "", "") });
  entry.setArchiveStamp("patches.7z|2|2");
  writeDatabase(nlohmann::json::array({ entry.toJson() }));
  std::string stamp;
  mReinstall  = [&](int, const std::string&) { return true; };
  mReinstallStamp = [&](const std::string& value) { stamp = value; };
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  const auto handle = finder.view().mods[0].options[0].handle;
  ASSERT_TRUE(finder.apply({ PatchActionKind::Reinstall, handle }).completed);
  EXPECT_EQ(stamp, "patches.7z|2|2");
}

TEST_F(PatchFinderTest, DismissalReturnsWhenTheMatchedModChanges)
{
  writeDatabase(database());
  mInstalled.origins = { { "master.esm", "Base@1.0" } };
  auto finder        = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  ASSERT_TRUE(finder.apply({ PatchActionKind::Dismiss, finder.view().mods[0].options[0].handle }).completed);
  EXPECT_EQ(finder.view().suggestedCount, 0);
  EXPECT_EQ(finder.view().dismissedCount, 1);

  // The same setup keeps it hidden, also after a restart.
  auto reopened = makeFinder();
  ASSERT_TRUE(reopened.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(reopened.view().suggestedCount, 0);

  // An update of the mod that provides the master brings it back.
  mInstalled.origins = { { "master.esm", "Base@1.1" } };
  ASSERT_TRUE(reopened.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(reopened.view().suggestedCount, 1);
  EXPECT_EQ(reopened.view().dismissedCount, 0);
}

TEST_F(PatchFinderTest, DismissalReturnsWhenTheOptionMatchesSomethingNew)
{
  std::vector<FomodOption> options { { "Two patches", "a.esp", { "Master.esm" }, "", "", SelectionState::Available, {},
      { { "a.esp", { "Master.esm" } }, { "b.esp", { "Later.esm" } } } } };
  writeDatabase(nlohmann::json::array({ FomodDbEntry(42, "Collection", options).toJson() }));
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  ASSERT_TRUE(finder.apply({ PatchActionKind::Dismiss, finder.view().mods[0].options[0].handle }).completed);
  EXPECT_EQ(finder.view().suggestedCount, 0);

  mInstalled.plugins.insert("Later.esm"); // The second plugin now matches too.
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view().suggestedCount, 1);
}

TEST_F(PatchFinderTest, DismissalOfANameMatchReturnsForAnotherMod)
{
  std::vector<FomodOption> options { { "Immersive Armors", "", {}, "", "" } };
  writeDatabase(nlohmann::json::array({ FomodDbEntry(42, "Collection", options).toJson() }));
  mInstalled.modNames = { "Immersive Armors" };
  mInstalled.origins  = { { "mod:immersive armors", "Immersive Armors@8.1" } };
  auto finder         = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  const auto possible = finder.view({ true, "", SuggestionTier::Possible });
  ASSERT_TRUE(finder.apply({ PatchActionKind::Dismiss, possible.mods[0].options[0].handle }).completed);
  EXPECT_EQ(finder.view().possibleCount, 0);

  mInstalled.origins = { { "mod:immersive armors", "Immersive Armors@8.2" } };
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view().possibleCount, 1);
}

TEST_F(PatchFinderTest, RestoreRemovesOneDismissalAndRestoreAllRemovesEvery)
{
  std::vector<FomodOption> options { { "One", "one.esp", { "Master.esm" }, "", "" },
    { "Two", "two.esp", { "Master.esm" }, "", "" } };
  writeDatabase(nlohmann::json::array({ FomodDbEntry(42, "Collection", options).toJson() }));
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  ASSERT_TRUE(finder.apply({ PatchActionKind::Dismiss, finder.view().mods[0].options[0].handle }).completed);
  ASSERT_TRUE(finder.apply({ PatchActionKind::Dismiss, finder.view().mods[0].options[0].handle }).completed);
  EXPECT_EQ(finder.view().dismissedCount, 2);

  auto query          = PatchQuery {};
  query.dismissedOnly = true;
  const auto dismissed = finder.view(query);
  ASSERT_EQ(dismissed.mods.size(), 1);
  ASSERT_EQ(dismissed.mods[0].options.size(), 2);

  ASSERT_TRUE(finder.apply({ PatchActionKind::Restore, dismissed.mods[0].options[0].handle }).completed);
  EXPECT_EQ(finder.view().dismissedCount, 1);
  EXPECT_EQ(finder.view().suggestedCount, 1);
  // Restore needs a dismissed option.
  EXPECT_FALSE(finder.apply({ PatchActionKind::Restore, finder.view().mods[0].options[0].handle }).completed);

  ASSERT_TRUE(finder.apply({ PatchActionKind::RestoreAll }).completed);
  EXPECT_EQ(finder.view().dismissedCount, 0);
  EXPECT_EQ(finder.view().suggestedCount, 2);
}

TEST_F(PatchFinderTest, OlderDismissalsWithoutAMatchStayHidden)
{
  writeDatabase(database());
  std::ofstream(mDirectory.filePath("fomod-dismissed.json").toStdString()) << R"(["42:patch.esp"])";
  mInstalled.origins = { { "master.esm", "Base@2.0" } };
  auto finder        = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view().suggestedCount, 0);
  EXPECT_EQ(finder.view().dismissedCount, 1);
}

TEST_F(PatchFinderTest, VanillaIsNotAWordForNameMatching)
{
  std::vector<FomodOption> options { { "Vanilla", "", {}, "", "" } };
  writeDatabase(nlohmann::json::array({ FomodDbEntry(42, "Collection", options).toJson() }));
  mInstalled.modNames = { "Vanilla Hair Remake" };
  auto finder         = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view().possibleCount, 0);
}

TEST_F(PatchFinderTest, DismissalKeepsAnEditableNote)
{
  writeDatabase(database());
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  ASSERT_TRUE(
      finder.apply({ PatchActionKind::Dismiss, finder.view().mods[0].options[0].handle, "Not my load order" })
          .completed);

  auto query          = PatchQuery {};
  query.dismissedOnly = true;
  auto reopened       = makeFinder();
  ASSERT_TRUE(reopened.apply({ PatchActionKind::Refresh }).completed);
  auto dismissed = reopened.view(query);
  ASSERT_EQ(dismissed.mods.size(), 1);
  EXPECT_EQ(dismissed.mods[0].options[0].dismissNote, "Not my load order");

  ASSERT_TRUE(reopened.apply({ PatchActionKind::SetNote, dismissed.mods[0].options[0].handle, "Changed" }).completed);
  dismissed = reopened.view(query);
  EXPECT_EQ(dismissed.mods[0].options[0].dismissNote, "Changed");
  EXPECT_EQ(reopened.view().suggestedCount, 0); // Still dismissed.

  // Only a dismissed option has a note.
  ASSERT_TRUE(reopened.apply({ PatchActionKind::RestoreAll }).completed);
  EXPECT_FALSE(reopened.apply({ PatchActionKind::SetNote, reopened.view().mods[0].options[0].handle, "x" }).completed);
}

TEST_F(PatchFinderTest, NoteOnAnOlderDismissalKeepsItHidden)
{
  writeDatabase(database());
  std::ofstream(mDirectory.filePath("fomod-dismissed.json").toStdString()) << R"(["42:patch.esp"])";
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  auto query          = PatchQuery {};
  query.dismissedOnly = true;
  ASSERT_TRUE(
      finder.apply({ PatchActionKind::SetNote, finder.view(query).mods[0].options[0].handle, "Old" }).completed);

  mInstalled.origins = { { "master.esm", "Base@2.0" } };
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view().suggestedCount, 0);
  EXPECT_EQ(finder.view(query).mods[0].options[0].dismissNote, "Old");
}

TEST_F(PatchFinderTest, InstalledOptionWithAMissingMasterIsInTheMissingMastersSection)
{
  std::vector<FomodOption> options { { "Patch A and B", "ab.esp", { "A.esm", "B.esm" }, "", "" },
    { "Complete", "full.esp", { "A.esm" }, "", "" }, { "Not installed", "c.esp", { "C.esm" }, "", "" } };
  writeDatabase(nlohmann::json::array({ FomodDbEntry(42, "Patches", options).toJson() }));
  mInstalled.plugins = { "ab.esp", "A.esm", "full.esp" };
  auto finder        = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);

  const auto view = finder.view(PatchQuery::allOpenTiers());
  EXPECT_EQ(view.missingMastersCount, 1);
  const auto sections = suggestionSections(view);
  ASSERT_EQ(sections.size(), 1);
  EXPECT_EQ(sections[0].kind, SuggestionSection::MissingMasters);
  ASSERT_EQ(sections[0].mods[0].options.size(), 1);
  const auto& row = sections[0].mods[0].options[0];
  EXPECT_EQ(row.option.name, "Patch A and B");
  EXPECT_TRUE(row.alreadyInstalled);
  EXPECT_EQ(row.missingMasters, std::vector<std::string> { "B.esm" });

  // It can be dismissed, and it comes back when another master goes missing.
  ASSERT_TRUE(finder.apply({ PatchActionKind::Dismiss, row.handle }).completed);
  EXPECT_EQ(finder.view().missingMastersCount, 0);
  mInstalled.plugins = { "ab.esp", "full.esp" };
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view().missingMastersCount, 2);
}

TEST_F(PatchFinderTest, MissingMastersSectionIsBelowNameMatched)
{
  std::vector<FomodOption> installed { { "Broken", "ab.esp", { "Gone.esm" }, "", "" } };
  std::vector<FomodOption> named { { "Immersive Armors", "", {}, "", "" } };
  writeDatabase(nlohmann::json::array(
      { FomodDbEntry(1, "Broken FOMOD", installed).toJson(), FomodDbEntry(2, "Named FOMOD", named).toJson() }));
  mInstalled.plugins  = { "ab.esp" };
  mInstalled.modNames = { "Immersive Armors" };
  auto finder         = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  const auto sections = suggestionSections(finder.view(PatchQuery::allOpenTiers()));
  ASSERT_EQ(sections.size(), 2);
  EXPECT_EQ(sections[0].kind, SuggestionSection::NameMatched);
  EXPECT_EQ(sections[1].kind, SuggestionSection::MissingMasters);
}

TEST_F(PatchFinderTest, DismissalEndsWhenTheOptionIsChosenInTheFomodLater)
{
  writeDatabase(database());
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  ASSERT_TRUE(finder.apply({ PatchActionKind::Dismiss, finder.view().mods[0].options[0].handle, "Later" }).completed);
  EXPECT_EQ(finder.view().dismissedCount, 1);

  // The user installs the FOMOD again and chooses the option.
  writeDatabase(nlohmann::json::array({ FomodDbEntry(42, "Patch collection",
      { FomodOption("Useful patch", "patch.esp", { "Master.esm" }, "Step", "Group", SelectionState::Selected) })
          .toJson() }));
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  std::ifstream file(mDirectory.filePath("fomod-dismissed.json").toStdString());
  EXPECT_TRUE(nlohmann::json::parse(file).empty());

  // Turned off again later: it is a suggestion again, not hidden by the old dismissal.
  writeDatabase(database());
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view().suggestedCount, 1);
  EXPECT_EQ(finder.view().dismissedCount, 0);
}

TEST_F(PatchFinderTest, ChoosingAnotherOptionWithTheSameNameKeepsTheDismissal)
{
  // Many FOMODs have options with the same name in different groups ("Yes", "Enable").
  std::vector<FomodOption> options { { "Enable", "patch.esp", { "Master.esm" }, "Step", "Group A", SelectionState::Selected },
    { "Enable", "patch.esp", { "Master.esm" }, "Step", "Group B" } };
  writeDatabase(nlohmann::json::array({ FomodDbEntry(42, "Patch collection", options).toJson() }));
  auto finder = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  const auto view = finder.view(PatchQuery::allOpenTiers());
  ASSERT_EQ(view.mods.size(), 1);
  const auto it = std::ranges::find_if(
      view.mods[0].options, [](const PatchOptionRow& row) { return row.option.group == "Group B"; });
  ASSERT_NE(it, view.mods[0].options.end());
  ASSERT_TRUE(finder.apply({ PatchActionKind::Dismiss, it->handle }).completed);
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  std::ifstream file(mDirectory.filePath("fomod-dismissed.json").toStdString());
  EXPECT_EQ(nlohmann::json::parse(file).size(), 1);
}

TEST_F(PatchFinderTest, DismissalOfAnInstalledOptionWithMissingMastersStays)
{
  std::vector<FomodOption> options { { "Broken", "ab.esp", { "Gone.esm" }, "", "", SelectionState::Selected } };
  writeDatabase(nlohmann::json::array({ FomodDbEntry(1, "Broken FOMOD", options).toJson() }));
  mInstalled.plugins = { "ab.esp" };
  auto finder        = makeFinder();
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  const auto view = finder.view(PatchQuery::allOpenTiers());
  ASSERT_EQ(view.mods.size(), 1);
  ASSERT_TRUE(finder.apply({ PatchActionKind::Dismiss, view.mods[0].options[0].handle }).completed);
  ASSERT_TRUE(finder.apply({ PatchActionKind::Refresh }).completed);
  EXPECT_EQ(finder.view(PatchQuery::allOpenTiers()).dismissedCount, 1);
  EXPECT_EQ(finder.view(PatchQuery::allOpenTiers()).missingMastersCount, 0);
}
