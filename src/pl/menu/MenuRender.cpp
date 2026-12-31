/**
 * @file MenuRender.cpp
 * @brief The in-game Mod Menu layout (see MenuRender.hpp).
 *
 * <p>Screen-level port of the UI pack's `imgui/src/CaramelMenu.cpp`. The pack's panel geometry,
 * header, tab bar, card grid and HUD-layout editor are kept; the "Example" module is replaced by the
 * real module catalogue and the settings panel is driven by the module's own config rows. Where the
 * pack draws a stand-in HUD ("144 FPS", "X: 128  Y: 64") this draws nothing, because the launcher
 * already has HUD elements and inventing numbers here would be the same dishonesty the FPS readout
 * was fixed for.
 */

#include "pl/menu/MenuRender.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "imgui.h"

#include "pl/menu/MenuCharacterPreview.hpp"
#include "pl/replay/ReplayRuntime.hpp"

namespace pl::menu {
namespace {

using ui::Icon;
using ui::Tone;

const ImVec2 kSize(1040, 580);

ImDrawList *DL() { return ImGui::GetWindowDrawList(); }
void At(ImVec2 o, float x, float y) { ImGui::SetCursorScreenPos({o.x + x, o.y + y}); }

/// The player's corner-radius setting, as the radius every panel, card and button uses.
float CornerRadius() { return static_cast<float>(theme::GetAppearance().cornerRadius); }

void Txt(ImVec2 o, float x, float y, const char *t, bool strong = true) {
  ui::TextAt({o.x + x, o.y + y}, strong ? theme::GetFonts().bodyMedium : theme::GetFonts().body,
             strong ? theme::colour::Text() : theme::colour::Text2(), t);
}
void Title(ImVec2 o, float x, float y, const char *t) {
  ui::TextAt({o.x + x, o.y + y}, theme::GetFonts().title, theme::colour::Text(), t);
}
void Rule(ImVec2 a, float x0, float x1, float y) { ui::Hairline(a.x + x0, a.x + x1, a.y + y); }

const ImU32 kSwatches[] = {IM_COL32(255, 255, 255, 255), theme::colour::Caramel(),
                           theme::colour::Blue(),       theme::colour::Green(),
                           theme::colour::Red(),        IM_COL32(150, 110, 255, 255)};

/// A stable ImGui id from a module key + a suffix, so two modules' widgets never collide.
std::string Keyed(const std::string &stableKey, const char *suffix) {
  return stableKey + "##" + suffix;
}

// ---- header -----------------------------------------------------------------------------------
/** The tabs the header shows: always the four core tabs and Settings; Controller only with a pad. */
std::vector<MenuTab> VisibleTabs(const MenuState &s) {
  std::vector<MenuTab> tabs{MenuTab::Mods, MenuTab::Replay, MenuTab::Cosmetics, MenuTab::Voice};
  if (s.controllerConnected) tabs.push_back(MenuTab::Controller);
  tabs.push_back(MenuTab::Settings);
  return tabs;
}

const char *TabLabel(MenuTab tab) {
  switch (tab) {
  case MenuTab::Mods: return "MODS";
  case MenuTab::Replay: return "REPLAY";
  case MenuTab::Cosmetics: return "COSMETICS";
  case MenuTab::Voice: return "VC";
  case MenuTab::Controller: return "PAD";
  case MenuTab::Settings: return "SETTINGS";
  }
  return "MODS";
}

Icon TabIcon(MenuTab tab) {
  switch (tab) {
  case MenuTab::Mods: return Icon::Puzzle;
  case MenuTab::Replay: return Icon::Replay;
  case MenuTab::Cosmetics: return Icon::Cube;
  case MenuTab::Voice: return Icon::Mic;
  case MenuTab::Controller: return Icon::Gamepad;
  case MenuTab::Settings: return Icon::Gear;
  }
  return Icon::Puzzle;
}

void Header(ImVec2 o, MenuState &s, const MenuActions &actions) {
  float x = o.x + 18;
  for (const char *c = "CARAMEL CLIENT"; *c != '\0'; ++c) {
    const char ch[2] = {*c, '\0'};
    ui::TextAt({x, o.y + 31}, theme::GetFonts().display, theme::colour::Text(), ch);
    ImGui::PushFont(theme::GetFonts().display);
    x += ImGui::CalcTextSize(ch).x + 1.6f;
    ImGui::PopFont();
  }
  // A grip beside the brand says the panel can be moved, and it is the whole drag handle: the
  // brand block used to be one, so a tap that slid a few pixels on the header dragged the panel and
  // left it pinned against an edge. The grip is small and only starts a drag after a real move.
  ui::DrawIcon(Icon::Dots, {x + 8, o.y + 31}, 14, theme::colour::Text3());
  ImGui::SetCursorScreenPos({x + 1, o.y + 20});
  // Expand the drag handle across the unused header strip and lower threshold for touch.
  ImGui::SetCursorScreenPos({o.x + 12, o.y + 8});
  ImGui::InvisibleButton("##menu_drag", ImVec2(std::max(80.0f, (kSize.x - 108.0f * static_cast<float>(VisibleTabs(s).size())) * 0.5f - 16.0f), 48.0f));
  if (ImGui::IsItemActive() && ImGui::IsMouseDragging(0, 6.0f)) {
    const ImVec2 delta = ImGui::GetIO().MouseDelta;
    s.dragOffsetX += std::max(-120.0f, std::min(120.0f, delta.x));
    s.dragOffsetY += std::max(-120.0f, std::min(120.0f, delta.y));
  }

  const std::vector<MenuTab> tabs = VisibleTabs(s);
  constexpr int kMaxTabs = 6;
  const char *labels[kMaxTabs] = {};
  Icon icons[kMaxTabs] = {};
  int replayIndex = -1;
  int current = 0;
  for (int i = 0; i < static_cast<int>(tabs.size()) && i < kMaxTabs; ++i) {
    labels[i] = TabLabel(tabs[static_cast<std::size_t>(i)]);
    icons[i] = TabIcon(tabs[static_cast<std::size_t>(i)]);
    if (tabs[static_cast<std::size_t>(i)] == MenuTab::Replay) replayIndex = i;
    if (tabs[static_cast<std::size_t>(i)] == s.tab) current = i;
  }
  const float tabWidth = 108.0f;
  const float barWidth = tabWidth * static_cast<float>(tabs.size());
  At(o, (kSize.x - barWidth) * 0.5f, 14);
  int selected = current;
  // Do not hard-disable the Replay tab (pass -1 instead of replayIndex).
  (void)replayIndex;
  if (ui::TabBar("tabs", labels, icons, static_cast<int>(tabs.size()), &selected, tabWidth,
                 -1)) {
    s.tab = tabs[static_cast<std::size_t>(selected)];
  }
  At(o, kSize.x - 52, 16);
  static const Icon closeIcon = Icon::Close;
  if (ui::GlassButton("close", nullptr, {34, 32}, false, false, &closeIcon) && actions.onClose)
    actions.onClose();
  Rule(o, 18, kSize.x - 18, 62);
}

// ---- Mods -------------------------------------------------------------------------------------
/// The pending edit for {@code key}, created on first use. Held until the launcher's catalogue
/// confirms the change, so the control does not snap back for the round trip.
MenuState::PendingEdit &RememberEdit(MenuState &s, const std::string &key) {
  for (MenuState::PendingEdit &e : s.pendingEdits) {
    if (e.key == key) {
      e.ttl = 1.0f;
      return e;
    }
  }
  MenuState::PendingEdit fresh;
  fresh.key = key;
  fresh.ttl = 1.0f;
  s.pendingEdits.push_back(std::move(fresh));
  return s.pendingEdits.back();
}

/**
 * Applies a module toggle, asking for the one-time server-risk confirmation first needed.
 *
 * <p>A server-decided module is not unavailable: it may run, but the server arbitrates the outcome
 * and automating it can break server rules. Refusing the toggle hid the module; this shows the
 * warning once and lets the player choose.
 */
void ApplyModuleToggle(MenuState &s, MenuModuleRow &m, bool enabled,
                       const MenuActions &actions) {
  if (enabled && !m.riskWarning.empty() && !m.riskAccepted) {
    s.riskWarningOpen = true;
    s.riskWarningModule = m.stableKey;
    s.riskWarningText = m.riskWarning;
    return;
  }
  m.enabled = enabled;
  RememberEdit(s, m.stableKey).enabled = enabled;
  if (actions.onToggleModule) actions.onToggleModule(m.stableKey, enabled);
}

void RiskWarningModal(ImVec2 o, ImVec2 display, MenuState &s, const MenuActions &actions) {
  if (!s.riskWarningOpen) return;
  DL()->AddRectFilled({0, 0}, display, IM_COL32(3, 7, 20, 180));
  const ImVec2 a{o.x + (kSize.x - 520) * 0.5f, o.y + 100};
  const ImVec2 b{a.x + 520, a.y + 300};
  ui::Glass(a, b, CornerRadius(), true, IM_COL32(120, 150, 255, 18));
  ui::TextAt({a.x + 28, a.y + 44}, theme::GetFonts().title, theme::colour::Text(),
             "USE AT YOUR OWN RISK");
  ui::TextAt({a.x + 28, a.y + 92}, theme::GetFonts().body, theme::colour::Text2(),
             s.riskWarningText.c_str());
  ui::TextAt({a.x + 28, a.y + 164}, theme::GetFonts().body, theme::colour::Text3(),
             "This warning is shown once. Server bans and account actions are your own "
             "responsibility.");
  ImGui::SetCursorScreenPos({a.x + 28, a.y + 222});
  if (ui::GlassButton("risk_cancel", "CANCEL", {200, 42}, false, false, nullptr)) {
    s.riskWarningOpen = false;
  }
  ImGui::SetCursorScreenPos({b.x - 28 - 220, a.y + 222});
  if (ui::PrimaryButton("risk_accept", "ENABLE ANYWAY", {220, 42}, ui::Tone::Red)) {
    for (MenuModuleRow &m : s.modules) {
      if (m.stableKey != s.riskWarningModule) continue;
      m.riskAccepted = true;
      m.enabled = true;
      if (actions.onAcceptRisk) actions.onAcceptRisk(m.stableKey);
      if (actions.onToggleModule) actions.onToggleModule(m.stableKey, true);
      break;
    }
    s.riskWarningOpen = false;
  }
}

void ModuleSettingsPanel(ImVec2 o, ImVec2 display, MenuState &s, const MenuActions &actions) {
  DL()->AddRectFilled({0, 0}, display, IM_COL32(3, 7, 20, 150));
  const float panelH = std::min(540.0f, kSize.y - 40.0f);
  const ImVec2 a{o.x + (kSize.x - 520) * 0.5f, o.y + 20};
  const ImVec2 b{a.x + 520, a.y + panelH};
  // Opaque backing: the module cards behind the panel used to read straight through it, so their
  // titles and switches sat on top of the options.
  DL()->AddRectFilled(a, b, IM_COL32(9, 14, 34, 238), 20);
  ui::Glass(a, b, CornerRadius(), true, IM_COL32(120, 150, 255, 18));
  auto at = [&](float x, float y) { ImGui::SetCursorScreenPos({a.x + x, a.y + y}); };

  if (s.settingsModule < 0 || s.settingsModule >= static_cast<int>(s.modules.size())) {
    s.moduleSettingsOpen = false;
    return;
  }
  MenuModuleRow &m = s.modules[static_cast<std::size_t>(s.settingsModule)];
  const bool unavailable = !m.unavailableReason.empty();

  static const Icon leftIcon = Icon::Left;
  at(18, 16);
  if (ui::GlassButton("back", nullptr, {34, 34}, false, false, &leftIcon)) s.moduleSettingsOpen = false;
  ui::TextAt({a.x + 68, a.y + 33}, theme::GetFonts().title, theme::colour::Text(), m.name.c_str());
  at(520 - 66, 22);
  bool enabled = m.enabled;
  if (ui::Toggle("mod_on_settings", &enabled, !unavailable)) {
    ApplyModuleToggle(s, m, enabled, actions);
  }
  Rule(a, 18, 520 - 18, 64);

  float y = 90;
  if (unavailable) {
    at(28, y);
    ui::StatusLabel(m.unavailableReason.c_str(), theme::colour::Orange());
    y += 34;
  }
  if (!m.description.empty()) {
    ui::TextAt({a.x + 28, a.y + y}, theme::GetFonts().body, theme::colour::Text2(),
               m.description.c_str());
    y += 30;
  }

  ui::TextAt({a.x + 28, a.y + y}, theme::GetFonts().bodyMedium, theme::colour::Text2(), "Options");
  y += 32;

  // The options list scrolls. A module with many entries used to be cut off at the panel's bottom
  // edge, so the later options could not be reached at all. The list is a child with a finger-sized
  // scrollbar, and a drag on it scrolls too.
  const float listHeight = std::max(60.0f, (b.y - 70) - (a.y + y) - 8.0f);
  ImGui::SetCursorScreenPos({a.x + 20, a.y + y});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 8));
  ImGui::BeginChild("##cfgscroll", ImVec2(480, listHeight), false, ImGuiWindowFlags_NoBackground);
  if (ImGui::IsWindowHovered() && ImGui::IsMouseDragging(0) && !ImGui::IsAnyItemActive()) {
    // Clamped like the mod grid: an unclamped drag overshoots past the ends and springs back.
    ImGui::SetScrollY(
        std::clamp(ImGui::GetScrollY() - ImGui::GetIO().MouseDelta.y, 0.0f, ImGui::GetScrollMaxY()));
  }
  if (m.configs.empty()) {
    ImGui::PushFont(theme::GetFonts().body);
    ImGui::PushStyleColor(ImGuiCol_Text, theme::colour::Text3());
    ImGui::TextUnformatted("This module has no options.");
    ImGui::PopStyleColor();
    ImGui::PopFont();
  }
  float rowY = 0.0f;
  for (std::size_t i = 0; i < m.configs.size(); ++i) {
    MenuConfigRow &cfg = m.configs[i];
    ImGui::PushFont(theme::GetFonts().bodyMedium);
    ImGui::PushStyleColor(ImGuiCol_Text, theme::colour::Text());
    ImGui::SetCursorPos({0, rowY});
    ImGui::TextUnformatted(cfg.label.c_str());
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::SetCursorPos({0, rowY + 20});
    const std::string id = Keyed(cfg.key, "cfg");
    if (cfg.kind == MenuConfigKind::Toggle) {
      bool v = cfg.floatValue > 0.5f;
      if (ui::Toggle(id.c_str(), &v)) {
        cfg.floatValue = v ? 1.0f : 0.0f;
        RememberEdit(s, m.stableKey).configs.emplace_back(cfg.key, cfg.floatValue);
        if (actions.onSetConfig) actions.onSetConfig(m.stableKey, cfg.key, v ? "true" : "false");
      }
    } else if (cfg.kind == MenuConfigKind::Slider) {
      float v = cfg.floatValue;
      if (ui::Slider(id.c_str(), &v, cfg.floatMin, cfg.floatMax, 448.0f)) {
        // The row is updated even when nothing is listening: the panel is the module's live value,
        // and a control that only commits while a callback happens to be installed is a control
        // that silently does nothing.
        cfg.floatValue = v;
        RememberEdit(s, m.stableKey).configs.emplace_back(cfg.key, v);
        if (actions.onSetConfig) {
          char buf[32];
          std::snprintf(buf, sizeof buf, "%.3f", v);
          actions.onSetConfig(m.stableKey, cfg.key, buf);
        }
      }
    } else {
      // A colour, a keybind or a text field has no in-game editor yet. It is shown with its value
      // rather than dropped, so the player is not told a module has no options it does have.
      ImGui::PushFont(theme::GetFonts().body);
      ImGui::PushStyleColor(ImGuiCol_Text, theme::colour::Text3());
      ImGui::TextUnformatted(cfg.value.empty() ? "Edit in the launcher" : cfg.value.c_str());
      ImGui::PopStyleColor();
      ImGui::PopFont();
    }
    rowY += 58;
  }
  ImGui::SetCursorPos({0, rowY});
  ImGui::Dummy(ImVec2(1, 1));
  ImGui::EndChild();
  ImGui::PopStyleVar();

