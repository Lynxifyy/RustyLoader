#pragma once

/**
 * @file MenuRender.hpp
 * @brief The in-game Mod Menu: the pack's layout, drawn on the game's own GL context.
 *
 * <p>This is the screen-level port of the UI pack's `imgui/src/CaramelMenu.{h,cpp}`
 * (Lynxifyy/CaramelClient-UI-pack). The pack's tab set, glass panels, HUD-layout editor and widget
 * arrangement are kept; what changes is the data behind them. The pack ships a single "Example"
 * module and stand-in HUD overlays; here the Mods tab is the real module catalogue and the settings
 * panel is driven by a module's config entries, so a toggle in the menu is a toggle of a real
 * module rather than a demo bool.
 *
 * <p>Pure presentation plus a small state machine: the module data arrives as an immutable
 * {@link MenuModuleRow} list, and every interaction is reported back through {@link MenuActions},
 * so the layout can be reviewed and unit-tested without a device or a GL context.
 */

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "pl/menu/MenuTypes.hpp"
#include "pl/menu/MenuWidgets.hpp"
#include "pl/replay/ReplayUiModel.hpp"

namespace pl::menu {

/** The menu tabs, in the order the header shows them. Controller is only present while a pad is. */
enum class MenuTab { Mods, Replay, Cosmetics, Voice, Controller, Settings };

/** The menu's whole mutable state. One instance lives on the render thread. */
/** The "last world" card on the Mods tab. The launcher supplies the text and the picture. */
struct LastWorldCard {
  bool has = false;
  std::string name;
  std::string line1;        ///< e.g. "Last played 2 days ago"
  std::string line2;        ///< e.g. "12h 30m in this instance"
  unsigned int texture = 0; ///< A GL texture, 0 when the world has no picture.
};

struct MenuState {
  bool open = false;
  /** Hide modules that cannot run on this build. On by default: a screen of greyed-out cards is noise. */
  bool availableOnly = true;
  LastWorldCard lastWorld;
  MenuTab tab = MenuTab::Mods;
  /**
   * Where the player has dragged the panel, relative to the centred position. The menu is a
   * free-floating overlay, so the player can move it off the game's own HUD; the header brand block
   * is the drag handle.
   */
  float dragOffsetX = 0.0f;
  float dragOffsetY = 0.0f;
  /**
   * The eased offset the panel is actually drawn at, plus the spring velocity. `dragOffset*` is the
   * target the pointer pushes toward; these ease toward it each frame so a fast drag has weight and
   * a release settles with a slight overshoot instead of snapping.
   */
  float visualDragX = 0.0f;
  float visualDragY = 0.0f;
  float dragVelX = 0.0f;
  float dragVelY = 0.0f;
  /** True while a controller is connected. The Controller tab only exists while this is true. */
  bool controllerConnected = false;
  /** The active controller profile name, pushed by the launcher ("" when unknown). */
  std::string controllerName;
  /** Every profile saved for the connected pad type, and the index of the active one. */
  std::vector<std::string> controllerProfiles;
  int controllerProfileIndex = 0;
  /** The mod profiles saved for this instance, and the index of the active one. */
  std::vector<std::string> profiles;
  int profileIndex = 0;
  int category = 0;
  /** The selected Mods-tab group chip; empty means "All". The Studio tab owns `category`. */
  std::string group;
  char search[64] = {};
  bool favoritesOnly = false;
  int selectedModule = -1;
  bool moduleSettingsOpen = false;
  /** The state the settings panel edits; index into {@link modules}. */
  int settingsModule = -1;

  // Replay. Everything the tab shows comes from the recorder in the game process; nothing here is
  // a setting the tab owns, because the recorder's lifetime is the game session, not the menu.
  /** The last status read from the runtime, refreshed when the tab draws. */
  bool replayRecording = false;
  std::string replayState;
  std::string replayDetail;
  std::string replayDirectory;
  std::uint64_t replayPackets = 0;
  std::uint64_t replayBytes = 0;
  std::uint64_t replayReplySeq = 0;
  std::vector<std::string> replayRows;
  /** Seconds until the recordings list is re-read; a directory scan per frame is wasted work. */
  float replayListRefresh = 0.0f;
  /** The recording row the player has asked to delete and is confirming; empty when none. */
  std::string replayPendingDelete;
  /** The selected recording, and its loaded playback model (P5). */
  std::string replaySelected;
  pl::replay::ReplayUiModel replayUi;
  /** Ticks accumulated from real time while a replay plays. */
  float replayPlayAccum = 0.0f;
  /** The recording state last frame, so a stop can select the file it just wrote. */
  bool replayWasRecording = false;
  /** The device layer installs this to show a loaded recording in the game; empty is preview-only. */
  pl::replay::PlaybackHook replayDispatch;

  // Voice chat
  bool voiceEnabled = false;   ///< The master switch: the proximity voice module is running.
  bool voiceMicEnabled = true; ///< Mic transmitting; false is listen-only (muted).
  int inDevice = 0;
  int outDevice = 0;
  float micVol = 0.8f;
  float outVol = 0.65f;
  float range = 0.45f;
  bool ptt = true;
  bool noiseSuppression = true;
  bool proximity = true;
  char pttKey[8] = "V";

