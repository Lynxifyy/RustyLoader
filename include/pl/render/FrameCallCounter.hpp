#pragma once

/**
 * @file FrameCallCounter.hpp
 * @brief Counts render-entry calls within a frame.
 *
 * <p>The player-render entry runs once per rendered player model, so the number of calls between
 * two frame boundaries is the number of models drawn that frame. With the present hook live the
 * boundary is exact; without it, the caller supplies the inferred boundary from
 * {@link pl::render::FrameTickClock}.
 *
 * <p>The count used to be reset to 1 on every call while the present hook was live, which pinned it
 * at 1 and made the documented `callsThisFrame &gt; 1` evidence of non-local-player coverage
 * unreachable. The rule is: a call that begins a frame starts the count at 1; every later call in
 * the same frame increments it.
 *
 * <p>Pure and allocation-free, so the rule is host-tested. It is render-thread-only, so its fields
 * are plain.
 */

#include <cstdint>

namespace pl::render {

/** @brief Tracks how many render-entry calls have happened since the current frame began. */
class FrameCallCounter {
public:
  /**
   * @brief Records one render-entry call.
   *
   * @param frameStarted true when this call is the first of a new frame.
   * @return the number of calls observed in the current frame after this call.
   */
  std::uint32_t onCall(bool frameStarted) noexcept {
    if (frameStarted) {
      callsThisFrame_ = 1;
      ++totalFrames_;
    } else if (callsThisFrame_ < UINT32_MAX) {
      ++callsThisFrame_;
    }
    return callsThisFrame_;
  }

  /** @brief Calls observed in the current frame; 0 before the first call. */
  [[nodiscard]] std::uint32_t callsThisFrame() const noexcept { return callsThisFrame_; }

  /** @brief Frames seen so far, i.e. calls that carried {@code frameStarted}. */
  [[nodiscard]] std::uint64_t totalFrames() const noexcept { return totalFrames_; }

  /** @brief Returns to the fresh state, e.g. when a session starts. */
  void reset() noexcept {
    callsThisFrame_ = 0;
    totalFrames_ = 0;
  }

private:
  std::uint32_t callsThisFrame_ = 0;
  std::uint64_t totalFrames_ = 0;
};

} // namespace pl::render
