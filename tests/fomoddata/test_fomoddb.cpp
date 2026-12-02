#include "FOMODData/FomodDB.h"
#include "FOMODData/FomodDBEntry.h"

#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

class FomodDBTest : public ::testing::Test {
  protected:
    std::string tempDir;
    std::string dbPath;

    void SetUp() override
    {
        // Create a temporary directory and test DB file
        tempDir = std::filesystem::temp_directory_path().string() + "/fomod_test_" + std::to_string(std::rand());
        std::filesystem::create_directory(tempDir);
        dbPath = tempDir + "/test.db";

        // Create an empty DB file
        std::ofstream file(dbPath);
        file << "[]";
        file.close();
    }

    void TearDown() override
    {
        // Clean up temporary directory
        std::filesystem::remove_all(tempDir);
    }
};

TEST_F(FomodDBTest, ParseFomodDb)
{
    // Parse the JSON object
    FomodDB fomodDb(TEST_DATA_DIR, "test-db.json");

    EXPECT_EQ(fomodDb.getEntries().size(), 2);
    EXPECT_EQ(fomodDb.getEntries()[0]->getOptions()[0].group, "Group One");
    EXPECT_EQ(fomodDb.getEntries()[1]->getOptions()[0].group, "Group Two");
    EXPECT_EQ(fomodDb.getEntries()[1]->getOptions()[0].fileName, "Lux - JK's Arcadia's Cauldron.esp");
}

TEST_F(FomodDBTest, UpsertReplacesTheEntryWithTheSameNexusIdAndName)
{
    FomodDB db(tempDir, "test.db");
    db.addEntry(std::make_shared<FomodDbEntry>(12345, "Name",
                    std::vector<FomodOption> { FomodOption("Option 1", "plugin1.esp", {}, "Step 1", "Group 1") }),
        true);
    db.addEntry(std::make_shared<FomodDbEntry>(12345, "Name",
                    std::vector<FomodOption> { FomodOption("Option 2", "plugin2.esp", {}, "Step 2", "Group 2") }),
        true);

    ASSERT_EQ(1, db.getEntries().size());
    EXPECT_EQ("Option 2", db.getEntries()[0]->getOptions()[0].name);
}

TEST_F(FomodDBTest, FomodsOfOneNexusPageWithDifferentNamesAreKeptApart)
{
    // A main FOMOD and a patches FOMOD from the same Nexus page.
    FomodDB db(tempDir, "test.db");
    db.addEntry(std::make_shared<FomodDbEntry>(10, "Midwood Isle", std::vector<FomodOption> {}), true);
    db.addEntry(std::make_shared<FomodDbEntry>(10, "Midwood Isle Patches", std::vector<FomodOption> {}), true);
    EXPECT_EQ(2, db.getEntries().size());
}

TEST_F(FomodDBTest, EntriesAreRemovedByArchiveStamp)
{
    FomodDB db(tempDir, "test.db");
    auto old = std::make_shared<FomodDbEntry>(10, "Old Name", std::vector<FomodOption> {});
    old->setArchiveStamp("v1.7z|1|1");
    db.addEntry(old);
    db.addEntry(std::make_shared<FomodDbEntry>(10, "New Name", std::vector<FomodOption> {}));

    EXPECT_TRUE(db.removeByArchiveStamp("v1.7z|1|1"));
    ASSERT_EQ(1, db.getEntries().size());
    EXPECT_EQ("New Name", db.getEntries()[0]->getDisplayName());
    EXPECT_FALSE(db.removeByArchiveStamp(""));
}

TEST_F(FomodDBTest, AddEntryWithoutUpsertDoesNotReplace)
{
    // Arrange
    FomodDB db(tempDir, "test.db");
    constexpr int modId = 12345;

    // Initial entry with modId 12345
    std::vector<FomodOption> options1
        = { FomodOption("Option 1", "plugin1.esp", { "master1.esm" }, "Step 1", "Group 1") };
    auto entry1 = std::make_unique<FomodDbEntry>(modId, "Original Name", options1);

    // Another entry with the same modId
    std::vector<FomodOption> options2
        = { FomodOption("Option 2", "plugin2.esp", { "master2.esm" }, "Step 2", "Group 2") };
    auto entry2 = std::make_unique<FomodDbEntry>(modId, "New Entry", options2);

    // Act
    db.addEntry(std::move(entry1), true);
    db.addEntry(std::move(entry2), false); // No upsert

    // Assert
    EXPECT_EQ(2, db.getEntries().size()); // Should have 2 entries
}

