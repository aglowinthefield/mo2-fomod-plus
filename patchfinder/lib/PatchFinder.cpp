#include "PatchFinder.h"
#include "../../share/FOMODData/FomodDB.h"
#include "NameMatcher.h"

#include <QCoreApplication>
#include <QSaveFile>
#include <QScopedValueRollback>
#include <algorithm>
#include <map>

using namespace std;

namespace {
string dismissKey(int modId, const FomodOption& option)
{
  return to_string(modId) + ":" + (option.fileName.empty() ? option.name : option.fileName);
}

// A dismissed option. An empty match means: dismissed for good (entries from versions before matches existed).
struct Dismissal {
  string match;
  string label; // "FOMOD name: option name", for people who read the file.
  string note; // Why the user dismissed the option.
  // The option was chosen in the FOMOD when it was dismissed (an installed option with missing masters).
  // A dismissal of an option that was not chosen ends when the user chooses the option in the FOMOD.
  bool chosen = false;
  // The FOMOD, step, group and name of the dismissed option. The key can be the same for other options (options
  // named "Yes" in two groups), so only this option ends the dismissal. Empty: no option ends it.
  string option;
};
using Dismissals = map<string, Dismissal>;

// The file is a JSON array. An entry is a key string (older versions), or {"key", "match", "label"}.
Dismissals loadDismissed(const string& basePath)
{
  const auto path = filesystem::path(basePath) / "fomod-dismissed.json";
  if (!filesystem::exists(path))
    return {};
  ifstream file(path);
  if (!file.is_open())
    throw runtime_error(QCoreApplication::translate("PatchFinder", "Cannot read dismissed patches.").toStdString());
  const auto json = nlohmann::json::parse(file);
  if (!json.is_array())
    throw runtime_error(
        QCoreApplication::translate("PatchFinder", "Dismissed patches must contain an array.").toStdString());
  Dismissals dismissed;
  for (const auto& item : json) {
    if (item.is_string())
      dismissed[item.get<string>()] = {};
    else
      dismissed[item.at("key").get<string>()]
          = { item.value("match", ""), item.value("label", ""), item.value("note", ""), item.value("chosen", false),
              item.value("option", "") };
  }
  return dismissed;
}

void saveDismissed(const string& basePath, const Dismissals& dismissed)
{
  const auto path = filesystem::path(basePath) / "fomod-dismissed.json";
  QSaveFile file(QString::fromStdString(path.string()));
  auto json = nlohmann::json::array();
  for (const auto& [key, dismissal] : dismissed) {
    if (dismissal.match.empty() && dismissal.note.empty() && !dismissal.chosen && dismissal.option.empty())
      json.push_back(key);
    else
      json.push_back({ { "key", key }, { "match", dismissal.match }, { "label", dismissal.label },
          { "note", dismissal.note }, { "chosen", dismissal.chosen }, { "option", dismissal.option } });
  }
  const auto data = json.dump(2);
  if (!file.open(QIODevice::WriteOnly)
      || file.write(data.data(), static_cast<qint64>(data.size())) != static_cast<qint64>(data.size())
      || !file.commit())
    throw runtime_error(QCoreApplication::translate("PatchFinder", "Cannot save dismissed patches: %1")
            .arg(file.errorString())
            .toStdString());
}

bool hidesOption(const Dismissals& dismissed, const string& key, const string& fingerprint)
{
  const auto it = dismissed.find(key);
  return it != dismissed.end() && (it->second.match.empty() || it->second.match == fingerprint);
}

string lower(const string& value)
{
  return QString::fromStdString(value).toLower().toStdString();
}

string baseName(const string& path)
{
  return path.substr(path.find_last_of("/\\") + 1);
}

bool hasEvaluableConditions(const FomodOption& option)
{
  return ranges::any_of(option.typePatterns, [](const StoredTypePattern& pattern) {
    return !pattern.dependencies.fileDependencies.empty() || !pattern.dependencies.nestedDependencies.empty();
  });
}

void collectConditionFiles(const StoredDependencies& dependencies, vector<string>& files)
{
  for (const auto& file : dependencies.fileDependencies)
    files.push_back(file.file);
  for (const auto& nested : dependencies.nestedDependencies)
    collectConditionFiles(nested, files);
}

// True when a plugin of the option, or a FOMOD condition of the option, names one of the plugins.
bool references(const FomodOption& option, const unordered_set<string>& lowerPlugins)
{
  for (const auto& plugin : option.plugins)
    for (const auto& master : plugin.masters)
      if (lowerPlugins.contains(lower(master)))
        return true;
  vector<string> files;
  for (const auto& pattern : option.typePatterns)
    collectConditionFiles(pattern.dependencies, files);
  return ranges::any_of(files, [&](const string& file) { return lowerPlugins.contains(lower(baseName(file))); });
}

struct Classification {
  bool alreadyInstalled   = false;
  SuggestionTier tier     = SuggestionTier::None;
  SuggestionReason reason = SuggestionReason::None;
  string matchedModName;
  vector<string> missingMasters;
};

string originOf(const unordered_map<string, string>& origins, const string& key)
{
  const auto it = origins.find(key);
  return it == origins.end() ? string() : it->second;
}

// Everything the match of a qualifying option depends on. See PatchOptionRow::matchFingerprint.
string fingerprint(const FomodOption& option, const Classification& match, const unordered_set<string>& installed,
    const PluginStateResolver& resolve, const unordered_map<string, string>& origins)
{
  string result;
  switch (match.reason) {
  case SuggestionReason::Masters:
    result = "masters";
    for (const auto& plugin : option.plugins) {
      if (plugin.masters.empty()
          || !ranges::all_of(plugin.masters, [&](const string& master) { return installed.contains(lower(master)); }))
        continue;
      result += "|" + lower(baseName(plugin.fileName)) + ":";
      for (const auto& master : plugin.masters)
        result += lower(master) + "=" + originOf(origins, lower(master)) + ";";
    }
    break;
  case SuggestionReason::Conditions: {
    result = "conditions|" + ConditionEvaluator::resolveMatchingType(option.typePatterns, resolve);
    vector<string> files;
    for (const auto& pattern : option.typePatterns)
      collectConditionFiles(pattern.dependencies, files);
    ranges::sort(files);
    files.erase(ranges::unique(files).begin(), files.end());
    for (const auto& file : files) {
      const auto name = lower(baseName(file));
      result += "|" + name + "=" + resolve(file) + "=" + originOf(origins, name);
    }
    break;
  }
  case SuggestionReason::Name:
    result = "name|" + lower(match.matchedModName) + "=" + originOf(origins, "mod:" + lower(match.matchedModName));
    break;
  case SuggestionReason::MissingMasters:
    result = "missing";
    for (const auto& master : match.missingMasters)
      result += "|" + lower(master);
    break;
  default:
    break;
  }
  return result;
}

Classification classify(const FomodOption& option, const string& ownerName, const unordered_set<string>& installed,
    const PluginStateResolver& resolve, const NameMatcher& names)
{
  // Any installed plugin of the option means the option (or a part of it) is already in the setup.
  if (ranges::any_of(option.plugins,
          [&](const OptionPlugin& plugin) { return installed.contains(lower(baseName(plugin.fileName))); })) {
    // An installed plugin whose master is gone: a missing dependency.
    Classification result { true };
    unordered_set<string> seen;
    for (const auto& plugin : option.plugins) {
      if (!installed.contains(lower(baseName(plugin.fileName))))
        continue;
      for (const auto& master : plugin.masters)
        if (!installed.contains(lower(master)) && seen.insert(lower(master)).second)
          result.missingMasters.push_back(master);
    }
    if (!result.missingMasters.empty()) {
      result.tier   = SuggestionTier::MissingMasters;
      result.reason = SuggestionReason::MissingMasters;
    }
    return result;
  }
  if (option.selectionState == SelectionState::Selected)
    return {};

  auto reason = SuggestionReason::None;
  if (ranges::any_of(option.plugins, [&](const OptionPlugin& plugin) {
        return !plugin.masters.empty() && ranges::all_of(plugin.masters, [&](const string& master) {
          return installed.contains(lower(master));
        });
      })) {
    reason = SuggestionReason::Masters;
  } else if (resolve) {
    const auto type = ConditionEvaluator::resolveMatchingType(option.typePatterns, resolve);
    if (type == "Recommended" || type == "Required")
      reason = SuggestionReason::Conditions;
  }
  if (reason != SuggestionReason::None)
    return { false,
      option.selectionState == SelectionState::Deselected ? SuggestionTier::Deselected : SuggestionTier::Suggested,
      reason, {} };

  if (option.selectionState == SelectionState::Deselected || !option.plugins.empty()
      || hasEvaluableConditions(option))
    return {};
  auto matched = names.match(option.name, ownerName);
  if (matched.empty())
    return {};
  return { false, SuggestionTier::Possible, SuggestionReason::Name, std::move(matched) };
}

string entryKey(const int modId, const string& displayName)
{
  return to_string(modId) + "\n" + displayName;
}

string entryKey(const PatchModRow& mod)
{
  return entryKey(mod.modId, mod.displayName);
}

string optionKey(const int modId, const string& displayName, const FomodOption& option)
{
  return entryKey(modId, displayName) + "\n" + option.step + "\n" + option.group + "\n" + option.name;
}

string optionKey(const PatchModRow& mod, const FomodOption& option)
{
  return optionKey(mod.modId, mod.displayName, option);
}
} // namespace

