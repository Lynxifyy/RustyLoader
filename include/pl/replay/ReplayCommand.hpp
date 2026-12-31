#pragma once

/**
 * @file ReplayCommand.hpp
 * @brief The `/replay` chat command: what the player typed, and what to answer.
 *
 * <p>The recorder lives in the game process, so the player needs a way to drive it from inside the
 * game rather than from a launcher screen. A chat command is the only channel the game already
 * offers that a player can reach mid-match: the command never reaches the server (the packet is
 * swallowed), so no server has to know it, and it works on a Realms world, a private world or a
 * server the player does not control.
 *
 * <p>Parsing is pure and host-testable because a mis-parse here swallows a packet the server should
 * have received. Only a line that starts with `/replay` (any case) is ours; everything else is
 * {@link ReplayVerb::None} and must be passed through untouched.
 */

#include <string>
#include <string_view>

namespace pl::replay {

enum class ReplayVerb {
  None,    ///< Not a `/replay` line: forward it.
  Start,   ///< `/replay start`
  Stop,    ///< `/replay stop`
  Status,  ///< `/replay status`
  List,    ///< `/replay list`
  Bookmark, ///< `/replay bookmark <name>`
  Help,    ///< `/replay`, `/replay help`, or an unknown verb (answer with usage).
};

struct ReplayCommand {
  ReplayVerb verb{ReplayVerb::None};
  /** The text after `/replay`, trimmed and lowercased. Empty for a bare `/replay`. */
  std::string argument;
};

/** Parses a chat line. A leading/trailing space is ignored; the verb is case-insensitive. */
ReplayCommand ParseReplayCommand(std::string_view line);

/** True when the line is a `/replay` line and must not be sent to the server. */
bool IsReplayCommand(std::string_view line);

/** The usage text, one line, for a bare or unknown verb. */
std::string_view ReplayUsageLine();

}  // namespace pl::replay
