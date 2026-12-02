#pragma once

#include "../../share/FOMODData/ConditionEvaluator.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class FomodDB;

enum class PatchFreshness { Fresh, Stale, Unavailable };

struct PatchHandle {
  std::uint64_t revision = 0;
  std::size_t mod        = 0;
  std::size_t option     = 0;
};

// Restore removes the dismissal of one option (by handle). RestoreAll removes every dismissal.
// SetNote changes the note of a dismissed option.
enum class PatchActionKind { Refresh, Dismiss, Reinstall, Rescan, Restore, RestoreAll, SetNote };

struct PatchAction {
  PatchActionKind kind = PatchActionKind::Refresh;
  PatchHandle handle;
  std::string note; // Dismiss and SetNote: why the user dismissed the option. Can be empty.
};

struct PatchActionResult {
  bool accepted  = false;
  bool completed = false;
  std::string error;
};

// How strongly an option is suggested. See GLOSSARY.md.
enum class SuggestionTier {
  None,
  Suggested, // Not chosen, and its masters or FOMOD conditions now match the mod setup.
  Deselected, // The same match, but the user turned the option off during install.
  Possible, // No plugin and no condition; only its name matches an installed mod.
  MissingMasters, // A plugin of the option is installed, but a master of that plugin is not.
};

enum class SuggestionReason { None, Masters, Conditions, Name, MissingMasters };

struct PatchOptionRow {
  PatchHandle handle;
  FomodOption option;
  bool suggested            = false; // tier == SuggestionTier::Suggested
  bool dismissed            = false;
  SuggestionTier tier       = SuggestionTier::None;
  SuggestionReason reason   = SuggestionReason::None;
  std::string matchedModName; // Set for SuggestionReason::Name.
  // The option qualifies now but did not qualify at the refresh before this one.
  bool isNew = false;
  // A plugin of the option is installed.
  bool alreadyInstalled = false;
  // Each plugin of the option has a master that is not installed, so the option cannot apply now.
  bool mastersMissing = false;
  // For tier MissingMasters: the masters of the installed plugins of the option that are not installed.
  std::vector<std::string> missingMasters;
  // What the option matches now: the plugins, conditions or mod name, with the mods that supply them.
  // A dismissal is kept only while this stays the same. Empty for tier None.
  std::string matchFingerprint;
  // The note of the user's dismissal of this option, also when the dismissal has ended.
  std::string dismissNote;
};

struct PatchModRow {
  int modId;
  std::string displayName;
  std::vector<PatchOptionRow> options;
  std::string archiveStamp; // Of the recorded entry. Empty for entries recorded before stamps existed.
};

struct PatchQuery {
  // Only undismissed rows of `tier`. Ignored when newOnly or referencedPlugins is set.
  bool suggestionsOnly = true;
  std::string filter;
  SuggestionTier tier = SuggestionTier::Suggested;
  // Only undismissed rows that qualify now and did not qualify at the refresh before.
  bool newOnly = false;
  // Reverse look-up: only rows whose plugins or FOMOD conditions name one of these plugin files.
  std::vector<std::string> referencedPlugins;
  // With suggestionsOnly: undismissed rows of every tier other than None. `tier` is ignored.
  bool anyOpenTier = false;
  // Only dismissed rows that are hidden now. Ignores the other filters, except `filter`.
  bool dismissedOnly = false;

  // With referencedPlugins: only options that are not chosen, not installed, not dismissed, do not apply yet,
  // and have all masters installed (a FOMOD condition still blocks them).
  bool waitingOnly = false;
  // Leave out the FOMOD of this mod: by Nexus ID when it is above 0, or by name (any case).
  int excludeModId = 0;
  std::string excludeModName;

  // The options of other FOMODs that name one of `plugins` and wait only for a condition.
  [[nodiscard]] static PatchQuery waitingFor(std::vector<std::string> plugins, int ownModId, std::string ownModName)
  {
    PatchQuery query;
    query.referencedPlugins = std::move(plugins);
    query.waitingOnly       = true;
    query.excludeModId      = ownModId;
    query.excludeModName    = std::move(ownModName);
    return query;
  }

