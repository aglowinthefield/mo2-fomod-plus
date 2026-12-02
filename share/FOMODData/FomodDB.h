#pragma once

#include <algorithm>
#include <cctype>
#include <fstream>
#include <stringutil.h>
#include <unordered_map>

#include <optional>
#include <QCoreApplication>
#include <QFileInfo>
#include <QSaveFile>

#include "FomodDBEntry.h"

#include <xml/ModuleConfiguration.h>

#include "PluginReader.h"

using FOMODDBEntries = std::vector<std::shared_ptr<FomodDbEntry>>;
using MastersCache   = std::unordered_map<std::string, std::vector<std::string>>; // FomodDB::pluginKey(file) -> masters

constexpr const char* FOMOD_DB_FILE = "fomod.db";

class FomodDB {
  public:
    /**
     *
     * @param moBasePath The organizer instance's basePath() value
     * @param dbName The filename of the db. Only settable for testing purposes.
     */
    explicit FomodDB(const std::string& moBasePath, const std::string& dbName = FOMOD_DB_FILE)
    {
        dbFilePath = (std::filesystem::path(moBasePath) / dbName).string();
        loadFromFile();
    }

    // TODO: Also pull from non install steps (requiredInstallFiles or whatever, and optional);
    static std::shared_ptr<FomodDbEntry> getEntryFromFomod(
        ModuleConfiguration* fomod, std::vector<QString> pluginPaths, int modId, MastersCache* cache = nullptr)
    {
        std::vector<FomodOption> options;
        for (const auto& installStep : fomod->installSteps.installSteps) {
            for (const auto& group : installStep.optionalFileGroups.groups) {
                for (const auto& plugin : group.plugins.plugins) {
                    // Create a DB entry for every FOMOD option (not just those with plugins)
                    // This allows searching/browsing all options, with master-matching for patches

                    std::vector<OptionPlugin> optionPlugins;

                    // Read every plugin file (.esp/.esm/.esl) of the option to get its masters for patch matching
                    for (const auto& file : plugin.files.files) {
                        if (file.isFolder || !isPluginFile(file.source)) {
                            continue;
                        }

                        const auto key = pluginKey(file.source);
                        if (cache) {
                            // Known masters: the plugin may not have been unpacked at all.
                            if (const auto cacheIt = cache->find(key); cacheIt != cache->end()) {
                                optionPlugins.push_back({ file.source, cacheIt->second });
                                continue;
                            }
                        }

                        // Normalize the source path for comparison (handle both / and \)
                        QString normalizedSource = QString::fromStdString(file.source).replace('\\', '/');

                        // Find the extracted path that ends with this file
                        auto it = std::ranges::find_if(pluginPaths, [&normalizedSource](const QString& path) {
                            QString normalizedPath = path;
                            normalizedPath.replace('\\', '/');
                            return normalizedPath.endsWith(normalizedSource, Qt::CaseInsensitive);
                        });
                        if (it == pluginPaths.end()) {
                            continue;
                        }

                        auto masters = PluginReader::readMasters(it->toStdString(), true);
                        if (cache) {
                            (*cache)[key] = masters;
                        }
                        optionPlugins.push_back({ file.source, std::move(masters) });
                    }

                    // The first plugin stays in fileName/masters for older readers of the database.
                    const std::string pluginFileName
                        = optionPlugins.empty() ? std::string {} : optionPlugins.front().fileName;
                    const std::vector<std::string> masters
                        = optionPlugins.empty() ? std::vector<std::string> {} : optionPlugins.front().masters;

                    // Extract TypeDescriptor patterns for condition-based suggestion
                    auto typePatterns = extractTypePatterns(plugin);

                    // Always create an option entry, even if no plugin files
                    options.emplace_back(plugin.name,
                        pluginFileName, // May be empty if no plugin files
                        masters, // May be empty if no plugin files
                        installStep.name, group.name, SelectionState::Unknown, std::move(typePatterns),
                        std::move(optionPlugins));
                }
            }
        }
        return std::make_shared<FomodDbEntry>(modId, fomod->moduleName, options);
    }

