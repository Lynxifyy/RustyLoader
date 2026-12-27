/**
 * @file MenuHost.cpp
 * @brief Owns the in-game Mod Menu's ImGui context, GLES backend and frame loop (see MenuHost.hpp).
 */

#include "pl/menu/MenuHost.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <GLES3/gl3.h>

#include "imgui.h"
#include "imgui_impl_opengl3.h"

#include "pl/Logger.hpp"
#include "pl/menu/MenuMerge.hpp"
#include "pl/menu/MenuTheme.hpp"
#include "pl/runtime/SwapFrameBoundary.h"

namespace pl::menu {
namespace {

std::atomic_bool g_wanted{false};
std::atomic_bool g_live{false};
std::atomic_bool g_open{false};
std::atomic_bool g_backPressed{false};

/// Guards the launcher-thread setters against the render-thread frame loop.
std::mutex g_mutex;
std::vector<MenuModuleRow> g_catalogue;
std::vector<MenuCosmeticRow> g_cosmetics;
std::vector<MenuState::HudWidget> g_hudWidgets;
std::string g_emptyReason;
bool g_controllerConnected = false;
std::string g_controllerName;
std::vector<std::string> g_controllerProfiles;
int g_controllerProfileIndex = 0;
std::vector<std::string> g_profiles;
int g_profileIndex = 0;
/// The launcher's current voice state, mirrored into the Voice tab each frame. Guarded by g_mutex.
struct VoiceState {
  bool enabled = false;
  bool micEnabled = true;
  float volume01 = 0.65f;
  float range01 = 0.45f;
};
VoiceState g_voiceState;
std::vector<TouchInput> g_pendingTouches;

/// The "last world" card, as the launcher sent it. Guarded by g_mutex. The texture is built on the
/// render thread, so this holds the pixels until the next frame.
struct PendingWorld {
  bool present = false;
  std::string name;
  std::string line1;
  std::string line2;
  int width = 0;
  int height = 0;
  std::vector<unsigned char> rgba;
  std::uint64_t generation = 0;
};
PendingWorld g_pendingWorld;
std::uint64_t g_uploadedWorldGeneration = 0;
GLuint g_worldTexture = 0;
constexpr int kMaxWorldImage = 512;
struct PadButton {
  int button;
  bool down;
};
std::vector<PadButton> g_pendingPad;
float g_padStickX = 0.0f;
float g_padStickY = 0.0f;
MenuState g_state;
/** Events the launcher drains each frame (a toggle, a config change, a close). */
std::vector<MenuEvent> g_events;

bool g_imguiReady = false;

/// Diagnostics. Written on the render thread, read from any thread.
std::atomic<std::uint64_t> g_menuFrames{0};
std::atomic<int> g_viewportW{0};
std::atomic<int> g_viewportH{0};
std::atomic<int> g_initFailures{0};
std::atomic<const char *> g_failure{""};

/// After this many failed backend initialisations the menu stops retrying every present. Each
/// attempt creates and destroys an ImGui context, which is far too costly to repeat per frame.
constexpr int kMaxInitFailures = 5;

/// Tracks the touch pointer ImGui is following, so a move without a fresh down still maps.
bool g_touchActive = false;
/// True once the current finger has travelled far enough to be a scroll rather than a tap.
bool g_touchDragging = false;
/// Where the finger landed, in display coordinates, so the drag slop is measured from the press.
ImVec2 g_touchDownPos{0, 0};
// Pixels of a vertical finger drag not yet turned into a wheel step. ImGui has no drag-to-scroll,
// so a swipe is translated into wheel events; the list then scrolls under the finger.
float g_touchScroll = 0.0f;
ImVec2 g_lastTouchPos{0, 0};

void PushEvent(MenuEvent event) {
  std::lock_guard<std::mutex> lock(g_mutex);
  // Bounded: a launcher that stops draining must not grow this without limit.
  if (g_events.size() > 256) g_events.erase(g_events.begin());
  g_events.push_back(std::move(event));
}

MenuActions BuildActions() {
  MenuActions actions;
  actions.onToggleModule = [](const std::string &key, bool enabled) {
    PushEvent(MenuEvent{MenuEventKind::ToggleModule, key, enabled ? "true" : "false"});
  };
  actions.onAcceptRisk = [](const std::string &key) {
    PushEvent(MenuEvent{MenuEventKind::AcceptRisk, key, "true"});
  };
  actions.onSetConfig = [](const std::string &key, const std::string &configKey,
                           const std::string &value) {
    PushEvent(MenuEvent{MenuEventKind::SetConfig, key, configKey + "=" + value});
  };
  actions.onToggleFavorite = [](const std::string &key) {
    PushEvent(MenuEvent{MenuEventKind::ToggleFavorite, key, ""});
  };
  // The close button must close the menu itself. It used to only queue a Close event, and the
  // launcher ignored that event, so the X did nothing at all: only the back path (g_backPressed)
  // actually cleared g_open. The event is still queued so the launcher can react (hide the
  // compatibility menu, update the open button), but the native menu is already closed here.
  // The player changed the appearance: the menu already shows it, the launcher saves it.
  actions.onSetAppearance = [](const std::string &encoded) {
    PushEvent(MenuEvent{MenuEventKind::Appearance, "appearance", encoded});
  };
  // The player asked for the HUD layout editor, which the launcher owns (the HUD modules are its
  // own overlays).
  actions.onEditHud = []() { PushEvent(MenuEvent{MenuEventKind::EditHud, "hud_editor", ""}); };
  actions.onToggleCosmetic = [](const std::string &key) {
    PushEvent(MenuEvent{MenuEventKind::ToggleCosmetic, key, ""});
  };
  // The profile list belongs to the launcher, and so does the per-instance binding: the menu only
  // names the choice, the launcher saves it for the instance that is running.
  actions.onSetProfile = [](const std::string &name) {
    PushEvent(MenuEvent{MenuEventKind::SetProfile, name, ""});
  };
  actions.onSaveProfile = []() { PushEvent(MenuEvent{MenuEventKind::SaveProfile, "", ""}); };
  actions.onSetControllerProfile = [](const std::string &name) {
    PushEvent(MenuEvent{MenuEventKind::SetControllerProfile, "controller_profile", name});
  };
  // Voice: the master switch and the mic/volume/range controls. The launcher owns the module
  // lifecycle and the consent/mic-permission flow, so the menu only names the change.
  actions.onSetVoiceEnabled = [](bool on) {
    PushEvent(MenuEvent{MenuEventKind::VoiceEnabled, "voice", on ? "true" : "false"});
  };
  actions.onSetVoiceConfig = [](const std::string &key, const std::string &value) {
    PushEvent(MenuEvent{MenuEventKind::VoiceConfig, "voice", key + "=" + value});
  };
  actions.onClose = []() {
    g_open.store(false, std::memory_order_relaxed);
    PushEvent(MenuEvent{MenuEventKind::Close, "", ""});
  };
  return actions;
}

/// Translates the queued Android touches into ImGui mouse state. Called on the render thread.
void ApplyInput(float width, float height, float framebufferScale) {
  ImGuiIO &io = ImGui::GetIO();
  io.DisplaySize = ImVec2(width, height);
  // The GL backend sizes its viewport as DisplaySize * FramebufferScale. Laying the frame out at a
  // logical size and setting the scale so the product equals the real surface lets the whole menu be
  // drawn at `width` x `height` logical units and stretched to fill the viewport.
  io.DisplayFramebufferScale = ImVec2(framebufferScale, framebufferScale);
  // The menu skips its whole ImGui frame while closed, so the first frame after it opens can carry
  // a delta of seconds. Clamp it, or every ImGui animation snaps to its end on the opening frame.
  if (io.DeltaTime <= 0.0f) io.DeltaTime = 1.0f / 60.0f;
  if (io.DeltaTime > 0.1f) io.DeltaTime = 0.1f;

  std::vector<TouchInput> touches;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    touches.swap(g_pendingTouches);
  }
  if (g_backPressed.exchange(false, std::memory_order_relaxed)) {
    g_open.store(false, std::memory_order_relaxed);
    PushEvent(MenuEvent{MenuEventKind::Close, "", ""});
  }
  // A finger that travels further than this is a scroll, not a tap. Below it the press is kept so
  // the widget under the finger still gets its click on lift.
  constexpr float kDragSlop = 12.0f;
  for (const TouchInput &t : touches) {
    // The touch arrives in the view's coordinate space. The menu draws at the GL viewport size, and
    // the two differ whenever the game renders below the display's resolution (render scale, a
    // letterboxed surface), so a raw coordinate would land on a different control than the one the
    // player touched. The launcher reports the view size; scale into the display and clamp.
    float x = t.x;
    float y = t.y;
    if (t.viewportWidth > 0.0f && t.viewportHeight > 0.0f) {
      x *= width / t.viewportWidth;
      y *= height / t.viewportHeight;
    }
    x = std::max(0.0f, std::min(width, x));
    y = std::max(0.0f, std::min(height, y));
    const float previousY = g_lastTouchPos.y;
    g_lastTouchPos = ImVec2(x, y);
    io.AddMousePosEvent(x, y);
    switch (t.action) {
    case 0: // ACTION_DOWN
      g_touchActive = true;
      g_touchDragging = false;
      g_touchDownPos = ImVec2(x, y);
      g_touchScroll = 0.0f;
      io.AddMouseButtonEvent(0, true);
      break;
    case 1: // ACTION_UP
      if (g_touchActive && !g_touchDragging) io.AddMouseButtonEvent(0, false);
      g_touchActive = false;
      g_touchDragging = false;
      g_touchScroll = 0.0f;
      break;
    case 2: // ACTION_MOVE
      if (!g_touchActive) break;
      if (!g_touchDragging) {
        const float dx = x - g_touchDownPos.x;
        const float dy = y - g_touchDownPos.y;
        // Only a mostly vertical travel is a scroll: the menu's own sliders and toggles are
        // horizontal, so a sideways drag stays theirs and a vertical one never fights them.
        const bool mostlyVertical = std::abs(dy) > std::abs(dx) * 1.5f;
        if (mostlyVertical && dx * dx + dy * dy > kDragSlop * kDragSlop) {
          g_touchDragging = true;
          // Release the press so the widget the finger landed on does not also fire on lift.
          io.AddMouseButtonEvent(0, false);
          g_touchScroll = 0.0f;
        } else {
          io.AddMouseButtonEvent(0, true);
        }
      }
      if (g_touchDragging) {
        constexpr float kWheelStep = 24.0f;
        g_touchScroll += y - previousY;
        while (g_touchScroll <= -kWheelStep) {
          io.AddMouseWheelEvent(0.0f, -1.0f);
          g_touchScroll += kWheelStep;
        }
        while (g_touchScroll >= kWheelStep) {
          io.AddMouseWheelEvent(0.0f, 1.0f);
          g_touchScroll -= kWheelStep;
        }
      }
      break;
    case 3: // ACTION_CANCEL
      g_touchActive = false;
      g_touchDragging = false;
      g_touchScroll = 0.0f;
      io.AddMouseButtonEvent(0, false);
      break;
    default:
      break;
    }
  }
}

ImGuiKey PadKey(int button) {
  switch (button) {
  case kPadUp: return ImGuiKey_GamepadDpadUp;
  case kPadDown: return ImGuiKey_GamepadDpadDown;
  case kPadLeft: return ImGuiKey_GamepadDpadLeft;
  case kPadRight: return ImGuiKey_GamepadDpadRight;
  case kPadActivate: return ImGuiKey_GamepadFaceDown;
  case kPadPrevTab: return ImGuiKey_GamepadL1;
  case kPadNextTab: return ImGuiKey_GamepadR1;
  default: return ImGuiKey_None;
  }
}

/// Feeds the queued controller state into ImGui's navigation. Called on the render thread.
/// Applies a new "last world" card, building its texture. Render thread, GL context current.
///
/// The engine owns the GL state, so what is touched here is read first and put back: the active
/// texture unit, the 2D binding and the unpack alignment.
void SyncLastWorld(MenuState &state) {
  PendingWorld world;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_pendingWorld.generation == g_uploadedWorldGeneration) return;
    world = g_pendingWorld;
    g_uploadedWorldGeneration = g_pendingWorld.generation;
  }
  if (g_worldTexture != 0) {
    glDeleteTextures(1, &g_worldTexture);
    g_worldTexture = 0;
  }
  state.lastWorld = LastWorldCard{};
  state.lastWorld.has = world.present;
  state.lastWorld.name = world.name;
  state.lastWorld.line1 = world.line1;
  state.lastWorld.line2 = world.line2;
  if (world.present && world.width > 0 && world.height > 0 && !world.rgba.empty()) {
    GLint previousActive = 0, previousTexture = 0, previousAlignment = 4;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActive);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &previousAlignment);
    glGenTextures(1, &g_worldTexture);
    glBindTexture(GL_TEXTURE_2D, g_worldTexture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, world.width, world.height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 world.rgba.data());
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture));
    glPixelStorei(GL_UNPACK_ALIGNMENT, previousAlignment);
    glActiveTexture(static_cast<GLenum>(previousActive));
    state.lastWorld.texture = g_worldTexture;
  }
}

