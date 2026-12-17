#pragma once

/**
 * @file ReplayConfig.hpp
 * @brief The launcher's "record this" note, read in the game process.
 *
 * <p>The recorder has to live in the game process, because that is where the packets are. The
 * launcher cannot call into it, so it writes a small file and the game process reads it once at
 * hook-install time. A missing file means "do not record", not an error: most launches are not
 * recordings.
 */

#include <string>
#include <string_view>

namespace pl::replay {

struct ReplayConfig {
  bool enabled{false};
  /** Where finished recordings are written. Required when enabled. */
  std::string directory;
  /** Optional labels; the launcher knows these, the game may not yet. */
  std::string worldName;
  std::string levelId;
};

/** Parses the config document. False with @p error when it is malformed or unusable. */
bool ParseReplayConfig(std::string_view json, ReplayConfig &config, std::string &error);

/**
 * Reads the config at @p path. A missing file yields `false` with @p error "missing" and leaves
 * @p config disabled; callers treat that as the normal case rather than a failure.
 */
bool ReadReplayConfig(const std::string &path, ReplayConfig &config, std::string &error);

}  // namespace pl::replay