    // With upsert, the entry replaces every recorded copy of the same FOMOD (see isSameFomod), at the place of the
    // first copy.
    // The cache key of a plugin file: its file name in lower case, without the folder.
    [[nodiscard]] static std::string pluginKey(const std::string& path)
    {
        auto name = path.substr(path.find_last_of("/\\") + 1);
        std::ranges::transform(name, name.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return name;
    }

    // The masters of every recorded plugin, so that a rescan does not need to unpack them again.
    [[nodiscard]] MastersCache knownMasters() const
    {
        MastersCache known;
        for (const auto& entry : entries) {
            for (const auto& option : entry->getOptions()) {
                for (const auto& plugin : option.plugins) {
                    if (!plugin.fileName.empty()) {
                        known.try_emplace(pluginKey(plugin.fileName), plugin.masters);
                    }
                }
            }
        }
        return known;
    }

    [[nodiscard]] std::shared_ptr<FomodDbEntry> findByArchiveStamp(const std::string& stamp) const
    {
        if (stamp.empty()) {
            return nullptr;
        }
        const auto it = std::ranges::find_if(
            entries, [&stamp](const std::shared_ptr<FomodDbEntry>& e) { return e->getArchiveStamp() == stamp; });
        return it == entries.end() ? nullptr : *it;
    }

    void addEntry(const std::shared_ptr<FomodDbEntry>& entry, const bool upsert = true)
    {
        if (!upsert) {
            entries.emplace_back(entry);
            return;
        }
        const auto first = std::ranges::find_if(
            entries, [&entry](const std::shared_ptr<FomodDbEntry>& e) { return isSameFomod(*e, *entry); });
        if (first == entries.end()) {
            entries.emplace_back(entry);
            return;
        }
        *first = entry;
        const auto keep = first - entries.begin();
        for (auto i = entries.size(); i-- > static_cast<std::size_t>(keep) + 1;) {
            if (isSameFomod(*entries[i], *entry)) {
                entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(i));
            }
        }
    }

    // Two entries are the same FOMOD when the FOMOD names are equal and, if both have a Nexus ID, the IDs are equal.
    // One Nexus page can have more than one FOMOD (for example a main file and a patches file).
    // A record of a FOMOD whose name changed is removed with removeByArchiveStamp.
    [[nodiscard]] static bool isSameFomod(const FomodDbEntry& a, const FomodDbEntry& b)
    {
        if (a.getModId() > 0 && b.getModId() > 0 && a.getModId() != b.getModId()) {
            return false;
        }
        return a.getDisplayName() == b.getDisplayName();
    }

    // Removes the entries recorded from an archive. Returns true if an entry was removed.
    bool removeByArchiveStamp(const std::string& stamp)
    {
        if (stamp.empty()) {
            return false;
        }
        return std::erase_if(entries, [&stamp](const std::shared_ptr<FomodDbEntry>& e) {
            return e->getArchiveStamp() == stamp;
        }) > 0;
    }

    [[nodiscard]] const FOMODDBEntries& getEntries() { return entries; }

    void reload() { loadFromFile(); }

    // Opt-in checked loading: legacy installer callers retain their current behavior.
    // Construct a private workspace before publishing anything to readers.
    [[nodiscard]] static FomodDB createEmpty(const std::string& basePath)
    {
        FomodDB database;
        database.dbFilePath = (std::filesystem::path(basePath) / FOMOD_DB_FILE).string();
        return database;
    }

    // Absence is distinct from a successfully read, empty database.
    [[nodiscard]] static std::optional<FomodDB> loadChecked(const std::string& basePath)
    {
        auto database = createEmpty(basePath);
        if (!std::filesystem::exists(database.dbFilePath))
            return std::nullopt;

        std::ifstream file(database.dbFilePath);
        if (!file.is_open())
            throw std::runtime_error(QCoreApplication::translate("FomodDB", "Cannot read FOMOD database: %1")
                .arg(QString::fromStdString(database.dbFilePath)).toStdString());
        const auto json = nlohmann::json::parse(file);
        if (!json.is_array())
            throw std::runtime_error(QCoreApplication::translate("FomodDB", "FOMOD database must contain an array.").toStdString());
        for (const auto& entry : json) {
            if (!entry.is_object() || !entry.contains("options") || !entry.at("options").is_array())
                throw std::runtime_error(QCoreApplication::translate("FomodDB", "FOMOD database entry must contain an options array.").toStdString());
            database.entries.push_back(std::make_shared<FomodDbEntry>(entry));
        }
        return database;
    }

    // Atomic replacement: an unsuccessful write never truncates the previous database.
    void saveChecked() const
    {
        QSaveFile file(QString::fromStdString(dbFilePath));
        const auto data = toJson().dump(2);
        if (!file.open(QIODevice::WriteOnly)
            || file.write(data.data(), static_cast<qint64>(data.size())) != static_cast<qint64>(data.size())
            || !file.commit())
            throw std::runtime_error(QCoreApplication::translate("FomodDB", "Cannot save FOMOD database: %1")
                .arg(file.errorString()).toStdString());
    }