void ApplyPad() {
  ImGuiIO &io = ImGui::GetIO();
  std::vector<PadButton> buttons;
  float sx = 0.0f;
  float sy = 0.0f;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    buttons.swap(g_pendingPad);
    sx = g_padStickX;
    sy = g_padStickY;
  }
  for (const PadButton &b : buttons) {
    const ImGuiKey key = PadKey(b.button);
    if (key != ImGuiKey_None) io.AddKeyEvent(key, b.down);
  }
  // The stick drives the same navigation as the d-pad. ImGui applies its own repeat rate, so the
  // axis is reported as an analogue value past a dead zone rather than as discrete presses.
  constexpr float kDead = 0.30f;
  io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickLeft, sx < -kDead, sx < -kDead ? -sx : 0.0f);
  io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickRight, sx > kDead, sx > kDead ? sx : 0.0f);
  io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickUp, sy < -kDead, sy < -kDead ? -sy : 0.0f);
  io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickDown, sy > kDead, sy > kDead ? sy : 0.0f);
}

bool InitImGui() {
  if (g_imguiReady) return true;
  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO &io = ImGui::GetIO();
  io.IniFilename = nullptr; // no imgui.ini on the game's storage
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  // Controller navigation. ImGui ignores gamepad input unless the backend also reports a gamepad,
  // so both flags are needed. The launcher only forwards pad input while the menu is open.
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
  io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
  io.ConfigNavCursorVisibleAuto = true;
  // Faces the launcher registered from the activity, before this context existed. Applied here so
  // they are in the atlas when the backend builds it, and never against a null context.
  theme::ApplyPendingFonts();
  theme::ApplyStyle();
  if (!ImGui_ImplOpenGL3_Init(nullptr)) {
    plRuntimeLogger.warn("Mod Menu: the GLES3 backend refused to initialise");
    ImGui::DestroyContext();
    g_initFailures.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  g_imguiReady = true;
  plRuntimeLogger.info("Mod Menu: ImGui context live");
  return true;
}

} // namespace

