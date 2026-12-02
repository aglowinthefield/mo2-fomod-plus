#pragma once

#include "ArchiveExtractor.h"
#include "ArchiveStamp.h"
#include "FomodDB.h"
#include "ParallelRunner.h"
#include "stringutil.h"
#include "xml/ModuleConfiguration.h"

#include <QDir>
#include <QString>
#include <functional>
#include <imodinterface.h>
#include <imoinfo.h>
#include <nlohmann/json.hpp>

struct RescanResult {
    int totalModsProcessed  = 0;
    int successfullyScanned = 0;
    int unchanged           = 0; // Same archive as the recorded entry: not unpacked, only the choices were updated.
    int skippedNoOptions    = 0; // FOMODs with no installSteps/options to track
    int missingArchives     = 0;
    int parseErrors         = 0;
    std::vector<std::string> failedMods; // Only actual failures, not skipped mods
};

struct RescanOptions {
    // false: reuse the recorded entry of an archive that did not change (same name, size and date).
    bool rescanAll = false;
    // Archives unpacked at the same time. 1 unpacks one archive at a time.
    int threads = 1;
};

/**
 * Orchestrates rescanning of all mods with stored FOMOD choices to repopulate the database.
 * Used when fomod.db is missing or needs to be regenerated from existing installations.
 *
 * MO2 is only called on the calling thread. Worker threads only unpack and read archives.
 */
class FomodRescan {
  public:
    // current/total count the mods. modName is empty while several archives are unpacked at the same time.
    using ProgressCallback = std::function<void(int current, int total, const QString& modName)>;

    FomodRescan(MOBase::IOrganizer* organizer, FomodDB* db)
        : mOrganizer(organizer)
        , mFomodDb(db)
    {
    }

    /**
     * Scan all mods that have stored FOMOD Plus choices and repopulate the database.
     * @param progressCallback Optional callback for progress updates
     * @param persist Save the database after scanning (false for a caller-owned workspace).
     * @param options What to scan, and how many archives to unpack at the same time.
     * Progress callbacks may throw to cancel before persistence.
     * @return RescanResult with statistics about the scan
     */
    RescanResult scanAllModsWithChoices(
        const ProgressCallback& progressCallback = nullptr, bool persist = true, const RescanOptions& options = {})
    {
        RescanResult result;

        const auto modList = mOrganizer->modList();
        if (!modList) {
            return result;
        }

        // First pass, on this thread: read everything that needs MO2.
        std::vector<Job> jobs;
        int current = 0;
        std::vector<MOBase::IModInterface*> modsWithChoices;
        for (const auto& modName : modList->allMods()) {
            auto* mod = modList->getMod(modName);
            if (mod && hasStoredChoices(mod)) {
                modsWithChoices.push_back(mod);
            }
        }
        result.totalModsProcessed = static_cast<int>(modsWithChoices.size());
        const auto total          = result.totalModsProcessed;

        for (auto* mod : modsWithChoices) {
            const auto installationFile = mod->installationFile();
            const auto archivePath      = installationFile.isEmpty() || QDir(installationFile).isAbsolute()
                     ? installationFile
                     : mOrganizer->downloadsPath() + "/" + installationFile;
            if (archivePath.isEmpty() || !QFile::exists(archivePath)) {
                result.missingArchives++;
                result.failedMods.push_back(mod->name().toStdString() + " (missing archive)");
                if (progressCallback) {
                    progressCallback(++current, total, mod->name());
                }
                continue;
            }

            Job job { archivePath, mod->nexusId(), archiveStamp(archivePath), mod->name(), getStoredChoices(mod) };
            if (!options.rescanAll) {
                if (const auto recorded = mFomodDb->findByArchiveStamp(job.stamp)) {
                    // The archive did not change: only the choices can be new.
                    recorded->applySelections(job.choices);
                    result.unchanged++;
                    if (progressCallback) {
                        progressCallback(++current, total, mod->name());
                    }
                    continue;
                }
            }
            jobs.push_back(std::move(job));
        }

        // Second pass, on worker threads: unpack and read the archives.
        // Plugins with known masters (from fomod.db) are not unpacked.
        const auto known      = mFomodDb->knownMasters();
        const auto unpacked   = current;
        const bool showsNames = options.threads <= 1;
        const auto results    = runParallel<Job, JobResult>(
            jobs, options.threads, [&known](const Job& job) { return processArchive(job, known); },
            [&](std::size_t done) {
                if (progressCallback) {
                    const auto index = static_cast<int>(done);
                    progressCallback(unpacked + index, total,
                        showsNames && done < jobs.size() ? jobs[done].modName : QString());
                }
            });

        // Third pass, on this thread: record the results.
        MastersCache learned;
        for (std::size_t i = 0; i < jobs.size(); ++i) {
            const auto& job      = jobs[i];
            const auto& outcome  = results[i];
            for (const auto& [plugin, masters] : outcome.learned) {
                learned.try_emplace(plugin, masters);
            }
            switch (outcome.outcome) {
            case ScanOutcome::Success:
                outcome.entry->applySelections(job.choices);
                mFomodDb->addEntry(outcome.entry, true);
                result.successfullyScanned++;
                break;
            case ScanOutcome::ParseError:
                result.parseErrors++;
                result.failedMods.push_back(job.modName.toStdString() + " (parse error: " + outcome.error + ")");
                break;
            case ScanOutcome::NoOptions:
                // Not a failure - FOMOD exists but has no installSteps/options to track
                result.skippedNoOptions++;
                break;
            }
        }

        // Save the database
        if (persist) {
            mFomodDb->saveToFile();
        }

        std::cout << "[FomodRescan] " << jobs.size() << " archives unpacked, " << result.unchanged
                  << " unchanged, " << known.size() << " plugins with known masters, " << learned.size()
                  << " plugins read" << std::endl;

        return result;
    }