#pragma region Initialization
PatchFinder::PatchFinder(string basePath, PatchFinderInputs inputs)
    : mBasePath(std::move(basePath))
    , mInputs(std::move(inputs))
{
}
#pragma endregion

#pragma region Actions
PatchActionResult PatchFinder::apply(PatchAction action)
{
  if (mBusy)
    return { false, false,
      QCoreApplication::translate("PatchFinder", "Another Patch Finder action is already running.").toStdString() };
  if (action.kind == PatchActionKind::Dismiss || action.kind == PatchActionKind::Reinstall
      || action.kind == PatchActionKind::Restore || action.kind == PatchActionKind::SetNote) {
    if (mFreshness != PatchFreshness::Fresh)
      return { false, false,
        QCoreApplication::translate("PatchFinder", "Refresh patch suggestions before changing them.").toStdString() };
    if (action.handle.revision != mRevision || action.handle.mod >= mMods.size()
        || action.handle.option >= mMods[action.handle.mod].options.size())
      return { false, false,
        QCoreApplication::translate("PatchFinder", "This patch belongs to an obsolete view. Please retry.")
            .toStdString() };
  }
  if (action.kind == PatchActionKind::Reinstall && !mInputs.reinstall)
    return { false, false, QCoreApplication::translate("PatchFinder", "Reinstall is unavailable.").toStdString() };
  if (action.kind == PatchActionKind::Rescan && !mInputs.rescan)
    return { false, false, QCoreApplication::translate("PatchFinder", "Rescan is unavailable.").toStdString() };
  QScopedValueRollback busy(mBusy, true);
  PatchActionResult result { true, false, {} };
  try {
    if (action.kind == PatchActionKind::Dismiss) {
      const auto& mod    = mMods[action.handle.mod];
      const auto& option = mod.options[action.handle.option];
      if (option.tier == SuggestionTier::None || option.dismissed)
        return { false, false,
          QCoreApplication::translate("PatchFinder", "This patch is not an undismissed suggestion.").toStdString() };
      auto dismissed                                = loadDismissed(mBasePath);
      dismissed[dismissKey(mod.modId, option.option)] = { option.matchFingerprint,
        mod.displayName + ": " + option.option.name, action.note,
        option.option.selectionState == SelectionState::Selected, optionKey(mod, option.option) };
      saveDismissed(mBasePath, dismissed);
      result.completed = true;
    } else if (action.kind == PatchActionKind::Restore) {
      const auto& mod    = mMods[action.handle.mod];
      const auto& option = mod.options[action.handle.option];
      if (!option.dismissed)
        return { false, false,
          QCoreApplication::translate("PatchFinder", "This patch is not dismissed.").toStdString() };
      auto dismissed = loadDismissed(mBasePath);
      dismissed.erase(dismissKey(mod.modId, option.option));
      saveDismissed(mBasePath, dismissed);
      result.completed = true;
    } else if (action.kind == PatchActionKind::SetNote) {
      const auto& mod    = mMods[action.handle.mod];
      const auto& option = mod.options[action.handle.option];
      auto dismissed     = loadDismissed(mBasePath);
      const auto it      = dismissed.find(dismissKey(mod.modId, option.option));
      if (!option.dismissed || it == dismissed.end())
        return { false, false,
          QCoreApplication::translate("PatchFinder", "This patch is not dismissed.").toStdString() };
      it->second.note = action.note;
      saveDismissed(mBasePath, dismissed);
      result.completed = true;
    } else if (action.kind == PatchActionKind::RestoreAll) {
      saveDismissed(mBasePath, {});
      result.completed = true;
    } else if (action.kind == PatchActionKind::Reinstall) {
      const auto& mod  = mMods[action.handle.mod];
      result.completed = mInputs.reinstall(mod.modId, mod.displayName, mod.archiveStamp);
    } else if (action.kind == PatchActionKind::Rescan) {
      auto workspace = [&] {
        try {
          return FomodDB::loadChecked(mBasePath).value_or(FomodDB::createEmpty(mBasePath));
        } catch (const exception&) {
          // Rescan is also the recovery path for a corrupt or missing database.
          return FomodDB::createEmpty(mBasePath);
        }
      }();
      if (mInputs.rescan(workspace)) {
        workspace.saveChecked();
        result.completed = true;
      }
    } else if (action.kind != PatchActionKind::Refresh) {
      return { false, false, QCoreApplication::translate("PatchFinder", "Unknown Patch Finder action.").toStdString() };
    }
    refresh();
    if (action.kind == PatchActionKind::Refresh)
      result.completed = true;
    return result;
  } catch (const exception& error) {
    fail(error.what());
  } catch (...) {
    fail(QCoreApplication::translate("PatchFinder", "Could not refresh patch suggestions.").toStdString());
  }
  result.error = mDiagnostic;
  return result;
}

