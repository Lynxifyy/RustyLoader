/**
 * @file ReplayRuntime.cpp
 * @brief Reads the recording note, pumps the session, and answers `/replay`.
 */

#include "pl/replay/ReplayRuntime.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>

#include "pl/Logger.hpp"
#include "pl/memory/Vtable.hpp"
#include "pl/replay/PacketCaptureHook.hpp"
#include "pl/replay/PacketCodec.hpp"
#include "pl/replay/ReplayCommand.hpp"
#include "pl/replay/ReplayCommandHook.hpp"
#include "pl/replay/ReplayConfig.hpp"
#include "pl/replay/ReplayController.hpp"
#include "pl/replay/ReplaySession.hpp"
#include "pl/replay/TickClock.hpp"

namespace pl::runtime {
/** Defined in GameLocalPlayer.cpp: true while a world has a local player to read. */
bool IsLocalPlayerAvailable();
}  // namespace pl::runtime

namespace pl::replay {
namespace {

constexpr const char *kModuleName = "libminecraftpe.so";
constexpr auto kPumpInterval = std::chrono::milliseconds(50);
constexpr const char *kExtension = ".crpl";
constexpr std::size_t kMaxListed = 20;

std::once_flag g_started;
std::mutex g_mutex;
std::string g_lastError;
std::string g_lastFile;
std::string g_directory;
std::string g_state = "idle";
std::string g_reply;
bool g_configured = false;
bool g_enabled = false;
std::uint64_t g_starts = 0;
std::uint64_t g_stops = 0;
std::uint64_t g_replySeq = 0;
std::string g_configPath;
// The file the current recording will be written to at Stop (empty when not recording). Set by the
// pump thread from the controller; read under g_mutex by DeleteReplayRecording so a delete can never
// remove the in-progress recording's target.
std::string g_activeRecordingPath;

// Owned by the pump thread once it starts; the packet hook holds a raw capture pointer that lives
// inside the controller, and the controller is never destroyed while the hook is installed.
std::unique_ptr<ReplayController> g_controller;
std::unique_ptr<ReplaySession> g_session;

/** 1 = start, 2 = stop, 3 = bookmark; written by any thread, consumed by the pump thread. */
std::atomic<int> g_pending{0};
/** The bookmark name for command 3; guarded by g_wakeMutex. */
std::string g_pendingBookmark;

// The pump blocks on this while no session is active instead of polling, so an idle launch (the
// common case: no recording requested) does not wake the thread 20 times a second for nothing.
std::mutex g_wakeMutex;
std::condition_variable g_wake;

/** Queues a start/stop for the pump and wakes it. */
void RequestPumpCommand(int command) {
  // Set the flag under the same mutex the pump waits on: otherwise the pump could read an empty
  // queue, and this notify could land before it starts waiting, losing the wakeup until the timeout.
  {
    std::lock_guard<std::mutex> lock(g_wakeMutex);
    g_pending.store(command, std::memory_order_release);
  }
  g_wake.notify_one();
}

/** Queues a bookmark (with its name) for the pump and wakes it. */
void RequestPumpBookmark(std::string name) {
  {
    std::lock_guard<std::mutex> lock(g_wakeMutex);
    g_pendingBookmark = std::move(name);
    g_pending.store(3, std::memory_order_release);
  }
  g_wake.notify_one();
}

std::uint64_t NowUnixMillis() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::system_clock::now().time_since_epoch())
          .count());
}

std::uint64_t SteadyMillis() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

void SetStatus(const char *state, std::string error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_state = state;
  if (!error.empty()) g_lastError = std::move(error);
}

void SetReply(std::string text) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_reply = std::move(text);
  ++g_replySeq;
  if (!g_reply.empty()) rustyLoaderLogger.info("Replay: {}", g_reply);
}

