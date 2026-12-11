#pragma once

/**
 * @file MenuMerge.hpp
 * @brief Folding the launcher's fresh module catalogue into the menu's live state.
 *
 * <p>Separated from the frame loop so it is host-testable: this is the rule that decides whether the
 * switch the player just flipped stays flipped while the launcher's answer is in flight.
 */

#include <string>
#include <vector>

#include "pl/menu/MenuRender.hpp"
#include "pl/menu/MenuTypes.hpp"

namespace pl::menu {

/**
 * Replaces {@code state.modules} with {@code fresh}, then re-applies the edits the player made that
 * the launcher has not confirmed yet.
 *
 * <p>The launcher answers a toggle with a whole new catalogue a frame or two later. Assigning it
 * outright made the switch flip back for that gap, and made a slider being dragged jump to the old
 * value every frame, which is what the player felt as "the module has a delay". Each pending edit is
 * held for {@link MenuState::PendingEdit::ttl} seconds and then released, so a change the launcher
 * refuses still reverts visibly instead of sticking forever.
 *
 * @param dt seconds since the previous frame; subtracted from each pending edit's remaining life.
 */
void MergeCatalogue(MenuState &state, const std::vector<MenuModuleRow> &fresh,
                    const std::string &emptyReason, float dt);

} // namespace pl::menu
