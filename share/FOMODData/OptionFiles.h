#pragma once

#include "FomodDBEntry.h"

#include <QCoreApplication>
#include <QString>
#include <algorithm>
#include <cctype>
#include <functional>
#include <string>
#include <unordered_set>
#include <vector>

// The files that a FOMOD option depends on, so that the installer can name them. Many FOMODs name Creation Club
// content by its title only; the file name and its source show what the option really matches.

// Installed is for a file that is not a plugin: it has no active state.
enum class FileState { Unknown, Active, Inactive, Installed, NotInstalled };

// What the setup has of one file. source: "Creation Club", "Base game", a mod name, or empty when unknown.
struct FileFacts {
  FileState state = FileState::Unknown;
  std::string source;
};
// Gets the file as the FOMOD names it: a plugin name, or a path in the data folder.
using DescribeFile = std::function<FileFacts(const std::string& path)>;

// A file that a FOMOD condition of the option checks, with the state that the condition wants.
struct ConditionFile {
  std::string file; // The file name without folders.
  std::string path; // As in the FOMOD, for the look-up.
  std::string state; // As in the FOMOD: "Active", "Inactive" or "Missing".
};

// Creation Club plugins have names like "ccBGSSSE001-Fish.esm": "cc", a 3-letter author code, the game code
// ("sse" or "fo4"), 3 digits, then "-" or "_".
[[nodiscard]] inline bool isCreationClubName(const std::string& fileName)
{
  std::string name;
  for (const unsigned char c : fileName)
    name += static_cast<char>(std::tolower(c));
  if (name.size() < 11 || name.compare(0, 2, "cc") != 0)
    return false;
  for (std::size_t i = 2; i < 5; ++i)
    if (!std::isalpha(static_cast<unsigned char>(name[i])))
      return false;
  std::size_t digits = 0;
  if (name.compare(5, 3, "sse") == 0)
    digits = 8;
  else if (name.compare(5, 3, "fo4") == 0)
    digits = 8;
  else
    return false;
  for (std::size_t i = digits; i < digits + 3; ++i)
    if (i >= name.size() || !std::isdigit(static_cast<unsigned char>(name[i])))
      return false;
  return digits + 3 < name.size() && (name[digits + 3] == '-' || name[digits + 3] == '_');
}

namespace OptionFilesDetail {
inline std::string baseName(const std::string& path)
{
  return path.substr(path.find_last_of("/\\") + 1);
}

inline std::string lower(std::string text)
{
  for (auto& c : text)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

inline std::string tr(const char* text)
{
  return QCoreApplication::translate("OptionFiles", text).toStdString();
}

inline std::string stateText(const FileState state)
{
  switch (state) {
  case FileState::Active:
    return tr("active");
  case FileState::Inactive:
    return tr("inactive");
  case FileState::Installed:
    return tr("installed");
  case FileState::NotInstalled:
    return tr("not installed");
  default:
    return {};
  }
}

// The state that a FOMOD file condition wants, or Unknown.
inline FileState wantedState(const std::string& fomodState)
{
  auto state = fomodState;
  for (auto& c : state)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (state == "active")
    return FileState::Active;
  if (state == "inactive")
    return FileState::Inactive;
  if (state == "missing")
    return FileState::NotInstalled;
  return FileState::Unknown;
}

inline std::string escape(const std::string& text)
{
  std::string result;
  for (const char c : text) {
    switch (c) {
    case '<':
      result += "&lt;";
      break;
    case '>':
      result += "&gt;";
      break;
    case '&':
      result += "&amp;";
      break;
    case '"':
      result += "&quot;";
      break;
    default:
      result += c;
    }
  }
  return result;
}

inline void collect(const StoredDependencies& dependencies, std::vector<ConditionFile>& files,
    std::unordered_set<std::string>& seen)
{
  for (const auto& dependency : dependencies.fileDependencies) {
    auto name = baseName(dependency.file);
    if (!name.empty() && seen.insert(lower(name)).second)
      files.push_back({ std::move(name), dependency.file, dependency.state });
  }
  for (const auto& nested : dependencies.nestedDependencies)
    collect(nested, files, seen);
}

// "file - source - state"; the parts that are not known are left out.
inline std::string describe(const std::string& file, const FileFacts& facts)
{
  auto text = "<b>" + escape(file) + "</b>";
  if (!facts.source.empty())
    text += " - " + escape(facts.source);
  if (const auto state = stateText(facts.state); !state.empty())
    text += " - " + escape(state);
  return text;
}
} // namespace OptionFilesDetail

// The files that the FOMOD conditions of the option check, each once, in the order of the FOMOD.
[[nodiscard]] inline std::vector<ConditionFile> conditionFiles(const FomodOption& option)
{
  std::vector<ConditionFile> files;
  std::unordered_set<std::string> seen;
  for (const auto& pattern : option.typePatterns)
    OptionFilesDetail::collect(pattern.dependencies, files, seen);
  return files;
}

// HTML for the installer's description box: the plugins of the option with their masters (base game masters are
// not recorded), and the files that its conditions check. Empty when the option has no plugin and no condition file.
[[nodiscard]] inline std::string optionFilesHtml(const FomodOption& option, const DescribeFile& describeFile)
{
  using namespace OptionFilesDetail;
  std::string html;
  for (const auto& plugin : option.plugins) {
    const auto name = QString::fromStdString(escape(baseName(plugin.fileName)));
    if (plugin.masters.empty()) {
      html += "<p>"
          + QCoreApplication::translate("OptionFiles", "Plugin <b>%1</b> needs only base game masters.")
                .arg(name)
                .toStdString()
          + "</p>";
      continue;
    }
    html += "<p>" + QCoreApplication::translate("OptionFiles", "Plugin <b>%1</b> needs:").arg(name).toStdString()
        + "</p><ul>";
    for (const auto& master : plugin.masters)
      html += "<li>" + describe(master, describeFile(master)) + "</li>";
    html += "</ul>";
  }

  const auto files = conditionFiles(option);
  if (!files.empty()) {
    html += "<p>" + tr("The FOMOD conditions of this option check:") + "</p><ul>";
    for (const auto& file : files) {
      const auto facts  = describeFile(file.path);
      const auto wanted = wantedState(file.state);
      // A file that is not a plugin is "active" when it is installed.
      const bool same = wanted == facts.state
          || (wanted == FileState::Active && facts.state == FileState::Installed);
      html += "<li>" + describe(file.file, facts);
      if (wanted != FileState::Unknown && !same)
        html += " ("
            + QCoreApplication::translate("OptionFiles", "the condition checks for: %1")
                  .arg(QString::fromStdString(escape(stateText(wanted))))
                  .toStdString()
            + ")";
      html += "</li>";
    }
    html += "</ul>";
  }
  if (html.empty())
    return {};
  return "<hr><p><b>" + tr("Files") + "</b></p>" + html;
}
