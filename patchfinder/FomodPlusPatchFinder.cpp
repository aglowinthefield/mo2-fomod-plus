#include "FomodPlusPatchFinder.h"
#include "PatchFinderHighlight.h"
#include "stringutil.h"

#include <ifiletree.h>
#include <imodinterface.h>
#include <imodlist.h>
#include <imoinfo.h>
#include <ipluginlist.h>
#include <algorithm>
#include <functional>
#include <stdexcept>

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QMainWindow>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QTextDocument>
#include <QScrollBar>
#include <QSet>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

using namespace MOBase;
using namespace std;

namespace {
constexpr int HandleRole    = Qt::UserRole;
constexpr int DismissedRole = Qt::UserRole + 1;
constexpr int OpenRole      = Qt::UserRole + 2;
constexpr int KeyRole       = Qt::UserRole + 3; // Stays the same across refreshes, unlike the handle.
constexpr int NoteRole      = Qt::UserRole + 4;

QString optionKey(const PatchModRow& mod, const PatchOptionRow& row)
{
  return QString::fromStdString(std::to_string(mod.modId) + "\n" + mod.displayName + "\n" + row.option.step + "\n"
      + row.option.group + "\n" + row.option.name);
}

// Sorts by the text of the sort column, without case.
class SortableItem final : public QTreeWidgetItem {
public:
  using QTreeWidgetItem::QTreeWidgetItem;

  bool operator<(const QTreeWidgetItem& other) const override
  {
    const int column = treeWidget() != nullptr ? treeWidget()->sortColumn() : 0;
    return text(column).compare(other.text(column), Qt::CaseInsensitive) < 0;
  }
};

PatchHandle handleOf(const QTreeWidgetItem* item)
{
  const auto values = item->data(0, HandleRole).toList();
  return { values.value(0).toULongLong(), static_cast<std::size_t>(values.value(1).toULongLong()),
    static_cast<std::size_t>(values.value(2).toULongLong()) };
}

// Sets the scroll bar to `value`. The new list gets its size after the layout runs, so the value is set again
// when the range grows, until the range is large enough or one second has passed.
void restoreScroll(QScrollBar* bar, const int value)
{
  if (value <= 0)
    return;
  bar->setValue(value);
  if (bar->value() == value)
    return;
  auto connection = std::make_shared<QMetaObject::Connection>();
  *connection     = QObject::connect(bar, &QScrollBar::rangeChanged, bar, [bar, value, connection](int, int max) {
    bar->setValue(value);
    if (max >= value)
      QObject::disconnect(*connection);
  });
  // Stop soon, so that a later change of the list does not move the user back.
  QTimer::singleShot(1000, bar, [connection] { QObject::disconnect(*connection); });
}

QString dismissTooltip()
{
  return QCoreApplication::translate("FomodPlusPatchFinder",
      "Hide this option. It comes back when what it matches changes (for example a mod update), or when it matches "
      "something new.");
}

// What supplies a plugin or mod: name, version and archive. A change of one of them ends dismissals that use it.
std::string originText(const IModInterface* mod)
{
  return (mod->name() + "@" + mod->version().canonicalString() + "@" + mod->installationFile()).toStdString();
}
} // namespace

#pragma region Initialization

bool FomodPlusPatchFinder::init(IOrganizer* organizer)
{
  mOrganizer = organizer;
  mDialog    = new QDialog();
  mDialog->setWindowTitle(tr("Patch Finder"));
  mDialog->setMinimumSize(400, 200);
  log.setLogFilePath(QDir::currentPath().toStdString() + "/logs/fomodplus-patchfinder.log");

  PatchFinderInputs inputs;
  inputs.captureInstalled = [this] {
    PatchFinderInputs::InstalledState installed;
    auto* mods    = mOrganizer->modList();
    auto* plugins = mOrganizer->pluginList();
    if (!mods || !plugins)
      throw std::runtime_error(tr("The MO2 mod or plugin list is unavailable.").toStdString());
    for (const auto& modName : mods->allMods()) {
      const auto* mod = mods->getMod(modName);
      if (!mod)
        throw std::runtime_error(tr("Could not read mod: %1").arg(modName).toStdString());
      installed.modNames.push_back(modName.toStdString());
      const auto tree = mod->fileTree();
      if (!tree)
        throw std::runtime_error(tr("Could not read files for mod: %1").arg(modName).toStdString());
      for (const auto& file : *tree) {
        if (!file)
          throw std::runtime_error(tr("Could not read files for mod: %1").arg(modName).toStdString());
        if (file->isFile() && isPluginFile(file->name()))
          installed.plugins.insert(file->name().toStdString());
      }
      installed.origins["mod:" + modName.toLower().toStdString()] = originText(mod);
    }
    // Plugins outside the mods, in the game's Data folder (base game and Creation Club content).
    for (const auto& name : plugins->pluginNames())
      installed.plugins.insert(name.toStdString());
    // The mod that wins each plugin. A dismissal ends when this mod, or its version or archive, changes.
    for (const auto& plugin : installed.plugins) {
      const auto name   = QString::fromStdString(plugin);
      const auto origin = plugins->origin(name);
      const auto* mod   = origin.isEmpty() ? nullptr : mods->getMod(origin);
      installed.origins[name.toLower().toStdString()] = mod ? originText(mod) : origin.toStdString();
    }
    installed.resolve = [this, plugins](const std::string& fileName) -> std::string {
      if (!isPluginFile(fileName))
        return mOrganizer->resolvePath(QString::fromStdString(fileName)).isEmpty() ? "Missing" : "Active";
      const auto state = plugins->state(QString::fromStdString(fileName));
      if (state & IPluginList::STATE_ACTIVE)
        return "Active";
      if (state & IPluginList::STATE_INACTIVE)
        return "Inactive";
      return "Missing";
    };
    return installed;
  };
  inputs.reinstall = [this](int modId, const std::string& displayName, const std::string& entryStamp) {
    return reinstall(modId, displayName, entryStamp);
  };
  inputs.rescan    = [this](FomodDB& workspace) { return rescan(workspace); };
  mPatchFinder     = std::make_unique<PatchFinder>(mOrganizer->basePath().toStdString(), std::move(inputs));
  mOrganizer->onUserInterfaceInitialized([this](QMainWindow* window) {
    mMainWindow = window;
    // Keep the non-modal window above MO2.
    mDialog->setParent(window, mDialog->windowFlags() | Qt::Dialog);
    // This first refresh is the baseline for "new" suggestions after later installs.
    (void)applySilently({ PatchActionKind::Refresh, {} });
    notifyChanged();
  });
  if (auto* mods = mOrganizer->modList()) {
    mods->onModInstalled([this](IModInterface* mod) { onModInstalled(mod); });
    mods->onModRemoved([this](const QString&) {
      mInstallIssues.reset();
      if (applySilently({ PatchActionKind::Refresh, {} }).completed)
        redrawIfOpen();
      notifyChanged();
    });
  }
  return true;
}

#pragma endregion

#pragma region Settings
QList<PluginSetting> FomodPlusPatchFinder::settings() const
{
  return { { QStringLiteral("notify_after_install"),
               QStringLiteral("After a mod is installed, show the FOMOD options of earlier mods that it makes useful."),
               true },
    { QStringLiteral("show_in_notifications"),
        QStringLiteral("Show open patch suggestions in the MO2 notification area."), true },
    { QStringLiteral("rescan_threads"),
        QStringLiteral("Archives that Rescan unpacks at the same time (1 to 8). Set 1 if Rescan is unstable."), 3 } };
}

bool FomodPlusPatchFinder::settingEnabled(const QString& key) const
{
  return mOrganizer->pluginSetting(name(), key).toBool();
}
#pragma endregion

#pragma region Helpers
PatchActionResult FomodPlusPatchFinder::applySilently(PatchAction action) const
{
  const auto result = mPatchFinder->apply(action);
  if (!result.error.empty())
    logMessage(INFO, result.error);
  return result;
}

void FomodPlusPatchFinder::redrawIfOpen() const
{
  if (mDialog != nullptr && mDialog->isVisible())
    QTimer::singleShot(0, mDialog, [this] { rebuild(); });
}

void FomodPlusPatchFinder::notifyChanged() const
{
  // MO2 registers the callback when it loads diagnose plugins. Before that, there is nothing to notify.
  try {
    const_cast<FomodPlusPatchFinder*>(this)->invalidate();
  } catch (const std::bad_function_call&) {
  }
}

QStringList FomodPlusPatchFinder::pluginsOfMod(const IModInterface* mod)
{
  QStringList plugins;
  if (mod == nullptr)
    return plugins;
  const auto tree = mod->fileTree();
  if (!tree)
    return plugins;
  for (const auto& file : *tree)
    if (file && file->isFile() && isPluginFile(file->name()))
      plugins << file->name();
  return plugins;
}