    void saveToFile() const
    {
        try {
            std::ofstream file(dbFilePath);
            if (!file.is_open()) {
                return;
            }

            file << toJson().dump(2); // Pretty-print with 2-space indentation
            file.close();
        } catch ([[maybe_unused]] const std::exception& e) {
            // Handle saving errors
        }
    }

    [[nodiscard]] nlohmann::json toJson() const
    {
        nlohmann::json jsonArray = nlohmann::json::array();

        for (const auto& entry : entries) {
            jsonArray.push_back(entry->toJson());
        }

        return jsonArray;
    }

  private:
    FomodDB() = default;

    FOMODDBEntries entries;
    std::string dbFilePath;

    static std::string pluginTypeToString(PluginTypeEnum type)
    {
        switch (type) {
        case PluginTypeEnum::Recommended:
            return "Recommended";
        case PluginTypeEnum::Required:
            return "Required";
        case PluginTypeEnum::Optional:
            return "Optional";
        case PluginTypeEnum::NotUsable:
            return "NotUsable";
        case PluginTypeEnum::CouldBeUsable:
            return "CouldBeUsable";
        default:
            return "Optional";
        }
    }

    static std::string fileDependencyStateToString(FileDependencyTypeEnum state)
    {
        switch (state) {
        case FileDependencyTypeEnum::Active:
            return "Active";
        case FileDependencyTypeEnum::Inactive:
            return "Inactive";
        case FileDependencyTypeEnum::Missing:
            return "Missing";
        default:
            return "Missing";
        }
    }

    static StoredDependencies convertCompositeDependency(const CompositeDependency& cd)
    {
        StoredDependencies deps;
        deps.operatorType = (cd.operatorType == OperatorTypeEnum::OR) ? "Or" : "And";

        for (const auto& fd : cd.fileDependencies) {
            deps.fileDependencies.push_back({ fd.file, fileDependencyStateToString(fd.state) });
        }

        for (const auto& fd : cd.flagDependencies) {
            deps.flagDependencies.push_back({ fd.flag, fd.value });
        }

        for (const auto& nd : cd.nestedDependencies) {
            deps.nestedDependencies.push_back(convertCompositeDependency(nd));
        }

        return deps;
    }

    static std::vector<StoredTypePattern> extractTypePatterns(const Plugin& plugin)
    {
        std::vector<StoredTypePattern> patterns;

        // Extract dependency patterns from TypeDescriptor
        for (const auto& pattern : plugin.typeDescriptor.dependencyType.patterns.patterns) {
            StoredTypePattern stored;
            stored.type         = pluginTypeToString(pattern.type);
            stored.dependencies = convertCompositeDependency(pattern.dependencies);
            patterns.push_back(std::move(stored));
        }

        // If no dependency patterns exist but the static type is Recommended/Required,
        // store it as a pattern with empty dependencies (always-true)
        if (patterns.empty() && plugin.typeDescriptor.type != PluginTypeEnum::Optional
            && plugin.typeDescriptor.type != PluginTypeEnum::UNKNOWN) {
            StoredTypePattern fallback;
            fallback.type                 = pluginTypeToString(plugin.typeDescriptor.type);
            fallback.dependencies.operatorType = "And";
            patterns.push_back(std::move(fallback));
        }

        // Also check dependencyType.defaultType as a fallback
        if (patterns.empty() && plugin.typeDescriptor.dependencyType.defaultType.has_value()) {
            auto defaultType = plugin.typeDescriptor.dependencyType.defaultType.value();
            if (defaultType != PluginTypeEnum::Optional && defaultType != PluginTypeEnum::UNKNOWN) {
                StoredTypePattern fallback;
                fallback.type                 = pluginTypeToString(defaultType);
                fallback.dependencies.operatorType = "And";
                patterns.push_back(std::move(fallback));
            }
        }

        return patterns;
    }

    void loadFromFile()
    {
        entries.clear();

        // Create empty file if it doesn't exist
        if (!std::filesystem::exists(dbFilePath)) {
            std::ofstream file(dbFilePath);
            file << "[]"; // Empty JSON array
            file.close();
            return; // No entries to load
        }

        try {
            // Read and parse the JSON file
            std::ifstream file(dbFilePath);
            if (!file.is_open()) {
                return;
            }

            nlohmann::json jsonArray = nlohmann::json::parse(file);

            // Ensure it's an array
            if (!jsonArray.is_array()) {
                return;
            }

            // Process each entry in the array
            for (const auto& entryJson : jsonArray) {
                entries.push_back(std::make_unique<FomodDbEntry>(entryJson));
            }
        } catch ([[maybe_unused]] const std::exception& e) {
            // Handle parsing errors (leave entries empty)
        }
    }
};
