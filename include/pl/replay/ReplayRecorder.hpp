#pragma once

/**
 * @file ReplayRecorder.hpp
 * @brief The recording state machine: ticks in, a verified replay container out.
 *
 * <p>The game seam (the packet hook) is not part of this class. It feeds bytes in and this decides
 * what is kept: a packet that fails the caller's round-trip check is counted and dropped, never
 * written, because the player will feed the file back to the game's deserializer. Keeping that rule
 * here rather than in the hook means it is tested on the host, where a bad packet can be produced on
 * purpose.
 *
 * <p>Ticks are the timeline: `AdvanceTo` is called from the game's tick, and a capture lands on the
 * current tick. The container refuses a tick that goes backwards, so the recorder never lets the
 * clock regress — a pause keeps the tick where it is and resumes counting from there.
 */

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

#include "pl/replay/Crpl2Archive.hpp"
#include "pl/replay/Crpl2WorldRecords.hpp"
#include "pl/replay/ReplayArchive.hpp"

namespace pl::replay {

class Recorder {
 public:
  enum class State { Idle, Recording, Paused, Finished };

  struct Config {
    std::string worldName;
    std::string levelId;
    /** Directory the finished recording is written into. */
    std::string directory;
    /** A ceiling on records, so a stuck capture cannot fill the device. */
    std::uint64_t maxRecords{2'000'000};
  };

  struct Stats {
    std::uint64_t accepted{0};
    std::uint64_t dropped{0};
    std::uint64_t ticks{0};
    std::uint64_t bytes{0};
    std::uint64_t blockChanges{0};
    std::uint64_t environments{0};
    std::uint64_t bookmarks{0};
    bool truncated{false};
  };

  /**
   * Returns false when @p payload would not survive a round trip through the game's deserializer.
   * An empty validator accepts everything, which is only for tests.
   */
  using Validator = std::function<bool(std::string_view payload)>;

  Recorder(Config config, Validator validator);

  /** Begins a recording. Fails when one is already running or the directory is empty. */
  bool Start(std::uint64_t startUnixMillis, std::string &error);

  /** Moves the timeline forward. A tick below the current one is refused, not clamped. */
  bool AdvanceTo(std::uint64_t tick, std::string &error);

  /** Records one entry at the current tick. */
  bool Capture(RecordKind kind, std::string_view payload, std::string &error);

  /**
   * Records one packet, also writing its classified segment to the parallel .crpl2 file.
   *
   * <p>The .crpl2 file is additive: a packet it cannot write does not fail the .crpl recording; the
   * failure is reported through crpl2Error() instead.
   */
  bool CapturePacket(std::uint32_t id, std::string_view name, std::string_view payload,
                     std::string &error);

  /** Records one block change (a delta over the snapshot) at the current tick. .crpl2 only. */
  bool CaptureBlockChange(const BlockChangeRecord &record, std::string &error);

  /** Records one world time/weather sample at the current tick. .crpl2 only. */
  bool CaptureEnvironment(const EnvironmentRecord &record, std::string &error);

  /** Records a named bookmark at the current tick. .crpl2 only. */
  bool CaptureBookmark(std::string_view name, std::string &error);

  bool Pause();
  bool Resume();

  /** Finishes the recording and writes it. @p outPath receives the file that was written. */
  bool Stop(std::string &outPath, std::string &error);

  State state() const { return state_; }
  std::uint64_t tick() const { return tick_; }
  /** A snapshot: the recorder is written from the packet hook and read from the session pump. */
  Stats stats() const;
  /** The path the next Stop will write to; stable for the life of one recording. */
  std::string pendingPath() const;

  /** The .crpl2 sibling path, empty before the first Start. */
  std::string pendingCrpl2Path() const;
  /** True while the .crpl2 writer is open. */
  bool crpl2Available() const;
  /** The last .crpl2 failure, empty when the last write succeeded. */
  std::string crpl2Error() const;

 private:
  mutable std::mutex mutex_;
  Config config_;
  Validator validator_;
  std::unique_ptr<Writer> writer_;
  State state_{State::Idle};
  std::uint64_t tick_{0};
  Stats stats_{};
  std::string pendingPath_;

  /** Assumes mutex_ is held; the shared body of Capture and CapturePacket. */
  bool CaptureLocked(RecordKind kind, std::string_view payload, std::string &error);

  std::unique_ptr<Crpl2Writer> crpl2_;
  std::string pendingCrpl2Path_;
  std::string crpl2Error_;
};

}  // namespace pl::replay
