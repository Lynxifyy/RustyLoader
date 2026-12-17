/**
 * @file ReplayConfig.cpp
 * @brief Parsing for the launcher's recording note.
 */

#include "pl/replay/ReplayConfig.hpp"

#include <fstream>
#include <iterator>

#include <nlohmann/json.hpp>

namespace pl::replay {

bool ParseReplayConfig(std::string_view json, ReplayConfig &config, std::string &error) {
  config = ReplayConfig{};

  nlohmann::json document = nlohmann::json::parse(json, nullptr, false);
  if (document.is_discarded() || !document.is_object()) {
    error = "the replay config is not a JSON object";
    return false;
  }

  if (const auto it = document.find("enabled"); it != document.end()) {
    if (!it->is_boolean()) {
      error = "replay config: 'enabled' must be true or false";
      return false;
    }
    config.enabled = it->get<bool>();
  }

  for (const auto *key : {"directory", "worldName", "levelId"}) {
    if (const auto it = document.find(key); it != document.end() && !it->is_null()) {
      if (!it->is_string()) {
        error = std::string("replay config: '") + key + "' must be a string";
        return false;
      }
      const std::string value = it->get<std::string>();
      if (std::string_view(key) == "directory") config.directory = value;
      if (std::string_view(key) == "worldName") config.worldName = value;
      if (std::string_view(key) == "levelId") config.levelId = value;
    }
  }

  if (config.enabled && config.directory.empty()) {
    error = "replay config: recording is enabled but no directory was given";
    return false;
  }

  return true;
}

bool ReadReplayConfig(const std::string &path, ReplayConfig &config, std::string &error) {
  config = ReplayConfig{};
  if (path.empty()) {
    error = "missing";
    return false;
  }

  std::ifstream in(path, std::ios::binary);
  if (!in) {
    error = "missing";
    return false;
  }

  const std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return ParseReplayConfig(content, config, error);
}

}  // namespace pl::replay