void PatchFinder::fail(const string& diagnostic)
{
  mFreshness  = mRevision == 0 ? PatchFreshness::Unavailable : PatchFreshness::Stale;
  mDiagnostic = diagnostic;
}

void PatchFinder::refresh()
{
  auto database = FomodDB::loadChecked(mBasePath);
  if (!database && mDatabaseWasPresent)
    throw runtime_error(
        QCoreApplication::translate("PatchFinder", "FOMOD database is missing. Rescan or restore it, then retry.")
            .toStdString());
  auto dismissed = loadDismissed(mBasePath);
  auto installed = mInputs.captureInstalled();
  if (installed.resolve)
    installed.resolve = makeCachedResolver(std::move(installed.resolve));
  unordered_set<string> installedPlugins;
  for (const auto& plugin : installed.plugins)
    installedPlugins.insert(lower(plugin));
  const NameMatcher names(installed.modNames);

  // "New" compares against the previous successful refresh. A FOMOD that was not recorded then is not new:
  // the user has just gone through it.
  unordered_set<string> previousEntries;
  unordered_set<string> previousQualifying;
  if (mRevision > 0) {
    for (const auto& mod : mMods) {
      previousEntries.insert(entryKey(mod));
      for (const auto& option : mod.options)
        if (option.tier != SuggestionTier::None && !option.dismissed)
          previousQualifying.insert(optionKey(mod, option.option));
    }
  }

  vector<PatchModRow> mods;
  const auto revision = mRevision + 1;
  const auto entries  = database ? database->getEntries() : FOMODDBEntries {};

  // The user chose a dismissed option in the FOMOD later: the dismissal is no longer wanted.
  bool dismissalsEnded = false;
  for (const auto& entry : entries)
    for (const auto& option : entry->getOptions()) {
      if (option.selectionState != SelectionState::Selected)
        continue;
      const auto it = dismissed.find(dismissKey(entry->getModId(), option));
      if (it != dismissed.end() && !it->second.chosen
          && it->second.option == optionKey(entry->getModId(), entry->getDisplayName(), option)) {
        dismissed.erase(it);
        dismissalsEnded = true;
      }
    }
  if (dismissalsEnded) {
    try {
      saveDismissed(mBasePath, dismissed);
    } catch (const exception&) {
      // The file is read again at the next refresh, which tries again. The view uses the new state now.
    }
  }
  for (const auto& entry : entries) {
    PatchModRow row { entry->getModId(), entry->getDisplayName(), {}, entry->getArchiveStamp() };
    const bool entryExisted = previousEntries.contains(entryKey(row));
    for (const auto& option : entry->getOptions()) {
      auto result = classify(option, row.displayName, installedPlugins, installed.resolve, names);
      auto match  = fingerprint(option, result, installedPlugins, installed.resolve, installed.origins);
      PatchOptionRow optionRow { { revision, mods.size(), row.options.size() }, option,
        result.tier == SuggestionTier::Suggested,
        result.tier != SuggestionTier::None && hidesOption(dismissed, dismissKey(row.modId, option), match),
        result.tier, result.reason, std::move(result.matchedModName) };
      optionRow.matchFingerprint = std::move(match);
      if (const auto it = dismissed.find(dismissKey(row.modId, option)); it != dismissed.end())
        optionRow.dismissNote = it->second.note;
      optionRow.alreadyInstalled = result.alreadyInstalled;
      optionRow.missingMasters   = result.missingMasters;
      optionRow.mastersMissing   = !option.plugins.empty()
          && ranges::all_of(option.plugins, [&](const OptionPlugin& plugin) {
               return ranges::any_of(
                   plugin.masters, [&](const string& master) { return !installedPlugins.contains(lower(master)); });
             });
      optionRow.isNew            = entryExisted && optionRow.tier != SuggestionTier::None && !optionRow.dismissed
          && !previousQualifying.contains(optionKey(row, option));
      row.options.push_back(std::move(optionRow));
    }
    mods.push_back(std::move(row));
  }
  mDatabaseWasPresent = mDatabaseWasPresent || database.has_value();
  mMods               = std::move(mods);
  mRevision           = revision;
  mFreshness          = PatchFreshness::Fresh;
  mDiagnostic.clear();
}
#pragma endregion