QString FomodPlusPatchFinder::reasonText(const PatchOptionRow& row)
{
  QString text;
  if (row.tier == SuggestionTier::Deselected)
    text = tr("You turned this off during install. ");
  switch (row.reason) {
  case SuggestionReason::Masters:
    return text + tr("All masters of its plugin are installed.");
  case SuggestionReason::Conditions:
    return text + tr("The FOMOD recommends it for your current load order.");
  case SuggestionReason::Name:
    return text + tr("Its name matches the installed mod \"%1\".").arg(QString::fromStdString(row.matchedModName));
  case SuggestionReason::MissingMasters: {
    QStringList masters;
    for (const auto& master : row.missingMasters)
      masters << QString::fromStdString(master);
    return tr("It is installed, but its plugin needs masters that are not installed: %1").arg(masters.join(", "));
  }
  default:
    break;
  }
  if (row.alreadyInstalled)
    return tr("Installed.");
  if (row.option.selectionState == SelectionState::Selected)
    return tr("Selected during install.");
  if (row.mastersMissing)
    return tr("A master of its plugin is not installed.");
  return tr("Its FOMOD condition does not match your setup yet.");
}
#pragma endregion

#pragma region Install Notification
void FomodPlusPatchFinder::onModInstalled(IModInterface* mod)
{
  if (mod == nullptr || !mPatchFinder)
    return;
  // A reinstall started from Patch Finder is busy here; it refreshes itself when it ends.
  mInstallIssues.reset(); // The install can merge into, or replace, another mod.
  const auto result = applySilently({ PatchActionKind::Refresh, {} });
  notifyChanged();
  if (result.completed)
    redrawIfOpen(); // The new FOMOD choices are in fomod.db now.
  if (!result.completed || !settingEnabled(QStringLiteral("notify_after_install")))
    return;

  // The user has just gone through the FOMOD of this mod, so its own options are left out.
  PatchQuery newQuery;
  newQuery.newOnly        = true;
  newQuery.excludeModId   = mod->nexusId();
  newQuery.excludeModName = mod->name().toStdString();
  const auto fresh        = mPatchFinder->view(newQuery);

  // Options of other FOMODs that name a plugin of the new mod and have all their masters installed, but do not
  // qualify yet (a FOMOD condition still blocks them, for example the plugin must be active first).
  PatchView waiting;
  const auto plugins = pluginsOfMod(mod);
  if (!plugins.isEmpty()) {
    std::vector<std::string> names;
    for (const auto& plugin : plugins)
      names.push_back(plugin.toStdString());
    waiting = mPatchFinder->view(PatchQuery::waitingFor(std::move(names), mod->nexusId(), mod->name().toStdString()));
  }

  constexpr int maxLines = 20;
  int lines              = 0;
  int hidden             = 0;
  const auto addLine     = [&](QString& html, const PatchModRow& owner, const PatchOptionRow& row) {
    if (lines++ >= maxLines) {
      ++hidden;
      return;
    }
    html += QStringLiteral("<li><b>%1</b> &gt; %2<br><small>%3</small></li>")
                .arg(QString::fromStdString(owner.displayName).toHtmlEscaped(),
                    QString::fromStdString(row.option.name).toHtmlEscaped(), reasonText(row).toHtmlEscaped());
  };

  QString freshHtml;
  for (const auto& owner : fresh.mods)
    for (const auto& row : owner.options)
      addLine(freshHtml, owner, row);
  QString waitingHtml;
  for (const auto& owner : waiting.mods)
    for (const auto& row : owner.options)
      addLine(waitingHtml, owner, row);
  if (freshHtml.isEmpty() && waitingHtml.isEmpty())
    return;

  QString text = tr("<p>You installed <b>%1</b>.</p>").arg(mod->name().toHtmlEscaped());
  if (!freshHtml.isEmpty())
    text += tr("<p>These options in earlier FOMODs may now apply:</p>") + "<ul>" + freshHtml + "</ul>";
  if (!waitingHtml.isEmpty())
    text += tr("<p>These options in earlier FOMODs name a plugin of this mod. Their masters are installed, but a "
               "FOMOD condition does not match yet (for example, the plugin must be active first):</p>")
        + "<ul>" + waitingHtml + "</ul>";
  if (hidden > 0)
    text += tr("<p>And %1 more. Open Patch Finder to see all of them.</p>").arg(hidden);

  auto* box = new QMessageBox(QMessageBox::Information, tr("Patch Finder"), text, QMessageBox::Close, mMainWindow);
  box->setTextFormat(Qt::RichText);
  box->setAttribute(Qt::WA_DeleteOnClose);
  auto* openButton = box->addButton(tr("Open Patch Finder"), QMessageBox::AcceptRole);
  connect(box, &QMessageBox::buttonClicked, this, [this, openButton](QAbstractButton* button) {
    if (button == openButton)
      QTimer::singleShot(0, this, [this] { display(); });
  });
  box->open(); // Not modal: MO2 stays usable.
}
#pragma endregion

#pragma region Diagnose
std::vector<unsigned int> FomodPlusPatchFinder::activeProblems() const
{
  if (!mPatchFinder || !settingEnabled(QStringLiteral("show_in_notifications")))
    return {};
  // Name matches are too uncertain for a notification; they show only inside Patch Finder.
  const auto view = mPatchFinder->view({ true, {}, SuggestionTier::Suggested });
  if (view.freshness == PatchFreshness::Unavailable || view.suggestedCount + view.deselectedCount == 0)
    return {};
  return { PROBLEM_OPEN_SUGGESTIONS };
}

QString FomodPlusPatchFinder::shortDescription(unsigned int key) const
{
  if (key != PROBLEM_OPEN_SUGGESTIONS || !mPatchFinder)
    return {};
  const auto view = mPatchFinder->view({ true, {}, SuggestionTier::Suggested });
  return tr("%1 FOMOD options may now apply to your setup")
      .arg(static_cast<qulonglong>(view.suggestedCount + view.deselectedCount));
}

QString FomodPlusPatchFinder::fullDescription(unsigned int key) const
{
  if (key != PROBLEM_OPEN_SUGGESTIONS || !mPatchFinder)
    return {};
  constexpr int maxLines = 30;
  int lines              = 0;
  QString html           = tr("<p>Options in FOMODs you installed earlier now match your mod setup:</p><ul>");
  for (const auto tier : { SuggestionTier::Suggested, SuggestionTier::Deselected }) {
    const auto view = mPatchFinder->view({ true, {}, tier });
    for (const auto& owner : view.mods)
      for (const auto& row : owner.options)
        if (lines++ < maxLines)
          html += QStringLiteral("<li><b>%1</b> &gt; %2 - %3</li>")
                      .arg(QString::fromStdString(owner.displayName).toHtmlEscaped(),
                          QString::fromStdString(row.option.name).toHtmlEscaped(), reasonText(row).toHtmlEscaped());
  }
  html += "</ul>";
  if (lines > maxLines)
    html += tr("<p>And %1 more.</p>").arg(lines - maxLines);
  html += tr("<p>Open Patch Finder to reinstall the FOMOD or to dismiss the suggestion.</p>");
  return html;
}

bool FomodPlusPatchFinder::hasGuidedFix(unsigned int key) const
{
  return key == PROBLEM_OPEN_SUGGESTIONS;
}

void FomodPlusPatchFinder::startGuidedFix(unsigned int key) const
{
  if (key == PROBLEM_OPEN_SUGGESTIONS)
    display();
}
#pragma endregion

#pragma region Navigation/UI
void FomodPlusPatchFinder::display() const
{
  mInstallIssues.reset(); // Read the mods and downloads again when the window opens.
  const auto result = mPatchFinder->apply({ PatchActionKind::Refresh, {} });
  notifyChanged();
  reportAction(result);
  if (!result.accepted)
    return;
  rebuild();
  // Not modal: the window stays usable and visible while a reinstall started from it runs.
  mDialog->show();
  mDialog->raise();
  mDialog->activateWindow();
}

void FomodPlusPatchFinder::reportAction(const PatchActionResult& result) const
{
  if (!result.error.empty() || !result.accepted) {
    QMessageBox::warning(mDialog, tr("Patch Finder"),
        result.error.empty() ? tr("This action is no longer available. Please retry.")
                             : QString::fromStdString(result.error));
  }
}

void FomodPlusPatchFinder::applyAction(PatchAction action) const
{
  const auto result = mPatchFinder->apply(action);
  notifyChanged();
  reportAction(result);
  // The action can come from a widget that rebuild() deletes. Rebuild after its signal returns.
  if (result.accepted)
    QTimer::singleShot(0, mDialog, [this] { rebuild(); });
}

