#pragma once

#include <cctype>
#include <string>
#include <utility>
#include <vector>

// Decides if an archive is the same Nexus file as the one in an existing mod (an update or a reinstall), or
// another file of the same Nexus page (for example a patches file). MO2 offers the name of any mod with the same
// Nexus ID first, so without this check a patches file goes into the main mod by default.

struct FileIdentity {
  int fileId = 0; // The Nexus file ID, 0 when not known.
  std::string nexusFileName; // The name of the file on Nexus, for example "Midwood Isle Patches".
  std::string fomodName; // The module name in ModuleConfig.xml.
};

enum class SameFile { Yes, No, Unknown };

namespace InstallTargetDetail {
// Lower case words without version numbers: "Midwood Isle v1.2" and "midwood isle 1.3" are both "midwood isle".
inline std::string normalized(const std::string& name)
{
  std::vector<std::string> words;
  std::string word;
  const auto flush = [&] {
    const bool number  = !word.empty() && word.find_first_not_of("0123456789") == std::string::npos;
    const bool version = word.size() > 1 && word[0] == 'v'
        && word.find_first_not_of("0123456789", 1) == std::string::npos;
    if (!word.empty() && !number && !version)
      words.push_back(word);
    word.clear();
  };
  for (const unsigned char c : name) {
    if (std::isalnum(c))
      word += static_cast<char>(std::tolower(c));
    else
      flush();
  }
  flush();
  std::string result;
  for (const auto& w : words)
    result += (result.empty() ? "" : " ") + w;
  return result;
}
} // namespace InstallTargetDetail

// Yes: the same Nexus file, or an equal Nexus file name or FOMOD name. No: names could be compared and all differ.
// Unknown: nothing to compare.
[[nodiscard]] inline SameFile compareFiles(const FileIdentity& existing, const FileIdentity& incoming)
{
  using InstallTargetDetail::normalized;
  if (existing.fileId > 0 && existing.fileId == incoming.fileId)
    return SameFile::Yes;
  bool compared = false;
  for (const auto& [a, b] : { std::pair { &existing.nexusFileName, &incoming.nexusFileName },
           std::pair { &existing.fomodName, &incoming.fomodName } }) {
    const auto left  = normalized(*a);
    const auto right = normalized(*b);
    if (left.empty() || right.empty())
      continue;
    if (left == right)
      return SameFile::Yes;
    compared = true;
  }
  return compared ? SameFile::No : SameFile::Unknown;
}

// The mod name for another file of a page: its Nexus file name, with the page name in front when the file name
// does not have it ("Patches" on page "Midwood Isle" gives "Midwood Isle - Patches"). Without a Nexus file name,
// the FOMOD name. Empty when there is neither.
[[nodiscard]] inline std::string nameForNewMod(const FileIdentity& incoming, const std::string& pageName)
{
  using InstallTargetDetail::normalized;
  if (incoming.nexusFileName.empty())
    return incoming.fomodName;
  const auto page = normalized(pageName);
  if (page.empty() || normalized(incoming.nexusFileName).find(page) != std::string::npos)
    return incoming.nexusFileName;
  return pageName + " - " + incoming.nexusFileName;
}
