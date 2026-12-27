#pragma once

/**
 * @file MenuHost.hpp
 * @brief Owns the in-game Mod Menu's ImGui context, GLES backend and frame loop.
 *
 * <p>The menu draws from the present hook (`pl::render::OnPresentBoundary`), the one point in the
 * process that is on the render thread with the game's GL context current. This class is what that
 * hook calls: it lazily creates the ImGui context on the first present where the seam is live, pumps
 * one ImGui frame per present, feeds the touch/keyboard state the launcher forwards, and renders
 * through ImGui's GLES3 backend.
 *
 * <p><b>Fail-closed.</b> {@link SetLive} is only true when the present hook is installed and a GLES
 * context is current. Until then {@link Frame} does nothing and {@link IsMenuLive} reports false, so
 * the launcher keeps the in-game menu badged rather than opening a menu that cannot draw.
 *
 * <p>All entry points are called on the render thread (from the present hook) except the input and
 * catalogue setters, which are called from the launcher thread and guarded by a mutex.
 */

#include <cstdint>
#include <string>
#include <vector>

#include "pl/menu/MenuRender.hpp"

namespace pl::menu {

/** A touch event forwarded from the launcher's view. */
struct TouchInput {
  int action = 0; // MotionEvent.ACTION_*
  float x = 0.0f;
  float y = 0.0f;
  float viewportWidth = 0.0f;
  float viewportHeight = 0.0f;
};

/** One frame's worth of input, drained by {@link Frame}. */
struct InputFrame {
  std::vector<TouchInput> touches;
  bool backPressed = false;
};

/** What a menu interaction asks the launcher to do. */
enum class MenuEventKind {
  ToggleModule,
  AcceptRisk,
  SetConfig,
  ToggleFavorite,
  Close,
  Appearance,
  EditHud,
  ToggleCosmetic,
  /** The player picked a controller profile in the Controller tab; {@code value} is its name. */
  SetControllerProfile,
  /** The player picked a mod profile in the Mods tab; {@code value} is its name. */
  SetProfile,
  /** The player asked to save the current module set as a new profile. */
  SaveProfile,
  /** The player turned proximity voice on/off; {@code value} is "true"/"false". */
  VoiceEnabled,
  /** The player changed a voice setting; {@code value} is "key=value" (mic/volume/range). */
  VoiceConfig,
  /** The player edited a HUD widget in the HUD Studio; {@code value} is the JSON payload. */
  HudConfig,
};

/** One queued interaction. For {@link MenuEventKind::SetConfig}, {@code value} is "key=value". */
struct MenuEvent {
  MenuEventKind kind = MenuEventKind::Close;
  std::string stableKey;
  std::string value;
};

/**
 * @brief Installs the menu's frame hook. Safe to call repeatedly.
 *
 * <p>Does not create the ImGui context (that needs a current GL context); it only marks the menu as
 * wanted. The context is created on the first {@link Frame} after the present seam is live.
 */
void InstallMenu();

/** @brief True once the menu's ImGui context and GLES backend are up. */
bool IsMenuLive();

/**
 * @brief Applies saved appearance settings (the {@code theme::EncodeAppearance} form).
 *
 * <p>The launcher pushes the player's saved choice when it installs the menu. Safe from any thread
 * before the first frame; the colours are plain integers read live by the render thread.
 */
bool SetAppearance(const std::string &encoded);

/**
 * @brief Sets the "last world" card on the Mods tab.
 *
 * <p>Any thread. The text is shown as given. {@code rgba} is the picture, {@code width} x
 * {@code height} 8-bit RGBA, and may be empty for a world with no picture. The texture is created
 * on the render thread, where the GL context is current, the next time the menu draws.
 *
 * @param present false clears the card (no world played yet).
 * @return false when the picture's size is out of range or does not match its pixel count; the text
 *     is still applied.
 */
bool SetLastWorld(bool present, const std::string &name, const std::string &line1,
                  const std::string &line2, int width, int height,
                  const std::vector<unsigned char> &rgba);

/** @brief True once the launcher has asked for the menu ({@link InstallMenu} was called). */
bool IsMenuWanted();

/**
 * @brief A snapshot of why the menu is or is not up, for diagnostics and for the launcher to word
 * an honest message instead of a generic "not available".
 */
struct MenuStatus {
  bool wanted = false;
  bool presentHookLive = false;
  bool imguiReady = false;
  bool live = false;
  bool open = false;
  std::uint64_t presents = 0;   ///< Presents the engine hook has seen.
  std::uint64_t menuFrames = 0; ///< Times Frame() was called.
  int viewportWidth = 0;
  int viewportHeight = 0;
  const char *reason = "";      ///< Why the menu is not live, or "" when it is.
};

/** @brief Reads the current status. Any thread. */
MenuStatus GetStatus();

/**
 * @brief Runs one menu frame on the render thread with the GL context current.
 *
 * @param viewportWidth  the game surface width in pixels.
 * @param viewportHeight the game surface height in pixels.
 */
void Frame(float viewportWidth, float viewportHeight);

/** @brief Replaces the module catalogue the Mods tab shows. Launcher thread. */
void SetCatalogue(std::vector<MenuModuleRow> modules, std::string emptyReason);

/** @brief Replaces the cosmetic catalogue the Cosmetics tab shows. Launcher thread. */
void SetCosmetics(std::vector<MenuCosmeticRow> cosmetics);

/**
 * @brief Reports whether a controller is connected, and the active profile's name.
 *
 * <p>Launcher thread. The Controller tab is only shown while {@code connected} is true, so a player
 * on a touch screen is not shown a tab with nothing to say.
 */
void SetControllerState(bool connected, std::string profileName,
                        std::vector<std::string> profiles = {}, int activeIndex = 0);

/**
 * @brief Replaces the mod profiles the Mods tab lists, and marks the active one.
 *
 * <p>Launcher thread. A profile is a named set of enabled modules, saved per instance, so the
 * column reflects what this instance will actually run rather than a fixed list of names.
 */
void SetProfiles(std::vector<std::string> names, int activeIndex);

/**
 * @brief Pushes the launcher's current voice state so the Voice tab reflects it.
 *
 * <p>Launcher thread. {@code enabled} is whether the proximity voice module is running,
 * {@code micEnabled} is the mic (transmit) flag, and the two fractions are the output volume and
 * proximity range normalised to 0..1. The tab reads these; it never invents its own.
 */
void SetVoiceState(bool enabled, bool micEnabled, float volume01, float range01);

/** @brief Queues a touch event for the next frame. Launcher thread. */
void PushTouch(const TouchInput &touch);

/** @brief Queues a back/close request for the next frame. Launcher thread. */
void PushBack();

/**
 * @brief Queues a controller button for the next frame. Launcher thread.
 *
 * @param button one of the {@code kPad*} codes below.
 * @param down   true on press, false on release.
 */
void PushPadButton(int button, bool down);

/** @brief Sets the left stick for navigation, each axis in [-1, 1]. Launcher thread. */
void PushPadStick(float x, float y);

/** Controller button codes shared with the launcher (see PreloaderMenu.PAD_*). */
constexpr int kPadUp = 0;
constexpr int kPadDown = 1;
constexpr int kPadLeft = 2;
constexpr int kPadRight = 3;
constexpr int kPadActivate = 4;   ///< A / Cross: press the focused control.
constexpr int kPadPrevTab = 8;    ///< L1 / LB.
constexpr int kPadNextTab = 9;    ///< R1 / RB.

/** @brief Opens or closes the menu. Launcher thread. */
void SetOpen(bool open);

/** @brief Whether the menu is currently open. */
bool IsOpen();

/** @brief Registers a font face for one role, from memory. Launcher thread, before the first frame. */
bool RegisterFont(theme::FontRole role, const void *data, int size);

/** Registers a face for the alternate ("Minecraft") family, under the same role/pixel-size layout. */
bool RegisterFontAlt(theme::FontRole role, const void *data, int size);

/**
 * @brief Replaces the HUD Studio's widget list (see {@link pl::menu::MenuState::HudWidget}).
 *
 * <p>Called by the launcher when the in-game HUD editor opens, before the player touches the
 * studio. Each widget carries its stored position fractions, size and opacity so the native panel
 * edits real values without re-reading prefs.
 */
void SetHudWidgets(std::vector<std::string> mods, std::vector<float> xs, std::vector<float> ys,
                   std::vector<int> sizes, std::vector<int> opacities);

/** @brief Drains the interactions the menu raised this frame. Launcher thread. */
std::vector<MenuEvent> DrainEvents();

} // namespace pl::menu
