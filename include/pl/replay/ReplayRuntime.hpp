#pragma once

/**
 * @file ReplayRuntime.hpp
 * @brief The game-process side of recording: read the launcher's note, then watch for world joins.
 *
 * <p>The recorder cannot be driven from the launcher, so this runs inside the game process: it reads
 * the config once and then pumps a ReplaySession from a background thread at the game's tick rate.
 * The thread exists so the file write at the end of a recording never happens on the render or
 * network thread.
 *
 * <p>The config path comes from `CARAMEL_REPLAY_CONFIG`. With no path the runtime is inert and says
 * so once — most launches are not recordings.
 */

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace pl::replay {

/**
 * Tells the runtime where the launcher's note is. Called from the launcher before the game
 * libraries load, in the same process; `StartReplayRuntime` falls back to `CARAMEL_REPLAY_CONFIG`
 * when this was never called.
 */
void ConfigureReplayRuntime(std::string configPath);

/** Starts the runtime. Idempotent; safe to call from the hook install path. */
void StartReplayRuntime();

struct ReplayRuntimeStatus {
  bool configured{false};
  bool enabled{false};
  std::string state;      // "idle", "recording", "failed"
  std::string lastError;
  std::string lastFile;   // the most recently finished recording
  std::string directory;  // where recordings are written; empty when unknown
  std::uint64_t accepted{0};
  std::uint64_t dropped{0};
  std::uint64_t bytes{0};
  std::uint64_t starts{0};
  std::uint64_t stops{0};
  /** The answer to the last command the pump thread executed; see {@link replySeq}. */
  std::string reply;
  /** Increments with every reply, so a reader can tell a new answer from the same one again. */
  std::uint64_t replySeq{0};
};

/** A snapshot for diagnostics. Never blocks on the pump. */
ReplayRuntimeStatus ReadReplayRuntimeStatus();

/**
 * Runs one `/replay` line and returns the answer to show the player.
 *
 * <p>`start` and `stop` only queue the work and return an empty string; the outcome arrives as the
 * status's `reply` once the pump thread has done it, because the detour cannot be installed from
 * the thread that draws. `status`, `list` and the usage text are answered immediately. Any other
 * line returns an empty string and must not be swallowed.
 */
std::string RunReplayCommand(std::string_view line);

/** Finished recordings in the runtime's directory, newest first, as bare file names. */
std::vector<std::string> ListReplayRecordings();

/**
 * Deletes one finished recording by bare file name from the runtime's directory.
 *
 * <p>Only a plain `.crpl` file name inside the recordings directory is accepted: a name containing a
 * path separator or `..` is refused, so a row can never delete a file outside it. Returns true when
 * the file was removed.
 */
bool DeleteReplayRecording(std::string_view name);

}  // namespace pl::replay