void InstallMenu() {
  g_wanted.store(true, std::memory_order_relaxed);
}

bool IsMenuLive() { return g_live.load(std::memory_order_relaxed); }

bool IsMenuWanted() { return g_wanted.load(std::memory_order_relaxed); }

bool SetAppearance(const std::string &encoded) { return theme::DecodeAppearance(encoded); }

bool SetLastWorld(bool present, const std::string &name, const std::string &line1,
                  const std::string &line2, int width, int height,
                  const std::vector<unsigned char> &rgba) {
  PendingWorld next;
  next.present = present;
  next.name = name;
  next.line1 = line1;
  next.line2 = line2;
  bool pictureOk = true;
  if (!rgba.empty()) {
    const bool sizeOk = width > 0 && height > 0 && width <= kMaxWorldImage && height <= kMaxWorldImage &&
                        rgba.size() == static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    if (sizeOk) {
      next.width = width;
      next.height = height;
      next.rgba = rgba;
    } else {
      pictureOk = false; // the text is still shown, without a picture
    }
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  next.generation = g_pendingWorld.generation + 1;
  g_pendingWorld = std::move(next);
  return pictureOk;
}

MenuStatus GetStatus() {
  MenuStatus status;
  status.wanted = g_wanted.load(std::memory_order_relaxed);
  status.live = g_live.load(std::memory_order_relaxed);
  status.open = g_open.load(std::memory_order_relaxed);
  status.imguiReady = status.live;
  status.menuFrames = g_menuFrames.load(std::memory_order_relaxed);
  status.viewportWidth = g_viewportW.load(std::memory_order_relaxed);
  status.viewportHeight = g_viewportH.load(std::memory_order_relaxed);
  const pl::runtime::SwapFrameBoundaryStats swap = pl::runtime::ReadSwapFrameBoundaryStats();
  status.presentHookLive = swap.installed;
  status.presents = swap.presents;

  // Word the first thing that is actually wrong, in the order the chain has to succeed.
  if (status.live) {
    status.reason = "";
  } else if (!status.wanted) {
    status.reason = "the launcher has not asked for the menu yet";
  } else if (!status.presentHookLive) {
    status.reason = "no present hook (libEGL not found, or the game is using Vulkan)";
  } else if (status.presents == 0) {
    status.reason = "the present hook is installed but no frame has been presented yet";
  } else if (status.menuFrames == 0) {
    status.reason = "the present hook runs but the menu frame was never called";
  } else {
    const char *failure = g_failure.load(std::memory_order_relaxed);
    status.reason = (failure != nullptr && failure[0] != '\0') ? failure
                                                               : "the menu is still starting";
  }
  return status;
}

bool IsOpen() { return g_open.load(std::memory_order_relaxed); }

void SetOpen(bool open) {
  g_open.store(open, std::memory_order_relaxed);
  if (!open) {
    g_touchActive = false;
    g_touchDragging = false;
    return;
  }
  // Every open starts centred. A drag is a per-session convenience, and carrying one over from a
  // previous open left the panel where the last finger had pushed it, which reads as "the menu
  // opens somewhere other than the middle". The Settings tab still has "Centre the panel" for a
  // deliberate move.
  g_state.dragOffsetX = 0.0f;
  g_state.dragOffsetY = 0.0f;
}

void SetCatalogue(std::vector<MenuModuleRow> modules, std::string emptyReason) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_catalogue = std::move(modules);
  g_emptyReason = std::move(emptyReason);
}

