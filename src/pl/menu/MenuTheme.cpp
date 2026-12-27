/**
 * @file MenuTheme.cpp
 * @brief ImGui style + font loading for the in-game Mod Menu (see MenuTheme.hpp).
 */

#include "pl/menu/MenuTheme.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace pl::menu::theme {
namespace {

Fonts g_fonts;

/**
 * A face registered before the ImGui context existed.
 *
 * <p>The launcher pushes the menu's fonts from the game activity, which runs before the first frame
 * creates the context. Touching `ImGui::GetIO()` then dereferences a null context and takes the
 * whole game process down, so a registration that arrives early is parked here and replayed by
 * {@link ApplyPendingFonts} once `InitImGui` has made a context.
 */
struct PendingFont {
  FontRole role;
  const unsigned char *data;
  int size;
  float pixelSize;
  bool alt = false; ///< Belongs to the alternate family bank rather than the default one.
};

/** Session-lifetime copies of every registered face; ImGui reads them when it builds the atlas. */
std::vector<std::vector<unsigned char>> g_fontStorage;
std::vector<PendingFont> g_pendingFonts;

/**
 * A face kept for the whole session so the atlas can be rebuilt at a new scale or family without
 * the launcher re-sending the bytes. One per role; a re-registration of the same role replaces the
 * entry.
 */
struct FontRegistration {
  FontRole role;
  const unsigned char *data;
  int size;
  float basePixelSize;
};
std::vector<FontRegistration> g_registrations;
/// The alternate family's registrations, one per role, set up through {@link AddFontAlt}.
std::vector<FontRegistration> g_altRegistrations;
/// The font scale the live atlas was built at; a mismatch is what triggers a rebuild.
float g_appliedFontScale = 1.0f;
/// The family the live atlas was built with; a mismatch is what triggers a rebuild.
int g_appliedFontFamily = 0;
bool g_fontRebuildRequested = false;

void UpsertRegistration(FontRole role, const unsigned char *data, int size, float basePixelSize) {
  for (FontRegistration &r : g_registrations) {
    if (r.role == role) {
      r.data = data;
      r.size = size;
      r.basePixelSize = basePixelSize;
      return;
    }
  }
  g_registrations.push_back({role, data, size, basePixelSize});
}

void UpsertAltRegistration(FontRole role, const unsigned char *data, int size, float basePixelSize) {
  for (FontRegistration &r : g_altRegistrations) {
    if (r.role == role) {
      r.data = data;
      r.size = size;
      r.basePixelSize = basePixelSize;
      return;
    }
  }
  g_altRegistrations.push_back({role, data, size, basePixelSize});
}

/// The role a loaded pointer belongs to, so a later AddFont for the same role is a no-op.
ImFont *&SlotFor(FontRole role) {
  switch (role) {
  case FontRole::BodyMedium: return g_fonts.bodyMedium;
  case FontRole::BodyBold: return g_fonts.bodyBold;
  case FontRole::Title: return g_fonts.title;
  case FontRole::Display: return g_fonts.display;
  case FontRole::Body:
  default: return g_fonts.body;
  }
}

} // namespace

Fonts &GetFonts() { return g_fonts; }

namespace {

/**
 * Reads one face into its role. Requires a live ImGui context; every caller checks first.
 *
 * <p>The atlas is owned by the context, so adding a face after it has been built is undefined: the
 * caller must do this before the first frame. A null result means the face could not be read, which
 * is a soft failure — the widgets fall back to the default font.
 */
bool ApplyFont(FontRole role, const unsigned char *data, int size, float pixelSize) {
  ImGuiIO &io = ImGui::GetIO();
  if (io.Fonts == nullptr) return false;
  ImFontConfig config;
  config.FontDataOwnedByAtlas = false; // g_fontStorage owns the bytes for the session
  ImFont *font = io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char *>(data), size, pixelSize,
                                               &config);
  if (font == nullptr) return false;
  SlotFor(role) = font;
  if (role == FontRole::Body && io.FontDefault == nullptr) io.FontDefault = font;
  return true;
}

} // namespace

Appearance g_appearance;

bool AddFont(FontRole role, const void *data, int size, float pixelSize) {
  if (data == nullptr || size <= 0) return false;
  // Copy first: on device the caller's bytes are a JNI temporary that dies with the call, while
  // ImGui reads the face when it builds the atlas.
  const auto *bytes = static_cast<const unsigned char *>(data);
  g_fontStorage.emplace_back(bytes, bytes + size);
  const unsigned char *copy = g_fontStorage.back().data();
  UpsertRegistration(role, copy, size, pixelSize);
  if (ImGui::GetCurrentContext() == nullptr) {
    g_pendingFonts.push_back({role, copy, size, pixelSize, false});
    return true;
  }
  return ApplyFont(role, copy, size, pixelSize);
}