void FomodPlusPatchFinder::rebuild() const
{
  // Forget checked options that are not listed any more.
  QSet<QString> listed;
  for (const auto& mod : mPatchFinder->view(PatchQuery::allOpenTiers()).mods)
    for (const auto& row : mod.options)
      listed.insert(optionKey(mod, row));
  mCheckedOptions.intersect(listed);

  // Keep the place of the user in the lists: scroll positions and the expanded mods of the browse tree.
  int suggestedScroll = -1;
  int browseScroll    = -1;
  QSet<QString> expandedMods;
  if (const auto* area = mDialog->findChild<QScrollArea*>("suggestedScroll"))
    suggestedScroll = area->verticalScrollBar()->value();
  if (const auto* tree = mDialog->findChild<QTreeWidget*>("browseTree")) {
    browseScroll = tree->verticalScrollBar()->value();
    for (int i = 0; i < tree->topLevelItemCount(); ++i)
      if (tree->topLevelItem(i)->isExpanded())
        expandedMods.insert(tree->topLevelItem(i)->text(0));
  }

  // Clear any existing layout
  if (mDialog->layout() != nullptr) {
    const auto clearLayout = [](auto&& self, QLayout* layout) -> void {
      while (auto* item = layout->takeAt(0)) {
        if (item->layout())
          self(self, item->layout());
        delete item->widget();
        delete item;
      }
    };
    clearLayout(clearLayout, mDialog->layout());
    delete mDialog->layout();
  }

  const auto view = mPatchFinder->view();
  if (view.trackedMods > 0 || view.freshness != PatchFreshness::Fresh)
    setupPatchList();
  else
    setupEmptyState();
  addFreshnessBanner(view);

  if (auto* tree = mDialog->findChild<QTreeWidget*>("browseTree")) {
    for (int i = 0; i < tree->topLevelItemCount(); ++i)
      if (expandedMods.contains(tree->topLevelItem(i)->text(0)))
        tree->topLevelItem(i)->setExpanded(true);
    restoreScroll(tree->verticalScrollBar(), browseScroll);
  }
  if (auto* area = mDialog->findChild<QScrollArea*>("suggestedScroll"))
    restoreScroll(area->verticalScrollBar(), suggestedScroll);
}

void FomodPlusPatchFinder::addFreshnessBanner(const PatchView& view) const
{
  if (view.freshness == PatchFreshness::Fresh)
    return;
  auto* banner  = new QWidget(mDialog);
  auto* layout  = new QHBoxLayout(banner);
  auto* message = new QLabel((view.freshness == PatchFreshness::Stale
                                     ? tr("Suggestions are stale. Refresh failed; showing the last successful results.")
                                     : tr("Suggestions are unavailable. Refresh failed."))
          + "\n" + QString::fromStdString(view.diagnostic),
      banner);
  message->setWordWrap(true);
  layout->addWidget(message, 1);
  auto* retry = new QPushButton(tr("Retry"), banner);
  retry->setEnabled(view.canRefresh);
  connect(retry, &QPushButton::clicked, mDialog, [this] { applyAction({ PatchActionKind::Refresh, {} }); });
  layout->addWidget(retry);
  static_cast<QVBoxLayout*>(mDialog->layout())->insertWidget(0, banner);
}
// ── Empty State ─────────────────────────────────────────────────────────────

void FomodPlusPatchFinder::setupEmptyState() const
{
  auto* mainLayout = new QVBoxLayout(mDialog);
  mainLayout->setAlignment(Qt::AlignCenter);

  auto* contentWidget = new QWidget(mDialog);
  auto* contentLayout = new QHBoxLayout(contentWidget);
  contentLayout->setAlignment(Qt::AlignCenter);
  contentLayout->setSpacing(16);

  auto* imageLabel = new QLabel(contentWidget);
  imageLabel->setPixmap(QPixmap(":/fomod/infoscroll").scaled(64, 64, Qt::KeepAspectRatio, Qt::SmoothTransformation));

  auto* textLabel
      = new QLabel(tr("Nothing of interest yet. The finder learns more as you\ninstall FOMODs, so check back later!"),
          contentWidget);
  textLabel->setAlignment(Qt::AlignVCenter | Qt::AlignLeft);

  contentLayout->addWidget(imageLabel);
  contentLayout->addWidget(textLabel);

  mainLayout->addWidget(contentWidget);

  auto* rescanButton = new QPushButton(tr("Rescan Load Order"), mDialog);
  rescanButton->setEnabled(mPatchFinder->view().canRescan);
  connect(rescanButton, &QPushButton::clicked, const_cast<FomodPlusPatchFinder*>(this),
      &FomodPlusPatchFinder::onRescanClicked);
  mainLayout->addWidget(rescanButton, 0, Qt::AlignCenter);
}

// ── Main Patch List View ────────────────────────────────────────────────────

void FomodPlusPatchFinder::setupPatchList() const
{
  mDialog->setMinimumSize(800, 600);

  auto* mainLayout = new QVBoxLayout(mDialog);

  // Top bar with search and rescan button
  auto* topBar = new QHBoxLayout();

  auto* searchBox = new QLineEdit(mDialog);
  searchBox->setPlaceholderText(tr("Search patches..."));
  searchBox->setClearButtonEnabled(true);
  topBar->addWidget(searchBox, 1);

  auto* findForModButton = new QPushButton(tr("Find Options for Mod..."), mDialog);
  findForModButton->setToolTip(tr("List the options in tracked FOMODs that name a plugin of an installed mod."));
  connect(findForModButton, &QPushButton::clicked, mDialog, [this] { showFindForModDialog(); });
  topBar->addWidget(findForModButton);

  const auto dismissedCount = static_cast<qulonglong>(mPatchFinder->view().dismissedCount);
  auto* dismissedButton     = new QPushButton(tr("Dismissed (%1)...").arg(dismissedCount), mDialog);
  dismissedButton->setToolTip(tr("Show the dismissed options and restore them."));
  dismissedButton->setEnabled(dismissedCount > 0);
  connect(dismissedButton, &QPushButton::clicked, mDialog, [this] { showDismissedDialog(); });
  topBar->addWidget(dismissedButton);

  auto* rescanButton = new QPushButton(tr("Rescan"), mDialog);
  rescanButton->setEnabled(mPatchFinder->view().canRescan);
  connect(rescanButton, &QPushButton::clicked, const_cast<FomodPlusPatchFinder*>(this),
      &FomodPlusPatchFinder::onRescanClicked);
  topBar->addWidget(rescanButton);

  mainLayout->addLayout(topBar);

  // Dismiss the checked options, with a preset note or with a note that the user types.
  auto* dismissBar   = new QHBoxLayout();
  auto* checkedLabel = new QLabel(mDialog);
  checkedLabel->setObjectName("checkedCount");
  dismissBar->addWidget(checkedLabel);
  dismissBar->addStretch(1);
  for (const auto& preset :
      { tr("Optional"), tr("Missing Master"), tr("Broken"), tr("Alternate Option"), tr("Mismatch") }) {
    auto* button = new QPushButton(preset, mDialog);
    button->setObjectName("dismissChecked");
    button->setToolTip(tr("Dismiss the checked options with the note \"%1\".").arg(preset));
    connect(button, &QPushButton::clicked, mDialog, [this, preset] { dismissChecked(preset.toStdString()); });
    dismissBar->addWidget(button);
  }
  auto* dismissButton = new QPushButton(tr("Dismiss..."), mDialog);
  dismissButton->setObjectName("dismissChecked");
  dismissButton->setToolTip(tr("Dismiss the checked options with a note that you type."));
  connect(dismissButton, &QPushButton::clicked, mDialog, [this] {
    if (const auto note = askNote(tr("Dismiss Options"), {}))
      dismissChecked(*note);
  });
  dismissBar->addWidget(dismissButton);
  mainLayout->addLayout(dismissBar);

  // Scroll area for the suggested patches list
  auto* scrollArea = new QScrollArea(mDialog);
  scrollArea->setObjectName("suggestedScroll");
  scrollArea->setWidgetResizable(true);
  scrollArea->setFrameShape(QFrame::NoFrame);

  auto* scrollContent = new QWidget();
  scrollContent->setObjectName("suggestedContent");
  auto* scrollLayout = new QVBoxLayout(scrollContent);
  scrollLayout->setAlignment(Qt::AlignTop);

  scrollArea->setWidget(scrollContent);
  mainLayout->addWidget(scrollArea, 1);

  // Populate the suggested list
  searchBox->setText(mSearchText);
  populateSuggested(scrollContent, mSearchText);

  // ── Browse All Section (collapsible) ────────────────────────────────────
  auto* browseGroup = new QGroupBox(tr("Browse all tracked options"), mDialog);
  browseGroup->setCheckable(true);
  browseGroup->setChecked(mBrowseOpen);

  auto* browseLayout = new QVBoxLayout(browseGroup);

  auto* browseTree = new QTreeWidget(browseGroup);
  browseTree->setObjectName("browseTree");
  browseTree->setHeaderLabels({ tr("Name"), tr("Status"), tr("Plugin File") });
  browseTree->setAlternatingRowColors(true);
  browseTree->setRootIsDecorated(true);
  browseTree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  browseTree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  browseTree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
  browseTree->setVisible(mBrowseOpen); // Hidden until expanded
  addOptionTreeMenu(browseTree, {}); // rebuild() fills the tree again after an action.
  if (mBrowseOpen)
    populateBrowseTree(browseTree, mSearchText);

  browseLayout->addWidget(browseTree);
  mainLayout->addWidget(browseGroup);

  // Reapply the current search whenever the hidden tree is expanded.
  connect(browseGroup, &QGroupBox::toggled, [browseTree, searchBox, this](bool checked) {
    browseTree->setVisible(checked);
    mBrowseOpen = checked;
    if (checked) {
      populateBrowseTree(browseTree, searchBox->text());
    }
  });

  // Connect search to rebuild both views
  connect(searchBox, &QLineEdit::textChanged, [scrollContent, browseTree, browseGroup, this](const QString& text) {
    mSearchText = text;
    populateSuggested(scrollContent, text);
    if (browseGroup->isChecked()) {
      populateBrowseTree(browseTree, text);
    }
  });

  // Stats label at the bottom
  const auto view = mPatchFinder->view();
  qulonglong recommended = 0, masters = 0, named = 0, missing = 0;
  for (const auto& mod : mPatchFinder->view(PatchQuery::allOpenTiers()).mods)
    for (const auto& row : mod.options)
      switch (sectionOf(row)) {
      case SuggestionSection::Recommended:
        ++recommended;
        break;
      case SuggestionSection::MastersPresent:
        ++masters;
        break;
      case SuggestionSection::NameMatched:
        ++named;
        break;
      case SuggestionSection::MissingMasters:
        ++missing;
        break;
      default:
        break;
      }
  auto* statsLabel = new QLabel(
      tr("%1 suggested, %2 with all masters present, %3 name matched, %4 with missing masters, %5 dismissed")
          .arg(recommended)
          .arg(masters)
          .arg(named)
          .arg(missing)
          .arg(static_cast<qulonglong>(view.dismissedCount)),
      mDialog);
  statsLabel->setVisible(view.freshness != PatchFreshness::Unavailable);
  statsLabel->setAlignment(Qt::AlignRight);
  mainLayout->addWidget(statsLabel);
  updateDismissBar();
}