  // Settings
  bool autoJoin = false;
  bool chatToggles = true;
  bool notifications = true;
  bool smoothCamera = false;
  float menuScale = 0.4f;
  float blur = 0.6f;
  int language = 0;
  int accent = 0;
  bool rounded = true;
  bool animations = true;

  /** Seconds left on the transient toast; 0 when none is showing. */
  float toastTimer = 0.0f;
  /** The toast text. Empty uses the default notice. */
  std::string toast;

  /** The module catalogue, refreshed by the caller when its revision changes. */
  std::vector<MenuModuleRow> modules;

  /**
   * A control the player just moved, held over the incoming catalogue until the launcher confirms
   * it. The launcher re-sends the whole catalogue after a toggle, so without this the switch (and a
   * slider being dragged) snapped back to the old value for the length of the round trip, which is
   * what the player feels as a delay.
   */
  struct PendingEdit {
    std::string key; ///< the module's stable key
    bool hasEnabled = false;
    bool enabled = false;
    std::vector<std::pair<std::string, float>> configs; ///< config key -> value
    float ttl = 0.0f;
  };
  std::vector<PendingEdit> pendingEdits;
  /** The cosmetic catalogue the Cosmetics tab shows, refreshed by the launcher. */
  std::vector<MenuCosmeticRow> cosmetics;
  /** 0 all, 1 capes, 2 accessories (wings/hats), 3 pets. */
  int cosmeticCategory = 0;
  /** A human-readable reason the catalogue is empty, shown in the placeholder. */
  std::string emptyReason;
  /** The studio character camera on the Cosmetics tab: orbit yaw/pitch in degrees and zoom. */
  float studioYawDeg = 30.0f;
  float studioPitchDeg = -18.0f;
  float studioZoom = 1.0f;

  /** A HUD widget the launcher owns, edited by the HUD Studio in Settings. */
  struct HudWidget {
    std::string mod;   ///< The module/config id, e.g. "fps_display".
    float x = 0.5f;    ///< Surface fraction.
    float y = 0.2f;
    int size = 40;     ///< dp.
    int opacity = 80;  ///< Percent.
  };
  /** Whether the HUD Studio modal is open, the selected widget, and the widgets the launcher sent. */
  bool hudStudioOpen = false;
  int hudSelected = -1;
  std::vector<HudWidget> hudWidgets;
  /** Snap edited positions to a 5% grid before sending them. */
  bool hudSnap = true;

  /** The "use at your own risk" confirmation the player is looking at, if any. */
  bool riskWarningOpen = false;
  std::string riskWarningModule;
  std::string riskWarningText;
};

/** Every interaction the menu can raise, so the caller owns the effects. */
struct MenuActions {
  std::function<void(const std::string &stableKey, bool enabled)> onToggleModule;
  /** The player accepted the one-time server-risk warning for this module. */
  std::function<void(const std::string &stableKey)> onAcceptRisk;
  std::function<void(const std::string &stableKey, const std::string &key,
                     const std::string &value)>
      onSetConfig;
  std::function<void(const std::string &stableKey)> onToggleFavorite;
  std::function<void()> onClose;
  std::function<void()> onRequestCatalogue;
  /** The player changed the appearance; the argument is theme::EncodeAppearance(). */
  std::function<void(const std::string &encoded)> onSetAppearance;
  /** The player asked to edit the HUD layout. */
  std::function<void()> onEditHud;
  /** The player equipped/unequipped a cosmetic; the key is "category:id". */
  std::function<void(const std::string &stableKey)> onToggleCosmetic;
  /** The player picked a controller profile by name; the launcher binds it to this instance. */
  std::function<void(const std::string &profileName)> onSetControllerProfile;
  /** The player picked a mod profile by name; the launcher applies it to this instance. */
  std::function<void(const std::string &profileName)> onSetProfile;
  /** The player asked to save the enabled set as a new mod profile. */
  std::function<void()> onSaveProfile;
  /** The player turned proximity voice on or off (the launcher handles consent and the mic request). */
  std::function<void(bool)> onSetVoiceEnabled;
  /** The player changed a voice setting; {@code key} is "mic"|"volume"|"range", value its new value. */
  std::function<void(const std::string &key, const std::string &value)> onSetVoiceConfig;
  /** The player edited a HUD widget in the HUD Studio; the JSON has mod/x/y/size/opacity or reset. */
  std::function<void(const std::string &json)> onHudConfig;
};

/**
 * Draws the whole menu centred in {@code display}. A no-op when {@code state.open} is false.
 *
 * <p>The caller must have an ImGui frame in progress on the game's GL context.
 */
void RenderMenu(MenuState &state, const MenuActions &actions, ImVec2 display);

/**
 * The panel's design size in logical units. The host scales the whole ImGui frame down when the GL
 * viewport is smaller than this, so the panel and its controls stay on screen on small displays.
 */
ImVec2 MenuDesignSize();

} // namespace pl::menu
