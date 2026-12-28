#pragma once

/**
 * @file MenuCharacterPreview.hpp
 * @brief A small GLES3 character stage drawn into an offscreen texture for the Cosmetics tab.
 *
 * <p>The Cosmetics tab used to say "preview renders here" and show nothing. This is the renderer
 * that fills that space: a procedural cube humanoid (head, torso, arms, legs and a waving cape)
 * lit by a single directional light, drawn every frame into an FBO the menu displays with
 * ImGui::Image. It is deliberately self-contained - no model files, no engine symbols, just GLES3
 * entry points from <GLES3/gl3.h>, the same context the ImGui menu already draws on.
 *
 * <p>Fail-closed by design: when the GL objects cannot be created or a draw fails, the function
 * returns 0 and the caller must keep showing the text fallback. It never falls over into a
 * half-initialised state that would leak into the next frame.
 *
 * <p>Single-threaded: call it from the menu's render thread only.
 */

namespace pl::menu::preview {

/**
 * Renders the studio character and returns the GL texture to display, or 0 when unavailable.
 *
 * @param yawDeg   orbit yaw around the character, in degrees.
 * @param pitchDeg orbit pitch, in degrees (negative looks down at the figure).
 * @param zoom     camera distance multiplier; 1.0 is the authored distance.
 */
unsigned int RenderStudioCharacter(float yawDeg, float pitchDeg, float zoom);

} // namespace pl::menu::preview