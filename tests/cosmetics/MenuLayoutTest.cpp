/**
 * @file MenuLayoutTest.cpp
 * @brief Host test for the in-game Mod Menu's layout and input rules.
 *
 * <p>The menu is drawn with ImGui against the game's GL context, so a device is normally needed to
 * see it at all. Nothing about the *layout* needs a GL context, though: an ImGui frame builds its
 * draw lists in plain memory. This test runs real frames of `RenderMenu` with a null backend and
 * feeds it synthetic touches, which is how the four defects this file pins were reproduced and
 * fixed:
 *
 *  - a tap on the header moved the panel, so it crept to a new position after a few opens;
 *  - a wheel/drag scrolled the full-screen root window, which moved its clip rect away from the
 *    absolutely positioned controls, so they stopped drawing and stopped responding;
 *  - a slider measured "the rest of the content region", which in the root window is the whole
 *    display, so its track ran across the game and its thumb left the panel;
 *  - the catalogue the launcher re-sent every few frames overwrote the switch the player had just
 *    flipped, so a module looked like it took a moment to turn on.
 *
 * <p>Pass `--dump <file.ppm>` to write the Mods tab as an image, so the layout can be looked at
 * without a device.
 */

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"
#include "pl/menu/MenuMerge.hpp"
#include "pl/menu/MenuRender.hpp"

using pl::menu::MenuActions;
using pl::menu::MenuConfigKind;
using pl::menu::MenuConfigRow;
using pl::menu::MenuModuleRow;
using pl::menu::MenuState;

namespace {

int checks = 0;

void expect(bool condition, const char *what) {
  ++checks;
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::abort();
  }
}

constexpr float kW = 1280.0f;
constexpr float kH = 720.0f;
/// The menu panel is 1040x580, so at this display it is centred at (120, 70).
constexpr float kPanelX = (kW - 1040.0f) * 0.5f;
constexpr float kPanelY = (kH - 580.0f) * 0.5f;

MenuModuleRow Module(const char *key, const char *name, bool enabled) {
  MenuModuleRow row;
  row.stableKey = key;
  row.name = name;
  row.groupName = "Combat";
  row.enabled = enabled;
  return row;
}

MenuModuleRow SliderModule() {
  MenuModuleRow row = Module("sprint", "Auto Sprint", false);
  MenuConfigRow cfg;
  cfg.key = "threshold";
  cfg.label = "Threshold";
  cfg.kind = MenuConfigKind::Slider;
  cfg.floatValue = 0.5f;
  cfg.floatMin = 0.0f;
  cfg.floatMax = 1.0f;
  row.configs.push_back(cfg);
  row.hasConfig = true;
  return row;
}

/// One frame: the same call order the present hook uses.
void Frame(MenuState &state, const MenuActions &actions) {
  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  ImGui::NewFrame();
  pl::menu::RenderMenu(state, actions, ImVec2(kW, kH));
  ImGui::Render();
}

void MoveTo(float x, float y) { ImGui::GetIO().AddMousePosEvent(x, y); }

void Down() { ImGui::GetIO().AddMouseButtonEvent(0, true); }

void Up() { ImGui::GetIO().AddMouseButtonEvent(0, false); }

void Wheel(float steps) { ImGui::GetIO().AddMouseWheelEvent(0.0f, steps); }

/// Puts every scrolling child back to the top. Window scroll survives between frames, so a scenario
/// that scrolls the module list would otherwise leave the next one looking at the wrong cards.
void ScrollChildrenToTop() {
  for (ImGuiWindow *w : GImGui->Windows) {
    if (w->ParentWindow != nullptr) {
      w->Scroll.y = 0.0f;
      w->ScrollTarget.y = 0.0f;
    }
  }
}

/// A tap: press and release on the same point, over three frames, as a finger arrives.
void Tap(MenuState &state, const MenuActions &actions, float x, float y) {
  MoveTo(x, y);
  Frame(state, actions); // hover only
  Down();
  Frame(state, actions); // press
  Up();
  Frame(state, actions); // release
}

struct Fixture {
  MenuState state;
  MenuActions actions;
  int toggles = 0;
  std::string lastToggled;
  bool lastEnabled = false;
  bool hudEditRequested = false;