#pragma region View
PatchView PatchFinder::view(const PatchQuery& query) const
{
  PatchView result;
  result.freshness   = mFreshness;
  result.diagnostic  = mDiagnostic;
  result.trackedMods = mMods.size();
  result.canModify   = mFreshness == PatchFreshness::Fresh && !mBusy;
  result.canRefresh  = !mBusy;
  result.canRescan   = !mBusy && static_cast<bool>(mInputs.rescan);
  const auto filter  = QString::fromStdString(query.filter).toLower();
  const auto matches = [&](const string& value) { return QString::fromStdString(value).toLower().contains(filter); };
  unordered_set<string> referenced;
  for (const auto& plugin : query.referencedPlugins)
    referenced.insert(lower(plugin));
  const auto excludeName = lower(query.excludeModName);
  for (const auto& mod : mMods) {
    const bool excluded = (query.excludeModId > 0 && mod.modId == query.excludeModId)
        || (!excludeName.empty() && lower(mod.displayName) == excludeName);
    PatchModRow row { mod.modId, mod.displayName, {}, mod.archiveStamp };
    bool hasSuggestion = false;
    for (const auto& option : mod.options) {
      const bool open = option.tier != SuggestionTier::None && !option.dismissed;
      if (option.dismissed)
        ++result.dismissedCount;
      if (open) {
        switch (option.tier) {
        case SuggestionTier::Suggested:
          ++result.suggestedCount;
          hasSuggestion = true;
          break;
        case SuggestionTier::Deselected:
          ++result.deselectedCount;
          break;
        case SuggestionTier::Possible:
          ++result.possibleCount;
          break;
        case SuggestionTier::MissingMasters:
          ++result.missingMastersCount;
          break;
        default:
          break;
        }
        if (option.isNew)
          ++result.newCount;
      }
      bool include = !excluded;
      if (query.dismissedOnly)
        include = option.dismissed;
      else if (!referenced.empty())
        include = include && references(option.option, referenced)
            && (!query.waitingOnly
                || (option.tier == SuggestionTier::None && !option.dismissed && !option.alreadyInstalled
                    && !option.mastersMissing && option.option.selectionState != SelectionState::Selected));
      else if (query.newOnly)
        include = include && open && option.isNew;
      else if (query.suggestionsOnly)
        include = include && open && (query.anyOpenTier || option.tier == query.tier);
      if (!include)
        continue;
      const auto& value = option.option;
      if (filter.isEmpty() || matches(mod.displayName) || matches(value.name) || matches(value.fileName)
          || ranges::any_of(value.masters, matches) || matches(option.matchedModName))
        row.options.push_back(option);
    }
    if (hasSuggestion)
      ++result.suggestedModCount;
    if (!row.options.empty())
      result.mods.push_back(std::move(row));
  }
  return result;
}
#pragma endregion