  Rule(a, 18, 520 - 18, b.y - 70);
  // There is no default plumbed across the bridge (the row carries the current value only), so a
  // "Reset defaults" button could only write each key back with the value it already had. The
  // defaults live in the launcher, so the panel says that instead of offering a dead control.
  ui::TextAt({a.x + 24, b.y - 54 + 13}, theme::GetFonts().body, theme::colour::Text3(),
             "Defaults live in the launcher");
  at(520 - 164, panelH - 54);
  if (ui::PrimaryButton("done", "Done", {140, 36}, Tone::Green)) s.moduleSettingsOpen = false;
}

// ---- HUD Studio -------------------------------------------------------------------------------

namespace {

/// Serializes one widget edit for {@link MenuActions::onHudConfig}. Mod ids never contain quotes,
/// so the string is safe to embed without escaping.
std::string EncodeHudConfig(const MenuState::HudWidget &widget, bool reset) {
  char buf[224];
  std::snprintf(buf, sizeof buf,
                "{\"mod\":\"%s\",\"x\":%.3f,\"y\":%.3f,\"size\":%d,\"opacity\":%d,\"reset\":%d}",
                widget.mod.c_str(), widget.x, widget.y, widget.size, widget.opacity, reset ? 1 : 0);
  return buf;
}

} // namespace

