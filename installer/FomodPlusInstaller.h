#pragma once

#include "PatchFinderHighlight.h"
#include "stringutil.h"

#include <iplugin.h>
#include <iplugininstaller.h>
#include <iplugininstallersimple.h>

#include "FomodInstallerWindow.h"
#include "lib/Logger.h"
#include "xml/FomodInfoFile.h"
#include "xml/ModuleConfiguration.h"
#include <nlohmann/json.hpp>
#include <optional>

#include <FOMODData/ArchiveStamp.h>
#include <FOMODData/FomodDB.h>
#include <FOMODData/InstallTarget.h>
#include <FOMODData/OptionFiles.h>
#include <QDialog>
#include <integration/FomodDataContent.h>

class FomodInstallerWindow;

using namespace MOBase;
using namespace std;

using ParsedFilesTuple = std::tuple<std::unique_ptr<FomodInfoFile>, std::unique_ptr<ModuleConfiguration>, QStringList>;

class FomodPlusInstaller final : public IPluginInstallerSimple {
    Q_OBJECT
    Q_INTERFACES(MOBase::IPlugin MOBase::IPluginInstaller)
    Q_PLUGIN_METADATA(IID "io.clearing.FomodPlus" FILE "fomodplus.json")

  public:
    bool init(IOrganizer* organizer) override;

    // constant values
    [[nodiscard]] QString name() const override { return StringConstants::Plugin::NAME.data(); }
    [[nodiscard]] QString author() const override { return StringConstants::Plugin::AUTHOR.data(); }
    [[nodiscard]] QString description() const override { return StringConstants::Plugin::DESCRIPTION.data(); }
    [[nodiscard]] VersionInfo version() const override { return { 1, 0, 0, VersionInfo::RELEASE_FINAL }; }

    [[nodiscard]] unsigned int priority() const override { return 999; /* Above installer_fomod's highest priority. */ }

    [[nodiscard]] std::vector<std::shared_ptr<const IPluginRequirement>> requirements() const override;

    [[nodiscard]] bool isManualInstaller() const override { return false; }

    [[nodiscard]] bool isArchiveSupported(std::shared_ptr<const IFileTree> tree) const override;

    [[nodiscard]] QList<PluginSetting> settings() const override;

    std::pair<nlohmann::json, IModInterface*> getExistingFomodJson(
        const GuessedValue<QString>& modName, const int& nexusId, const int& stepsInCurrentFomod) const;

    void clearPriorInstallData();

    EInstallResult install(
        GuessedValue<QString>& modName, std::shared_ptr<IFileTree>& tree, QString& version, int& nexusID) override;

    void onInstallationStart(QString const& archive, bool reinstallation, IModInterface* currentMod) override;

    void onInstallationEnd(EInstallResult result, IModInterface* newMod) override;

    [[nodiscard]] bool shouldShowImages() const;

    [[nodiscard]] bool shouldShowNotifications() const;
    bool shouldShowSidebarFilter() const;

    [[nodiscard]] bool shouldAutoRestoreChoices() const;

    [[nodiscard]] bool isWizardIntegrated() const;

    void toggleShouldShowImages() const;

    QString getSelectedColor() const;

    [[nodiscard]] QString getNexusGameName() const;

  private:
    Logger& log            = Logger::getInstance();
    IOrganizer* mOrganizer = nullptr;
    QString mFomodPath {};
    QString mUrl {};
    QString mArchivePath {}; // The archive of the running install. Set in onInstallationStart.
    bool mReinstallation { false }; // MO2's "Reinstall": the target mod was chosen on purpose.
    // The mod that the install can replace, and the stamp of its archive. When the install replaces that mod from
    // another archive, onInstallationEnd removes the fomod.db record of the old archive (its FOMOD name can differ).
    QString mReplacedModName {};
    std::string mReplacedStamp {};
    std::shared_ptr<nlohmann::json> mFomodJson { nullptr };
    bool mInstallerUsed { false };
    std::shared_ptr<FomodDataContent> mFomodContent { nullptr };
    std::unique_ptr<FomodDB> mFomodDb;

    void removeReplacedRecord(const IModInterface* newMod) const;

    // The Nexus file of an archive (from the ".meta" file of the download) and its FOMOD name.
    // pageName gets the name of the Nexus page.
    [[nodiscard]] static FileIdentity archiveIdentity(
        const QString& archivePath, const std::string& fomodName, QString* pageName = nullptr);
    // The archive of an installed mod, as an absolute path. Empty when the mod has none.
    [[nodiscard]] QString archivePathOf(const IModInterface* mod) const;
    // True when the archive is another Nexus file of the page of `existing` (for example its patches file).
    [[nodiscard]] bool isOtherFileOfPage(const IModInterface* existing, const FileIdentity& incoming);

    /**
     * @brief Retrieve the tree entry corresponding to the fomod directory.
     *
     * @param tree Tree to look-up the directory in.
     *
     * @return the entry corresponding to the fomod directory in the tree, or a null
     * pointer if the entry was not found.
     */
    [[nodiscard]] static shared_ptr<const IFileTree> findFomodDirectory(const shared_ptr<const IFileTree>& tree);

    [[nodiscard]] static QDialog::DialogCode showInstallerWindow(const shared_ptr<FomodInstallerWindow>& window);

    // The options that Patch Finder asks to mark for this install, if it started it. Clears the request.
    [[nodiscard]] std::optional<PatchFinderHighlight> takePatchFinderHighlight() const;

    // Tells the state and the source (Creation Club, base game or mod) of a file, for the option file list.
    [[nodiscard]] DescribeFile fileDescriber() const;

    [[nodiscard]] ParsedFilesTuple parseFomodFiles(const shared_ptr<IFileTree>& tree);

    static void appendImageFiles(
        vector<shared_ptr<const FileTreeEntry>>& entries, const shared_ptr<const IFileTree>& tree);

    void appendPluginFiles(vector<shared_ptr<const FileTreeEntry>>& entries, const shared_ptr<const IFileTree>& tree);

    void setupUiInjection() const;
    void toggleFeature(bool enabled) const;

    [[nodiscard]] bool shouldFallbackToLegacyInstaller() const;

    void logMessage(const LogLevel level, const std::string& message) const
    {
        log.logMessage(level, "[INSTALLER] " + message);
    }
};
