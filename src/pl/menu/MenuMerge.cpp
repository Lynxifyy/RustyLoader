/**
 * @file MenuMerge.cpp
 * @brief See MenuMerge.hpp.
 */

#include "pl/menu/MenuMerge.hpp"

#include <utility>

namespace pl::menu {

void MergeCatalogue(MenuState &state, const std::vector<MenuModuleRow> &fresh,
                    const std::string &emptyReason, float dt) {
  std::vector<MenuState::PendingEdit> pending = std::move(state.pendingEdits);
  state.pendingEdits.clear();
  state.modules = fresh;
  state.emptyReason = emptyReason;
  for (MenuState::PendingEdit &edit : pending) {
    edit.ttl -= dt;
    if (edit.ttl <= 0.0f) continue;
    bool matched = false;
    for (MenuModuleRow &row : state.modules) {
      if (row.stableKey != edit.key) continue;
      matched = true;
      if (edit.hasEnabled) row.enabled = edit.enabled;
      for (const auto &cfg : edit.configs) {
        for (MenuConfigRow &c : row.configs) {
          if (c.key == cfg.first) c.floatValue = cfg.second;
        }
      }
      break;
    }
    if (matched) state.pendingEdits.push_back(std::move(edit));
  }
}

} // namespace pl::menu