void FomodPlusPatchFinder::updateDismissBar() const
{
  const bool enabled = !mCheckedOptions.isEmpty() && mPatchFinder->view().canModify;
  for (auto* button : mDialog->findChildren<QPushButton*>("dismissChecked"))
    button->setEnabled(enabled);
  if (auto* label = mDialog->findChild<QLabel*>("checkedCount"))
    label->setText(mCheckedOptions.isEmpty()
            ? tr("Check options to dismiss them:")
            : tr("%1 options checked. Dismiss them as:").arg(static_cast<qulonglong>(mCheckedOptions.size())));
}

void FomodPlusPatchFinder::dismissChecked(const std::string& note) const
{
  // Each action makes a new revision, so the handle of each option is read again before its action.
  QStringList errors;
  for (const auto& key : QStringList(mCheckedOptions.cbegin(), mCheckedOptions.cend())) {
    bool found = false;
    for (const auto& mod : mPatchFinder->view(PatchQuery::allOpenTiers()).mods) {
      for (const auto& row : mod.options) {
        if (optionKey(mod, row) != key)
          continue;
        found             = true;
        const auto result = mPatchFinder->apply({ PatchActionKind::Dismiss, row.handle, note });
        if (!result.completed && !result.error.empty() && !errors.contains(QString::fromStdString(result.error)))
          errors << QString::fromStdString(result.error);
        break;
      }
      if (found)
        break;
    }
  }
  mCheckedOptions.clear();
  notifyChanged();
  if (!errors.isEmpty())
    QMessageBox::warning(mDialog, tr("Patch Finder"), errors.join("\n"));
  QTimer::singleShot(0, mDialog, [this] { rebuild(); });
}

// ── Populate Suggested Patches ──────────────────────────────────────────────

QString FomodPlusPatchFinder::sectionTitle(const SuggestionSection section)
{
  switch (section) {
  case SuggestionSection::Recommended:
    return tr("Suggested");
  case SuggestionSection::MastersPresent:
    return tr("All Masters Present");
  case SuggestionSection::NameMatched:
    return tr("Name Matched");
  case SuggestionSection::MissingMasters:
    return tr("Missing Masters");
  default:
    return {};
  }
}

void FomodPlusPatchFinder::addSectionHeader(QWidget* container, QLayout* layout, const PatchSection& section)
{
  QString hint;
  switch (section.kind) {
  case SuggestionSection::Recommended:
    hint = tr("Options you did not choose. Their FOMOD conditions now recommend them for your setup.");
    break;
  case SuggestionSection::MastersPresent:
    hint = tr("Options you did not choose. All masters of one of their plugins are now installed.");
    break;
  case SuggestionSection::NameMatched:
    hint = tr("Options with no plugin and no condition to check. Only their name matches an installed mod. "
              "Verify these yourself.");
    break;
  case SuggestionSection::MissingMasters:
    hint = tr("Options you installed. A plugin of each needs a master that is not installed now. Install the "
              "missing master, or reinstall the FOMOD without the option.");
    break;
  default:
    break;
  }
  std::size_t options = 0;
  for (const auto& mod : section.mods)
    options += mod.options.size();
  addHeader(container, layout,
      tr("%1 (%2 mods, %3 options)")
          .arg(sectionTitle(section.kind))
          .arg(static_cast<qulonglong>(section.mods.size()))
          .arg(static_cast<qulonglong>(options)),
      hint);
}

QHBoxLayout* FomodPlusPatchFinder::addHeader(
    QWidget* container, QLayout* layout, const QString& titleText, const QString& hint)
{
  auto* header       = new QWidget(container);
  auto* headerLayout = new QVBoxLayout(header);
  headerLayout->setContentsMargins(0, layout->count() == 0 ? 0 : 24, 0, 6);
  headerLayout->setSpacing(2);

  auto* titleRow = new QHBoxLayout();
  auto* title    = new QLabel(titleText, header);
  auto titleFont = title->font();
  titleFont.setBold(true);
  titleFont.setPointSizeF(titleFont.pointSizeF() * 1.7);
  title->setFont(titleFont);
  titleRow->addWidget(title);
  titleRow->addStretch(1);
  headerLayout->addLayout(titleRow);

  auto* line = new QFrame(header);
  line->setFrameShape(QFrame::HLine);
  line->setFixedHeight(3);
  line->setStyleSheet(QStringLiteral("background-color: palette(highlight); border: none;"));
  headerLayout->addWidget(line);

  auto* hintLabel = new QLabel(hint, header);
  hintLabel->setWordWrap(true);
  hintLabel->setStyleSheet(QStringLiteral("color: gray;"));
  headerLayout->addWidget(hintLabel);

  layout->addWidget(header);
  return titleRow; // For buttons at the right of the title.
}

// ── Possible Wrong Install ──────────────────────────────────────────────────

const std::vector<InstallIssue>& FomodPlusPatchFinder::installIssues() const
{
  if (mInstallIssues)
    return *mInstallIssues;
  std::vector<InstalledMod> installedMods;
  if (auto* mods = mOrganizer->modList()) {
    for (const auto& modName : mods->allMods()) {
      const auto* mod = mods->getMod(modName);
      if (mod == nullptr)
        continue;
      InstalledMod entry { modName.toStdString(), mod->installationFile().toStdString(), {} };
      for (const auto& ids : mod->installedFiles())
        entry.files.push_back(ids);
      installedMods.push_back(std::move(entry));
    }
  }
  // MO2 writes a ".meta" file next to each download with its Nexus IDs and install state.
  std::vector<DownloadRecord> downloads;
  const QDir downloadsDir(mOrganizer->downloadsPath());
  for (const auto& metaName : downloadsDir.entryList({ QStringLiteral("*.meta") }, QDir::Files)) {
    const QSettings meta(downloadsDir.filePath(metaName), QSettings::IniFormat);
    QTextDocument nexusName; // MO2 stores the Nexus file name as HTML text.
    nexusName.setHtml(meta.value(QStringLiteral("name")).toString());
    downloads.push_back({ metaName.chopped(5).toStdString(), meta.value(QStringLiteral("modID"), 0).toInt(),
        meta.value(QStringLiteral("fileID"), 0).toInt(), nexusName.toPlainText().trimmed().toStdString(),
        meta.value(QStringLiteral("fileCategory"), 0).toInt(), meta.value(QStringLiteral("installed"), false).toBool(),
        meta.value(QStringLiteral("uninstalled"), false).toBool() });
  }
  mInstallIssues = findInstallIssues(installedMods, downloads);
  logMessage(DEBUG,
      "Install check: " + std::to_string(installedMods.size()) + " mods, " + std::to_string(downloads.size())
          + " downloads, " + std::to_string(mInstallIssues->size()) + " possible wrong installs");
  return *mInstallIssues;
}