  Fixture() {
    state.open = true;
    // Twelve rows, so the two-column grid is taller than its child window: without that the list
    // has no scroll range at all and the drag-to-scroll path is never exercised.
    state.modules = {Module("hitboxes", "Hitboxes", false), Module("cps", "CPS Counter", true)};
    for (int i = 2; i < 12; ++i) {
      state.modules.push_back(Module(("mod" + std::to_string(i)).c_str(), "Module", false));
    }
    actions.onToggleModule = [this](const std::string &key, bool enabled) {
      ++toggles;
      lastToggled = key;
      lastEnabled = enabled;
    };
    actions.onEditHud = [this]() { hudEditRequested = true; };
    actions.onClose = []() {};
  }
};

// ---- the rasteriser (only used by --dump) ------------------------------------------------------

struct Bitmap {
  int w = 0;
  int h = 0;
  std::vector<unsigned char> rgb;

  Bitmap(int width, int height) : w(width), h(height), rgb(static_cast<std::size_t>(w) * h * 3, 0) {}

  void blend(int x, int y, float r, float g, float b, float a) {
    if (x < 0 || y < 0 || x >= w || y >= h || a <= 0.0f) return;
    const std::size_t i = (static_cast<std::size_t>(y) * w + x) * 3;
    const float ia = 1.0f - a;
    rgb[i] = static_cast<unsigned char>(std::min(255.0f, rgb[i] * ia + r * a));
    rgb[i + 1] = static_cast<unsigned char>(std::min(255.0f, rgb[i + 1] * ia + g * a));
    rgb[i + 2] = static_cast<unsigned char>(std::min(255.0f, rgb[i + 2] * ia + b * a));
  }
};

/// Fills one ImGui triangle, with the font atlas sampled at each pixel centre. Pixels outside
/// {@code clip} are dropped: ImGui clips per command, so a dump that ignored it showed cards a
/// device never draws.
void Triangle(Bitmap &bmp, const ImDrawVert &v0, const ImDrawVert &v1, const ImDrawVert &v2,
              const unsigned char *pixels, int texW, int texH, const ImVec4 &clip) {
  const float minX = std::min({v0.pos.x, v1.pos.x, v2.pos.x});
  const float maxX = std::max({v0.pos.x, v1.pos.x, v2.pos.x});
  const float minY = std::min({v0.pos.y, v1.pos.y, v2.pos.y});
  const float maxY = std::max({v0.pos.y, v1.pos.y, v2.pos.y});
  const int x0 = std::max({0, static_cast<int>(minX), static_cast<int>(clip.x)});
  const int x1 = std::min({bmp.w - 1, static_cast<int>(maxX) + 1, static_cast<int>(clip.z)});
  const int y0 = std::max({0, static_cast<int>(minY), static_cast<int>(clip.y)});
  const int y1 = std::min({bmp.h - 1, static_cast<int>(maxY) + 1, static_cast<int>(clip.w)});
  const float area = (v1.pos.x - v0.pos.x) * (v2.pos.y - v0.pos.y) -
                     (v2.pos.x - v0.pos.x) * (v1.pos.y - v0.pos.y);
  if (std::fabs(area) < 1e-6f) return;
  for (int y = y0; y <= y1; ++y) {
    for (int x = x0; x <= x1; ++x) {
      const float px = x + 0.5f, py = y + 0.5f;
      float w0 = ((v1.pos.x - px) * (v2.pos.y - py) - (v2.pos.x - px) * (v1.pos.y - py)) / area;
      float w1 = ((v2.pos.x - px) * (v0.pos.y - py) - (v0.pos.x - px) * (v2.pos.y - py)) / area;
      float w2 = 1.0f - w0 - w1;
      if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;
      const float u = w0 * v0.uv.x + w1 * v1.uv.x + w2 * v2.uv.x;
      const float v = w0 * v0.uv.y + w1 * v1.uv.y + w2 * v2.uv.y;
      const int tx = std::min(texW - 1, std::max(0, static_cast<int>(u * texW)));
      const int ty = std::min(texH - 1, std::max(0, static_cast<int>(v * texH)));
      const float texA = pixels != nullptr ? pixels[(static_cast<std::size_t>(ty) * texW + tx) * 4 + 3] / 255.0f
                                          : 1.0f;
      auto channel = [](ImU32 c, int shift) { return static_cast<float>((c >> shift) & 0xFF); };
      const ImU32 c = v0.col;
      const float a = (channel(c, IM_COL32_A_SHIFT) / 255.0f) * texA;
      bmp.blend(x, y, channel(c, IM_COL32_R_SHIFT), channel(c, IM_COL32_G_SHIFT),
                channel(c, IM_COL32_B_SHIFT), a);
    }
  }
}

