#pragma once

#include <algorithm>
#include <cctype>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

// Patch Finder starts a reinstall and tells the FOMOD installer which options to mark.
// Patch Finder stores this in the persistent settings of the installer plugin (key KEY) before the install,
// and the installer clears it when it reads it.
struct PatchFinderHighlight {
  struct Option {
    std::string step;
    std::string group;
    std::string name;
    std::string reason; // Why Patch Finder lists the option. Shown as a tooltip.
  };

  static constexpr const char* KEY = "patch_finder_highlight";

  std::string archive; // The archive of the reinstall. Other installs ignore the data.
  std::vector<Option> options;

  [[nodiscard]] std::string toJson() const
  {
    auto list = nlohmann::json::array();
    for (const auto& option : options)
      list.push_back(
          { { "step", option.step }, { "group", option.group }, { "name", option.name }, { "reason", option.reason } });
    return nlohmann::json { { "archive", archive }, { "options", list } }.dump();
  }

  [[nodiscard]] static std::optional<PatchFinderHighlight> fromJson(const std::string& text)
  {
    try {
      const auto json = nlohmann::json::parse(text);
      if (!json.is_object() || !json.contains("archive") || !json.contains("options"))
        return std::nullopt;
      PatchFinderHighlight result;
      result.archive = json.at("archive").get<std::string>();
      for (const auto& option : json.at("options"))
        result.options.push_back({ option.value("step", ""), option.value("group", ""), option.value("name", ""),
            option.value("reason", "") });
      return result;
    } catch (const nlohmann::json::exception&) {
      return std::nullopt;
    }
  }

  [[nodiscard]] bool isForArchive(const std::string& path) const
  {
    return !archive.empty() && normalized(archive) == normalized(path);
  }

  [[nodiscard]] const Option* find(const std::string& step, const std::string& group, const std::string& name) const
  {
    const auto it = std::ranges::find_if(options,
        [&](const Option& option) { return option.step == step && option.group == group && option.name == name; });
    return it == options.end() ? nullptr : &*it;
  }

private:
  static std::string normalized(std::string path)
  {
    for (auto& c : path)
      c = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return path;
  }
};