QStringList FomodPlusPatchFinder::ignoredInstallIssues() const
{
  return mOrganizer->persistent(name(), QStringLiteral("ignored_install_issues"), QStringList()).toStringList();
}

void FomodPlusPatchFinder::setIgnoredInstallIssues(const QStringList& keys) const
{
  mOrganizer->setPersistent(name(), QStringLiteral("ignored_install_issues"), keys, true);
  QTimer::singleShot(0, mDialog, [this] { rebuild(); });
}

int FomodPlusPatchFinder::populateInstallIssues(QWidget* container, QLayout* layout, const QString& filter) const
{
  const auto ignored = ignoredInstallIssues();
  std::vector<const InstallIssue*> shown;
  int ignoredCount = 0;
  for (const auto& issue : installIssues()) {
    if (ignored.contains(QString::fromStdString(issue.key))) {
      ++ignoredCount;
      continue;
    }
    const auto matches = [&](const std::string& text) {
      return QString::fromStdString(text).contains(filter, Qt::CaseInsensitive);
    };
    if (filter.isEmpty() || matches(issue.modName) || std::ranges::any_of(issue.files, matches)
        || std::ranges::any_of(issue.archives, matches))
      shown.push_back(&issue);
  }
  if (shown.empty() && (ignoredCount == 0 || !filter.isEmpty()))
    return 0;

  auto* titleRow = addHeader(container, layout,
      tr("Possible Wrong Install (%1 mods)").arg(static_cast<qulonglong>(shown.size())),
      tr("Mods that have the files of another Nexus file from the same page, or that replaced one. When you "
         "install a second file of a page (for example a patches file), MO2 offers the name of the mod that "
         "you already have, so it can go into that mod by mistake."));
  if (ignoredCount > 0) {
    auto* showButton = new QPushButton(tr("Show Ignored Again (%1)").arg(ignoredCount), container);
    connect(showButton, &QPushButton::clicked, mDialog, [this] { setIgnoredInstallIssues({}); });
    titleRow->addWidget(showButton);
  }

  const auto describeFile = [](const std::string& file, const std::string& archive) {
    return archive.empty() ? QStringLiteral("\"%1\"").arg(QString::fromStdString(file))
                           : QStringLiteral("\"%1\" (%2)")
                                 .arg(QString::fromStdString(file), QString::fromStdString(archive));
  };
  for (const auto* issue : shown) {
    auto* frame = new QFrame(container);
    frame->setFrameShape(QFrame::StyledPanel);
    frame->setFrameShadow(QFrame::Raised);
    auto* frameLayout = new QVBoxLayout(frame);
    frameLayout->setContentsMargins(8, 6, 8, 6);

    auto* headerRow = new QHBoxLayout();
    auto* nameLabel = new QLabel(QString::fromStdString(issue->modName), frame);
    auto font       = nameLabel->font();
    font.setBold(true);
    nameLabel->setFont(font);
    headerRow->addWidget(nameLabel);
    headerRow->addStretch();
    auto* ignoreButton = new QPushButton(tr("Ignore"), frame);
    ignoreButton->setToolTip(tr("Hide this entry. It comes back when the files of the mod change."));
    const auto key = QString::fromStdString(issue->key);
    connect(ignoreButton, &QPushButton::clicked, mDialog, [this, key] {
      auto keys = ignoredInstallIssues();
      keys << key;
      setIgnoredInstallIssues(keys);
    });
    headerRow->addWidget(ignoreButton);
    frameLayout->addLayout(headerRow);

    QString text;
    if (issue->kind == InstallIssueKind::Merged) {
      QStringList files;
      for (std::size_t i = 0; i < issue->files.size(); ++i)
        files << describeFile(issue->files[i], i < issue->archives.size() ? issue->archives[i] : std::string());
      text = tr("This mod has the files of %1 Nexus files from one page: %2. If one of them is a patch or an "
                "option, it may belong in its own mod.")
                 .arg(static_cast<qulonglong>(issue->files.size()))
                 .arg(files.join(", "));
    } else {
      const auto gone    = describeFile(issue->files[0], issue->archives[0]);
      const auto current = describeFile(issue->files[1], issue->archives[1]);
      text = tr("MO2 marks %1 as installed, but no mod has its files. This mod now has %2, which may have replaced "
                "it. Install %1 again, with its own mod name.")
                 .arg(gone, current);
    }
    auto* textLabel = new QLabel(text, frame);
    textLabel->setWordWrap(true);
    frameLayout->addWidget(textLabel);
    layout->addWidget(frame);
  }
  return static_cast<int>(shown.size());
}

void FomodPlusPatchFinder::populateSuggested(QWidget* container, const QString& filter) const
{
  // Clear existing content
  auto* layout = container->layout();
  if (layout != nullptr) {
    QLayoutItem* item;
    while ((item = layout->takeAt(0)) != nullptr) {
      delete item->widget();
      delete item;
    }
  }

  int totalSuggested = 0;
  PatchQuery query    = PatchQuery::allOpenTiers();
  query.filter        = filter.toStdString();
  const auto view     = mPatchFinder->view(query);
  bool installShown   = false;
  for (const auto& section : suggestionSections(view)) {
    // "Possible Wrong Install" is above "Missing Masters".
    if (section.kind == SuggestionSection::MissingMasters && !installShown) {
      totalSuggested += populateInstallIssues(container, layout, filter);
      installShown = true;
    }
    addSectionHeader(container, layout, section);
    for (const auto& mod : section.mods) {
      if (mod.options.empty())
        continue;
      totalSuggested += static_cast<int>(mod.options.size());

      // ── Mod Group Frame ─────────────────────────────────────────────
      auto* groupFrame = new QFrame(container);
      groupFrame->setFrameShape(QFrame::StyledPanel);
      groupFrame->setFrameShadow(QFrame::Raised);
      auto* groupLayout = new QVBoxLayout(groupFrame);
      groupLayout->setContentsMargins(8, 6, 8, 6);
      groupLayout->setSpacing(4);

      // Header row: mod name + reinstall button
      auto* headerRow    = new QHBoxLayout();
      auto* modNameLabel = new QLabel(QString::fromStdString(mod.displayName), groupFrame);
      auto font          = modNameLabel->font();
      font.setBold(true);
      modNameLabel->setFont(font);
      headerRow->addWidget(modNameLabel);

      headerRow->addStretch();

      auto* reinstallButton = new QPushButton(tr("Reinstall Mod"), groupFrame);
      reinstallButton->setFixedHeight(24);
      reinstallButton->setEnabled(view.canModify);
      const auto handle = mod.options.front().handle;
      connect(reinstallButton, &QPushButton::clicked, mDialog,
          [this, handle] { applyAction({ PatchActionKind::Reinstall, handle }); });
      headerRow->addWidget(reinstallButton);

      groupLayout->addLayout(headerRow);

      // Separator line under header
      auto* separator = new QFrame(groupFrame);
      separator->setFrameShape(QFrame::HLine);
      separator->setFrameShadow(QFrame::Sunken);
      groupLayout->addWidget(separator);

      // ── Option Rows ─────────────────────────────────────────────────
      for (const auto& row : mod.options) {
        const auto* option = &row.option;
        auto* optionWidget = new QWidget(groupFrame);
        auto* optionLayout = new QVBoxLayout(optionWidget);
        optionLayout->setContentsMargins(16, 2, 4, 2);
        optionLayout->setSpacing(0);

        // Option name as primary label
        auto nameText = QString::fromStdString(option->name);
        if (sectionOf(row) != section.kind)
          nameText += "  [" + sectionTitle(sectionOf(row)) + "]";
        // Check the option to dismiss it with the buttons under the top bar.
        auto* nameBox   = new QCheckBox(nameText, optionWidget);
        const auto key  = optionKey(mod, row);
        nameBox->setChecked(mCheckedOptions.contains(key));
        connect(nameBox, &QCheckBox::toggled, mDialog, [this, key](const bool checked) {
          if (checked)
            mCheckedOptions.insert(key);
          else
            mCheckedOptions.remove(key);
          updateDismissBar();
        });
        optionLayout->addWidget(nameBox);

        // Each plugin file of the option, with its masters, in smaller, dimmer text
        for (const auto& plugin : option->plugins) {
          auto text = QString::fromStdString(plugin.fileName);
          if (!plugin.masters.empty()) {
            QStringList masters;
            for (const auto& master : plugin.masters)
              masters << QString::fromStdString(master);
            text += "\n" + tr("Masters: %1").arg(masters.join(", "));
          }
          auto* pluginLabel = new QLabel(text, optionWidget);
          auto pluginFont   = pluginLabel->font();
          pluginFont.setPointSizeF(pluginFont.pointSizeF() * 0.85);
          pluginLabel->setFont(pluginFont);
          pluginLabel->setStyleSheet("color: gray;");
          optionLayout->addWidget(pluginLabel);
        }

        // Why the option is listed
        auto* reasonLabel = new QLabel(reasonText(row), optionWidget);
        auto reasonFont   = reasonLabel->font();
        reasonFont.setPointSizeF(reasonFont.pointSizeF() * 0.85);
        reasonLabel->setFont(reasonFont);
        reasonLabel->setStyleSheet("color: gray;");
        reasonLabel->setWordWrap(true);
        optionLayout->addWidget(reasonLabel);

        // Enable right-click context menu for dismiss
        optionWidget->setContextMenuPolicy(Qt::CustomContextMenu);
        const auto optionHandle = row.handle;
        connect(optionWidget, &QWidget::customContextMenuRequested, mDialog,
            [this, optionHandle, optionWidget, canModify = view.canModify, oldNote = row.dismissNote](
                const QPoint& pos) {
              QMenu menu;
              auto* dismissAction = menu.addAction(tr("Dismiss..."));
              dismissAction->setEnabled(canModify);
              dismissAction->setToolTip(dismissTooltip());
              menu.setToolTipsVisible(true);
              if (menu.exec(optionWidget->mapToGlobal(pos)) == dismissAction)
                dismissOption(optionHandle, oldNote);
            });
        groupLayout->addWidget(optionWidget);
      }

      layout->addWidget(groupFrame);
    }
  }

  if (!installShown)
    totalSuggested += populateInstallIssues(container, layout, filter);

  // Empty state when nothing is suggested
  if (totalSuggested == 0 && view.freshness == PatchFreshness::Fresh) {
    auto* emptyLabel = new QLabel(filter.isEmpty()
            ? tr("No suggested patches found. All your patches are installed,\nor run Rescan to check for new ones.")
            : tr("No patches match your search."),
        container);
    emptyLabel->setAlignment(Qt::AlignCenter);
    emptyLabel->setStyleSheet("color: gray; padding: 40px;");
    layout->addWidget(emptyLabel);
  }
}