/// The in-Settings inspector that edits the launcher's HUD widgets by their real stored values.
/// Every change is committed to the launcher when the slider is released, not while it drags.
void HudStudioModal(ImVec2 o, ImVec2 display, MenuState &s, const MenuActions &actions) {
  static bool pendingHudConfig = false;
  static bool studioWasOpen = false;
  if (!s.hudStudioOpen) {
    studioWasOpen = false;  // so a fresh open below clears any stale pending edit
    return;
  }
  // Commit on release: a static flag survives the frame the slider actually moved, so a drag that
  // lets go without further movement still writes once instead of hammering the bridge every frame.
  if (!studioWasOpen) pendingHudConfig = false;  // a fresh open must not fire a stale edit
  studioWasOpen = true;
  DL()->AddRectFilled({0, 0}, display, IM_COL32(3, 7, 20, 180));
  const float w = 640.0f;
  const float h = 430.0f;
  const ImVec2 a{o.x + (kSize.x - w) * 0.5f, o.y + (kSize.y - h) * 0.5f};
  const ImVec2 b{a.x + w, a.y + h};
  ui::Glass(a, b, CornerRadius(), true, IM_COL32(120, 150, 255, 18));
  ui::TextAt({a.x + 28, a.y + 34}, theme::GetFonts().title, theme::colour::Text(), "HUD Studio");
  ImGui::SetCursorScreenPos({b.x - 74, a.y + 16});
  if (ui::GlassButton("hud_st_close", "Done", {46, 34}, true)) {
    s.hudStudioOpen = false;
  }

  if (s.hudWidgets.empty()) {
    ui::TextAt({a.x + 28, a.y + 130}, theme::GetFonts().body, theme::colour::Text2(),
               "No HUD widgets were shared on this build.");
    return;
  }

  ImGui::SetCursorScreenPos({a.x + 28, a.y + 92});
  for (std::size_t i = 0; i < s.hudWidgets.size(); ++i) {
    const std::string &label = s.hudWidgets[i].mod;
    if (ui::Chip(label.c_str(), s.hudSelected == static_cast<int>(i))) {
      s.hudSelected = static_cast<int>(i);
    }
    ImGui::SameLine(0, 6);
    if (ImGui::GetCursorScreenPos().x + 130.0f > b.x - 46) ImGui::NewLine();
  }

  if (s.hudSelected < 0 || static_cast<std::size_t>(s.hudSelected) >= s.hudWidgets.size()) return;
  MenuState::HudWidget &widget = s.hudWidgets[static_cast<std::size_t>(s.hudSelected)];
  const float iw = w - 290;
  bool edited = false;

  ImGui::PushFont(theme::GetFonts().body);
  ImGui::PushStyleColor(ImGuiCol_Text, theme::colour::Text3());
  ImGui::SetCursorScreenPos({a.x + 28, a.y + 146});
  ImGui::TextUnformatted("X position");
  ImGui::PopStyleColor();
  ImGui::PopFont();
  ImGui::SetCursorScreenPos({a.x + 210, a.y + 136});
  ImGui::PushItemWidth(iw);
  if (ui::Slider("hud_x", &widget.x, 0.0f, 1.0f, iw)) edited = true;

  ui::TextAt({a.x + 28, a.y + 182}, theme::GetFonts().body, theme::colour::Text3(), "Y position");
  ImGui::SetCursorScreenPos({a.x + 210, a.y + 172});
  if (ui::Slider("hud_y", &widget.y, 0.0f, 1.0f, iw)) edited = true;

  ui::TextAt({a.x + 28, a.y + 218}, theme::GetFonts().body, theme::colour::Text3(), "Scale");
  ImGui::SetCursorScreenPos({a.x + 210, a.y + 208});
  float size = static_cast<float>(widget.size);
  if (ui::Slider("hud_scale", &size, 24.0f, 96.0f, iw)) {
    widget.size = static_cast<int>(size + 0.5f);
    edited = true;
  }

  ui::TextAt({a.x + 28, a.y + 254}, theme::GetFonts().body, theme::colour::Text3(), "Opacity");
  ImGui::SetCursorScreenPos({a.x + 210, a.y + 244});
  float opacity = static_cast<float>(widget.opacity);
  if (ui::Slider("hud_op", &opacity, 0.0f, 100.0f, iw)) {
    widget.opacity = static_cast<int>(opacity + 0.5f);
    edited = true;
  }
  ImGui::PopItemWidth();

  ui::TextAt({a.x + 28, a.y + 290}, theme::GetFonts().body, theme::colour::Text3(),
             "Snap to 5% grid");
  ImGui::SetCursorScreenPos({a.x + 210, a.y + 280});
  ui::Toggle("hud_snap", &s.hudSnap);  // menu-side only; the launcher never sees raw grid reflow

  // Commit on release so a long drag writes once instead of hammering the bridge every frame.
  if (edited) pendingHudConfig = true;
  if (pendingHudConfig && !ImGui::IsMouseDown(0) && actions.onHudConfig) {
    pendingHudConfig = false;
    if (s.hudSnap) {
      widget.x = std::floor(widget.x * 20.0f + 0.5f) / 20.0f;
      widget.y = std::floor(widget.y * 20.0f + 0.5f) / 20.0f;
    }
    actions.onHudConfig(EncodeHudConfig(widget, false));
  }

  ImGui::SetCursorScreenPos({a.x + 210, a.y + 330});
  if (ui::GlassButton("hud_center", "Centre", {120, 36}, false) && actions.onHudConfig) {
    widget.x = 0.5f;
    widget.y = 0.5f;
    actions.onHudConfig(EncodeHudConfig(widget, true));
  }
}

// ---- Last world -------------------------------------------------------------------------------
namespace {

/// Shortens {@code text} with an ellipsis so it fits {@code maxWidth} in {@code font}.
std::string FitText(const std::string &text, ImFont *font, float maxWidth) {
  ImFont *face = font != nullptr ? font : ImGui::GetFont();
  if (face == nullptr) return text;
  auto width = [&](const std::string &t) {
    return face->CalcTextSizeA(face->FontSize, 100000.0f, 0.0f, t.c_str()).x;
  };
  if (width(text) <= maxWidth) return text;
  std::string t = text;
  while (!t.empty() && width(t + "...") > maxWidth) {
    t.pop_back();
    while (!t.empty() && (static_cast<unsigned char>(t.back()) & 0xC0) == 0x80) t.pop_back();
  }
  return t + "...";
}

/// The card in the Mods tab's right column: the world the player last had open, its picture and how
/// long they have played. The launcher reads these from the instance's folders.
void DrawLastWorld(ImVec2 o, const MenuState &s) {
  const float gridRight = o.x + 250 + 2 * 214 + 12 + 22 + 6;
  const ImVec2 a{gridRight + 14, o.y + 124};
  const ImVec2 b{o.x + kSize.x - 18, o.y + kSize.y - 18};
  if (b.x - a.x < 120) return; // no room on a very narrow layout
  ui::Glass(a, b, CornerRadius(), false);
  ui::TextAt({a.x + 16, a.y + 20}, theme::GetFonts().bodyMedium, theme::colour::Text2(), "LAST WORLD");

  const LastWorldCard &w = s.lastWorld;
  if (!w.has) {
    ui::TextAt({(a.x + b.x) * 0.5f, a.y + 92}, theme::GetFonts().body, theme::colour::Text3(),
               "No world played yet", true);
    return;
  }
  const float inner = b.x - a.x - 32;
  const ImVec2 pa{a.x + 16, a.y + 44};
  const ImVec2 pb{pa.x + inner, pa.y + inner * 9.0f / 16.0f};
  if (w.texture != 0) {
    DL()->AddImageRounded(static_cast<ImTextureID>(w.texture), pa, pb, ImVec2(0, 0), ImVec2(1, 1),
                          IM_COL32_WHITE, 12.0f);
  } else {
    DL()->AddRectFilled(pa, pb, IM_COL32(255, 255, 255, 14), 12.0f);
    ui::DrawIcon(Icon::Puzzle, {(pa.x + pb.x) * 0.5f, (pa.y + pb.y) * 0.5f}, 26,
                 theme::colour::Text3());
  }
  DL()->AddRect(pa, pb, IM_COL32(255, 255, 255, 40), 12.0f, 0, 1.0f);
  ImFont *title = theme::GetFonts().title;
  const std::string name = FitText(w.name, title, inner);
  ui::TextAt({a.x + 16, pb.y + 14}, title, theme::colour::Text(), name.c_str());
  ImFont *body = theme::GetFonts().body;
  const std::string l1 = FitText(w.line1, body, inner);
  const std::string l2 = FitText(w.line2, body, inner);
  ui::TextAt({a.x + 16, pb.y + 44}, body, theme::colour::Text2(), l1.c_str());
  ui::TextAt({a.x + 16, pb.y + 66}, body, theme::colour::Text2(), l2.c_str());
}

} // namespace