std::string BaseName(const std::string &path) {
  const auto slash = path.find_last_of('/');
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string HumanBytes(std::uint64_t bytes) {
  char text[32];
  if (bytes >= 1024ull * 1024ull) {
    std::snprintf(text, sizeof(text), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
  } else if (bytes >= 1024ull) {
    std::snprintf(text, sizeof(text), "%.1f kB", static_cast<double>(bytes) / 1024.0);
  } else {
    std::snprintf(text, sizeof(text), "%llu B", static_cast<unsigned long long>(bytes));
  }
  return text;
}

/** The one-line answer to `/replay status`. */
std::string DescribeStatus(const ReplayRuntimeStatus &status) {
  if (!status.configured) return "Replay: no recording note for this launch";
  if (status.state == "recording") {
    return "Replay: recording (" + std::to_string(status.accepted) + " packets, " +
           HumanBytes(status.bytes) + ")";
  }
  if (status.state == "failed") {
    return "Replay: failed - " + (status.lastError.empty() ? "no reason given" : status.lastError);
  }
  if (!status.lastFile.empty()) return "Replay: idle. Last: " + BaseName(status.lastFile);
  return "Replay: idle. /replay start begins a recording";
}

void PumpLoop() {
  while (true) {
    const bool inWorld = pl::runtime::IsLocalPlayerAvailable();

    // A command is executed here, never on the thread that asked: installing or removing the
    // packet detour takes a pattern scan, and stopping from the render thread would race the
    // capture the detour is writing into.
    const int pending = g_pending.exchange(0);
    if (pending == 1) {
      std::string why;
      if (g_session == nullptr) {
        SetReply("Replay: no recording note for this launch");
      } else if (!inWorld) {
        SetReply("Replay: join a world first");
      } else if (g_session->StartNow(why)) {
        SetReply("Replay: recording started");
      } else {
        SetReply("Replay: could not start - " + why);
      }
    } else if (pending == 2) {
      std::string why;
      if (g_session != nullptr && g_session->StopNow(why)) {
        std::string written;
        {
          std::lock_guard<std::mutex> lock(g_mutex);
          written = g_lastFile;
        }
        SetReply(written.empty() ? "Replay: recording stopped"
                                 : "Replay: saved " + BaseName(written));
      } else if (g_session != nullptr) {
        SetReply("Replay: could not stop - " + why);
      }
    } else if (pending == 3) {
      std::string name;
      {
        std::lock_guard<std::mutex> lock(g_wakeMutex);
        name.swap(g_pendingBookmark);
      }
      std::string why;
      if (name.empty()) {
        SetReply("Replay: a bookmark needs a name");
      } else if (g_controller == nullptr || !g_controller->recording()) {
        SetReply("Replay: no recording is running");
      } else if (g_controller->CaptureBookmark(name, why)) {
        SetReply("Replay: bookmark '" + name + "' set");
      } else {
        SetReply("Replay: could not bookmark - " + why);
      }
    }

    if (g_session != nullptr) {
      g_session->Pump(inWorld);
      const auto state = g_session->state();
      if (state == ReplaySession::State::Recording) {
        SetStatus("recording", {});
      } else if (state == ReplaySession::State::Failed) {
        SetStatus("failed", g_session->lastError());
      } else {
        SetStatus("idle", {});
      }
      const std::string active =
          (state == ReplaySession::State::Recording && g_controller) ? g_controller->pendingPath()
                                                                      : std::string();
      std::lock_guard<std::mutex> lock(g_mutex);
      g_activeRecordingPath = active;
    } else {
      std::lock_guard<std::mutex> lock(g_mutex);
      g_activeRecordingPath.clear();
    }

    // While a session exists, poll at the tick interval (it may need to notice a world join for
    // auto-record). With no session there is nothing to pump, so block until a command arrives
    // rather than waking every 50 ms for the whole launch.
    std::unique_lock<std::mutex> lock(g_wakeMutex);
    if (g_session != nullptr) {
      g_wake.wait_for(lock, kPumpInterval,
                      [] { return g_pending.load(std::memory_order_acquire) != 0; });
    } else {
      g_wake.wait_for(lock, std::chrono::seconds(30),
                      [] { return g_pending.load(std::memory_order_acquire) != 0; });
    }
  }
}

}  // namespace

void ConfigureReplayRuntime(std::string configPath) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_configPath = std::move(configPath);
}