bool AddFontAlt(FontRole role, const void *data, int size, float pixelSize) {
  if (data == nullptr || size <= 0) return false;
  const auto *bytes = static_cast<const unsigned char *>(data);
  g_fontStorage.emplace_back(bytes, bytes + size);
  const unsigned char *copy = g_fontStorage.back().data();
  UpsertAltRegistration(role, copy, size, pixelSize);
  if (ImGui::GetCurrentContext() == nullptr) {
    g_pendingFonts.push_back({role, copy, size, pixelSize, true});
    return true;
  }
  // The alternate family only becomes the visible face through RebuildFontsIntoAtlas (which the
  // family switch triggers on the next frame boundary); a registration arriving with a live context
  // while family 0 is active must not overwrite the default face.
  if (g_appearance.fontFamily == 1) return ApplyFont(role, copy, size, pixelSize);
  return true;
}

void ApplyPendingFonts() {
  if (g_pendingFonts.empty()) return;
  if (ImGui::GetCurrentContext() == nullptr) return;
  for (const PendingFont &pending : g_pendingFonts) {
    const bool active = pending.alt ? g_appearance.fontFamily == 1 : g_appearance.fontFamily != 1;
    if (active) ApplyFont(pending.role, pending.data, pending.size, pending.pixelSize);
  }
  g_pendingFonts.clear();
}

std::size_t PendingFontCount() { return g_pendingFonts.size(); }

Fonts LoadFonts(const char *assetDir) {
  if (assetDir == nullptr || ImGui::GetCurrentContext() == nullptr) return g_fonts;
  const std::string dir(assetDir);
  auto load = [&](const char *file, float px) {
    const std::string path = dir + "/" + file;
    return ImGui::GetIO().Fonts->AddFontFromFileTTF(path.c_str(), px);
  };
  g_fonts.body = load("Inter-Medium.otf", 15.0f);
  g_fonts.bodyMedium = load("Inter-SemiBold.otf", 15.0f);
  g_fonts.bodyBold = load("Inter-Bold.otf", 13.0f);
  g_fonts.title = load("Poppins-Medium.ttf", 19.0f);
  g_fonts.display = load("Poppins-Bold.ttf", 17.0f);
  if (g_fonts.body != nullptr) ImGui::GetIO().FontDefault = g_fonts.body;
  return g_fonts;
}

// ---- Appearance ---------------------------------------------------------------------------------
namespace {


int Chan(std::uint32_t rgb, int shift) { return static_cast<int>((rgb >> shift) & 0xFFu); }

ImU32 Rgb(std::uint32_t rgb, int alpha = 255) {
  return IM_COL32(Chan(rgb, 16), Chan(rgb, 8), Chan(rgb, 0), alpha);
}

/// Moves each channel toward {@code target} (0 or 255) by {@code t} in [0, 1].
ImU32 Shift(std::uint32_t rgb, int target, float t) {
  auto mix = [&](int c) { return static_cast<int>(static_cast<float>(c) + (target - c) * t + 0.5f); };
  return IM_COL32(mix(Chan(rgb, 16)), mix(Chan(rgb, 8)), mix(Chan(rgb, 0)), 255);
}

/// WCAG relative luminance of a 0xRRGGBB colour.
float Luminance(std::uint32_t rgb) {
  auto lin = [](int c) {
    const float x = static_cast<float>(c) / 255.0f;
    return x <= 0.03928f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f);
  };
  return 0.2126f * lin(Chan(rgb, 16)) + 0.7152f * lin(Chan(rgb, 8)) + 0.0722f * lin(Chan(rgb, 0));
}

int Clamp(int v, int lo, int hi) { return std::max(lo, std::min(hi, v)); }

} // namespace

Appearance &GetAppearance() { return g_appearance; }

int PanelAlpha() {
  if (!g_appearance.glassOn) return 238; // the original frosted navy
  const float t = static_cast<float>(Clamp(g_appearance.glassPercent, 0, 100)) / 100.0f;
  return static_cast<int>(238.0f - t * (238.0f - 110.0f) + 0.5f);
}