// ── Browse All Tree ─────────────────────────────────────────────────────────

void FomodPlusPatchFinder::populateBrowseTree(QTreeWidget* tree, const QString& filter) const
{
  populateOptionTree(tree, { false, filter.toStdString() });
}

void FomodPlusPatchFinder::populateOptionTree(QTreeWidget* tree, const PatchQuery& query, const bool dismissedList) const
{
  // Tree: Name | Status | Plugin File, with options under their FOMOD.
  // Dismissed list: FOMOD | Option | Status | Note | Plugin File, one row per option, so that a sort covers all rows.
  const int nameColumn   = dismissedList ? 1 : 0;
  const int statusColumn = dismissedList ? 2 : 1;
  const int noteColumn   = 3;
  const int pluginColumn = dismissedList ? 4 : 2;
  // Keep the place of the user when the tree is filled again after an action.
  const int scroll = tree->verticalScrollBar()->value();
  QSet<QString> expandedMods;
  for (int i = 0; i < tree->topLevelItemCount(); ++i)
    if (tree->topLevelItem(i)->isExpanded())
      expandedMods.insert(tree->topLevelItem(i)->text(0));
  tree->clear();

  const auto view     = mPatchFinder->view(query);
  const bool filtered = !query.filter.empty() || !query.referencedPlugins.empty();
  for (const auto& mod : view.mods) {
    // Mod-level item
    QTreeWidgetItem* modItem = nullptr;
    if (!dismissedList) {
      modItem = new QTreeWidgetItem(tree);
      modItem->setText(0, QString::fromStdString(mod.displayName));
      modItem->setExpanded(filtered || expandedMods.contains(modItem->text(0)));
    }

    // Option items (flat — 2 levels total)
    for (const auto& row : mod.options) {
      const auto* option = &row.option;
      auto* optionItem   = modItem != nullptr ? new SortableItem(modItem) : new SortableItem(tree);
      if (dismissedList)
        optionItem->setText(0, QString::fromStdString(mod.displayName));
      optionItem->setText(nameColumn, QString::fromStdString(option->name));
      optionItem->setData(0, HandleRole,
          QVariantList { static_cast<qulonglong>(row.handle.revision), static_cast<qulonglong>(row.handle.mod),
              static_cast<qulonglong>(row.handle.option) });
      optionItem->setData(0, DismissedRole, row.dismissed);
      optionItem->setData(0, OpenRole, row.tier != SuggestionTier::None && !row.dismissed);
      optionItem->setData(0, KeyRole, optionKey(mod, row));
      optionItem->setData(0, NoteRole, QString::fromStdString(row.dismissNote));
      if (dismissedList) {
        optionItem->setText(noteColumn, QString::fromStdString(row.dismissNote));
        optionItem->setToolTip(noteColumn, QString::fromStdString(row.dismissNote));
      }

      // Status column
      QString status;
      if (const auto section = sectionOf(row); section != SuggestionSection::None) {
        status = sectionTitle(section);
        if (row.tier == SuggestionTier::Deselected)
          status += tr(" (turned off during install)");
        optionItem->setForeground(statusColumn,
            QBrush(section == SuggestionSection::MissingMasters ? Qt::darkRed
                    : section == SuggestionSection::NameMatched  ? Qt::darkYellow
                                                                 : Qt::darkCyan));
      } else if (row.alreadyInstalled) {
        status = tr("Installed");
        optionItem->setForeground(statusColumn, QBrush(Qt::darkGreen));
      } else {
        switch (option->selectionState) {
        case SelectionState::Selected:
          status = tr("Selected");
          optionItem->setForeground(statusColumn, QBrush(Qt::darkGreen));
          break;
        case SelectionState::Deselected:
          status = tr("Deselected");
          optionItem->setForeground(statusColumn, QBrush(Qt::darkRed));
          break;
        case SelectionState::Available:
          status = tr("Available");
          optionItem->setForeground(statusColumn, QBrush(Qt::darkGray));
          break;
        default:
          status = tr("Unknown");
          break;
        }
      }

      if (row.dismissed)
        status += tr(" (dismissed)");
      optionItem->setText(statusColumn, status);

      // Plugin file column
      QStringList pluginNames;
      for (const auto& plugin : option->plugins)
        pluginNames << QString::fromStdString(plugin.fileName);
      optionItem->setText(pluginColumn, pluginNames.join(", "));

      // Tooltip with reason, step/group and plugins with masters
      QStringList tooltipParts;
      tooltipParts << reasonText(row);
      if (!option->step.empty() || !option->group.empty()) {
        tooltipParts << QString::fromStdString(option->step + " > " + option->group);
      }
      for (const auto& plugin : option->plugins) {
        QStringList masters;
        for (const auto& master : plugin.masters)
          masters << QString::fromStdString(master);
        tooltipParts << QString::fromStdString(plugin.fileName)
                + (masters.isEmpty() ? QString() : " - " + tr("Masters: %1").arg(masters.join(", ")));
      }
      if (!tooltipParts.isEmpty()) {
        const auto tooltip = tooltipParts.join("\n");
        optionItem->setToolTip(nameColumn, tooltip);
        optionItem->setToolTip(pluginColumn, tooltip);
      }
    }
  }
  restoreScroll(tree->verticalScrollBar(), scroll);
}

// ── Option Tree Menu ────────────────────────────────────────────────────────

