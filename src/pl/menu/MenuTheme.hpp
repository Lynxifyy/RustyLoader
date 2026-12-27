#pragma once

/**
 * @file MenuTheme.hpp
 * @brief The in-game Mod Menu's design tokens and ImGui style.
 *
 * <p>Ported from the UI pack's `imgui/src/CaramelTheme.{h,cpp}` (Lynxifyy/CaramelClient-UI-pack).
 * The pack's tokens are the same ones the launcher's Compose theme uses, so the in-game menu and the
 * launcher look like one product rather than two. Only the renderer-agnostic half of the pack is
 * used: its GLFW desktop backend has no Android path, so the backend here is ImGui's GLES3 one.
 *
 * <p>The colours are plain `ImU32`s rather than a class so a widget can blend one without an
 * allocation. Nothing here draws; it is a token table plus the one `ApplyStyle` call.
 */

#include <cstddef>
#include <cstdint>
#include <string>

#include "imgui.h"

namespace pl::menu::theme {

/**
 * What the player chose in Settings. Colours are 0xRRGGBB. Applied by {@link ApplyAppearance} and
 * saved by the launcher through {@link EncodeAppearance} / {@link DecodeAppearance}.
 */
struct Appearance {
  std::uint32_t accentRgb = 0x4A78FF; ///< Buttons, toggles, tabs.
  std::uint32_t panelRgb = 0x0C1638;  ///< The glass panel's base colour (the old fixed navy).
  int glassPercent = 40;              ///< 0 least see-through .. 100 most. Used when glassOn.
  bool glassOn = false;               ///< Off keeps the original near-opaque panel.
  int textMode = 0;                   ///< 0 auto, 1 light, 2 dark.
  float fontScale = 1.0f;             ///< 0.8 .. 1.4; a change rebuilds the font atlas next frame.
  float menuScale = 1.0f;             ///< 0.75 .. 1.25; the whole panel's on-screen size.
  int cornerRadius = 16;              ///< 8 .. 24; panels, cards and buttons.
  bool textShadow = false;            ///< Subtle dark 1px offset behind the menu's text.
  int fontFamily = 0;                 ///< 0 the launcher's default faces, 1 the alternate (Minecraft) face.
};

/** The live settings. Render thread. */
Appearance &GetAppearance();

/** Clamps the settings and refreshes the ImGui style so every token reads the new values. */
void ApplyAppearance();

/** The settings as {@code accent=RRGGBB;panel=RRGGBB;glass=N;on=0|1;text=N}. */
std::string EncodeAppearance();

/** Parses {@link EncodeAppearance}'s form into the live settings. False when it is unreadable. */
bool DecodeAppearance(const std::string &text);

/** Alpha (0-255) of the panel's base fill: near-opaque, or lower with glass on. */
int PanelAlpha();

/**
 * Whether the menu draws light text. Auto picks whichever of light and dark contrasts better with
 * the panel, allowing for how see-through the glass is.
 */
bool UsesLightText();

/** The pack's colour tokens, each named after the role it plays, not the hue it happens to be. */
namespace colour {
// The tokens that follow the player's appearance settings (accent, panel colour, text contrast) are
// declared here and defined in MenuTheme.cpp. The rest are fixed brand colours.
ImU32 Abyss();
ImU32 Navy();
ImU32 Blue();
ImU32 BlueLight();
ImU32 BlueDark();
ImU32 Text();
ImU32 Text2();
ImU32 Text3();
inline ImU32 Caramel() { return IM_COL32(245, 167, 66, 255); }
inline ImU32 Green() { return IM_COL32(47, 211, 107, 255); }
inline ImU32 GreenLight() { return IM_COL32(62, 226, 122, 255); }
inline ImU32 GreenDark() { return IM_COL32(24, 160, 80, 255); }
inline ImU32 Red() { return IM_COL32(255, 84, 104, 255); }
inline ImU32 Orange() { return IM_COL32(255, 159, 46, 255); }
inline ImU32 OnGreen() { return IM_COL32(6, 36, 18, 255); }
inline ImU32 White(int alpha) { return IM_COL32(255, 255, 255, alpha); }
} // namespace colour

/** The five font roles the pack's layout uses. A null entry means "fall back to the default font". */
struct Fonts {
  ImFont *body = nullptr;
  ImFont *bodyMedium = nullptr;
  ImFont *bodyBold = nullptr;
  ImFont *title = nullptr;
  ImFont *display = nullptr;
};

/** Which slot a face fills. */
enum class FontRole { Body, BodyMedium, BodyBold, Title, Display };

/** The loaded fonts, valid after {@link LoadFonts}. */
Fonts &GetFonts();

/**
 * Loads a face from memory into one role at {@code pixelSize}.
 *
 * <p>Memory rather than a path: the game ships no loose font files, and on Android the launcher's
 * faces live inside the APK's `res/font`, so the Java side reads the bytes and pushes them here.
 * Returns false (and leaves the role on the default font) when the data is empty or unreadable, so a
 * build with no font assets still shows a legible menu. Must run before the atlas is first built.
 */
bool AddFont(FontRole role, const void *data, int size, float pixelSize);

/**
 * @brief Registers a second face for every role under the same slot layout.
 *
 * <p>The face ({@link RebuildFontsIntoAtlas} calls it the "alternate" family, selected by
 * {@link Appearance#fontFamily}) replaces every role at its own pixel size when the player picks
 * it, leaving the default family's bytes registered for the switch back. Parking and failure rules
 * match {@link AddFont}.
 */
bool AddFontAlt(FontRole role, const void *data, int size, float pixelSize);

/**
 * Applies every face registered before an ImGui context existed.
 *
 * <p>{@link AddFont} parks a registration it cannot apply yet (the launcher registers the menu's
 * fonts from the game activity, the context is created on the first rendered frame) and this
 * replays it. {@code InitImGui} calls it immediately after creating the context, which is still
 * before the atlas is built. Safe to call at any time: without a context it does nothing.
 */
void ApplyPendingFonts();

/** How many registrations are waiting for a context. For the host test and diagnostics. */
std::size_t PendingFontCount();

/**
 * @brief True once a font-scale change needs the atlas rebuilt; cleared as it is read.
 *
 * <p>Rebuilding the atlas mid-frame is undefined, so a scale change is deferred: the launcher calls
 * this at the start of a frame (before {@code NewFrame}) and, when it returns true, rebuilds the
 * atlas and recreates the backend's GL font texture there.
 */
bool TakeFontRebuildRequest();

/**
 * @brief Rebuilds the atlas from the retained registrations at the current {@code fontScale}.
 *
 * <p>Requires a live context and at least one registered face; returns false otherwise, so a build
 * with no font assets keeps the default font and a font-scale change simply has no visible effect.
 * The caller must recreate the backend's GL font texture afterwards.
 */
bool RebuildFontsIntoAtlas();

/** Loads every role from files under {@code assetDir}; used by the host test, not on device. */
Fonts LoadFonts(const char *assetDir);

/** Applies the pack's rounding, spacing and colour scheme to the current ImGui style. */
void ApplyStyle();

} // namespace pl::menu::theme