void SetCosmetics(std::vector<MenuCosmeticRow> cosmetics) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_cosmetics = std::move(cosmetics);
}

void SetHudWidgets(std::vector<std::string> mods, std::vector<float> xs, std::vector<float> ys,
                   std::vector<int> sizes, std::vector<int> opacities) {
  std::vector<MenuState::HudWidget> widgets;
  const std::size_t n = std::min({mods.size(), xs.size(), ys.size(), sizes.size(), opacities.size()});
  widgets.reserve(n);
  for (std::size_t i = 0; i < n; ++i) {
    MenuState::HudWidget widget;
    widget.mod = std::move(mods[i]);
    widget.x = xs[i];
    widget.y = ys[i];
    widget.size = sizes[i];
    widget.opacity = opacities[i];
    widgets.push_back(std::move(widget));
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  g_hudWidgets = std::move(widgets);
}

void SetControllerState(bool connected, std::string profileName,
                        std::vector<std::string> profiles, int activeIndex) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_controllerConnected = connected;
  g_controllerName = std::move(profileName);
  g_controllerProfiles = std::move(profiles);
  g_controllerProfileIndex = activeIndex;
}

void SetProfiles(std::vector<std::string> names, int activeIndex) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_profiles = std::move(names);
  g_profileIndex = activeIndex;
}