void FomodPlusPatchFinder::addOptionTreeMenu(QTreeWidget* tree, const std::function<void()>& refill) const
{
  tree->setContextMenuPolicy(Qt::CustomContextMenu);
  tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
  connect(tree, &QTreeWidget::customContextMenuRequested, tree, [this, tree, refill](const QPoint& pos) {
    const auto* item = tree->itemAt(pos);
    if (item == nullptr || !item->data(0, HandleRole).isValid())
      return;
    const bool dismissed = item->data(0, DismissedRole).toBool();
    const bool open      = item->data(0, OpenRole).toBool();
    if (!dismissed && !open)
      return;
    const auto handle    = handleOf(item);
    const auto note      = item->data(0, NoteRole).toString().toStdString();
    const bool canModify = mPatchFinder->view().canModify;
    QMenu menu;
    menu.setToolTipsVisible(true);
    auto* action = menu.addAction(dismissed ? tr("Restore") : tr("Dismiss..."));
    action->setEnabled(canModify);
    if (!dismissed)
      action->setToolTip(dismissTooltip());
    QAction* noteAction = nullptr;
    if (dismissed) {
      noteAction = menu.addAction(tr("Edit Note..."));
      noteAction->setEnabled(canModify);
    }
    const auto* chosen = menu.exec(tree->viewport()->mapToGlobal(pos));
    if (chosen == nullptr)
      return;
    if (chosen == noteAction)
      editNote(handle, note);
    else if (dismissed)
      applyAction({ PatchActionKind::Restore, handle });
    else
      dismissOption(handle, note);
    if (refill)
      refill();
  });
}

std::optional<std::string> FomodPlusPatchFinder::askNote(const QString& title, const std::string& current) const
{
  bool accepted   = false;
  const auto text = QInputDialog::getText(QApplication::activeWindow() ? QApplication::activeWindow() : mDialog, title,
      tr("Why do you dismiss this option? (optional)"), QLineEdit::Normal, QString::fromStdString(current), &accepted);
  if (!accepted)
    return std::nullopt;
  return text.trimmed().toStdString();
}

void FomodPlusPatchFinder::dismissOption(const PatchHandle& handle, const std::string& previousNote) const
{
  // An earlier note of the same option (from a dismissal that has ended) is the default.
  if (const auto note = askNote(tr("Dismiss Option"), previousNote))
    applyAction({ PatchActionKind::Dismiss, handle, *note });
}

void FomodPlusPatchFinder::editNote(const PatchHandle& handle, const std::string& current) const
{
  if (const auto note = askNote(tr("Edit Note"), current))
    applyAction({ PatchActionKind::SetNote, handle, *note });
}

void FomodPlusPatchFinder::showDismissedDialog() const
{
  PatchQuery query;
  query.dismissedOnly = true;

  QDialog dialog(mDialog);
  dialog.setWindowTitle(tr("Dismissed Options"));
  dialog.resize(950, 450);
  auto* layout = new QVBoxLayout(&dialog);
  auto* note   = new QLabel(tr("A dismissed option comes back by itself when what it matches changes (for example a "
                               "mod update), or when it matches something new."),
      &dialog);
  note->setWordWrap(true);
  layout->addWidget(note);
  auto* tree = new QTreeWidget(&dialog);
  tree->setHeaderLabels({ tr("FOMOD"), tr("Option"), tr("Status"), tr("Note"), tr("Plugin File") });
  tree->setAlternatingRowColors(true);
  tree->setRootIsDecorated(false);
  tree->header()->setSectionResizeMode(QHeaderView::Interactive);
  tree->header()->setStretchLastSection(true);
  tree->setColumnWidth(0, 180);
  tree->setColumnWidth(1, 180);
  tree->setColumnWidth(2, 160);
  tree->setColumnWidth(3, 200);
  // Click a column header to sort by it. Click it again to reverse the order.
  tree->setSortingEnabled(true);
  tree->sortByColumn(0, Qt::AscendingOrder);
  const auto refill = [this, tree, query] { populateOptionTree(tree, query, true); };
  refill();
  addOptionTreeMenu(tree, refill);
  layout->addWidget(tree, 1);

  auto* buttons        = new QHBoxLayout();
  auto* restoreButton  = new QPushButton(tr("Restore Selected"), &dialog);
  auto* restoreAll     = new QPushButton(tr("Restore All"), &dialog);
  auto* noteButton     = new QPushButton(tr("Edit Note..."), &dialog);
  auto* closeButton    = new QPushButton(tr("Close"), &dialog);
  noteButton->setToolTip(tr("Change the note of the selected option. You can also double-click the option."));
  buttons->addWidget(noteButton);
  buttons->addWidget(restoreButton);
  buttons->addWidget(restoreAll);
  buttons->addStretch(1);
  buttons->addWidget(closeButton);
  layout->addLayout(buttons);

  connect(restoreButton, &QPushButton::clicked, &dialog, [this, tree, refill] {
    // One action changes the revision of all handles: collect the options first, then restore them one by one.
    QStringList chosen;
    for (const auto* item : tree->selectedItems()) {
      if (item->data(0, DismissedRole).toBool())
        chosen << item->data(0, KeyRole).toString();
    }
    for (const auto& key : chosen) {
      PatchQuery current;
      current.dismissedOnly = true;
      for (const auto& mod : mPatchFinder->view(current).mods)
        for (const auto& row : mod.options)
          if (optionKey(mod, row) == key)
            applyAction({ PatchActionKind::Restore, row.handle });
    }
    refill();
  });
  connect(restoreAll, &QPushButton::clicked, &dialog, [this, &dialog, refill] {
    if (QMessageBox::question(&dialog, tr("Restore All"), tr("Restore all dismissed options?"))
        != QMessageBox::Yes)
      return;
    applyAction({ PatchActionKind::RestoreAll, {} });
    refill();
  });
  const auto editCurrent = [this, tree, refill](const QTreeWidgetItem* item) {
    if (item == nullptr || !item->data(0, DismissedRole).toBool())
      return;
    editNote(handleOf(item), item->data(0, NoteRole).toString().toStdString());
    refill();
  };
  connect(noteButton, &QPushButton::clicked, &dialog, [tree, editCurrent] { editCurrent(tree->currentItem()); });
  connect(tree, &QTreeWidget::itemDoubleClicked, &dialog,
      [editCurrent](QTreeWidgetItem* item, int) { editCurrent(item); });
  connect(closeButton, &QPushButton::clicked, &dialog, &QDialog::accept);
  dialog.exec();
}

// ── Find Options for Mod ────────────────────────────────────────────────────

void FomodPlusPatchFinder::showFindForModDialog() const
{
  auto* mods = mOrganizer->modList();
  if (mods == nullptr)
    return;
  auto modNames = mods->allMods();
  modNames.sort(Qt::CaseInsensitive);

  bool accepted         = false;
  const auto chosenName = QInputDialog::getItem(mDialog, tr("Find Options for Mod"),
      tr("Show the options in tracked FOMODs that name a plugin of this mod:"), modNames, 0, true, &accepted);
  if (!accepted || chosenName.isEmpty())
    return;
  const auto* mod = mods->getMod(chosenName);
  if (mod == nullptr) {
    QMessageBox::warning(mDialog, tr("Mod Not Found"), tr("Could not find \"%1\" in your mod list.").arg(chosenName));
    return;
  }
  const auto plugins = pluginsOfMod(mod);
  if (plugins.isEmpty()) {
    QMessageBox::information(mDialog, tr("Find Options for Mod"),
        tr("\"%1\" has no plugin files (.esp, .esm, .esl). Only options that name a plugin can be found.")
            .arg(chosenName));
    return;
  }

  PatchQuery query;
  query.suggestionsOnly = false;
  for (const auto& plugin : plugins)
    query.referencedPlugins.push_back(plugin.toStdString());

  QDialog dialog(mDialog);
  dialog.setWindowTitle(tr("Options for %1").arg(chosenName));
  dialog.resize(700, 450);
  auto* layout = new QVBoxLayout(&dialog);
  layout->addWidget(new QLabel(tr("Plugins of this mod: %1").arg(plugins.join(", ")), &dialog));
  auto* tree = new QTreeWidget(&dialog);
  tree->setHeaderLabels({ tr("Name"), tr("Status"), tr("Plugin File") });
  tree->setAlternatingRowColors(true);
  tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  tree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
  populateOptionTree(tree, query);
  addOptionTreeMenu(tree, [this, tree, query] { populateOptionTree(tree, query); });
  layout->addWidget(tree, 1);
  if (tree->topLevelItemCount() == 0) {
    tree->setVisible(false);
    layout->addWidget(new QLabel(tr("No tracked FOMOD option names a plugin of this mod."), &dialog), 1);
  }
  auto* closeButton = new QPushButton(tr("Close"), &dialog);
  connect(closeButton, &QPushButton::clicked, &dialog, &QDialog::accept);
  layout->addWidget(closeButton, 0, Qt::AlignRight);
  dialog.exec();
}

// ── Reinstall Action ────────────────────────────────────────────────────────