bool Dump(const char *path) {
  ImDrawData *data = ImGui::GetDrawData();
  if (data == nullptr) return false;
  Bitmap bmp(static_cast<int>(kW), static_cast<int>(kH));
  unsigned char *pixels = nullptr;
  int texW = 0, texH = 0;
  if (ImGui::GetIO().Fonts->IsBuilt()) {
    unsigned char *alpha = nullptr;
    ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&alpha, &texW, &texH);
    pixels = alpha;
  }
  for (int n = 0; n < data->CmdListsCount; ++n) {
    const ImDrawList *list = data->CmdLists[n];
    for (const ImDrawCmd &cmd : list->CmdBuffer) {
      if (cmd.UserCallback != nullptr) continue;
      const unsigned int count = cmd.ElemCount;
      for (unsigned int i = 0; i + 2 < count; i += 3) {
        const ImDrawIdx *idx = list->IdxBuffer.Data + cmd.IdxOffset + i;
        Triangle(bmp, list->VtxBuffer[idx[0]], list->VtxBuffer[idx[1]], list->VtxBuffer[idx[2]],
                 pixels, texW, texH, cmd.ClipRect);
      }
    }
  }
  std::FILE *f = std::fopen(path, "wb");
  if (f == nullptr) return false;
  std::fprintf(f, "P6\n%d %d\n255\n", bmp.w, bmp.h);
  std::fwrite(bmp.rgb.data(), 1, bmp.rgb.size(), f);
  std::fclose(f);
  return true;
}

} // namespace

/// The drag grip sits just after the wordmark, whose width depends on the font, so the test finds
/// it by probing the header: the press that starts a drag is the grip. Returns its x, or -1.
float FindGripX() {
  for (float x = kPanelX + 20.0f; x < kPanelX + 520.0f; x += 6.0f) {
    Fixture probe;
    MoveTo(x, kPanelY + 31);
    Frame(probe.state, probe.actions);
    Down();
    Frame(probe.state, probe.actions);
    MoveTo(x + 24.0f, kPanelY + 31);
    Frame(probe.state, probe.actions);
    Up();
    Frame(probe.state, probe.actions);
    if (probe.state.dragOffsetX != 0.0f) return x;
  }
  return -1.0f;
}