TEST_F(FomodDBTest, EntriesWithoutNexusIdAreKeptApartByName)
{
    FomodDB db(tempDir, "test.db");
    db.addEntry(std::make_shared<FomodDbEntry>(0, "First", std::vector<FomodOption> {}), true);
    db.addEntry(std::make_shared<FomodDbEntry>(0, "Second", std::vector<FomodOption> {}), true);
    ASSERT_EQ(2, db.getEntries().size());

    std::vector<FomodOption> chosen = { FomodOption("Option", "a.esp", {}, "Step", "Group") };
    db.addEntry(std::make_shared<FomodDbEntry>(0, "First", chosen), true);
    ASSERT_EQ(2, db.getEntries().size());
    EXPECT_EQ(1, db.getEntries()[0]->getOptions().size());
}

TEST_F(FomodDBTest, UpsertReplacesEveryCopyOfTheSameFomod)
{
    FomodDB db(tempDir, "test.db");
    // The same FOMOD, recorded once without and once with its Nexus ID.
    db.addEntry(std::make_shared<FomodDbEntry>(0, "Outfits", std::vector<FomodOption> {}), false);
    db.addEntry(std::make_shared<FomodDbEntry>(77, "Outfits", std::vector<FomodOption> {}), false);
    db.addEntry(std::make_shared<FomodDbEntry>(5, "Other", std::vector<FomodOption> {}), false);

    std::vector<FomodOption> chosen = { FomodOption("Option", "a.esp", {}, "Step", "Group") };
    db.addEntry(std::make_shared<FomodDbEntry>(77, "Outfits", chosen), true);
    ASSERT_EQ(2, db.getEntries().size());
    EXPECT_EQ("Outfits", db.getEntries()[0]->getDisplayName());
    EXPECT_EQ(1, db.getEntries()[0]->getOptions().size());
    EXPECT_EQ("Other", db.getEntries()[1]->getDisplayName());
}

TEST_F(FomodDBTest, ToJsonSerializesAllEntries)
{
    // Arrange
    FomodDB db(tempDir, "test.db");

    // Create first entry
    std::vector<FomodOption> options1
        = { FomodOption("Option 1", "plugin1.esp", { "master1.esm" }, "Step 1", "Group 1") };
    auto entry1 = std::make_unique<FomodDbEntry>(12345, "First Mod", options1);

    // Create second entry
    std::vector<FomodOption> options2
        = { FomodOption("Option A", "pluginA.esp", { "masterA.esm" }, "Step A", "Group A"),
              FomodOption("Option B", "pluginB.esp", { "masterB.esm" }, "Step B", "Group B") };
    auto entry2 = std::make_unique<FomodDbEntry>(67890, "Second Mod", options2);

    // Add entries to DB
    db.addEntry(std::move(entry1));
    db.addEntry(std::move(entry2));

    // Act - Get JSON
    nlohmann::json result = db.toJson();

    // Assert
    ASSERT_TRUE(result.is_array());
    ASSERT_EQ(2, result.size());

    // Verify first entry
    EXPECT_EQ(12345, result[0]["modId"]);
    EXPECT_EQ("First Mod", result[0]["displayName"]);
    EXPECT_EQ(1, result[0]["options"].size());
    EXPECT_EQ("Option 1", result[0]["options"][0]["name"]);

    // Verify second entry
    EXPECT_EQ(67890, result[1]["modId"]);
    EXPECT_EQ("Second Mod", result[1]["displayName"]);
    EXPECT_EQ(2, result[1]["options"].size());
    EXPECT_EQ("Option A", result[1]["options"][0]["name"]);
    EXPECT_EQ("Option B", result[1]["options"][1]["name"]);
}
namespace {
// Minimal TES4 header with MAST subrecords, enough for PluginReader::readMasters.
void writePlugin(const std::filesystem::path& path, const std::vector<std::string>& masters)
{
    std::string body;
    for (const auto& master : masters) {
        const auto size = static_cast<uint16_t>(master.size() + 1);
        body += "MAST";
        body.append(reinterpret_cast<const char*>(&size), 2);
        body += master;
        body += '\0';
        constexpr uint16_t dataSize = 8;
        body += "DATA";
        body.append(reinterpret_cast<const char*>(&dataSize), 2);
        body.append(8, '\0');
    }
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    const auto recordSize = static_cast<uint32_t>(body.size());
    file.write("TES4", 4);
    file.write(reinterpret_cast<const char*>(&recordSize), 4);
    file.write(std::string(16, '\0').data(), 16);
    file.write(body.data(), static_cast<std::streamsize>(body.size()));
}
} // namespace