void ModsTab(ImVec2 o, ImVec2 display, MenuState &s, const MenuActions &actions) {
  // The profiles are this instance's saved module sets, sent by the launcher. They used to be a
  // hardcoded list of three names that changed nothing, so every instance looked like it was on the
  // same profile no matter what was selected.
  Txt(o, 18, 86, "Profiles", false);
  const int shownProfiles = std::min<int>(5, static_cast<int>(s.profiles.size()));
  for (int i = 0; i < shownProfiles; ++i) {
    const ImVec2 a{o.x + 18, o.y + 104 + i * 42};
    At(o, 18, 104 + i * 42);
    char id[16];
    std::snprintf(id, sizeof id, "prof%d", i);
    const bool active = s.profileIndex == i;
    if (ui::GlassButton(id, nullptr, {200, 36}, false, active)) {
      if (actions.onSetProfile) actions.onSetProfile(s.profiles[static_cast<std::size_t>(i)]);
    }
    ImFont *face = theme::GetFonts().bodyMedium;
    const std::string name = FitText(s.profiles[static_cast<std::size_t>(i)], face, 160.0f);
    ui::TextAt({a.x + 14, a.y + 18}, face, active ? theme::colour::Text() : theme::colour::Text2(),
               name.c_str());
    if (active) ui::DrawIcon(Icon::Check, {a.x + 180, a.y + 18}, 13, theme::colour::Green());
  }
  const bool noProfiles = shownProfiles == 0;
  if (noProfiles) {
    ui::TextAt({o.x + 18, o.y + 110}, theme::GetFonts().body, theme::colour::Text3(),
               "No profiles yet");
  }
  // The empty-state line and the save button used to be drawn on the same row.
  At(o, 18, noProfiles ? 126 : 104 + shownProfiles * 42 + 6);
  if (ui::GlassButton("prof_save", "Save current", {200, 32}, false, false)) {
    if (actions.onSaveProfile) actions.onSaveProfile();
  }
  DL()->AddLine({o.x + 232, o.y + 78}, {o.x + 232, o.y + kSize.y - 24},
                IM_COL32(255, 255, 255, 20));

  // The chips are the groups the catalogue actually carries. The old fixed set ("New", "HUD",
  // "Server", "Mechanic") matched no group name, so selecting one filtered nothing at all.
  std::vector<std::string> groups;
  for (const MenuModuleRow &m : s.modules) {
    if (m.groupName.empty()) continue;
    if (std::find(groups.begin(), groups.end(), m.groupName) != groups.end()) continue;
    groups.push_back(m.groupName);
  }
  // Every group gets a chip, in a horizontally scrollable strip. The old code broke out after four
  // groups, so a catalogue with more categories hid the rest behind a filter that could not be
  // selected. The strip is bounded so it never runs under the search field and the two toggles.
  const float chipsWidth = kSize.x - 18 - 230 - 92 - 96 - 12 - 256;
  At(o, 256, 78);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 6.0f);
  ImGui::BeginChild("##groupchips", ImVec2(chipsWidth, 40), false,
                    ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoBackground);
  const bool allSelected = s.group.empty();
  if (ui::Chip("All", allSelected)) s.group.clear();
  ImGui::SameLine(0, 6);
  for (const std::string &g : groups) {
    std::string label = g.substr(0, g.find(' '));
    if (label.size() > 9) label.resize(9);
    if (ui::Chip(label.c_str(), s.group == g)) s.group = (s.group == g) ? std::string() : g;
    ImGui::SameLine(0, 6);
  }
  ImGui::EndChild();
  ImGui::PopStyleVar(2);
  At(o, kSize.x - 18 - 230, 74);
  ui::SearchField("##search", s.search, sizeof s.search, 230, "Search modules");
  At(o, kSize.x - 18 - 230 - 92, 74);
  if (ui::GlassButton("favonly", "Favs", {80, 36}, false, s.favoritesOnly)) {
    s.favoritesOnly = !s.favoritesOnly;
  }
  At(o, kSize.x - 18 - 230 - 92 - 96, 74);
  if (ui::GlassButton("availonly", "Ready only", {84, 36}, false, s.availableOnly)) {
    s.availableOnly = !s.availableOnly;
  }

  const std::vector<int> rows = VisibleModuleIndices(
      s.modules, MenuFilter{std::string(s.search), s.favoritesOnly, s.group, s.availableOnly});

  DrawLastWorld(o, s); // the right-hand column: the space the grid never used

  if (rows.empty()) {
    const char *msg = s.modules.empty()
                          ? (s.emptyReason.empty() ? "No modules available" : s.emptyReason.c_str())
                          : "No modules match the search";
    ui::TextAt({o.x + 256 + 214 * 0.5f, o.y + 300}, theme::GetFonts().title,
               theme::colour::Text2(), msg, true);
  } else {
    // A two-column card grid, the pack's card geometry (214x158, 12px gutter), inside a scrolling
    // child. The grid used to stop at the panel's bottom edge and drop every module past the first
    // six, so most of the catalogue could not be reached at all. The scrollbar is wide enough for a
    // finger, and the child also scrolls with the wheel and with controller navigation.
    const float cardW = 214, cardH = 158, gutter = 12, scrollbar = 22;
    const ImVec2 gridPos{o.x + 250, o.y + 124};
    const ImVec2 gridSize{2 * cardW + gutter + scrollbar + 6, kSize.y - 124 - 18};
    ImGui::SetCursorScreenPos(gridPos);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, scrollbar);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, IM_COL32(255, 255, 255, 10));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, theme::colour::Blue());
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, theme::colour::BlueLight());
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, theme::colour::BlueLight());
    ImGui::BeginChild("##modgrid", gridSize, false, ImGuiWindowFlags_NoBackground);
    // A finger drag scrolls the grid. ImGui only scrolls on the wheel by default, so dragging the
    // list did nothing on a phone; this maps a drag on empty grid space to scroll movement. A drag
    // that started on a button leaves that button active, so it is not mistaken for a scroll.
    if (ImGui::IsWindowHovered() && ImGui::IsMouseDragging(0) && !ImGui::IsAnyItemActive()) {
      // Clamp to the scroll range: an unclamped SetScrollY overshoots past the top/bottom and
      // springs back, and a finger landing on empty padding near a card would fling the list.
      ImGui::SetScrollY(
          std::clamp(ImGui::GetScrollY() - ImGui::GetIO().MouseDelta.y, 0.0f, ImGui::GetScrollMaxY()));
    }
    const float scrollY = ImGui::GetScrollY();
    const float clipTop = gridPos.y, clipBottom = gridPos.y + gridSize.y;
    for (std::size_t n = 0; n < rows.size(); ++n) {
      const int col = static_cast<int>(n) % 2;
      const int line = static_cast<int>(n) / 2;
      const ImVec2 a{gridPos.x + col * (cardW + gutter), gridPos.y + line * (cardH + gutter) - scrollY};
      const ImVec2 b{a.x + cardW, a.y + cardH};
      if (b.y < clipTop - 4 || a.y > clipBottom + 4) continue; // off screen: no work, no widgets
      MenuModuleRow &m = s.modules[static_cast<std::size_t>(rows[n])];
      const bool unavailable = !m.unavailableReason.empty();

      ui::Glass(a, b, CornerRadius(), true);
      const ImVec2 ic{(a.x + b.x) * 0.5f, a.y + 42};
      DL()->AddRectFilled({ic.x - 26, ic.y - 26}, {ic.x + 26, ic.y + 26}, IM_COL32(74, 120, 255, 46),
                          14);
      DL()->AddRect({ic.x - 26, ic.y - 26}, {ic.x + 26, ic.y + 26}, IM_COL32(74, 120, 255, 140), 14);
      ui::DrawIcon(Icon::Puzzle, ic, 26, IM_COL32(140, 175, 255, 255));

      ui::TextAt({ic.x, a.y + 88}, theme::GetFonts().title, theme::colour::Text(), m.name.c_str(), true);
      if (unavailable) {
        ui::TextAt({ic.x, a.y + 106}, theme::GetFonts().body, theme::colour::Orange(), "Unavailable",
                   true);
      }

      char openId[64], favId[64], toggleId[64];
      std::snprintf(openId, sizeof openId, "open_%d", rows[n]);
      std::snprintf(favId, sizeof favId, "fav_%d", rows[n]);
      std::snprintf(toggleId, sizeof toggleId, "mod_on_%d", rows[n]);

      static const Icon slidersIcon = Icon::Sliders;
      ImGui::SetCursorScreenPos({a.x + 14, a.y + 110});
      if (ui::GlassButton(openId, "OPTIONS", {cardW - 28 - 52, 32}, false, false, &slidersIcon)) {
        s.settingsModule = rows[n];
        s.moduleSettingsOpen = true;
      }
      ImGui::SetCursorScreenPos({b.x - 14 - 40, a.y + 115});
      bool enabled = m.enabled;
      if (ui::Toggle(toggleId, &enabled, !unavailable)) {
        ApplyModuleToggle(s, m, enabled, actions);
      }
      static const Icon starIcon = Icon::Star;
      ImGui::SetCursorScreenPos({b.x - 30, a.y + 6});
      if (ui::GlassButton(favId, nullptr, {24, 24}, false, m.favorite, &starIcon)) {
        if (actions.onToggleFavorite) actions.onToggleFavorite(m.stableKey);
      }
      if (unavailable) DL()->AddRectFilled(a, b, IM_COL32(4, 9, 28, 90), 16);
    }
    // Tell ImGui how tall the content is, so the scroll range covers every row.
    const int lineCount = (static_cast<int>(rows.size()) + 1) / 2;
    ImGui::SetCursorScreenPos({gridPos.x, gridPos.y + lineCount * (cardH + gutter) - scrollY});
    ImGui::Dummy(ImVec2(1, 1));
    ImGui::EndChild();
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar(2);
  }

  if (s.moduleSettingsOpen) {
    // An overlay needs its own window. A child's draw list is rendered after its parent's, so the
    // options panel drawn into the menu's own list was painted *under* the module grid and the
    // cards read straight through it. As a window it also swallows the taps meant for the grid.
    ImGui::SetCursorScreenPos({0, 0});
    ImGui::BeginChild("##modoptions", display, false,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar |
                          ImGuiWindowFlags_NoScrollWithMouse);
    ModuleSettingsPanel(o, display, s, actions);
    ImGui::EndChild();
  }
}

