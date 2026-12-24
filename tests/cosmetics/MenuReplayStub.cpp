/**
 * @file MenuReplayStub.cpp
 * @brief The replay runtime's menu-facing three functions, for the menu layout test.
 *
 * <p>{@code MenuRender.cpp}'s Replay tab reads the runtime status, lists recordings and posts a
 * command. The runtime itself lives in {@code ReplayRuntime.cpp}, which pulls in Logger (and with it
 * android/log.h and fmt) and the session/controller stack — far more than a layout test needs.
 *
 * <p>This is the "no launch is a recording" case the runtime already handles: no note configured,
 * no recordings, an empty answer. The layout test drives the tab against it, so the panel is
 * exercised without the runtime's thread and file work. The runtime's own behaviour is covered by
 * ReplayRuntimeTest, ReplayCommandTest, ReplayControllerTest and ReplayRoundTripTest, which link the
 * real translation units.
 */

#include <string>
#include <string_view>
#include <vector>

#include "pl/replay/ReplayRuntime.hpp"

namespace pl::replay {

ReplayRuntimeStatus ReadReplayRuntimeStatus() {
  ReplayRuntimeStatus status;
  status.state = "idle";
  return status;
}

std::string RunReplayCommand(std::string_view) { return {}; }

std::vector<std::string> ListReplayRecordings() { return {}; }

bool DeleteReplayRecording(std::string_view) { return false; }

}  // namespace pl::replay
