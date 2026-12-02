#pragma once

#include <cctype>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Weak fallback for FOMOD options that carry no plugin and no evaluable condition:
// match the option name against installed mod names by whole words.
// Results are "possible" matches only. False matches are expected.
class NameMatcher final {
public:
  explicit NameMatcher(const std::vector<std::string>& modNames)
  {
    for (const auto& modName : modNames) {
      const auto words = significantWords(modName);
      if (words.empty())
        continue;
      const auto index = mMods.size();
      mMods.push_back({ modName, join(words, 0, words.size()) });
      mFullNames.try_emplace(mMods.back().key, index);
      for (std::size_t begin = 0; begin < words.size(); ++begin)
        for (std::size_t end = begin + 1; end <= words.size(); ++end)
          mPhrases.try_emplace(join(words, begin, end), index);
    }
  }

  // Returns the installed mod name that matches the option name, or an empty string.
  // ownerName is the FOMOD's own name: a mod with that name never matches its own options.
  [[nodiscard]] std::string match(const std::string& optionName, const std::string& ownerName) const
  {
    const auto words = significantWords(optionName);
    if (words.empty())
      return {};
    const auto owner    = significantWords(ownerName);
    const auto ownerKey = join(owner, 0, owner.size());
    const auto accept   = [&](const std::string& phrase, std::size_t mod) {
      return isDistinctive(phrase) && phrase != ownerKey && mMods[mod].key != ownerKey;
    };

    // The option names the mod, or a part of its name ("Ordinator" -> "Ordinator - Perks of Skyrim").
    const auto full = join(words, 0, words.size());
    if (const auto it = mPhrases.find(full); it != mPhrases.end() && accept(full, it->second))
      return mMods[it->second].name;

    // The option name contains a full mod name ("Patch for Immersive Armors" -> "Immersive Armors").
    for (std::size_t length = words.size(); length > 0; --length)
      for (std::size_t begin = 0; begin + length <= words.size(); ++begin) {
        const auto phrase = join(words, begin, begin + length);
        if (const auto it = mFullNames.find(phrase); it != mFullNames.end() && accept(phrase, it->second))
          return mMods[it->second].name;
      }
    return {};
  }

  // Lower case words without punctuation and without words that are common in FOMOD option names.
  [[nodiscard]] static std::vector<std::string> significantWords(const std::string& text)
  {
    static const std::unordered_set<std::string> generic { "a", "add", "addon", "aio", "ae", "all", "an", "and",
      "anniversary", "by", "compat", "compatibility", "core", "default", "edition", "esl", "esm", "esp", "file",
      "files", "for", "in", "install", "le", "main", "mod", "mods", "no", "none", "of", "on", "option", "optional",
      "options", "patch", "patches", "plugin", "plugins", "s", "se", "skyrim", "special", "sse", "the", "to", "vanilla", "ver",
      "version", "vr", "with", "yes" };
    std::vector<std::string> words;
    std::string word;
    const auto flush = [&] {
      if (!word.empty() && !generic.contains(word))
        words.push_back(word);
      word.clear();
    };
    for (const unsigned char c : text) {
      if (std::isalnum(c))
        word += static_cast<char>(std::tolower(c));
      else if (c != '\'')
        flush();
    }
    flush();
    return words;
  }

private:
  struct Mod {
    std::string name;
    std::string key; // significant words, joined
  };
  std::vector<Mod> mMods;
  std::unordered_map<std::string, std::size_t> mFullNames; // whole significant name -> mod
  std::unordered_map<std::string, std::size_t> mPhrases; // every contiguous word run -> first mod with it

  static std::string join(const std::vector<std::string>& words, std::size_t begin, std::size_t end)
  {
    std::string result;
    for (auto i = begin; i < end; ++i) {
      if (i > begin)
        result += ' ';
      result += words[i];
    }
    return result;
  }

  // One short word ("Lux", "Ice") matches too much. Two words, or one word of 6+ characters, is enough.
  static bool isDistinctive(const std::string& phrase)
  {
    return phrase.find(' ') != std::string::npos || phrase.size() >= 6;
  }
};