  private:
    MOBase::IOrganizer* mOrganizer;
    FomodDB* mFomodDb;

    enum class ScanOutcome {
        Success,
        ParseError,
        NoOptions // FOMOD exists but has no installSteps/options to track
    };

    struct Job {
        QString archivePath;
        int modId = 0;
        std::string stamp;
        QString modName;
        nlohmann::json choices;
    };

    struct JobResult {
        ScanOutcome outcome = ScanOutcome::NoOptions;
        std::string error;
        std::shared_ptr<FomodDbEntry> entry;
        MastersCache learned; // Masters read from plugins that were unpacked.
    };

    /**
     * Check if a mod has stored FOMOD Plus choices (non-zero pluginSetting).
     */
    bool hasStoredChoices(MOBase::IModInterface* mod) const
    {
        const auto fomodData = mod->pluginSetting(StringConstants::Plugin::NAME.data(), "fomod", 0);

        if (!fomodData.isValid() || fomodData.isNull()) {
            return false;
        }

        // Check if it's actually valid JSON with steps
        try {
            const auto json = nlohmann::json::parse(fomodData.toString().toStdString());
            return json.contains("steps") && json["steps"].is_array() && !json["steps"].empty();
        } catch (...) {
            return false;
        }
    }

    /**
     * Get the stored choices JSON from a mod's pluginSetting.
     */
    nlohmann::json getStoredChoices(MOBase::IModInterface* mod) const
    {
        const auto fomodData = mod->pluginSetting(StringConstants::Plugin::NAME.data(), "fomod", 0);

        try {
            return nlohmann::json::parse(fomodData.toString().toStdString());
        } catch (...) {
            return nlohmann::json();
        }
    }

    /**
     * Runs on a worker thread: unpack the FOMOD files of one archive and build its DB entry. Does not call MO2.
     */
    static JobResult processArchive(const Job& job, const MastersCache& known)
    {
        JobResult result;
        try {
            auto extractionResult = ArchiveExtractor::extractFomodData(job.archivePath, nullptr,
                [&known](const QString& path) { return known.contains(FomodDB::pluginKey(path.toStdString())); });
            if (!extractionResult.success) {
                return { ScanOutcome::ParseError, "extraction: " + extractionResult.errorMessage.toStdString() };
            }

            auto moduleConfig = std::make_unique<ModuleConfiguration>();
            if (!moduleConfig->deserialize(extractionResult.moduleConfigPath)) {
                return { ScanOutcome::ParseError, "XML deserialization failed" };
            }

            MastersCache cache = known;
            auto entry = FomodDB::getEntryFromFomod(moduleConfig.get(), extractionResult.pluginPaths, job.modId, &cache);
            if (!entry || entry->getOptions().empty()) {
                // Not a failure - FOMOD exists but has no installSteps/options to track
                return { ScanOutcome::NoOptions };
            }
            entry->setArchiveStamp(job.stamp);
            result.outcome = ScanOutcome::Success;
            result.entry   = std::move(entry);
            for (auto& [plugin, masters] : cache) {
                if (!known.contains(plugin)) {
                    result.learned.emplace(plugin, std::move(masters));
                }
            }
            return result;
        } catch (const std::exception& e) {
            return { ScanOutcome::ParseError, std::string("exception: ") + e.what() };
        } catch (...) {
            return { ScanOutcome::ParseError, "unknown exception" };
        }
    }
};