#pragma region Sections
SuggestionSection sectionOf(const PatchOptionRow& row)
{
  if (row.tier == SuggestionTier::None)
    return SuggestionSection::None;
  switch (row.reason) {
  case SuggestionReason::Conditions:
    return SuggestionSection::Recommended;
  case SuggestionReason::Masters:
    return SuggestionSection::MastersPresent;
  case SuggestionReason::Name:
    return SuggestionSection::NameMatched;
  case SuggestionReason::MissingMasters:
    return SuggestionSection::MissingMasters;
  default:
    return SuggestionSection::None;
  }
}

vector<PatchSection> suggestionSections(const PatchView& view)
{
  constexpr SuggestionSection order[] = { SuggestionSection::Recommended, SuggestionSection::MastersPresent,
    SuggestionSection::NameMatched, SuggestionSection::MissingMasters };
  const auto rank = [&](const PatchOptionRow& row) {
    const auto it = ranges::find(order, sectionOf(row));
    return static_cast<std::size_t>(it - std::begin(order));
  };
  vector<PatchSection> sections;
  for (const auto kind : order)
    sections.push_back({ kind, {} });
  for (auto mod : view.mods) {
    ranges::stable_sort(mod.options, {}, rank);
    if (mod.options.empty() || rank(mod.options.front()) >= std::size(order))
      continue;
    sections[rank(mod.options.front())].mods.push_back(std::move(mod));
  }
  std::erase_if(sections, [](const PatchSection& section) { return section.mods.empty(); });
  return sections;
}
#pragma endregion

#pragma region Mod Lookup
optional<size_t> findModForEntry(
    const vector<ModCandidate>& mods, const int modId, const string& displayName, const string& archiveStamp)
{
  if (!archiveStamp.empty())
    for (size_t i = 0; i < mods.size(); ++i)
      if (mods[i].archiveStamp == archiveStamp)
        return i;

  const auto name = lower(displayName);
  optional<size_t> best;
  int bestScore = 0;
  for (size_t i = 0; i < mods.size(); ++i) {
    const bool sameId   = modId > 0 && mods[i].nexusId == modId;
    const bool sameName = !name.empty() && lower(mods[i].name) == name;
    if (!sameId && !sameName)
      continue;
    const int score = (mods[i].hasFomodChoices ? 2 : 0) + (sameName ? 1 : 0);
    if (!best || score > bestScore) {
      best      = i;
      bestScore = score;
    }
  }
  return best;
}
#pragma endregion