void StartReplayRuntime() {
  std::call_once(g_started, [] {
    std::string path;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      path = g_configPath;
    }
    if (path.empty()) {
      const char *fromEnv = std::getenv("CARAMEL_REPLAY_CONFIG");
      if (fromEnv != nullptr) path = fromEnv;
    }

    // The command hook is installed even without a note: a player typing `/replay` must get an
    // answer, and the packet must be swallowed either way, or the server would reject an unknown
    // command and the client would print that rejection into chat.
    std::string hookError;
    if (!InstallReplayCommandHook(hookError)) {
      rustyLoaderLogger.warn("Replay: /replay is unavailable: {}", hookError);
    }

    // The pump starts even with no note: a `/replay` line still has to be answered, and the answer
    // is produced on this thread. Without a session it says there is nothing to record into.
    std::thread(PumpLoop).detach();

    if (path.empty()) {
      rustyLoaderLogger.info("Replay: no recording requested for this launch");
      return;
    }

    ReplayConfig config;
    std::string error;
    if (!ReadReplayConfig(path, config, error)) {
      // A missing file is the normal case; a malformed one is the launcher's bug and is named.
      if (error != "missing") {
        rustyLoaderLogger.warn("Replay: the config at {} is unusable: {}", path, error);
        std::lock_guard<std::mutex> lock(g_mutex);
        g_lastError = error;
      }
      return;
    }

    {
      std::lock_guard<std::mutex> lock(g_mutex);
      g_configured = true;
      g_enabled = config.enabled;
      g_directory = config.directory;
    }

    const PacketCodec codec({&pl::memory::resolveVtable}, kModuleName);
    if (!codec.ready()) {
      rustyLoaderLogger.warn(
          "Replay: the packet stream vtables did not resolve; recording is unavailable");
      std::lock_guard<std::mutex> lock(g_mutex);
      g_lastError = "the packet stream vtables did not resolve";
      return;
    }

    Recorder::Config recorderConfig;
    recorderConfig.worldName = config.worldName;
    recorderConfig.levelId = config.levelId;
    recorderConfig.directory = config.directory;

    g_controller = std::make_unique<ReplayController>(
        recorderConfig, [](std::string_view) { return true; }, codec,
        ReplayController::Hooks{&InstallPacketCaptureHook, &RemovePacketCaptureHook});

    ReplaySession::Hooks hooks;
    hooks.start = [](std::string &why) {
      if (!g_controller->Start(NowUnixMillis(), why)) return false;
      // The capture only exists after Start, so the tick source is attached here.
      auto clock = std::make_shared<TickClock>(SteadyMillis());
      g_controller->SetTickSource([clock] { return clock->TickAt(SteadyMillis()); });
      {
        std::lock_guard<std::mutex> lock(g_mutex);
        ++g_starts;
      }
      return true;
    };
    hooks.stop = [](std::string &why) {
      std::string outPath;
      if (!g_controller->Stop(outPath, why)) return false;
      {
        std::lock_guard<std::mutex> lock(g_mutex);
        ++g_stops;
        g_lastFile = outPath;
      }
      const auto stats = g_controller->recorderStats();
      rustyLoaderLogger.info("Replay: wrote {} ({} records, {} dropped, {} bytes)", outPath,
                             stats.accepted, stats.dropped, stats.bytes);
      return true;
    };

    // `config.enabled` is the launcher's auto-record switch, not a gate on the whole subsystem:
    // with it off, a recording still starts when the player asks for one.
    g_session = std::make_unique<ReplaySession>(std::move(hooks), config.enabled);
    rustyLoaderLogger.info("Replay: armed into {}{}", config.directory,
                           config.enabled ? " (records on join)" : "");
  });
}

ReplayRuntimeStatus ReadReplayRuntimeStatus() {
  ReplayRuntimeStatus status;
  std::lock_guard<std::mutex> lock(g_mutex);
  status.configured = g_configured;
  status.enabled = g_enabled;
  status.state = g_state;
  status.lastError = g_lastError;
  status.lastFile = g_lastFile;
  status.directory = g_directory;
  status.starts = g_starts;
  status.stops = g_stops;
  status.reply = g_reply;
  status.replySeq = g_replySeq;
  if (g_controller != nullptr) {
    const auto stats = g_controller->recorderStats();
    status.accepted = stats.accepted;
    status.dropped = stats.dropped;
    status.bytes = stats.bytes;
  }
  return status;
}

std::string RunReplayCommand(std::string_view line) {
  const ReplayCommand command = ParseReplayCommand(line);
  switch (command.verb) {
    case ReplayVerb::None:
      return {};
    case ReplayVerb::Help:
      return std::string(ReplayUsageLine());
    case ReplayVerb::Start:
      RequestPumpCommand(1);
      return {};
    case ReplayVerb::Stop:
      RequestPumpCommand(2);
      return {};
    case ReplayVerb::Status:
      return DescribeStatus(ReadReplayRuntimeStatus());
    case ReplayVerb::List: {
      const auto rows = ListReplayRecordings();
      if (rows.empty()) return "Replay: no recordings yet";
      std::string text = "Replay: " + std::to_string(rows.size()) + " recording(s):";
      for (const auto &row : rows) text += " " + row;
      return text;
    }
    case ReplayVerb::Bookmark:
      if (command.argument.empty()) return "Usage: /replay bookmark <name>";
      RequestPumpBookmark(command.argument);
      return {};
  }
  return {};
}

