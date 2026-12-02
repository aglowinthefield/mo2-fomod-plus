#pragma once
#include "../installer/lib/Logger.h"
#include "../share/FOMODData/FomodRescan.h"
#include "lib/InstallCheck.h"
#include "lib/PatchFinder.h"

#include <iplugindiagnose.h>
#include <iplugintool.h>
#include <memory>
#include <optional>
#include <qtmetamacros.h>

#include <QSet>
#include <QString>
#include <QStringList>

class QMainWindow;
class QTreeWidget;
class QHBoxLayout;
class QLayout;
class QWidget;

namespace MOBase {
class IModInterface;
}

using namespace MOBase;

class FomodPlusPatchFinder final : public IPluginTool, public IPluginDiagnose {
  Q_OBJECT
  Q_INTERFACES(MOBase::IPlugin MOBase::IPluginTool MOBase::IPluginDiagnose)
#if QT_VERSION >= QT_VERSION_CHECK(5, 0, 0)
  Q_PLUGIN_METADATA(IID "io.clearing.FomodPlusPatchFinder" FILE "fomodpluspatchfinder.json")
#endif

public:
  bool init(IOrganizer* organizer) override;

  [[nodiscard]] QString name() const override { return tr("Patch Finder"); };

  [[nodiscard]] QString author() const override { return "clearing"; };

  [[nodiscard]] QString description() const override
  {
    return tr("Find missing patches from FOMODs in your load order.");
  };

  [[nodiscard]] VersionInfo version() const override { return { 1, 0, 0, VersionInfo::RELEASE_BETA }; };

  [[nodiscard]] QList<PluginSetting> settings() const override;

  [[nodiscard]] QString displayName() const override { return tr("Patch Finder"); };

  [[nodiscard]] QString tooltip() const override { return tr("Find missing patches from FOMODs in your load order."); };

  [[nodiscard]] QIcon icon() const override { return QIcon(":/fomod/hat"); }

  void display() const override;

  // IPluginDiagnose: open suggestions show in the MO2 notification area.
  [[nodiscard]] std::vector<unsigned int> activeProblems() const override;
  [[nodiscard]] QString shortDescription(unsigned int key) const override;
  [[nodiscard]] QString fullDescription(unsigned int key) const override;
  [[nodiscard]] bool hasGuidedFix(unsigned int key) const override;
  void startGuidedFix(unsigned int key) const override;

private:
  static constexpr unsigned int PROBLEM_OPEN_SUGGESTIONS = 1;

  QMainWindow* mMainWindow { nullptr };
  Logger& log = Logger::getInstance();
  QDialog* mDialog { nullptr };
  IOrganizer* mOrganizer { nullptr };
  mutable std::unique_ptr<PatchFinder> mPatchFinder { nullptr };
  std::optional<RescanResult> mRescanResult;
  RescanOptions mRescanOptions;
  // Kept when the window is built again after an action.
  mutable QString mSearchText;
  mutable bool mBrowseOpen = false;
  // The options that the user checked in the list (see optionKey), for the dismiss buttons.
  mutable QSet<QString> mCheckedOptions;
  // Mods that may have the files of another Nexus file of their page. Read again when it is reset.
  mutable std::optional<std::vector<InstallIssue>> mInstallIssues;

  void rebuild() const;
  void addFreshnessBanner(const PatchView& view) const;
  void applyAction(PatchAction action) const;
  void reportAction(const PatchActionResult& result) const;
  void setupEmptyState() const;
  void setupPatchList() const;
  void onRescanClicked();
  void populateSuggested(QWidget* container, const QString& filter) const;
  void populateBrowseTree(QTreeWidget* tree, const QString& filter) const;
  bool reinstall(int modId, const std::string& displayName, const std::string& entryStamp);
  bool rescan(FomodDB& workspace);

  [[nodiscard]] bool settingEnabled(const QString& key) const;
  [[nodiscard]] PatchActionResult applySilently(PatchAction action) const;
  void notifyChanged() const;
  void redrawIfOpen() const;
  void onModInstalled(IModInterface* mod);
  void showFindForModDialog() const;
  void populateOptionTree(QTreeWidget* tree, const PatchQuery& query, bool dismissedList = false) const;
  [[nodiscard]] std::optional<std::string> askNote(const QString& title, const std::string& current) const;
  void dismissOption(const PatchHandle& handle, const std::string& previousNote) const;
  void editNote(const PatchHandle& handle, const std::string& current) const;
  void addOptionTreeMenu(QTreeWidget* tree, const std::function<void()>& refill) const;
  void showDismissedDialog() const;
  void updateDismissBar() const;
  void dismissChecked(const std::string& note) const;
  [[nodiscard]] static QStringList pluginsOfMod(const IModInterface* mod);
  [[nodiscard]] static QString reasonText(const PatchOptionRow& row);
  [[nodiscard]] static QString sectionTitle(SuggestionSection section);
  static void addSectionHeader(QWidget* container, QLayout* layout, const PatchSection& section);
  static QHBoxLayout* addHeader(QWidget* container, QLayout* layout, const QString& titleText, const QString& hint);
  [[nodiscard]] const std::vector<InstallIssue>& installIssues() const;
  [[nodiscard]] QStringList ignoredInstallIssues() const;
  void setIgnoredInstallIssues(const QStringList& keys) const;
  int populateInstallIssues(QWidget* container, QLayout* layout, const QString& filter) const;
  void setInstallerHighlight(const QString& value) const;

  void logMessage(const LogLevel level, const std::string& message) const
  {
    log.logMessage(level, "[PATCHFINDER] " + message);
  }
};