void SetVoiceState(bool enabled, bool micEnabled, float volume01, float range01) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_voiceState.enabled = enabled;
  g_voiceState.micEnabled = micEnabled;
  g_voiceState.volume01 = std::max(0.0f, std::min(1.0f, volume01));
  g_voiceState.range01 = std::max(0.0f, std::min(1.0f, range01));
}

void PushTouch(const TouchInput &touch) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_pendingTouches.size() > 64) return; // a stalled frame must not queue unbounded input
  g_pendingTouches.push_back(touch);
}

void PushBack() { g_backPressed.store(true, std::memory_order_relaxed); }

void PushPadButton(int button, bool down) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_pendingPad.size() > 64) return; // a stalled frame must not queue unbounded input
  g_pendingPad.push_back(PadButton{button, down});
}

void PushPadStick(float x, float y) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_padStickX = x;
  g_padStickY = y;
}

bool RegisterFont(theme::FontRole role, const void *data, int size) {
  // Sizes match the pack's roles: body 15, bold 13, title 19, display 17.
  const float px = role == theme::FontRole::BodyBold ? 13.0f
                   : role == theme::FontRole::Title  ? 19.0f
                   : role == theme::FontRole::Display ? 17.0f
                                                     : 15.0f;
  return theme::AddFont(role, data, size, px);
}