// ---- Replay -----------------------------------------------------------------------------------
std::string HumanSize(std::uint64_t bytes) {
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

/**
 * The recorder's own state, read once per frame. The tab owns no recording state: the recorder
 * lives in the game process for the whole session, so a value cached here would be a copy that
 * could disagree with the file being written.
 */
void RefreshReplay(MenuState &s) {
  const auto status = pl::replay::ReadReplayRuntimeStatus();
  s.replayRecording = status.state == "recording";
  s.replayState = status.state;
  s.replayDirectory = status.directory;
  s.replayPackets = status.accepted;
  s.replayBytes = status.bytes;
  if (status.state == "failed") {
    s.replayDetail = status.lastError.empty() ? "the recorder reported a failure" : status.lastError;
  } else if (!status.lastFile.empty()) {
    s.replayDetail = status.lastFile;
  } else if (!status.configured) {
    s.replayDetail = "The launcher did not leave a recording note for this launch";
  } else {
    s.replayDetail.clear();
  }
  // A command's answer arrives on the pump thread, so it is shown once as a toast rather than
  // polled into a label that would look like state.
  if (status.replySeq != s.replayReplySeq) {
    s.replayReplySeq = status.replySeq;
    if (!status.reply.empty()) {
      s.toast = status.reply;
      s.toastTimer = 4.0f;
    }
  }
  s.replayListRefresh -= ImGui::GetIO().DeltaTime;
  if (s.replayListRefresh <= 0.0f) {
    s.replayRows = pl::replay::ListReplayRecordings();
    s.replayListRefresh = 1.5f;
  }
}

void LoadReplayIntoModel(MenuState &s, const std::string &name, const std::string &path) {
  s.replaySelected = name;
  s.replayPlayAccum = 0.0f;
  pl::replay::Crpl2ReadResult read;
  std::string readError;
  if (pl::replay::ReadCrpl2File(path, read, readError)) {
    s.replayUi.LoadFromResult(name, read, readError);
  } else {
    s.replayUi.SetError(name, readError.empty() ? "Could not read the recording" : readError);
  }
}

void ReplayTab(ImVec2 o, MenuState &s) {
  RefreshReplay(s);
  // The device layer owns the game side; the model calls it on every seek and advance.
  s.replayUi.SetPlaybackHook(s.replayDispatch);

  // A stop leaves the file it wrote in replayDetail: select it so the next tap is Play.
  if (s.replayWasRecording && !s.replayRecording && !s.replayDetail.empty() &&
      s.replayState != "failed") {
    const std::string &path = s.replayDetail;
    const std::size_t slash = path.find_last_of('/');
    LoadReplayIntoModel(s, slash == std::string::npos ? path : path.substr(slash + 1), path);
  }
  s.replayWasRecording = s.replayRecording;

  // While a recording plays, advance its position from real time at 20 ticks per second. The model
  // owns the clamp and the finish transition.
  if (s.replayUi.state() == pl::replay::ReplayUiState::Playing) {
    s.replayPlayAccum += ImGui::GetIO().DeltaTime * 20.0f;
    const std::uint64_t ticks = static_cast<std::uint64_t>(s.replayPlayAccum);
    if (ticks > 0) {
      s.replayPlayAccum -= static_cast<float>(ticks);
      s.replayUi.Advance(ticks);
    }
  }

  const ImVec2 l{o.x + 28, o.y + 84};
  const float lw = 600;
  ui::Glass(l, {l.x + lw, o.y + kSize.y - 28}, CornerRadius(), false);
  const ImVec2 r{l.x + lw + 24, l.y};
  ui::Glass(r, {o.x + kSize.x - 28, o.y + kSize.y - 28}, CornerRadius(), false);

  Title(l, 22, 30, "Recordings");
  ImGui::SetCursorScreenPos({l.x + lw - 198, l.y + 14});
  const bool pressed = ui::PrimaryButton("rec", s.replayRecording ? "Stop recording" : "Start recording",
                                         {180, 32}, s.replayRecording ? Tone::Red : Tone::Green);
  if (pressed) {
    // The recorder is driven by the same path a chat command uses, so the two cannot disagree
    // about what "start" means.
    pl::replay::RunReplayCommand(s.replayRecording ? "/replay stop" : "/replay start");
    s.replayListRefresh = 0.0f;
  }

  const ImVec2 listPos{l.x + 14, l.y + 62};
  const ImVec2 listSize{lw - 28, o.y + kSize.y - 28 - listPos.y - 14};
  ImGui::SetCursorScreenPos(listPos);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 8));
  ImGui::BeginChild("##recordings", listSize, false, ImGuiWindowFlags_NoBackground);
  if (s.replayRows.empty()) {
    ui::TextAt({listPos.x + 8, listPos.y + 8}, theme::GetFonts().body, theme::colour::Text2(),
               s.replayDirectory.empty()
                   ? "No recordings folder was configured for this launch."
                   : "No recordings yet. Start one, play, then stop it.");
  }
  for (const std::string &row : s.replayRows) {
    ImGui::PushID(row.c_str());
    const float rowY = ImGui::GetCursorScreenPos().y;
    const bool selected = s.replaySelected == row;
    // The row is a button: a tap selects the recording and loads it into the playback model.
    ImGui::SetCursorScreenPos({listPos.x + 6, rowY});
    if (ImGui::InvisibleButton("sel", {listSize.x - 200, 30})) {
      LoadReplayIntoModel(s, row, s.replayDirectory.empty() ? row : s.replayDirectory + "/" + row);
    }
    ui::TextAt({listPos.x + 10, rowY + 6}, theme::GetFonts().bodyMedium,
               selected ? theme::colour::Green() : theme::colour::Text(), row.c_str());
    // Each row can be deleted, with an in-place confirm so a stray tap cannot erase a recording. The
    // recorder has no playback or export yet, so delete is the only management action offered.
    const bool confirming = s.replayPendingDelete == row;
    if (confirming) {
      ImGui::SetCursorScreenPos({listPos.x + listSize.x - 190, rowY + 3});
      if (ui::GlassButton("delok", "Delete", {80, 24}, true)) {
        pl::replay::DeleteReplayRecording(row);
        s.replayPendingDelete.clear();
        s.replayListRefresh = 0.0f;
      }
      ImGui::SetCursorScreenPos({listPos.x + listSize.x - 104, rowY + 3});
      if (ui::GlassButton("delno", "Cancel", {84, 24}, false)) {
        s.replayPendingDelete.clear();
      }
    } else {
      ImGui::SetCursorScreenPos({listPos.x + listSize.x - 104, rowY + 3});
      if (ui::GlassButton("del", "Delete", {84, 24}, true)) {
        s.replayPendingDelete = row;
      }
    }
    // Reset to the row top: the buttons move the cursor, and the fixed 30px advance keeps rows
    // aligned whether or not a row is in its confirm state.
    ImGui::SetCursorScreenPos({listPos.x + 10, rowY});
    ImGui::Dummy({listSize.x - 20, 30});
    ImGui::PopID();
  }
  ImGui::EndChild();
  ImGui::PopStyleVar();

  const float rw = o.x + kSize.x - 28 - r.x - 44;
  if (s.replayUi.loaded()) {
    Title(r, 22, 30, "Playback");
    const pl::replay::ReplayUiInfo &info = s.replayUi.info();
    ui::TextAt({r.x + 22, r.y + 74}, theme::GetFonts().bodyMedium, theme::colour::Text(),
               info.name.c_str());
    ImGui::SetCursorScreenPos({r.x + 22, r.y + 96});
    ImGui::PushTextWrapPos(r.x + 22 + rw);
    ImGui::PushStyleColor(ImGuiCol_Text, theme::colour::Text3());
    ImGui::TextUnformatted(s.replayUi.MetadataText().c_str());
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();

    const float by = r.y + 150;
    const bool playing = s.replayUi.state() == pl::replay::ReplayUiState::Playing;
    ImGui::SetCursorScreenPos({r.x + 22, by});
    if (ui::GlassButton("rp_play", playing ? "Pause" : "Play", {92, 30}, false, playing)) {
      if (playing) {
        s.replayUi.Pause();
      } else {
        s.replayUi.Play();
      }
    }
    ImGui::SetCursorScreenPos({r.x + 122, by});
    if (ui::GlassButton("rp_stop", "Stop", {72, 30}, false, false)) {
      s.replayUi.Stop();
      s.replayPlayAccum = 0.0f;
    }

    const std::uint64_t first = info.firstTick;
    const std::uint64_t duration = s.replayUi.durationTicks();
    float fraction = duration == 0
                         ? 0.0f
                         : static_cast<float>(s.replayUi.position() - first) /
                               static_cast<float>(duration);
    ImGui::SetCursorScreenPos({r.x + 22, by + 44});
    if (ui::Slider("rp_seek", &fraction, 0.0f, 1.0f, rw)) {
      s.replayUi.Seek(first +
                      static_cast<std::uint64_t>(fraction * static_cast<float>(duration)));
    }

    ui::TextAt({r.x + 22, by + 84}, theme::GetFonts().body, theme::colour::Text2(),
               s.replayUi.StatusText().c_str());
    ImGui::SetCursorScreenPos({r.x + 22, by + 112});
    ImGui::PushTextWrapPos(r.x + 22 + rw);
    ImGui::PushStyleColor(ImGuiCol_Text, theme::colour::Text3());
    ImGui::TextUnformatted(s.replayDispatch
                               ? "Seeking and playing dispatch to the game."
                               : "Seeking previews the timeline. Playback dispatches to the game "
                                 "once the world seam is ready.");
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();

    const pl::replay::Crpl2Playback *playback = s.replayUi.playback();
    if (playback != nullptr && playback->bookmarkCount() > 0) {
      ui::TextAt({r.x + 22, by + 142}, theme::GetFonts().bodyMedium, theme::colour::Text3(),
                 "Bookmarks");
      ImGui::SetCursorScreenPos({r.x + 22, by + 162});
      ImGui::BeginChild("rp_bookmarks", {rw, 84}, false);
      const auto &bookmarks = playback->bookmarks();
      for (std::size_t i = 0; i < bookmarks.size(); ++i) {
        const auto &bookmark = bookmarks[i];
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::InvisibleButton("bm", {rw - 12, 22})) {
          s.replayUi.Seek(bookmark.tick);
        }
        const std::string label =
            pl::replay::ReplayUiModel::FormatTicks(bookmark.tick - info.firstTick) + "  " +
            bookmark.name;
        ui::TextAt({ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().y - 19},
                   theme::GetFonts().body, theme::colour::Text(), label.c_str());
        ImGui::PopID();
      }
      ImGui::EndChild();
    }
    return;
  }
  Title(r, 22, 30, "This session");
  const char *state = s.replayState.empty() ? "idle" : s.replayState.c_str();
  ui::TextAt({r.x + 22, r.y + 76}, theme::GetFonts().body, theme::colour::Text2(), "State");
  ui::TextAt({r.x + 22, r.y + 94}, theme::GetFonts().bodyMedium,
             s.replayRecording ? theme::colour::Red() : theme::colour::Text(), state);
  ui::TextAt({r.x + 22, r.y + 136}, theme::GetFonts().body, theme::colour::Text2(), "Captured");
  const std::string captured = std::to_string(s.replayPackets) + " packets, " +
                               HumanSize(s.replayBytes);
  ui::TextAt({r.x + 22, r.y + 154}, theme::GetFonts().bodyMedium, theme::colour::Text(),
             captured.c_str());
  ui::TextAt({r.x + 22, r.y + 196}, theme::GetFonts().body, theme::colour::Text2(), "Last file");
  ui::TextAt({r.x + 22, r.y + 214}, theme::GetFonts().body, theme::colour::Text3(),
             s.replayDetail.empty() ? "None" : s.replayDetail.c_str());
  ui::TextAt({r.x + 22, r.y + 262}, theme::GetFonts().body, theme::colour::Text2(), "Folder");
  ui::TextAt({r.x + 22, r.y + 280}, theme::GetFonts().body, theme::colour::Text3(),
             s.replayDirectory.empty() ? "Not configured" : s.replayDirectory.c_str());
  ImGui::SetCursorScreenPos({r.x + 22, r.y + 320});
  ImGui::PushTextWrapPos(r.x + 22 + rw);
  ImGui::PushStyleColor(ImGuiCol_Text, theme::colour::Text3());
  ImGui::TextUnformatted("Type /replay start or /replay stop in chat; the command never reaches "
                         "the server. Auto-record on join is a launcher setting.");
  ImGui::PopStyleColor();
  ImGui::PopTextWrapPos();
}

// ---- Cosmetics --------------------------------------------------------------------------------
const char *CosmeticCategoryLabel(const std::string &category) {
  if (category == "cape") return "Cape";
  if (category == "pet") return "Pet";
  return "Accessory";
}