  [[nodiscard]] static PatchQuery allOpenTiers()
  {
    PatchQuery query;
    query.anyOpenTier = true;
    return query;
  }
};

struct PatchView {
  PatchFreshness freshness = PatchFreshness::Unavailable;
  std::string diagnostic;
  std::vector<PatchModRow> mods;
  std::size_t trackedMods       = 0;
  std::size_t suggestedCount    = 0;
  std::size_t suggestedModCount = 0;
  std::size_t deselectedCount   = 0;
  std::size_t possibleCount     = 0;
  std::size_t missingMastersCount = 0;
  std::size_t newCount          = 0;
  std::size_t dismissedCount    = 0; // Options that a dismissal hides now.
  bool canModify                = false;
  bool canRefresh               = true;
  bool canRescan                = true;
};

// An installed MO2 mod, as findModForEntry sees it.
struct ModCandidate {
  std::string name;
  int nexusId = 0;
  std::string archiveStamp; // Of the mod's archive in the downloads folder. Empty when unknown.
  bool hasFomodChoices = false; // FOMOD Plus stored choices for the mod.
};

// Finds the installed mod of a fomod.db entry. Several mods can have the same Nexus ID (a main file and a patches
// FOMOD from one Nexus page), so: the same archive wins; else, among mods with the Nexus ID or the FOMOD name,
// a mod with FOMOD choices, then a mod with the name, wins. Returns nothing when no mod matches.
[[nodiscard]] std::optional<std::size_t> findModForEntry(
    const std::vector<ModCandidate>& mods, int modId, const std::string& displayName, const std::string& archiveStamp);

// The blocks of the Patch Finder list, by what the option matches. An option that the user turned off during
// install is in the block of its match. See GLOSSARY.md.
enum class SuggestionSection {
  None,
  Recommended, // The FOMOD conditions of the option now give "Recommended" or "Required".
  MastersPresent, // All masters of a plugin of the option are installed.
  NameMatched, // Only the option name matches an installed mod.
  MissingMasters, // The option is installed, but a master of its plugin is not.
};

[[nodiscard]] SuggestionSection sectionOf(const PatchOptionRow& row);

// One block of the Patch Finder list: the mods whose highest open section is `kind`.
struct PatchSection {
  SuggestionSection kind = SuggestionSection::None;
  std::vector<PatchModRow> mods;
};

// Puts each mod of `view` in one section only, its highest section (Recommended, then MastersPresent, then
// NameMatched, then MissingMasters). The options of a mod keep all their sections, highest first. Empty sections are left out.
[[nodiscard]] std::vector<PatchSection> suggestionSections(const PatchView& view);

// Only MO2 operations cross this seam; database/dismissal files remain real in tests.
// Callbacks throw on failure and return false for a cancelled action.
struct PatchFinderInputs {
  struct InstalledState {
    std::unordered_set<std::string> plugins;
    PluginStateResolver resolve;
    std::vector<std::string> modNames; // For name matching of options with no plugin and no condition.
    // What supplies each plugin and mod, for example "Mod name@1.2@archive.7z". Keys: the plugin file name in lower
    // case, and "mod:" + the mod name in lower case. When an origin changes, the dismissals that use it end.
    std::unordered_map<std::string, std::string> origins;
  };
  std::function<InstalledState()> captureInstalled;
  std::function<bool(int modId, const std::string& displayName, const std::string& archiveStamp)> reinstall;
  std::function<bool(FomodDB& workspace)> rescan;
};

class PatchFinder final {
public:
  PatchFinder(std::string basePath, PatchFinderInputs inputs);

  [[nodiscard]] PatchActionResult apply(PatchAction action);
  [[nodiscard]] PatchView view(const PatchQuery& query = {}) const;

private:
  std::string mBasePath;
  PatchFinderInputs mInputs;
  std::vector<PatchModRow> mMods;
  PatchFreshness mFreshness = PatchFreshness::Unavailable;
  std::string mDiagnostic;
  std::uint64_t mRevision  = 0;
  bool mBusy               = false;
  bool mDatabaseWasPresent = false;

  void refresh();
  void fail(const std::string& diagnostic);
};
