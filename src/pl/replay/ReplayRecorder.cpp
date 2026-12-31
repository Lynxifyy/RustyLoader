/**
 * @file ReplayRecorder.cpp
 * @brief The recording state machine described in ReplayRecorder.hpp.
 */

#include "pl/replay/ReplayRecorder.hpp"

#include <cctype>
#include <optional>

#include "pl/replay/Crpl2Archive.hpp"
#include "pl/replay/ReplayPacketTable.hpp"

namespace pl::replay {
namespace {

/** Keeps a world name usable as a file name without dropping it entirely. */
std::string Sanitize(std::string_view name) {
  std::string out;
  out.reserve(name.size());
  for (const char ch : name) {
    const auto c = static_cast<unsigned char>(ch);
    out.push_back(std::isalnum(c) || ch == '-' || ch == '_' ? ch : '-');
  }
  while (!out.empty() && out.back() == '-') out.pop_back();
  return out.empty() ? std::string("world") : out;
}

}  // namespace

Recorder::Recorder(Config config, Validator validator)
    : config_(std::move(config)), validator_(std::move(validator)) {}

bool Recorder::Start(std::uint64_t startUnixMillis, std::string &error) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (state_ == State::Recording || state_ == State::Paused) {
    error = "a recording is already running";
    return false;
  }
  if (config_.directory.empty()) {
    error = "no directory to record into";
    return false;
  }

  Header header;
  header.worldName = config_.worldName;
  header.levelId = config_.levelId;
  header.startUnixMillis = startUnixMillis;
  writer_ = std::make_unique<Writer>(std::move(header));

  tick_ = 0;
  stats_ = Stats{};
  pendingPath_ = config_.directory + "/" + Sanitize(config_.worldName) + "-" +
                 std::to_string(startUnixMillis) + ".crpl";

  // The .crpl2 sibling is written as packets arrive, so a crash keeps everything up to the cut.
  // A writer that cannot open (a missing directory) leaves .crpl recording intact.
  pendingCrpl2Path_ = config_.directory + "/" + Sanitize(config_.worldName) + "-" +
                      std::to_string(startUnixMillis) + ".crpl2";
  crpl2_ = std::make_unique<Crpl2Writer>(
      pendingCrpl2Path_, Crpl2Header{startUnixMillis, std::string(PacketTableVersion()), 0});
  if (!crpl2_->ok()) {
    crpl2Error_ = "could not open the .crpl2 file";
    crpl2_.reset();
  } else {
    crpl2Error_.clear();
  }

  state_ = State::Recording;
  error.clear();
  return true;
}

bool Recorder::AdvanceTo(std::uint64_t tick, std::string &error) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (state_ != State::Recording && state_ != State::Paused) {
    error = "no recording is running";
    return false;
  }
  if (tick < tick_) {
    error = "the tick went backwards";
    return false;
  }
  tick_ = tick;
  stats_.ticks = tick + 1;
  error.clear();
  return true;
}

bool Recorder::Capture(RecordKind kind, std::string_view payload, std::string &error) {
  std::lock_guard<std::mutex> lock(mutex_);
  return CaptureLocked(kind, payload, error);
}

bool Recorder::CapturePacket(std::uint32_t id, std::string_view name, std::string_view payload,
                             std::string &error) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (state_ == State::Paused) {
    error.clear();
    return true;
  }
  if (!CaptureLocked(RecordKind::Packet, payload, error)) return false;
  if (crpl2_ != nullptr) {
    const std::optional<Crpl2SegmentType> type = ClassifyPacketForReplay(name);
    if (type.has_value()) {
      std::string writeError;
      if (!crpl2_->Append(*type, EncodePacketRecord(tick_, id, name, payload), writeError)) {
        crpl2Error_ = writeError;
      }
    }
  }
  return true;
}

bool Recorder::CaptureBlockChange(const BlockChangeRecord &record, std::string &error) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (state_ == State::Paused) {
    error.clear();
    return true;
  }
  if (state_ != State::Recording) {
    error = "no recording is running";
    return false;
  }
  if (stats_.accepted + stats_.dropped + stats_.blockChanges + stats_.environments >=
      config_.maxRecords) {
    stats_.truncated = true;
    error = "the record limit was reached; the recording is truncated";
    return false;
  }
  if (crpl2_ == nullptr) {
    error = "the .crpl2 writer is not open";
    return false;
  }
  const std::string encoded = EncodeBlockChangeRecord(record);
  std::string writeError;
  if (!crpl2_->Append(Crpl2SegmentType::BlockChange, encoded, writeError)) {
    crpl2Error_ = writeError;
    error = writeError;
    return false;
  }
  ++stats_.blockChanges;
  stats_.bytes += encoded.size();
  error.clear();
  return true;
}