bool DeleteReplayRecording(std::string_view name) {
  if (name.empty()) return false;
  // Only a bare file name in the recordings directory: reject separators and ".." so a crafted row
  // cannot reach outside it.
  if (name.find('/') != std::string_view::npos || name.find('\\') != std::string_view::npos ||
      name.find("..") != std::string_view::npos) {
    return false;
  }
  std::string directory;
  std::string active;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    directory = g_directory;
    active = g_activeRecordingPath;
  }
  if (directory.empty()) return false;
  std::error_code error;
  const std::filesystem::path path = std::filesystem::path(directory) / std::string(name);
  if (path.extension() != kExtension) return false;

  // Resolve the directory and the candidate through weakly_canonical: a symlink inside the
  // recordings directory must not redirect the delete to a file elsewhere. The resolved path has to
  // stay a direct child of the resolved directory.
  const std::filesystem::path base = std::filesystem::weakly_canonical(directory, error);
  if (error) return false;
  const std::filesystem::path resolved = std::filesystem::weakly_canonical(path, error);
  if (error) return false;
  if (resolved.parent_path() != base) {
    rustyLoaderLogger.warn(
        "Replay: refusing to delete {} (resolves outside the recordings directory)", name);
    return false;
  }
  if (resolved.extension() != kExtension) return false;

  // Never remove the file the current recording will be written to at Stop.
  if (!active.empty()) {
    std::error_code activeError;
    const std::filesystem::path activeResolved =
        std::filesystem::weakly_canonical(active, activeError);
    if (!activeError && activeResolved == resolved) {
      rustyLoaderLogger.warn("Replay: refusing to delete the active recording {}", name);
      return false;
    }
  }

  if (!std::filesystem::is_regular_file(resolved, error) || error) return false;
  std::filesystem::remove(path, error);
  if (error) {
    rustyLoaderLogger.warn("Replay: could not delete {}: {}", name, error.message());
    return false;
  }
  // The recorder writes a .crpl2 sibling alongside the .crpl, so deleting one must not leave the
  // other behind. The sibling is in the same verified directory; never remove the active one.
  std::filesystem::path sibling = resolved;
  sibling.replace_extension(".crpl2");
  bool siblingIsActive = false;
  if (!active.empty()) {
    std::error_code activeError;
    const std::filesystem::path activeResolved =
        std::filesystem::weakly_canonical(active, activeError);
    if (!activeError) {
      std::filesystem::path activeCrpl2 = activeResolved;
      activeCrpl2.replace_extension(".crpl2");
      siblingIsActive = (activeCrpl2 == sibling);
    }
  }
  if (!siblingIsActive) {
    std::error_code siblingError;
    if (std::filesystem::is_regular_file(sibling, siblingError) && !siblingError) {
      std::filesystem::remove(sibling, siblingError);
    }
  }

  rustyLoaderLogger.info("Replay: deleted {}", name);
  return true;
}

std::vector<std::string> ListReplayRecordings() {
  std::string directory;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    directory = g_directory;
  }
  std::vector<std::pair<std::filesystem::file_time_type, std::string>> found;
  if (directory.empty()) return {};
  std::error_code error;
  for (const auto &entry : std::filesystem::directory_iterator(directory, error)) {
    if (error) break;
    const auto &path = entry.path();
    if (path.extension() != kExtension) continue;
    std::error_code timeError;
    const auto stamp = std::filesystem::last_write_time(path, timeError);
    found.emplace_back(timeError ? std::filesystem::file_time_type{} : stamp,
                       path.filename().string());
  }
  std::sort(found.begin(), found.end(),
            [](const auto &a, const auto &b) { return a.first > b.first; });
  std::vector<std::string> rows;
  rows.reserve(std::min(found.size(), kMaxListed));
  for (std::size_t i = 0; i < found.size() && i < kMaxListed; ++i) {
    rows.push_back(found[i].second);
  }
  return rows;
}

}  // namespace pl::replay