TEST_F(FomodDBTest, EntryRecordsEveryPluginOfAnOption)
{
    const auto root = std::filesystem::path(tempDir) / "extracted";
    writePlugin(root / "Data" / "Standalone.esp", { "Skyrim.esm" });
    writePlugin(root / "Data" / "Patch.esp", { "Skyrim.esm", "Other Mod.esp" });

    ModuleConfiguration config;
    ASSERT_TRUE(config.deserialize(
        QString::fromStdString((std::filesystem::path(TEST_DATA_DIR) / "multi-plugin-fomod.xml").string())));
    const std::vector<QString> paths { QString::fromStdString((root / "Data" / "Standalone.esp").string()),
        QString::fromStdString((root / "Data" / "Patch.esp").string()) };

    const auto entry = FomodDB::getEntryFromFomod(&config, paths, 7);

    ASSERT_EQ(entry->getOptions().size(), 1);
    const auto& option = entry->getOptions()[0];
    EXPECT_EQ(option.fileName, "Data\\Standalone.esp");
    EXPECT_TRUE(option.masters.empty()); // Vanilla masters are trimmed.
    ASSERT_EQ(option.plugins.size(), 2);
    EXPECT_EQ(option.plugins[1].fileName, "Data\\Patch.esp");
    EXPECT_EQ(option.plugins[1].masters, std::vector<std::string> { "Other Mod.esp" });
}

TEST_F(FomodDBTest, KnownMastersAreUsedForPluginsThatWereNotUnpacked)
{
    const auto root = std::filesystem::path(tempDir) / "extracted";
    writePlugin(root / "Data" / "Standalone.esp", { "Skyrim.esm" });

    ModuleConfiguration config;
    ASSERT_TRUE(config.deserialize(
        QString::fromStdString((std::filesystem::path(TEST_DATA_DIR) / "multi-plugin-fomod.xml").string())));
    // Patch.esp was not unpacked, because its masters are known.
    const std::vector<QString> paths { QString::fromStdString((root / "Data" / "Standalone.esp").string()) };
    MastersCache cache { { "patch.esp", { "Other Mod.esp" } } };

    const auto entry = FomodDB::getEntryFromFomod(&config, paths, 7, &cache);

    const auto& option = entry->getOptions()[0];
    ASSERT_EQ(option.plugins.size(), 2);
    EXPECT_EQ(option.plugins[1].fileName, "Data\\Patch.esp");
    EXPECT_EQ(option.plugins[1].masters, std::vector<std::string> { "Other Mod.esp" });
    EXPECT_TRUE(cache.contains("standalone.esp")); // Read from the unpacked file and remembered.
}

TEST_F(FomodDBTest, KnownMastersComeFromRecordedPlugins)
{
    FomodDB db(tempDir, "test.db");
    db.addEntry(std::make_shared<FomodDbEntry>(1, "Mod",
        std::vector<FomodOption> { FomodOption("Option", "Data\\Patch.ESP", { "Other Mod.esp" }, "Step", "Group") }));

    const auto known = db.knownMasters();
    ASSERT_TRUE(known.contains("patch.esp"));
    EXPECT_EQ(known.at("patch.esp"), std::vector<std::string> { "Other Mod.esp" });
    EXPECT_EQ(FomodDB::pluginKey("Data/Sub\\Patch.ESP"), "patch.esp");
}

TEST_F(FomodDBTest, EntriesAreFoundByArchiveStamp)
{
    FomodDB db(tempDir, "test.db");
    auto entry = std::make_shared<FomodDbEntry>(1, "Mod", std::vector<FomodOption> {});
    entry->setArchiveStamp("mod-1.7z|100|5");
    db.addEntry(entry);
    db.addEntry(std::make_shared<FomodDbEntry>(2, "No stamp", std::vector<FomodOption> {}));

    EXPECT_EQ(db.findByArchiveStamp("mod-1.7z|100|5"), entry);
    EXPECT_EQ(db.findByArchiveStamp("mod-1.7z|100|6"), nullptr);
    EXPECT_EQ(db.findByArchiveStamp(""), nullptr);
}