bool Recorder::CaptureEnvironment(const EnvironmentRecord &record, std::string &error) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (state_ == State::Paused) {
    error.clear();
    return true;
  }
  if (state_ != State::Recording) {
    error = "no recording is running";
    return false;
  }
  if (stats_.accepted + stats_.dropped + stats_.blockChanges + stats_.environments >=
      config_.maxRecords) {
    stats_.truncated = true;
    error = "the record limit was reached; the recording is truncated";
    return false;
  }
  if (crpl2_ == nullptr) {
    error = "the .crpl2 writer is not open";
    return false;
  }
  const std::string encoded = EncodeEnvironmentRecord(record);
  std::string writeError;
  if (!crpl2_->Append(Crpl2SegmentType::Environment, encoded, writeError)) {
    crpl2Error_ = writeError;
    error = writeError;
    return false;
  }
  ++stats_.environments;
  stats_.bytes += encoded.size();
  error.clear();
  return true;
}

bool Recorder::CaptureLocked(RecordKind kind, std::string_view payload, std::string &error) {
  if (state_ == State::Paused) {
    // A pause is deliberate, so its packets are ignored rather than counted as failures.
    error.clear();
    return true;
  }
  if (state_ != State::Recording || writer_ == nullptr) {
    error = "no recording is running";
    return false;
  }
  if (stats_.accepted + stats_.dropped >= config_.maxRecords) {
    stats_.truncated = true;
    error = "the record limit was reached; the recording is truncated";
    return false;
  }
  if (validator_ && !validator_(payload)) {
    ++stats_.dropped;
    error = "the packet did not survive its round trip and was not written";
    return false;
  }
  if (!writer_->append(tick_, kind, payload, error)) return false;

  ++stats_.accepted;
  stats_.bytes += payload.size();
  error.clear();
  return true;
}

bool Recorder::CaptureBookmark(std::string_view name, std::string &error) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (name.empty()) {
    error = "a bookmark needs a name";
    return false;
  }
  if (state_ == State::Paused) {
    error.clear();
    return true;
  }
  if (state_ != State::Recording) {
    error = "no recording is running";
    return false;
  }
  if (stats_.accepted + stats_.dropped + stats_.blockChanges + stats_.environments +
          stats_.bookmarks >=
      config_.maxRecords) {
    stats_.truncated = true;
    error = "the record limit was reached; the recording is truncated";
    return false;
  }
  if (crpl2_ == nullptr) {
    error = "the .crpl2 writer is not open";
    return false;
  }
  BookmarkRecord record;
  record.tick = tick_;
  record.name = std::string(name);
  const std::string encoded = EncodeBookmarkRecord(record);
  std::string writeError;
  if (!crpl2_->Append(Crpl2SegmentType::Bookmark, encoded, writeError)) {
    crpl2Error_ = writeError;
    error = writeError;
    return false;
  }
  ++stats_.bookmarks;
  stats_.bytes += encoded.size();
  error.clear();
  return true;
}

bool Recorder::Pause() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (state_ != State::Recording) return false;
  state_ = State::Paused;
  return true;
}

bool Recorder::Resume() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (state_ != State::Paused) return false;
  state_ = State::Recording;
  return true;
}

bool Recorder::Stop(std::string &outPath, std::string &error) {
  std::lock_guard<std::mutex> lock(mutex_);
  if ((state_ != State::Recording && state_ != State::Paused) || writer_ == nullptr) {
    error = "no recording is running";
    return false;
  }

  // Finish the streaming .crpl2 file first, so it is complete even if writing the .crpl fails.
  if (crpl2_ != nullptr) {
    std::string crpl2FinishError;
    if (!crpl2_->Finish(crpl2FinishError)) crpl2Error_ = crpl2FinishError;
    crpl2_.reset();
  }

  // The container's tick count is the last record's tick, so a session that ended without a packet
  // would claim a shorter timeline than it had. A closing boundary at the current tick states the
  // real end, and it is harmless for a player (a boundary carries no payload).
  if (!writer_->append(tick_, RecordKind::TickBoundary, {}, error)) {
    state_ = State::Idle;
    writer_.reset();
    return false;
  }

  std::string bytes;
  if (!writer_->finish(bytes, error)) {
    state_ = State::Idle;
    writer_.reset();
    return false;
  }
  if (!WriteFile(pendingPath_, bytes, error)) {
    state_ = State::Idle;
    writer_.reset();
    return false;
  }

  outPath = pendingPath_;
  state_ = State::Finished;
  writer_.reset();
  error.clear();
  return true;
}

Recorder::Stats Recorder::stats() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return stats_;
}

std::string Recorder::pendingPath() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return pendingPath_;
}

std::string Recorder::pendingCrpl2Path() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return pendingCrpl2Path_;
}

bool Recorder::crpl2Available() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return crpl2_ != nullptr;
}

std::string Recorder::crpl2Error() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return crpl2Error_;
}

}  // namespace pl::replay