bool UsesLightText() {
  if (g_appearance.textMode == 1) return true;
  if (g_appearance.textMode == 2) return false;
  // Auto. With the glass on the panel lets the game through, so blend the panel with a typical
  // mid-dark scene before judging it; a panel judged alone would be too optimistic.
  const float panel = Luminance(g_appearance.panelRgb);
  const float opacity = static_cast<float>(PanelAlpha()) / 255.0f;
  const float effective = opacity * panel + (1.0f - opacity) * 0.18f;
  // Light text wins while the background is darker than the point where white and black contrast
  // equally (luminance 0.179).
  return effective <= 0.179f;
}

void ApplyAppearance() {
  Appearance &a = g_appearance;
  a.accentRgb &= 0xFFFFFFu;
  a.panelRgb &= 0xFFFFFFu;
  a.glassPercent = Clamp(a.glassPercent, 0, 100);
  a.textMode = Clamp(a.textMode, 0, 2);
  a.fontScale = std::max(0.8f, std::min(1.4f, a.fontScale));
  a.menuScale = std::max(0.75f, std::min(1.25f, a.menuScale));
  a.cornerRadius = Clamp(a.cornerRadius, 8, 24);
  a.fontFamily = (a.fontFamily == 1) ? 1 : 0;
  if (std::abs(a.fontScale - g_appliedFontScale) > 0.001f ||
      a.fontFamily != g_appliedFontFamily) {
    g_fontRebuildRequested = true;
  }
  ApplyStyle(); // no-op until a context exists; the tokens themselves are read live
}

std::string EncodeAppearance() {
  char buffer[192];
  std::snprintf(buffer, sizeof buffer,
                "accent=%06X;panel=%06X;glass=%d;on=%d;text=%d;fs=%g;ms=%g;cr=%d;shd=%d;ff=%d",
                static_cast<unsigned>(g_appearance.accentRgb & 0xFFFFFFu),
                static_cast<unsigned>(g_appearance.panelRgb & 0xFFFFFFu), g_appearance.glassPercent,
                g_appearance.glassOn ? 1 : 0, g_appearance.textMode,
                static_cast<double>(g_appearance.fontScale),
                static_cast<double>(g_appearance.menuScale), g_appearance.cornerRadius,
                g_appearance.textShadow ? 1 : 0, g_appearance.fontFamily);
  return buffer;
}

bool DecodeAppearance(const std::string &text) {
  Appearance next = g_appearance;
  bool any = false;
  std::size_t pos = 0;
  while (pos < text.size()) {
    std::size_t end = text.find(';', pos);
    if (end == std::string::npos) end = text.size();
    const std::string part = text.substr(pos, end - pos);
    pos = end + 1;
    const std::size_t eq = part.find('=');
    if (eq == std::string::npos) continue;
    const std::string key = part.substr(0, eq);
    const std::string value = part.substr(eq + 1);
    char *tail = nullptr;
    if (key == "accent" || key == "panel") {
      const unsigned long v = std::strtoul(value.c_str(), &tail, 16);
      if (tail == value.c_str() || value.size() > 6) continue;
      (key == "accent" ? next.accentRgb : next.panelRgb) = static_cast<std::uint32_t>(v) & 0xFFFFFFu;
      any = true;
    } else if (key == "glass" || key == "on" || key == "text") {
      const long v = std::strtol(value.c_str(), &tail, 10);
      if (tail == value.c_str()) continue;
      if (key == "glass") next.glassPercent = static_cast<int>(v);
      if (key == "on") next.glassOn = v != 0;
      if (key == "text") next.textMode = static_cast<int>(v);
      any = true;
    } else if (key == "fs" || key == "ms") {
      char *fend = nullptr;
      const float v = std::strtof(value.c_str(), &fend);
      if (fend == value.c_str()) continue;
      (key == "fs" ? next.fontScale : next.menuScale) = v;
      any = true;
    } else if (key == "cr" || key == "shd") {
      const long v = std::strtol(value.c_str(), &tail, 10);
      if (tail == value.c_str()) continue;
      if (key == "cr") next.cornerRadius = static_cast<int>(v);
      if (key == "shd") next.textShadow = v != 0;
      any = true;
    } else if (key == "ff") {
      const long v = std::strtol(value.c_str(), &tail, 10);
      if (tail == value.c_str()) continue;
      next.fontFamily = static_cast<int>(v);
      any = true;
    }
  }
  if (!any) return false;
  g_appearance = next;
  ApplyAppearance();
  return true;
}

bool TakeFontRebuildRequest() {
  const bool requested = g_fontRebuildRequested;
  g_fontRebuildRequested = false;
  return requested;
}

