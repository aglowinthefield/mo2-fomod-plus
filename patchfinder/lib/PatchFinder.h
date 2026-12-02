#pragma once

#include "../../share/FOMODData/ConditionEvaluator.h"

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_set>
#include <vector>

class FomodDB;

enum class PatchFreshness { Fresh, Stale, Unavailable };

struct PatchHandle {
  std::uint64_t revision = 0;
  std::size_t mod        = 0;
  std::size_t option     = 0;
};

enum class PatchActionKind { Refresh, Dismiss, Reinstall, Rescan };

struct PatchAction {
  PatchActionKind kind = PatchActionKind::Refresh;
  PatchHandle handle;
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
};

enum class SuggestionReason { None, Masters, Conditions, Name };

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
};

struct PatchModRow {
  int modId;
  std::string displayName;
  std::vector<PatchOptionRow> options;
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
  std::size_t newCount          = 0;
  bool canModify                = false;
  bool canRefresh               = true;
  bool canRescan                = true;
};

// One block of the Patch Finder list: the mods whose highest open tier is `tier`.
struct PatchSection {
  SuggestionTier tier = SuggestionTier::None;
  std::vector<PatchModRow> mods;
};

// Puts each mod of `view` in one section only, the section of its highest tier (Suggested, then Deselected, then
// Possible). The options of a mod keep all their tiers, highest first. Empty sections are left out.
[[nodiscard]] std::vector<PatchSection> suggestionSections(const PatchView& view);

// Only MO2 operations cross this seam; database/dismissal files remain real in tests.
// Callbacks throw on failure and return false for a cancelled action.
struct PatchFinderInputs {
  struct InstalledState {
    std::unordered_set<std::string> plugins;
    PluginStateResolver resolve;
    std::vector<std::string> modNames; // For name matching of options with no plugin and no condition.
  };
  std::function<InstalledState()> captureInstalled;
  std::function<bool(int modId, const std::string& displayName)> reinstall;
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
