// Host test for the in-game Mod Menu's filter rule (src/pl/menu/MenuFilter.cpp).
//
// The filter is the one part of the Mods tab that can be wrong in a way a screenshot would not
// reveal: a module silently missing from the list looks the same as a module that was never
// registered. It is ImGui-free on purpose, so it is verified here rather than on a device.

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

#include "pl/menu/MenuTypes.hpp"

using pl::menu::MenuFilter;
using pl::menu::MenuModuleRow;
using pl::menu::MatchesSearch;
using pl::menu::VisibleModuleIndices;

static MenuModuleRow Row(const char *name, const char *description, const char *group, bool fav) {
  MenuModuleRow row;
  row.stableKey = name;
  row.name = name;
  row.description = description;
  row.groupName = group;
  row.favorite = fav;
  return row;
}

int main() {
  const std::vector<MenuModuleRow> modules = {
      Row("FPS Boost", "Quiets the launcher's host work", "Performance", false),
      Row("Motion Blur", "Softens the image with a trailing blend", "Visual", true),
      Row("Frame Generation", "Interpolates the presented frame", "Visual", true),
      Row("Hitboxes", "Draws entity hitboxes", "Combat", false),
  };

  // An empty search matches everything.
  assert(MatchesSearch(modules[0], ""));
  assert(MatchesSearch(modules[0], nullptr));

  // Case-insensitive, and matches any of name/description/group.
  assert(MatchesSearch(modules[0], "fps"));
  assert(MatchesSearch(modules[0], "FPS"));
  assert(MatchesSearch(modules[0], "launcher"));
  assert(MatchesSearch(modules[0], "performance"));
  assert(!MatchesSearch(modules[0], "motion"));

  // The visible set: no filter shows all four, in catalogue order.
  {
    const std::vector<int> all = VisibleModuleIndices(modules, MenuFilter{});
    assert(all.size() == 4);
    assert(all[0] == 0 && all[1] == 1 && all[2] == 2 && all[3] == 3);
  }

  // Search narrows to the matches without reordering.
  {
    const std::vector<int> visual =
        VisibleModuleIndices(modules, MenuFilter{std::string("visual"), false});
    assert(visual.size() == 2);
    assert(visual[0] == 1 && visual[1] == 2);
  }

  // Favourites-only keeps just the starred rows.
  {
    const std::vector<int> favs = VisibleModuleIndices(modules, MenuFilter{std::string(), true});
    assert(favs.size() == 2);
    assert(favs[0] == 1 && favs[1] == 2);
  }

  // Both filters compose: a favourite that does not match the search is still hidden.
  {
    const std::vector<int> both =
        VisibleModuleIndices(modules, MenuFilter{std::string("frame"), true});
    assert(both.size() == 1 && both[0] == 2);
  }

  // A search that matches nothing yields an empty list, not the whole catalogue.
  {
    const std::vector<int> none =
        VisibleModuleIndices(modules, MenuFilter{std::string("zzzz"), false});
    assert(none.empty());
  }

  // A group chip keeps only that group, in catalogue order. The chips are built from these group
  // names, so the rule and the chips agree on the string.
  {
    const std::vector<int> visual = VisibleModuleIndices(
        modules, MenuFilter{std::string(), false, std::string("Visual")});
    assert(visual.size() == 2);
    assert(visual[0] == 1);
    assert(visual[1] == 2);
    const std::vector<int> empty = VisibleModuleIndices(
        modules, MenuFilter{std::string(), false, std::string("New")});
    assert(empty.empty());
  }

  // The group and the search are ANDed: a hit in another group's row does not appear.
  {
    const std::vector<int> hitsInVisual = VisibleModuleIndices(
        modules, MenuFilter{std::string("hitboxes"), false, std::string("Visual")});
    assert(hitsInVisual.empty());
    const std::vector<int> hitInCombat = VisibleModuleIndices(
        modules, MenuFilter{std::string("hitboxes"), false, std::string("Combat")});
    assert(hitInCombat.size() == 1 && hitInCombat[0] == 3);
  }

  // A needle longer than the haystack must not read past it.
  assert(!MatchesSearch(modules[0], "FPS Boost and then some"));

  // "Ready only": a module that cannot run on this build is hidden, and everything else stays.
  {
    std::vector<MenuModuleRow> mixed = modules;
    mixed[1].unavailableReason = "server-decided";
    mixed[3].unavailableReason = "no game data";
    MenuFilter ready;
    ready.availableOnly = true;
    const std::vector<int> shown = VisibleModuleIndices(mixed, ready);
    assert(shown.size() == 2);
    assert(shown[0] == 0 && shown[1] == 2);

    // Off by default in the filter itself: the rule never hides anything unless asked.
    const std::vector<int> everything = VisibleModuleIndices(mixed, MenuFilter{});
    assert(everything.size() == 4);

    // It composes with the other filters instead of replacing them.
    MenuFilter readyVisual;
    readyVisual.availableOnly = true;
    readyVisual.group = "Visual";
    const std::vector<int> readyInVisual = VisibleModuleIndices(mixed, readyVisual);
    assert(readyInVisual.size() == 1 && readyInVisual[0] == 2);
  }

  std::printf("MenuFilterTest: all assertions passed\n");
  return 0;
}