bool RebuildFontsIntoAtlas() {
  if (ImGui::GetCurrentContext() == nullptr) return false;
  ImGuiIO &io = ImGui::GetIO();
  if (io.Fonts == nullptr) return false;
  // The alternate family applies when it is selected and at least one of its faces was registered;
  // otherwise (no alternate shipped) the default family is kept, which is the fail-closed case.
  const std::vector<FontRegistration> &source =
      g_appearance.fontFamily == 1 && !g_altRegistrations.empty() ? g_altRegistrations
                                                                  : g_registrations;
  if (source.empty()) return false;
  const float scale = std::max(0.8f, std::min(1.4f, g_appearance.fontScale));
  io.Fonts->Clear();
  g_fonts = Fonts{};
  io.FontDefault = nullptr;
  for (const FontRegistration &reg : source) {
    ApplyFont(reg.role, reg.data, reg.size, reg.basePixelSize * scale);
  }
  io.Fonts->Build();
  g_appliedFontScale = scale;
  g_appliedFontFamily = g_appearance.fontFamily;
  return true;
}

namespace colour {
ImU32 Navy() { return Rgb(g_appearance.panelRgb); }
ImU32 Abyss() { return Shift(g_appearance.panelRgb, 0, 0.5f); }
ImU32 Blue() { return Rgb(g_appearance.accentRgb); }
ImU32 BlueLight() { return Shift(g_appearance.accentRgb, 255, 0.12f); }
ImU32 BlueDark() { return Shift(g_appearance.accentRgb, 0, 0.18f); }
ImU32 Text() { return UsesLightText() ? IM_COL32(234, 240, 255, 255) : IM_COL32(16, 22, 40, 255); }
ImU32 Text2() { return UsesLightText() ? IM_COL32(154, 168, 208, 255) : IM_COL32(52, 64, 104, 255); }
ImU32 Text3() { return UsesLightText() ? IM_COL32(102, 116, 158, 255) : IM_COL32(86, 98, 138, 255); }
} // namespace colour


void ApplyStyle() {
  if (ImGui::GetCurrentContext() == nullptr) return;
  ImGuiStyle &s = ImGui::GetStyle();
  s.WindowRounding = 18;
  s.ChildRounding = 14;
  s.FrameRounding = 11;
  s.PopupRounding = 16;
  s.GrabRounding = 10;
  s.ScrollbarRounding = 8;
  s.WindowBorderSize = 0;
  s.ChildBorderSize = 0;
  s.FrameBorderSize = 1;
  s.PopupBorderSize = 0;
  s.WindowPadding = ImVec2(0, 0);
  s.FramePadding = ImVec2(14, 9);
  s.ItemSpacing = ImVec2(10, 10);
  s.ScrollbarSize = 6;

  ImVec4 *c = s.Colors;
  c[ImGuiCol_Text] = ImColor(colour::Text());
  c[ImGuiCol_TextDisabled] = ImColor(colour::Text3());
  c[ImGuiCol_WindowBg] = ImVec4(0, 0, 0, 0);
  c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
  c[ImGuiCol_PopupBg] = ImColor(14, 24, 58, 245);
  c[ImGuiCol_Border] = ImColor(255, 255, 255, 36);
  c[ImGuiCol_FrameBg] = ImColor(4, 9, 26, 120);
  c[ImGuiCol_FrameBgHovered] = ImColor(255, 255, 255, 20);
  {
    const ImVec4 accent = ImColor(colour::Blue());
    c[ImGuiCol_FrameBgActive] = ImVec4(accent.x, accent.y, accent.z, 0.16f);
    c[ImGuiCol_Header] = ImVec4(accent.x, accent.y, accent.z, 0.27f);
    c[ImGuiCol_HeaderHovered] = ImVec4(accent.x, accent.y, accent.z, 0.39f);
    c[ImGuiCol_HeaderActive] = ImVec4(accent.x, accent.y, accent.z, 0.51f);
    c[ImGuiCol_TextSelectedBg] = ImVec4(accent.x, accent.y, accent.z, 0.43f);
  }
  c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
  c[ImGuiCol_ScrollbarGrab] = ImColor(255, 255, 255, 70);
  c[ImGuiCol_ScrollbarGrabHovered] = ImColor(255, 255, 255, 110);
  c[ImGuiCol_ScrollbarGrabActive] = ImColor(255, 255, 255, 140);
  c[ImGuiCol_Button] = ImColor(255, 255, 255, 20);
  c[ImGuiCol_ButtonHovered] = ImColor(255, 255, 255, 36);
  c[ImGuiCol_ButtonActive] = ImColor(255, 255, 255, 50);
}

} // namespace pl::menu::theme