void StudioTab(ImVec2 o, MenuState &s, const MenuActions &actions) {
  const ImVec2 l{o.x + 28, o.y + 84};
  ui::Glass(l, {l.x + 300, o.y + kSize.y - 28}, CornerRadius(), false);
  Title(l, 22, 30, "Equipped");

  // Live studio stage: a GLES3 procedural figure rendered off-screen and shown here. It orbits
  // with a drag, zooms with the wheel and falls back to a text notice when the GL objects cannot
  // be created on this build.
  const ImVec2 stageA{l.x + 22, l.y + 54}, stageB{l.x + 278, l.y + 268};
  ui::Glass(stageA, stageB, CornerRadius(), false);
  const unsigned int previewTex =
      preview::RenderStudioCharacter(s.studioYawDeg, s.studioPitchDeg, s.studioZoom);
  if (previewTex != 0) {
    ImGui::SetCursorScreenPos({l.x + 58, l.y + 62});
    // The FBO's first row is the bottom of the drawn scene, so V runs bottom-up; present it the
    // right way up by reading the texture from V = 1 at the top to V = 0 at the bottom.
    ImGui::Image(static_cast<ImTextureID>(previewTex), ImVec2(184, 200), ImVec2(0, 1), ImVec2(1, 0));
    if (ImGui::IsItemHovered()) {
      const ImVec2 d = ImGui::GetIO().MouseDelta;
      if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        s.studioYawDeg += d.x * 0.45f;
        s.studioPitchDeg = std::clamp(s.studioPitchDeg - d.y * 0.45f, -70.0f, 70.0f);
      }
      const float wheel = ImGui::GetIO().MouseWheel;
      if (wheel != 0.0f) {
        s.studioZoom = std::clamp(s.studioZoom * (1.0f + wheel * 0.12f), 0.6f, 2.2f);
      }
    }
    ui::TextAt({l.x + 44, l.y + 276}, theme::GetFonts().body, theme::colour::Text3(),
               "Drag to rotate  ·  scroll to zoom");
  } else {
    ui::TextAt({l.x + 40, l.y + 152}, theme::GetFonts().body, theme::colour::Text3(),
               "Character preview is not available on this build.");
  }

  const MenuCosmeticRow *cape = nullptr;
  const MenuCosmeticRow *accessory = nullptr;
  const MenuCosmeticRow *pet = nullptr;
  for (const MenuCosmeticRow &c : s.cosmetics) {
    if (!c.equipped) continue;
    if (c.category == "cape") cape = &c;
    else if (c.category == "pet") pet = &c;
    else accessory = &c;
  }
  auto equippedRow = [&](float y, const char *label, const MenuCosmeticRow *row) {
    ui::TextAt({l.x + 22, l.y + y}, theme::GetFonts().body, theme::colour::Text2(), label);
    ui::TextAt({l.x + 22, l.y + y + 18}, theme::GetFonts().bodyMedium, theme::colour::Text(),
               row != nullptr ? row->name.c_str() : "None");
  };
  equippedRow(300, "Cape", cape);
  equippedRow(340, "Accessory", accessory);
  equippedRow(380, "Pet", pet);
  ui::TextAt({l.x + 22, l.y + 424}, theme::GetFonts().body, theme::colour::Text3(),
             "Equipped cosmetics are applied live and saved on this device.");

  // Catalogue: every cosmetic the launcher knows, filterable, with a real equip toggle. This
  // replaces the old "preview renders here" placeholder, which had no data and no action.
  const float gx = l.x + 324;
  ImGui::SetCursorScreenPos({gx, l.y});
  static const char *cats[] = {"All", "Capes", "Accessories", "Pets"};
  for (int i = 0; i < 4; ++i) {
    if (ui::Chip(cats[i], s.cosmeticCategory == i)) s.cosmeticCategory = i;
    ImGui::SameLine(0, 6);
  }

  const ImVec2 listPos{gx, l.y + 44};
  const ImVec2 listSize{o.x + kSize.x - 28 - gx, o.y + kSize.y - 28 - listPos.y};
  ImGui::SetCursorScreenPos(listPos);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 18.0f);
  ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, IM_COL32(255, 255, 255, 10));
  ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, theme::colour::Blue());
  ImGui::BeginChild("##cosmetics", listSize, false, ImGuiWindowFlags_NoBackground);

  std::vector<int> shown;
  for (int i = 0; i < static_cast<int>(s.cosmetics.size()); ++i) {
    const std::string &cat = s.cosmetics[static_cast<std::size_t>(i)].category;
    if (s.cosmeticCategory == 1 && cat != "cape") continue;
    if (s.cosmeticCategory == 2 && cat != "accessory") continue;
    if (s.cosmeticCategory == 3 && cat != "pet") continue;
    shown.push_back(i);
  }

  constexpr float rowH = 56.0f;
  if (shown.empty()) {
    ImGui::PushFont(theme::GetFonts().body);
    ImGui::PushStyleColor(ImGuiCol_Text, theme::colour::Text3());
    ImGui::SetCursorPos({8, 8});
    ImGui::TextUnformatted("No cosmetics in this category yet.");
    ImGui::PopStyleColor();
    ImGui::PopFont();
  }
  for (int n = 0; n < static_cast<int>(shown.size()); ++n) {
    const int idx = shown[static_cast<std::size_t>(n)];
    MenuCosmeticRow &c = s.cosmetics[static_cast<std::size_t>(idx)];
    ImGui::SetCursorPos({0, n * rowH});
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const ImVec2 b{a.x + listSize.x - 24, a.y + rowH - 8};
    ui::Glass(a, b, CornerRadius(), false);
    ui::TextAt({a.x + 14, a.y + 18}, theme::GetFonts().bodyMedium, theme::colour::Text(),
               c.name.c_str());
    ui::TextAt({a.x + 14, a.y + 37}, theme::GetFonts().body, theme::colour::Text3(),
               CosmeticCategoryLabel(c.category));
    ImGui::SetCursorPos({listSize.x - 24 - 112, n * rowH + 11});
    char id[96];
    std::snprintf(id, sizeof id, "cos_%d", idx);
    if (c.equipped) {
      if (ui::GlassButton(id, "EQUIPPED", {96, 32}, false, true) && actions.onToggleCosmetic) {
        actions.onToggleCosmetic(c.stableKey);
      }
    } else if (ui::PrimaryButton(id, "EQUIP", {96, 32}, Tone::Green) && actions.onToggleCosmetic) {
      actions.onToggleCosmetic(c.stableKey);
    }
  }
  ImGui::SetCursorPos({0, static_cast<float>(shown.size()) * rowH});
  ImGui::Dummy(ImVec2(1, 1));
  ImGui::EndChild();
  ImGui::PopStyleColor(2);
  ImGui::PopStyleVar(2);
}

// ---- Controller -------------------------------------------------------------------------------
void ControllerTab(ImVec2 o, MenuState &s, const MenuActions &a) {
  const float cw = (kSize.x - 84) * 0.5f;
  const ImVec2 l{o.x + 28, o.y + 84}, r{l.x + cw + 28, l.y};
  ui::Glass(l, {l.x + cw, o.y + kSize.y - 28}, CornerRadius(), false);
  ui::Glass(r, {r.x + cw, o.y + kSize.y - 28}, CornerRadius(), false);

  Title(l, 22, 30, "Controller");
  ui::TextAt({l.x + 22, l.y + 82}, theme::GetFonts().body, theme::colour::Text2(), "Status");
  ImGui::SetCursorScreenPos({l.x + 22, l.y + 102});
  // Report the real pad state. This used to hardcode "Connected" in green, so a player with no pad
  // was told one was attached.
  ui::StatusLabel(s.controllerConnected ? "Connected" : "Disconnected",
                  s.controllerConnected ? theme::colour::Green() : theme::colour::Text3());
  ui::TextAt({l.x + 22, l.y + 136}, theme::GetFonts().body, theme::colour::Text2(),
             "Active profile");
  if (s.controllerProfiles.empty()) {
    // The launcher has not sent the list yet; show the name it did send rather than an empty box.
    ui::TextAt({l.x + 22, l.y + 158}, theme::GetFonts().title, theme::colour::Text(),
               s.controllerName.empty() ? "Default" : s.controllerName.c_str());
  } else {
    std::vector<const char *> names;
    names.reserve(s.controllerProfiles.size());
    for (const auto &name : s.controllerProfiles) names.push_back(name.c_str());
    if (s.controllerProfileIndex < 0 ||
        s.controllerProfileIndex >= static_cast<int>(names.size())) {
      s.controllerProfileIndex = 0;
    }
    ImGui::SetCursorScreenPos({l.x + 22, l.y + 152});
    int picked = s.controllerProfileIndex;
    if (ui::Dropdown("ctrl_profile", names.data(), static_cast<int>(names.size()), &picked,
                     cw - 44) &&
        picked != s.controllerProfileIndex) {
      s.controllerProfileIndex = picked;
      s.controllerName = s.controllerProfiles[static_cast<std::size_t>(picked)];
      if (a.onSetControllerProfile) a.onSetControllerProfile(s.controllerName);
    }
    ui::TextAt({l.x + 22, l.y + 202}, theme::GetFonts().body, theme::colour::Text3(),
               "The choice is saved for this instance.");
  }

  Title(r, 22, 30, "Controls");
  struct Row {
    const char *key;
    const char *action;
  } rows[] = {{"D-pad / Left stick", "Move the highlight"},
              {"A / Cross", "Press the highlighted control"},
              {"B / Circle / Start", "Close the menu"},
              {"L1 / R1", "Previous or next tab"}};
  for (int i = 0; i < 4; ++i) {
    ui::TextAt({r.x + 22, r.y + 84 + i * 44}, theme::GetFonts().bodyMedium, theme::colour::Text(),
               rows[i].key);
    ui::TextAt({r.x + 22, r.y + 102 + i * 44}, theme::GetFonts().body, theme::colour::Text3(),
               rows[i].action);
  }
  ui::TextAt({r.x + 22, r.y + 276}, theme::GetFonts().body, theme::colour::Text3(),
             "Remaps, deadzones and rumble live in the launcher's Controller settings, so a "
             "profile stays with its instance.");
}

