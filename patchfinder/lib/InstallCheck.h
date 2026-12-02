#pragma once

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

// Finds mods that probably got the files of another Nexus file of the same page by mistake. MO2 offers the name
// of an existing mod with the same Nexus ID when you install a second file of that page (for example a patches
// file), so it is easy to merge it into, or replace, the main mod.
//
// MO2 records the Nexus files installed into each mod (meta.ini "installedFiles": Nexus mod ID and file ID) and,
// for each download, its IDs, its Nexus file name and if it is installed (the ".meta" file of the archive).

struct InstalledMod {
  std::string name;
  std::string installationFile; // The archive of the last install, as MO2 stores it.
  std::vector<std::pair<int, int>> files; // Nexus mod ID and file ID of each file installed into the mod.
};

struct DownloadRecord {
  std::string archive; // File name in the downloads folder.
  int modId  = 0;
  int fileId = 0;
  std::string fileName; // The name of the file on Nexus, for example "Midwood Isle Patches".
  int category = 0; // Nexus file category: 1 main, 2 update, 3 optional, 4 old version, 5 miscellaneous.
  bool installed   = false;
  bool uninstalled = false;
};

enum class InstallIssueKind {
  Merged, // The mod has the files of two or more different Nexus files of one page.
  Replaced, // An installed download has no mod; a mod of the same page has another file now.
};

struct InstallIssue {
  InstallIssueKind kind = InstallIssueKind::Merged;
  std::string modName;
  // Merged: the Nexus file names in the mod. Replaced: the file that is gone, then the file that the mod has now.
  std::vector<std::string> files;
  std::vector<std::string> archives; // The archives of `files`, in the same order. Empty when not known.
  // Changes when the files change, so that an ignored issue comes back.
  std::string key;
};

namespace InstallCheckDetail {
inline std::string lower(std::string text)
{
  for (auto& c : text)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

inline std::string baseName(const std::string& path)
{
  return path.substr(path.find_last_of("/\\") + 1);
}

constexpr int UPDATE_CATEGORY = 2;
} // namespace InstallCheckDetail

[[nodiscard]] inline std::vector<InstallIssue> findInstallIssues(
    const std::vector<InstalledMod>& mods, const std::vector<DownloadRecord>& downloads)
{
  using namespace InstallCheckDetail;
  std::map<std::pair<int, int>, const DownloadRecord*> byIds;
  for (const auto& download : downloads)
    if (download.modId > 0 && download.fileId > 0)
      byIds.try_emplace({ download.modId, download.fileId }, &download);
  const auto record = [&](const std::pair<int, int>& ids) -> const DownloadRecord* {
    const auto it = byIds.find(ids);
    return it == byIds.end() ? nullptr : it->second;
  };

  std::vector<InstallIssue> issues;

  // Merged: files of two different Nexus files of one page in one mod. Versions of one file have the same name,
  // and "Update" files are made to be merged into the main file, so they do not count.
  for (const auto& mod : mods) {
    std::map<int, std::set<int>> pages;
    for (const auto& ids : mod.files)
      if (ids.first > 0 && ids.second > 0)
        pages[ids.first].insert(ids.second);
    for (const auto& [modId, fileIds] : pages) {
      if (fileIds.size() < 2)
        continue;
      InstallIssue issue { InstallIssueKind::Merged, mod.name, {}, {}, "merged|" + mod.name + "|" };
      std::set<std::string> names;
      for (const auto fileId : fileIds) {
        issue.key += std::to_string(modId) + ":" + std::to_string(fileId) + ";";
        const auto* file = record({ modId, fileId });
        if (file == nullptr || file->fileName.empty() || file->category == UPDATE_CATEGORY
            || !names.insert(lower(file->fileName)).second)
          continue;
        issue.files.push_back(file->fileName);
        issue.archives.push_back(file->archive);
      }
      if (issue.files.size() >= 2)
        issues.push_back(std::move(issue));
    }
  }

  // Replaced: MO2 still marks the download as installed, but no mod has its files, and a mod of the same page has
  // another Nexus file now.
  std::set<std::pair<int, int>> listed;
  std::set<std::string> installationFiles;
  for (const auto& mod : mods) {
    listed.insert(mod.files.begin(), mod.files.end());
    if (!mod.installationFile.empty())
      installationFiles.insert(lower(baseName(mod.installationFile)));
  }
  for (const auto& download : downloads) {
    if (!download.installed || download.uninstalled || download.modId <= 0 || download.fileId <= 0
        || download.fileName.empty() || download.category == UPDATE_CATEGORY
        || listed.contains({ download.modId, download.fileId })
        || installationFiles.contains(lower(baseName(download.archive))))
      continue;
    for (const auto& mod : mods) {
      for (const auto& ids : mod.files) {
        if (ids.first != download.modId)
          continue;
        const auto* current = record(ids);
        if (current == nullptr || current->fileName.empty() || current->category == UPDATE_CATEGORY
            || lower(current->fileName) == lower(download.fileName))
          continue;
        issues.push_back({ InstallIssueKind::Replaced, mod.name, { download.fileName, current->fileName },
            { download.archive, current->archive },
            "replaced|" + mod.name + "|" + std::to_string(download.modId) + ":" + std::to_string(download.fileId)
                + ">" + std::to_string(ids.second) });
        break;
      }
    }
  }
  return issues;
}