int main(int argc, char **argv) {
  ImGui::CreateContext();
  ImGuiIO &io = ImGui::GetIO();
  io.DisplaySize = ImVec2(kW, kH);
  io.DeltaTime = 1.0f / 60.0f;
  io.IniFilename = nullptr;
  io.BackendPlatformName = "null";
  io.BackendRendererName = "null";
  io.Fonts->AddFontDefault();
  io.Fonts->Build();

  // --- a tap on the header must not move the panel --------------------------
  {
    Fixture f;
    Tap(f.state, f.actions, kPanelX + 40, kPanelY + 30);
    expect(f.state.dragOffsetX == 0.0f && f.state.dragOffsetY == 0.0f,
           "a tap on the header does not move the panel");
  }

  // --- a drag on the grip moves it by the finger's travel -------------------
  {
    Fixture f;
    const float gripX = FindGripX();
    expect(gripX > 0.0f, "the header has a drag grip");
    MoveTo(gripX, kPanelY + 31);
    Frame(f.state, f.actions);
    Down();
    Frame(f.state, f.actions);
    MoveTo(gripX + 40.0f, kPanelY + 51);
    Frame(f.state, f.actions);
    Up();
    Frame(f.state, f.actions);
    expect(std::fabs(f.state.dragOffsetX - 40.0f) < 1.5f, "the panel follows a horizontal drag");
    expect(std::fabs(f.state.dragOffsetY - 20.0f) < 1.5f, "the panel follows a vertical drag");
  }

  // --- the full-screen window never scrolls --------------------------------
  {
    Fixture f;
    Frame(f.state, f.actions);
    ImGuiWindow *root = ImGui::FindWindowByName("##caramel");
    expect(root != nullptr, "the menu window exists");
    MoveTo(kPanelX + 300, kPanelY + 300); // panel background, not the grid
    for (int i = 0; i < 10; ++i) {
      Wheel(-1.0f);
      Frame(f.state, f.actions);
    }
    expect(root->Scroll.y == 0.0f, "the root window does not scroll");
    // And the controls still respond afterwards: this is the "became non-functional" report.
    // Tabs start at o.x+250 and are 108 wide: the fourth (Voice) is centred at o.x+631.
    Tap(f.state, f.actions, kPanelX + 631, kPanelY + 31);
    expect(f.state.tab == pl::menu::MenuTab::Voice, "a tab still responds after scrolling attempts");
  }

  // --- the module grid scrolls, and its cards keep working -----------------
  {
    Fixture f;
    Frame(f.state, f.actions);
    MoveTo(kPanelX + 250 + 100, kPanelY + 124 + 60); // over the first card
    for (int i = 0; i < 6; ++i) {
      Wheel(-1.0f);
      Frame(f.state, f.actions);
    }
    // A child's window name carries its parent's, so the grid is found by shape: the only scrolling
    // child of the menu window.
    ImGuiWindow *grid = nullptr;
    for (ImGuiWindow *w : GImGui->Windows) {
      if (w->ParentWindow != nullptr && w->ParentWindow->ID == ImHashStr("##caramel") &&
          w->ScrollMax.y > 0.0f) {
        grid = w;
        break;
      }
    }
    expect(grid != nullptr, "the module grid is a scrollable child window");
    expect(grid->Scroll.y > 200.0f, "a drag/wheel over the grid scrolls the module list");
    // The first card has scrolled away, so its switch position now belongs to another module.
    const float sx = kPanelX + 250 + 214 - 14 - 40 + 20;
    const float sy = kPanelY + 124 + 115 + 11;
    Tap(f.state, f.actions, sx, sy);
    expect(f.lastToggled != "hitboxes", "the card that scrolled away is no longer at its old place");
  }

  // --- a card toggle flips the module and reports it -----------------------
  {
    Fixture warm;
    Frame(warm.state, warm.actions);
    ScrollChildrenToTop();
    Fixture f;
    // Card 0 occupies (gridPos) .. (+214, +158); the switch sits at (b.x-14-40, a.y+115).
    const float sx = kPanelX + 250 + 214 - 14 - 40 + 20;
    const float sy = kPanelY + 124 + 115 + 11;
    Tap(f.state, f.actions, sx, sy);
    expect(f.toggles == 1, "tapping the switch reports one toggle");
    expect(f.lastToggled == "hitboxes" && f.lastEnabled, "the first card's module is turned on");
    expect(f.state.modules[0].enabled, "the row shows the module as on immediately");
  }

  // --- the options panel opens, and its slider maps across its own width ---
  {
    Fixture f;
    f.state.modules = {SliderModule()};
    const float ox = kPanelX + 250 + 14 + 60;
    const float oy = kPanelY + 124 + 110 + 16;
    Tap(f.state, f.actions, ox, oy);
    expect(f.state.moduleSettingsOpen, "the OPTIONS button opens the settings panel");
    // The panel is 520 wide, centred: a = (kPanelX+260, kPanelY+20). Its option list starts at
    // a.y + 122, the child is inset by 8, and the slider row is 20 below the label.
    const float sliderX = kPanelX + 260 + 28;
    const float sliderY = kPanelY + 20 + 122 + 8 + 20;
    MoveTo(sliderX + 448 * 0.25f, sliderY + 11);
    Frame(f.state, f.actions);
    Down();
    Frame(f.state, f.actions);
    const float quarter = f.state.modules[0].configs[0].floatValue;
    expect(std::fabs(quarter - 0.25f) < 0.03f, "the slider maps a quarter of its own width to 0.25");
    MoveTo(sliderX + 448 * 0.90f, sliderY + 11);
    Frame(f.state, f.actions);
    Up();
    Frame(f.state, f.actions);
    const float near = f.state.modules[0].configs[0].floatValue;
    expect(near > 0.85f && near <= 1.0f, "dragging right raises the value and stops at the maximum");
  }

  // --- the options panel is a card inside the menu, and dims the whole screen --
  {
    Fixture f;
    f.state.modules = {SliderModule()};
    f.state.settingsModule = 0;
    f.state.moduleSettingsOpen = true;
    Frame(f.state, f.actions);
    // The scrim is a full-display quad; the panel and everything in it must stay inside the menu
    // panel. The panel used to be 620 tall from o.y-20, so it covered the tab bar and hung out of
    // the panel's bottom edge, and its scrim was drawn to kSize from the screen origin, which
    // dimmed a rectangle in the top-left corner instead of the display.
    const ImU32 scrim = IM_COL32(3, 7, 20, 150);
    const ImU32 shadow = IM_COL32(0, 0, 8, 16); // the panel glow, which is meant to spill
    bool scrimReachesCorner = false;
    float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
    ImDrawData *data = ImGui::GetDrawData();
    for (int n = 0; n < data->CmdListsCount; ++n) {
      const ImDrawList *list = data->CmdLists[n];
      for (int i = 0; i < list->VtxBuffer.Size; ++i) {
        const ImDrawVert &v = list->VtxBuffer[i];
        if (v.col == scrim) {
          if (v.pos.x >= kW - 1.0f && v.pos.y >= kH - 1.0f) scrimReachesCorner = true;
          continue;
        }
        // The glow's anti-aliased fringe is alpha 0: geometry, but nothing you can see.
        if (v.col == shadow || (v.col & IM_COL32_A_MASK) == 0u) continue;
        minX = std::min(minX, v.pos.x);
        maxX = std::max(maxX, v.pos.x);
        minY = std::min(minY, v.pos.y);
        maxY = std::max(maxY, v.pos.y);
      }
    }
    expect(scrimReachesCorner, "the options scrim dims the whole display");
    // 4px of slack: ImGui rounds child edges and its scrollbars to whole pixels.
    expect(minX >= kPanelX - 4.0f && maxX <= kPanelX + 1040.0f + 4.0f,
           "nothing in the options panel draws past the menu's left or right edge");
    expect(minY >= kPanelY - 4.0f && maxY <= kPanelY + 580.0f + 4.0f,
           "nothing in the options panel draws above or below the menu panel");
  }

  // --- a toggle survives the catalogue the launcher re-sends --------------
  {
    MenuState state;
    state.open = true;
    std::vector<MenuModuleRow> fresh = {Module("hitboxes", "Hitboxes", false)};
    pl::menu::MergeCatalogue(state, fresh, "", 1.0f / 60.0f);
    state.pendingEdits.push_back(MenuState::PendingEdit{});
    state.pendingEdits.back().key = "hitboxes";
    state.pendingEdits.back().hasEnabled = true;
    state.pendingEdits.back().enabled = true;
    state.pendingEdits.back().ttl = 0.5f;
    // The launcher's answer still says "off" for a couple of frames.
    for (int i = 0; i < 10; ++i) pl::menu::MergeCatalogue(state, fresh, "", 1.0f / 60.0f);
    expect(state.modules[0].enabled, "the switch stays on while the launcher catches up");
    for (int i = 0; i < 40; ++i) pl::menu::MergeCatalogue(state, fresh, "", 1.0f / 60.0f);
    expect(!state.modules[0].enabled, "an unconfirmed edit is released, not stuck forever");
  }

  // --- a config value survives the catalogue too --------------------------
  {
    MenuState state;
    state.pendingEdits.push_back(MenuState::PendingEdit{});
    state.pendingEdits.back().key = "sprint";
    state.pendingEdits.back().configs.emplace_back("threshold", 0.8f);
    state.pendingEdits.back().ttl = 1.0f;
    pl::menu::MergeCatalogue(state, {SliderModule()}, "", 1.0f / 60.0f);
    expect(std::fabs(state.modules[0].configs[0].floatValue - 0.8f) < 1e-4f,
           "a slider being dragged is not reset by the incoming catalogue");
  }

  // --- the HUD Studio edits the widgets the launcher shared over the bridge -----
  {
    Fixture f;
    f.state.modules = {};
    f.state.hudWidgets = {MenuState::HudWidget{"fps_display", 0.3f, 0.2f, 40, 80},
                          MenuState::HudWidget{"cps_display", 0.5f, 0.9f, 48, 60}};
    std::vector<std::string> hudEvents;
    f.actions.onHudConfig = [&](const std::string &json) { hudEvents.push_back(json); };
    f.state.tab = pl::menu::MenuTab::Settings;
    f.state.hudStudioOpen = true;
    f.state.hudSelected = 0;
    MoveTo(0.0f, 0.0f);
    Frame(f.state, f.actions);
    // The modal is centred in the 1040x580 panel: window origin (120,70), card size 640x430,
    // so the card starts at (320,145). The opacity slider's track starts at a.x+210 with width 350.
    // Grab the 80% thumb and drag it to the track's left end.
    const float oX = kPanelX, oY = kPanelY;
    const float aX = oX + 200.0f, aY = oY + 75.0f;
    const float sliderX = aX + 210.0f;
    const float sliderY = aY + 244.0f + 8.0f;
    MoveTo(sliderX + 280.0f, sliderY);
    Frame(f.state, f.actions);
    Down();
    Frame(f.state, f.actions);
    MoveTo(sliderX + 6.0f, sliderY);
    Frame(f.state, f.actions);
    Up();
    Frame(f.state, f.actions);
    expect(f.state.hudWidgets[0].opacity < 20, "the opacity slider edits the widget's stored value");
    expect(!hudEvents.empty(), "editing a widget raises a hud_config event");
    const std::string &evt = hudEvents.back();
    expect(evt.find("\"mod\":\"fps_display\"") != std::string::npos,
           "the hud_config names the widget");
    expect(evt.find("\"reset\":0") != std::string::npos, "a slider edit is not a reset");
    // Centre: writes 0.5/0.5 and marks the event a reset. Button centre is (590,493).
    const int before = static_cast<int>(hudEvents.size());
    Tap(f.state, f.actions, aX + 210.0f + 60.0f, aY + 330.0f + 18.0f);
    expect(static_cast<int>(hudEvents.size()) == before + 1, "Centre emits one hud_config");
    expect(hudEvents.back().find("\"reset\":1") != std::string::npos, "Centre reports a reset");
    expect(std::fabs(f.state.hudWidgets[0].x - 0.5f) < 1e-4f &&
               std::fabs(f.state.hudWidgets[0].y - 0.5f) < 1e-4f,
           "Centre recentres the widget in the studio state");
    // Done closes the studio.
    Tap(f.state, f.actions, aX + 640.0f - 74.0f + 23.0f, aY + 16.0f + 17.0f);
    expect(!f.state.hudStudioOpen, "Done closes the HUD Studio");
  }

  if (argc >= 3 && std::strcmp(argv[1], "--probe") == 0) {
    Fixture f;
    for (int i = 0; i < 3; ++i) Frame(f.state, f.actions);
    for (ImGuiWindow *w : GImGui->Windows) {
      std::fprintf(stderr, "win '%s' pos(%.1f,%.1f) size(%.1f,%.1f) clip(%.1f,%.1f)-(%.1f,%.1f) scrollMax=%.1f\n",
                   w->Name, w->Pos.x, w->Pos.y, w->Size.x, w->Size.y,
                   w->ClipRect.Min.x, w->ClipRect.Min.y, w->ClipRect.Max.x, w->ClipRect.Max.y,
                   w->ScrollMax.y);
    }
  }
  if (argc >= 3 && std::strcmp(argv[1], "--dump-settings") == 0) {
    Fixture f;
    f.state.modules = {SliderModule(), Module("cps", "CPS Counter", true)};
    f.state.settingsModule = 0;
    f.state.moduleSettingsOpen = true;
    for (int i = 0; i < 3; ++i) Frame(f.state, f.actions);
    if (!Dump(argv[2])) {
      std::fprintf(stderr, "FAIL: could not write %s\n", argv[2]);
      return 1;
    }
    std::printf("wrote %s\n", argv[2]);
  }
  if (argc >= 3 && std::strcmp(argv[1], "--dump") == 0) {
    Fixture f;
    for (int i = 0; i < 3; ++i) Frame(f.state, f.actions);
    if (!Dump(argv[2])) {
      std::fprintf(stderr, "FAIL: could not write %s\n", argv[2]);
      return 1;
    }
    std::printf("wrote %s\n", argv[2]);
  }

  ImGui::DestroyContext();
  std::printf("MenuLayoutTest: %d checks passed\n", checks);
  return 0;
}