// ---- Voice ------------------------------------------------------------------------------------
// Only the controls with a real backend are interactive: the master switch starts/stops the
// proximity voice module (the launcher owns consent and the RECORD_AUDIO request), the mic toggle
// is the module's mic-enable flag, and the two sliders map to the saved volume percent and range.
// Push-to-talk, noise suppression and device selection have no backend in this build, so they are
// stated as unavailable rather than drawn as switches that would do nothing.
void VoiceTab(ImVec2 o, MenuState &s, const MenuActions &actions) {
  const float cw = (kSize.x - 84) * 0.5f;
  const ImVec2 l{o.x + 28, o.y + 84}, r{l.x + cw + 28, l.y};
  ui::Glass(l, {l.x + cw, o.y + kSize.y - 28}, CornerRadius(), false);
  ui::Glass(r, {r.x + cw, o.y + kSize.y - 28}, CornerRadius(), false);
  const float iw = cw - 44;

  Title(l, 22, 30, "Connection");
  ui::TextAt({l.x + 22, l.y + 76}, theme::GetFonts().body, theme::colour::Text(), "Voice chat");
  ui::TextAt({l.x + 22, l.y + 94}, theme::GetFonts().body, theme::colour::Text2(),
             "Hear and speak to players near you");
  ImGui::SetCursorScreenPos({l.x + 22 + iw - 40, l.y + 65});
  if (ui::Toggle("voice_on", &s.voiceEnabled) && actions.onSetVoiceEnabled) {
    actions.onSetVoiceEnabled(s.voiceEnabled);
  }
  // The mic toggle only means something while voice is running; a disabled toggle renders greyed.
  ui::TextAt({l.x + 22, l.y + 152}, theme::GetFonts().body, theme::colour::Text(), "Microphone");
  ui::TextAt({l.x + 22, l.y + 170}, theme::GetFonts().body, theme::colour::Text2(),
             "Transmit your voice (off = listen only)");
  ImGui::SetCursorScreenPos({l.x + 22 + iw - 40, l.y + 141});
  if (ui::Toggle("voice_mic", &s.voiceMicEnabled, s.voiceEnabled) && actions.onSetVoiceConfig) {
    actions.onSetVoiceConfig("mic", s.voiceMicEnabled ? "true" : "false");
  }

  Title(r, 22, 30, "Audio");
  ui::TextAt({r.x + 22, r.y + 76}, theme::GetFonts().body, theme::colour::Text(), "Output volume");
  ImGui::SetCursorScreenPos({r.x + 22, r.y + 94});
  ImGui::PushItemWidth(iw);
  if (ui::Slider("voice_vol", &s.outVol, 0, 1, iw) && actions.onSetVoiceConfig) {
    actions.onSetVoiceConfig("volume", std::to_string(s.outVol));
  }
  ui::TextAt({r.x + 22, r.y + 150}, theme::GetFonts().body, theme::colour::Text(),
             "Proximity range");
  ImGui::SetCursorScreenPos({r.x + 22, r.y + 168});
  if (ui::Slider("voice_range", &s.range, 0, 1, iw) && actions.onSetVoiceConfig) {
    actions.onSetVoiceConfig("range", std::to_string(s.range));
  }
  ImGui::PopItemWidth();
  ui::TextAt({r.x + 22, r.y + 236}, theme::GetFonts().body, theme::colour::Text3(),
             "Push-to-talk, noise suppression and device selection are not available in this "
             "build.");
}

// ---- Settings ---------------------------------------------------------------------------------
// Every control on this tab used to be dead: the toggles, sliders and swatches wrote into a
// MenuState field that nothing else read, and none of it was saved. They are replaced by settings
// that act: an accent colour, a panel colour, a glass option and the text contrast, all applied to
// the menu immediately and saved by the launcher, plus the entry to the HUD layout editor.
void SettingsTab(ImVec2 o, MenuState &s, const MenuActions &actions) {
  theme::Appearance &ap = theme::GetAppearance();
  const float cw = (kSize.x - 84) * 0.5f;
  const ImVec2 l{o.x + 28, o.y + 84}, r{l.x + cw + 28, l.y};
  ui::Glass(l, {l.x + cw, o.y + kSize.y - 28}, CornerRadius(), false);
  ui::Glass(r, {r.x + cw, o.y + kSize.y - 28}, CornerRadius(), false);
  const ImFont *body = theme::GetFonts().body;
  bool changed = false;

  Title(l, 22, 30, "Appearance");

  // Accent presets. A custom colour from the maker simply selects nothing here.
  static const std::uint32_t kPresets[] = {0xF5A742, 0x4A78FF, 0x2FD36B, 0xFF5468, 0x966EFF, 0xFFFFFF};
  ImU32 presetColours[6];
  int selectedPreset = -1;
  for (int i = 0; i < 6; ++i) {
    presetColours[i] = IM_COL32((kPresets[i] >> 16) & 255, (kPresets[i] >> 8) & 255, kPresets[i] & 255, 255);
    if (kPresets[i] == ap.accentRgb) selectedPreset = i;
  }
  ui::TextAt({l.x + 22, l.y + 76}, const_cast<ImFont *>(body), theme::colour::Text(), "Accent colour");
  ImGui::SetCursorScreenPos({l.x + cw - 22 - 6 * 32, l.y + 64});
  if (ui::ColorSwatches("ac", presetColours, 6, &selectedPreset) && selectedPreset >= 0) {
    ap.accentRgb = kPresets[selectedPreset];
    changed = true;
  }

  ui::TextAt({l.x + 22, l.y + 128}, const_cast<ImFont *>(body), theme::colour::Text(), "Glassmorphism");
  ImGui::SetCursorScreenPos({l.x + cw - 62, l.y + 117});
  if (ui::Toggle("glass_on", &ap.glassOn)) changed = true;

  ui::TextAt({l.x + 22, l.y + 172}, const_cast<ImFont *>(body),
             ap.glassOn ? theme::colour::Text() : theme::colour::Text3(), "Glass intensity");
  ImGui::SetCursorScreenPos({l.x + 22, l.y + 192});
  ImGui::PushItemWidth(cw - 44);
  float glass = static_cast<float>(ap.glassPercent) / 100.0f;
  if (ui::Slider("glass_amt", &glass, 0.0f, 1.0f, cw - 44) && ap.glassOn) {
    ap.glassPercent = static_cast<int>(glass * 100.0f + 0.5f);
    changed = true;
  }
  ImGui::PopItemWidth();

  ui::TextAt({l.x + 22, l.y + 244}, const_cast<ImFont *>(body), theme::colour::Text(), "Text contrast");
  ImGui::SetCursorScreenPos({l.x + cw - 22 - 3 * 78 - 8, l.y + 232});
  static const char *kModes[] = {"Auto", "Light", "Dark"};
  if (ui::Segmented("tmode", kModes, 3, &ap.textMode, 78)) changed = true;

  ui::TextAt({l.x + 22, l.y + 286}, const_cast<ImFont *>(body), theme::colour::Text(), "Font family");
  ImGui::SetCursorScreenPos({l.x + cw - 22 - 2 * 100 - 8, l.y + 276});
  static const char *kFamilies[] = {"Default", "Minecraft"};
  if (ui::Segmented("ffam", kFamilies, 2, &ap.fontFamily, 100)) changed = true;

  const float twoButtons = (cw - 44 - 8) * 0.5f;
  ImGui::SetCursorScreenPos({l.x + 22, l.y + 316});
  if (ui::PrimaryButton("hud_edit", "Edit HUD layout", {twoButtons, 40}, Tone::Green) && actions.onEditHud) {
    actions.onEditHud();
  }
  ImGui::SetCursorScreenPos({l.x + 22 + twoButtons + 8, l.y + 316});
  if (ui::GlassButton("hud_studio", "HUD Studio", {twoButtons, 40}, false)) {
    s.hudStudioOpen = true;
  }
  ImGui::SetCursorScreenPos({l.x + 22, l.y + 372});
  if (ui::GlassButton("ap_reset", "Reset appearance", {cw - 44, 36}, true)) {
    ap = theme::Appearance{};
    changed = true;
  }
  // The panel is draggable, and a player who drags it somewhere awkward needs a way back without
  // restarting the game.
  ImGui::SetCursorScreenPos({l.x + 22, l.y + 418});
  if (ui::GlassButton("pos_reset", "Centre the panel", {cw - 44, 36}, false)) {
    s.dragOffsetX = 0.0f;
    s.dragOffsetY = 0.0f;
    s.dragVelX = 0.0f;
    s.dragVelY = 0.0f;
  }

  // Text and panel scale, saved with the appearance. A font-scale change rebuilds the atlas on the
  // next frame boundary, never mid-frame.
  ui::TextAt({l.x + 22, l.y + 466}, const_cast<ImFont *>(body), theme::colour::Text(), "Font scale");
  ImGui::SetCursorScreenPos({l.x + 22, l.y + 484});
  ImGui::PushItemWidth(cw - 44);
  if (ui::Slider("font_scale", &ap.fontScale, 0.8f, 1.4f, cw - 44)) changed = true;
  ui::TextAt({l.x + 22, l.y + 508}, const_cast<ImFont *>(body), theme::colour::Text(), "Menu scale");
  ImGui::SetCursorScreenPos({l.x + 22, l.y + 526});
  if (ui::Slider("menu_scale", &ap.menuScale, 0.75f, 1.25f, cw - 44)) changed = true;
  ImGui::PopItemWidth();

  // ---- Colour maker -------------------------------------------------------------------------
  Title(r, 22, 30, "Colour maker");
  static int target = 0; // 0 accent, 1 panel
  static const char *kTargets[] = {"Accent", "Panel"};
  ImGui::SetCursorScreenPos({r.x + 22, r.y + 70});
  ui::Segmented("ctarget", kTargets, 2, &target, 110);

  std::uint32_t &rgb = target == 0 ? ap.accentRgb : ap.panelRgb;
  static float h = 0.0f, sat = 0.0f, val = 0.0f;
  static std::uint32_t lastRgb = 0xFFFFFFFFu;
  static int lastTarget = -1;
  if (rgb != lastRgb || target != lastTarget) { // changed elsewhere (a preset, a reset): resync
    ImGui::ColorConvertRGBtoHSV(static_cast<float>((rgb >> 16) & 255) / 255.0f,
                                static_cast<float>((rgb >> 8) & 255) / 255.0f,
                                static_cast<float>(rgb & 255) / 255.0f, h, sat, val);
    lastRgb = rgb;
    lastTarget = target;
  }
  const char *sliderLabels[] = {"Hue", "Saturation", "Brightness"};
  float *channels[] = {&h, &sat, &val};
  bool colourEdited = false;
  for (int i = 0; i < 3; ++i) {
    ui::TextAt({r.x + 22, r.y + 124 + i * 56}, const_cast<ImFont *>(body), theme::colour::Text(),
               sliderLabels[i]);
    ImGui::SetCursorScreenPos({r.x + 22, r.y + 144 + i * 56});
    ImGui::PushItemWidth(cw - 44);
    char id[8];
    std::snprintf(id, sizeof id, "hsv%d", i);
    if (ui::Slider(id, channels[i], 0.0f, 1.0f, cw - 44)) colourEdited = true;
    ImGui::PopItemWidth();
  }
  if (colourEdited) {
    float rr = 0.0f, gg = 0.0f, bb = 0.0f;
    ImGui::ColorConvertHSVtoRGB(h, sat, val, rr, gg, bb);
    rgb = (static_cast<std::uint32_t>(rr * 255.0f + 0.5f) << 16) |
          (static_cast<std::uint32_t>(gg * 255.0f + 0.5f) << 8) |
          static_cast<std::uint32_t>(bb * 255.0f + 0.5f);
    lastRgb = rgb;
    changed = true;
  }

  // Preview: the swatch, its hex value, and the text colour the menu will use on this panel.
  const ImVec2 pa{r.x + 22, r.y + 292}, pb{r.x + cw - 22, r.y + 360};
  ImDrawList *d = DL();
  d->AddRectFilled(pa, pb, IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, 255), 12);
  d->AddRect(pa, pb, theme::colour::White(60), 12, 0, 1.0f);
  char hex[16];
  std::snprintf(hex, sizeof hex, "#%06X", rgb & 0xFFFFFF);
  ui::TextAt({pa.x + 16, pa.y + 14}, theme::GetFonts().bodyBold, theme::colour::Text(), hex);
  ui::TextAt({pa.x + 16, pa.y + 44}, const_cast<ImFont *>(body), theme::colour::Text2(),
             "Sample text on this panel");

  // Text shadow and corner radius, saved with the appearance like the rest of the settings.
  ui::TextAt({r.x + 22, r.y + 376}, const_cast<ImFont *>(body), theme::colour::Text(), "Text shadow");
  ImGui::SetCursorScreenPos({r.x + cw - 62, r.y + 364});
  if (ui::Toggle("tshadow", &ap.textShadow)) changed = true;

  ui::TextAt({r.x + 22, r.y + 414}, const_cast<ImFont *>(body), theme::colour::Text(), "Corner radius");
  ImGui::SetCursorScreenPos({r.x + 22, r.y + 432});
  float radius = static_cast<float>(ap.cornerRadius);
  ImGui::PushItemWidth(cw - 44);
  if (ui::Slider("corner_radius", &radius, 8.0f, 24.0f, cw - 44)) {
    ap.cornerRadius = static_cast<int>(radius + 0.5f);
    changed = true;
  }
  ImGui::PopItemWidth();

  if (changed) theme::ApplyAppearance(); // live: every token is read from the appearance
  // Save once the finger lifts, so dragging a slider does not send an event per frame.
  static bool pendingSave = false;
  if (changed) pendingSave = true;
  if (pendingSave && !ImGui::IsMouseDown(0)) {
    pendingSave = false;
    if (actions.onSetAppearance) actions.onSetAppearance(theme::EncodeAppearance());
  }
}

} // namespace