bool RegisterFontAlt(theme::FontRole role, const void *data, int size) {
  const float px = role == theme::FontRole::BodyBold ? 13.0f
                   : role == theme::FontRole::Title  ? 19.0f
                   : role == theme::FontRole::Display ? 17.0f
                                                     : 15.0f;
  return theme::AddFontAlt(role, data, size, px);
}

std::vector<MenuEvent> DrainEvents() {
  std::lock_guard<std::mutex> lock(g_mutex);
  std::vector<MenuEvent> out;
  out.swap(g_events);
  return out;
}

void Frame(float viewportWidth, float viewportHeight) {
  g_menuFrames.fetch_add(1, std::memory_order_relaxed);
  if (!g_wanted.load(std::memory_order_relaxed)) {
    g_failure.store("the launcher has not asked for the menu yet", std::memory_order_relaxed);
    return;
  }
  g_viewportW.store(static_cast<int>(viewportWidth), std::memory_order_relaxed);
  g_viewportH.store(static_cast<int>(viewportHeight), std::memory_order_relaxed);
  if (viewportWidth <= 0.0f || viewportHeight <= 0.0f) {
    g_failure.store("the GL viewport is 0x0 at present time", std::memory_order_relaxed);
    return;
  }
  if (!g_imguiReady && g_initFailures.load(std::memory_order_relaxed) >= kMaxInitFailures) {
    g_failure.store("the GLES3 backend refused to initialise (gave up after repeated tries)",
                    std::memory_order_relaxed);
    return;
  }
  if (!InitImGui()) {
    g_failure.store("the GLES3 backend refused to initialise", std::memory_order_relaxed);
    return;
  }
  g_failure.store("", std::memory_order_relaxed);
  if (!g_live.exchange(true, std::memory_order_relaxed)) {
    plRuntimeLogger.info("Mod Menu: live on the first present frame ({}x{})",
                           static_cast<int>(viewportWidth), static_cast<int>(viewportHeight));
  }

  const bool open = g_open.load(std::memory_order_relaxed);
  if (!open) {
    // The menu is closed, which is most of a play session. Skip the whole ImGui frame: building a
    // frame the player cannot see still costs vertex work and a GLES draw every present, which is
    // exactly the overhead an overlay must not add. Still drain the touch queue so a stale touch
    // does not replay when the menu next opens.
    std::lock_guard<std::mutex> lock(g_mutex);
    g_pendingTouches.clear();
    g_pendingPad.clear();
    g_padStickX = 0.0f;
    g_padStickY = 0.0f;
    g_backPressed.store(false, std::memory_order_relaxed);
    // A menu closed mid-drag never receives the ACTION_UP, so ImGui would keep the button held.
    // On the next open that stale press counts as a drag on the header and moves the panel, which
    // is why the menu crept to a new position after a few opens. Release it explicitly.
    if (g_touchActive) {
      g_touchActive = false;
      g_touchDragging = false;
      g_touchScroll = 0.0f;
      ImGui::GetIO().AddMouseButtonEvent(0, false);
    }
    return;
  }

  SyncLastWorld(g_state);

  // Uniformly scale the whole menu down when the GL viewport is smaller than the panel's design
  // size, so no control runs off the edge on a small or narrow display. A normal landscape phone has
  // a larger viewport than the design size, so the scale is 1 and the layout is unchanged.
  const ImVec2 design = MenuDesignSize();
  float uiScale = 1.0f;
  if (design.x > 0.0f && design.y > 0.0f) {
    uiScale = std::min({1.0f, viewportWidth / design.x, viewportHeight / design.y});
  }
  // The player's menu scale multiplies the fit scale, then the fit is re-clamped so a large scale
  // never pushes the panel off the display.
  uiScale *= theme::GetAppearance().menuScale;
  if (design.x > 0.0f) uiScale = std::min(uiScale, viewportWidth / design.x);
  if (design.y > 0.0f) uiScale = std::min(uiScale, viewportHeight / design.y);
  if (!(uiScale > 0.0f)) uiScale = 1.0f;
  const float logicalW = viewportWidth / uiScale;
  const float logicalH = viewportHeight / uiScale;

  ApplyInput(logicalW, logicalH, uiScale);
  ApplyPad();

  // Copy the catalogue under the lock, then render from the copy: the render thread must not hold
  // the launcher's mutex for the length of a frame.
  std::vector<MenuModuleRow> fresh;
  std::string emptyReason;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    fresh = g_catalogue;
    emptyReason = g_emptyReason;
    g_state.cosmetics = g_cosmetics;
    g_state.hudWidgets = g_hudWidgets;
    g_state.controllerConnected = g_controllerConnected;
    g_state.controllerName = g_controllerName;
    g_state.controllerProfiles = g_controllerProfiles;
    g_state.controllerProfileIndex = g_controllerProfileIndex;
    g_state.profiles = g_profiles;
    g_state.profileIndex = g_profileIndex;
    g_state.voiceEnabled = g_voiceState.enabled;
    g_state.voiceMicEnabled = g_voiceState.micEnabled;
    g_state.outVol = g_voiceState.volume01;
    g_state.range = g_voiceState.range01;
  }
  const float dt = ImGui::GetIO().DeltaTime > 0.0f ? ImGui::GetIO().DeltaTime : 1.0f / 60.0f;
  MergeCatalogue(g_state, fresh, emptyReason, dt);
  g_state.open = true;

  // A font-scale change can only rebuild the atlas between frames, so it is applied here, before
  // NewFrame. RebuildFontsIntoAtlas does nothing when no face was registered (the default font is
  // in use), so a font-scale change then simply has no visible effect.
  if (theme::TakeFontRebuildRequest() && theme::RebuildFontsIntoAtlas()) {
    ImGui_ImplOpenGL3_DestroyFontsTexture();
    ImGui_ImplOpenGL3_CreateFontsTexture();
  }

  ImGui_ImplOpenGL3_NewFrame();
  ImGui::NewFrame();
  RenderMenu(g_state, BuildActions(), ImVec2(logicalW, logicalH));
  ImGui::Render();
  ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

} // namespace pl::menu