bool FomodPlusPatchFinder::reinstall(int modId, const std::string& displayName, const std::string& entryStamp)
{
  logMessage(DEBUG, "Reinstall requested for: " + displayName);

  auto* modList = mOrganizer->modList();
  if (!modList)
    throw std::runtime_error(tr("The MO2 mod or plugin list is unavailable.").toStdString());

  // Several mods can have the Nexus ID of the entry (a main file and a patches FOMOD from one Nexus page).
  // findModForEntry prefers the same archive, then a mod with FOMOD choices, then the FOMOD name.
  std::vector<MOBase::IModInterface*> mods;
  std::vector<ModCandidate> candidates;
  for (const auto& modName : modList->allMods()) {
    auto* mod = modList->getMod(modName);
    if (mod == nullptr)
      continue;
    ModCandidate candidate { mod->name().toStdString(), mod->nexusId(), {}, false };
    if (!entryStamp.empty() && !mod->installationFile().isEmpty()) {
      const auto file = mod->installationFile();
      candidate.archiveStamp
          = archiveStamp(QDir(file).isAbsolute() ? file : mOrganizer->downloadsPath() + "/" + file);
    }
    const auto choices = mod->pluginSetting(QString::fromLatin1(StringConstants::Plugin::NAME.data()), "fomod", 0);
    candidate.hasFomodChoices = choices.isValid() && choices.toString().contains(QStringLiteral("\"steps\""));
    mods.push_back(mod);
    candidates.push_back(std::move(candidate));
  }
  const auto found = findModForEntry(candidates, modId, displayName, entryStamp);
  MOBase::IModInterface* targetMod = found ? mods[*found] : nullptr;
  if (targetMod != nullptr)
    logMessage(INFO, "Reinstall target: " + targetMod->name().toStdString());

  if (targetMod == nullptr) {
    QMessageBox::warning(mDialog, tr("Mod Not Found"),
        tr("Could not find \"%1\" in your mod list.").arg(QString::fromStdString(displayName)));
    return false;
  }

  // Get the archive path
  const auto installationFile = targetMod->installationFile();
  if (installationFile.isEmpty()) {
    QMessageBox::warning(mDialog, tr("Archive Not Found"),
        tr("No archive file is associated with \"%1\".\nThe download may have been deleted.")
            .arg(QString::fromStdString(displayName)));
    return false;
  }

  // Resolve relative paths against downloads directory
  const auto archivePath
      = QDir(installationFile).isAbsolute() ? installationFile : mOrganizer->downloadsPath() + "/" + installationFile;

  if (!QFile::exists(archivePath)) {
    QMessageBox::warning(mDialog, tr("Archive Not Found"),
        tr("Archive file not found:\n%1\n\nRe-download from Nexus to reinstall.").arg(archivePath));
    return false;
  }

  logMessage(INFO, "Triggering reinstall from: " + archivePath.toStdString());

  // Tell the FOMOD installer which options Patch Finder lists, so that it can mark them.
  PatchFinderHighlight highlight;
  highlight.archive = archivePath.toStdString();
  for (const auto& mod : mPatchFinder->view(PatchQuery::allOpenTiers()).mods)
    if (mod.modId == modId && mod.displayName == displayName)
      for (const auto& row : mod.options)
        highlight.options.push_back(
            { row.option.step, row.option.group, row.option.name, reasonText(row).toStdString() });
  setInstallerHighlight(QString::fromStdString(highlight.toJson()));

  // The Patch Finder window stays open, so that the user can read why they started the reinstall.
  // The existing mod name makes MO2 replace that mod, and lets the installer restore its earlier choices.
  const auto installed = mOrganizer->installMod(archivePath, targetMod->name()) != nullptr;
  setInstallerHighlight({});
  return installed;
}

void FomodPlusPatchFinder::setInstallerHighlight(const QString& value) const
{
  try {
    mOrganizer->setPersistent(QString::fromLatin1(StringConstants::Plugin::NAME.data()),
        QString::fromLatin1(PatchFinderHighlight::KEY), value, true);
  } catch (const std::exception& e) {
    // The installer plugin is not loaded. The reinstall works without the marks.
    logMessage(INFO, std::string("Could not pass the options to the installer: ") + e.what());
  }
}

#pragma endregion

#pragma region Rescan
// ── Rescan ──────────────────────────────────────────────────────────────────

void FomodPlusPatchFinder::onRescanClicked()
{
  if (!mPatchFinder || !mPatchFinder->view().canRescan)
    return;

  QMessageBox confirm(QMessageBox::Question, tr("Rescan Load Order"),
      tr("Rescan reads the FOMOD of each mod from its downloaded archive. Mods whose archive was deleted are "
         "missing from the result.\n\n"
         "\"New and Changed\" unpacks only archives that are not recorded yet, or that changed since. "
         "\"All\" unpacks every archive again, which can take a few minutes on a large load order."),
      QMessageBox::Cancel, mDialog);
  auto* changedButton = confirm.addButton(tr("New and Changed"), QMessageBox::AcceptRole);
  auto* allButton     = confirm.addButton(tr("All"), QMessageBox::AcceptRole);
  confirm.setDefaultButton(changedButton);
  confirm.exec();

  // Confirmation also pumps events; recheck before touching an active scan's state.
  if ((confirm.clickedButton() != changedButton && confirm.clickedButton() != allButton)
      || !mPatchFinder->view().canRescan) {
    return;
  }
  mRescanOptions.rescanAll = confirm.clickedButton() == allButton;
  mRescanOptions.threads   = std::clamp(mOrganizer->pluginSetting(name(), QStringLiteral("rescan_threads")).toInt(), 1, 8);

  logMessage(DEBUG, "Rescan requested by user");

  mRescanResult.reset();
  const auto action = mPatchFinder->apply({ PatchActionKind::Rescan, {} });
  notifyChanged();
  // Own the summary before showing dialogs that can dispatch another action.
  const auto rescanResult = std::move(mRescanResult);
  mRescanResult.reset();
  reportAction(action);
  if (!action.accepted)
    return;
  rebuild();
  if (action.completed && rescanResult) {
    const auto& result = *rescanResult;
    // Show result summary
    QString summary = tr("Rescan complete!\n\n"
                         "FOMODs scanned: %1\n"
                         "Unchanged (not unpacked): %5\n"
                         "Skipped (no options): %2\n"
                         "Missing archives: %3\n"
                         "Parse errors: %4")
                          .arg(result.successfullyScanned)
                          .arg(result.skippedNoOptions)
                          .arg(result.missingArchives)
                          .arg(result.parseErrors)
                          .arg(result.unchanged);

    if (!result.failedMods.empty() && result.failedMods.size() <= 10) {
      summary += tr("\n\nIssues:");
      for (const auto& mod : result.failedMods) {
        summary += QString("\n- %1").arg(QString::fromStdString(mod));
      }
    } else if (result.failedMods.size() > 10) {
      summary += tr("\n\n%1 mods had issues (see log for details)").arg(result.failedMods.size());
      for (const auto& mod : result.failedMods) {
        logMessage(INFO, "Issue: " + mod);
      }
    }

    QMessageBox::information(mDialog, tr("Rescan Complete"), summary);

    logMessage(INFO,
        "Rescan complete: " + std::to_string(result.successfullyScanned) + " scanned, "
            + std::to_string(result.skippedNoOptions) + " skipped (no options), "
            + std::to_string(result.missingArchives) + " missing archives, " + std::to_string(result.parseErrors)
            + " parse errors");
  }
}

bool FomodPlusPatchFinder::rescan(FomodDB& workspace)
{
  if (!mOrganizer->modList())
    throw std::runtime_error(tr("The MO2 mod or plugin list is unavailable.").toStdString());

  // Exceptions from the progress callback unwind the scan without saving its private workspace.
  struct ScanCancelled { };
  QProgressDialog progress(tr("Scanning mods..."), tr("Cancel"), 0, 100, mDialog);
  progress.setWindowModality(Qt::WindowModal);
  progress.setMinimumDuration(0);
  progress.setAutoClose(false);
  progress.setAutoReset(false);
  progress.setValue(0);
  FomodRescan scanner(mOrganizer, &workspace);
  try {
    auto result = scanner.scanAllModsWithChoices(
        [&](int current, int total, const QString& modName) {
          progress.setValue(total > 0 ? current * 100 / total : 0);
          progress.setLabelText(modName.isEmpty()
                  ? tr("Scanning mods (%1/%2)").arg(current).arg(total)
                  : tr("Scanning: %1 (%2/%3)").arg(modName).arg(current).arg(total));
          QApplication::processEvents();
          if (progress.wasCanceled())
            throw ScanCancelled {};
        },
        false, mRescanOptions);
    QApplication::processEvents();
    if (progress.wasCanceled())
      throw ScanCancelled {};
    progress.setValue(100);
    mRescanResult = std::move(result);
    return true;
  } catch (const ScanCancelled&) {
    QMessageBox::information(mDialog, tr("Rescan Cancelled"), tr("The rescan was cancelled. No changes were saved."));
    logMessage(INFO, "Rescan cancelled by user");
    return false;
  }
}
#pragma endregion
