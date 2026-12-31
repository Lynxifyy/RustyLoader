#pragma once

/**
 * @file ReplayController.hpp
 * @brief One recording, from the first packet to the finished file.
 *
 * <p>This is what a caller holds: it owns the recorder, the capture and the hook, and it decides
 * the order they start and stop in. Starting installs the detour last, so a hook never runs against
 * a recorder that has not begun; stopping removes the detour first, so no packet can be captured
 * into a recorder that is finishing.
 *
 * <p>The hook install/remove pair is injected because the real one needs the game module, which does
 * not exist on a host. Everything else — the ordering, the failure paths, the stats — is real code
 * and is tested.
 */

#include <functional>
#include <memory>
#include <string>

#include "pl/replay/PacketCapture.hpp"
#include "pl/replay/PacketCodec.hpp"
#include "pl/replay/ReplayRecorder.hpp"

namespace pl::replay {

class ReplayController {
 public:
  struct Hooks {
    /** Installs the packet detour for @p capture. */
    std::function<bool(PacketCapture *, std::string &)> install;
    /** Removes the detour. */
    std::function<void()> remove;
  };

  ReplayController(Recorder::Config config, Recorder::Validator validator,
                   const PacketCodec &codec, Hooks hooks);

  /**
   * Begins a recording and installs the hook. On a refused install the recorder is not left
   * running: a started recorder with no hook would write an empty file and report success.
   */
  bool Start(std::uint64_t startUnixMillis, std::string &error);

  /** Removes the hook and finishes the recording. @p outPath receives the written file. */
  bool Stop(std::string &outPath, std::string &error);

  bool Pause();
  bool Resume();

  /** Records a named bookmark at the current tick; refused when nothing is recording. */
  bool CaptureBookmark(std::string_view name, std::string &error);

  /** Sets the tick the next record lands on. */
  void SetTickSource(PacketCapture::TickSource source);

  bool recording() const { return recording_; }
  Recorder::State state() const { return recorder_.state(); }
  Recorder::Stats recorderStats() const { return recorder_.stats(); }
  /** The capture's counters; valid after Stop, when they describe the file just written. */
  const PacketCapture::Stats &captureStats() const {
    return capture_ != nullptr ? capture_->stats() : noCapture_;
  }
  std::string pendingPath() const { return recorder_.pendingPath(); }

 private:
  Recorder recorder_;
  const PacketCodec &codec_;
  Hooks hooks_;
  std::unique_ptr<PacketCapture> capture_;
  PacketCapture::Stats noCapture_{};
  bool recording_{false};
};

}  // namespace pl::replay
