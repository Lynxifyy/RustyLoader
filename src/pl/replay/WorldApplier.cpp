#include "pl/replay/WorldApplier.hpp"

namespace pl::replay {

ApplyStats ApplyWorld(const WorldPlan &plan, WorldSink &sink) {
  ApplyStats stats;

  bool hasLast = false;
  BlockChangeRecord last{};

  for (const BlockChangeRecord &change : plan.blockChanges) {
    if (hasLast && change.x == last.x && change.y == last.y && change.z == last.z &&
        change.layer == last.layer && change.blockHash == last.blockHash) {
      ++stats.blocksSkipped;
      continue;
    }
    if (!sink.SetBlock(change.x, change.y, change.z, change.layer, change.blockHash, change.flags)) {
      continue;
    }
    ++stats.blocksApplied;
    last = change;
    hasLast = true;
  }

  if (plan.hasEnvironment) {
    const EnvironmentRecord &environment = plan.environment;
    stats.environmentApplied = sink.SetEnvironment(
        environment.worldTime, environment.rainLevel, environment.rainTarget,
        environment.lightningLevel, environment.lightningTarget);
  }
  return stats;
}

ApplyStats ApplyWorldAt(const Crpl2Playback &playback, std::uint64_t tick, WorldSink &sink) {
  return ApplyWorld(playback.PlanWorld(tick), sink);
}

}  // namespace pl::replay