ImVec2 MenuDesignSize() { return kSize; }

void RenderMenu(MenuState &s, const MenuActions &actions, ImVec2 display) {
  if (!s.open) return;
  ImGui::SetNextWindowPos({0, 0});
  ImGui::SetNextWindowSize(display);
  // The window must never scroll. Everything inside is placed at absolute screen coordinates, so a
  // scrolled window moves the clip rect away from the controls: they stop drawing and stop
  // responding, which is what "the menu became non-functional" was.
  ImGui::SetNextWindowContentSize(display);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::Begin("##caramel", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                   ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar |
                   ImGuiWindowFlags_NoScrollWithMouse);
  // The panel is free-floating: the player can drag it by its header, and the offset is clamped so
  // the whole panel stays reachable on the display.
  // Never negative: a display smaller than the panel would otherwise place it off the top-left
  // corner, where the header (and its close button) is unreachable.
  const float baseX = std::max(0.0f, (display.x - kSize.x) * 0.5f);
  const float baseY = std::max(0.0f, (display.y - kSize.y) * 0.5f);
  const float limitX = std::max(0.0f, baseX);
  const float limitY = std::max(0.0f, baseY);
  s.dragOffsetX = std::max(-limitX, std::min(limitX, s.dragOffsetX));
  s.dragOffsetY = std::max(-limitY, std::min(limitY, s.dragOffsetY));
  // Critically-damped spring: the drawn offset eases toward the drag target so a fast drag has
  // weight and a release settles instead of snapping. The timestep is clamped so a stalled frame
  // cannot make the spring explode, and the target (not the visual offset) is what is clamped to
  // the display above, so the resting panel always stays reachable.
  const float dt = std::min(ImGui::GetIO().DeltaTime, 0.05f);
  const float kStiffness = 220.0f;
  const float kDamping = 22.0f;
  s.dragVelX += ((s.dragOffsetX - s.visualDragX) * kStiffness - s.dragVelX * kDamping) * dt;
  s.dragVelY += ((s.dragOffsetY - s.visualDragY) * kStiffness - s.dragVelY * kDamping) * dt;
  s.visualDragX += s.dragVelX * dt;
  s.visualDragY += s.dragVelY * dt;
  const ImVec2 o{baseX + s.visualDragX, baseY + s.visualDragY};
  // The menu's glass panel is drawn straight over the game. There is deliberately no full-screen
  // scrim behind it: the panel is opaque enough to read against the world, and the scrim dimmed the
  // game for no benefit on a phone-sized display.
  ui::Glass(o, {o.x + kSize.x, o.y + kSize.y}, CornerRadius(), true, IM_COL32(120, 150, 255, 14));
  // The Controller tab disappears the moment the pad does, so a stale selection must not leave the
  // menu on a tab that no longer exists.
  if (!s.controllerConnected && s.tab == MenuTab::Controller) s.tab = MenuTab::Mods;
  // Controller: the shoulder buttons cycle the visible tabs.
  if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false)) {
    const int dir = ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) ? 1 : -1;
    const std::vector<MenuTab> tabs = VisibleTabs(s);
    const int n = static_cast<int>(tabs.size());
    int idx = 0;
    for (int i = 0; i < n; ++i) {
      if (tabs[static_cast<std::size_t>(i)] == s.tab) idx = i;
    }
    s.tab = tabs[static_cast<std::size_t>((idx + dir + n) % n)];
  }
  Header(o, s, actions);
  switch (s.tab) {
  case MenuTab::Mods: ModsTab(o, display, s, actions); break;
  case MenuTab::Replay: ReplayTab(o, s); break;
  case MenuTab::Cosmetics: StudioTab(o, s, actions); break;
  case MenuTab::Voice: VoiceTab(o, s, actions); break;
  case MenuTab::Controller: ControllerTab(o, s, actions); break;
  case MenuTab::Settings: SettingsTab(o, s, actions); break;
  }
  if (s.toastTimer > 0.0f) {
    s.toastTimer = std::max(0.0f, s.toastTimer - ImGui::GetIO().DeltaTime);
    const char *msg = s.toast.empty()
                          ? "Tap the replay button in the header to record"
                          : s.toast.c_str();
    ImGui::PushFont(theme::GetFonts().bodyBold);
    const float tw = ImGui::CalcTextSize(msg).x;
    ImGui::PopFont();
    const float w = tw + 48.0f;
    const float x = o.x + (kSize.x - w) * 0.5f;
    const float y = o.y + kSize.y - 64.0f;
    // Fade out over the last third of a second so the notice does not vanish abruptly.
    const float a = std::min(1.0f, s.toastTimer / 0.35f);
    const int alpha = static_cast<int>(255.0f * a);
    ui::Glass({x, y}, {x + w, y + 40}, CornerRadius(), true, IM_COL32(40, 60, 120, static_cast<int>(200.0f * a)));
    ui::TextAt({x + w * 0.5f, y + 20}, theme::GetFonts().bodyBold,
               IM_COL32(255, 255, 255, alpha), msg, true);
  }
  if (s.riskWarningOpen) {
    // Same reason as the options panel: the modal must not be painted under the grid.
    ImGui::SetCursorScreenPos({0, 0});
    ImGui::BeginChild("##modrisk", display, false,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar |
                          ImGuiWindowFlags_NoScrollWithMouse);
    RiskWarningModal(o, display, s, actions);
    ImGui::EndChild();
  }
  if (s.hudStudioOpen) {
    // Same reasoning as the others: drawn in its own child so the modal is never clipped by the
    // tab content, and the scrim stays above the panel grid.
    ImGui::SetCursorScreenPos({0, 0});
    ImGui::BeginChild("##hudstudio", display, false,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar |
                          ImGuiWindowFlags_NoScrollWithMouse);
    HudStudioModal(o, display, s, actions);
    ImGui::EndChild();
  }
  ImGui::End();
  ImGui::PopStyleVar();
}

} // namespace pl::menu
