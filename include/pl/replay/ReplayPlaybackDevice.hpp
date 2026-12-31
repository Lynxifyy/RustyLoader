#pragma once

/**
 * @file ReplayPlaybackDevice.hpp
 * @brief The device assembly of a replay player: the real seam, the live handler, the world sink.
 *
 * <p>Fail-closed: without a resolved packet seam it returns nullptr and the caller shows the reason.
 * The world sink is optional; without a world offsets pack and a level, it refuses and only the
 * packets replay, which is still a faithful rebuild because the packets carry the world state.
 */

#include <memory>
#include <string>

#include "pl/replay/ReplayPlaybackController.hpp"
#include "pl/replay/SeamWorldSink.hpp"
#include "pl/replay/WorldOffsets.hpp"

namespace pl::replay {

std::shared_ptr<ReplayPlaybackController> MakeDeviceReplayPlayback(
    const Crpl2Playback &playback, const WorldOffsets &offsets, void *level, SetWeatherFn setWeather,
    std::string &reason);

}  // namespace pl::replay
