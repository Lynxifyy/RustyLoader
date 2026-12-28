/**
 * @file MenuPreviewStub.cpp
 * @brief The studio character renderer's menu-facing entry point, for the menu layout test.
 *
 * <p>{@code MenuRender.cpp}'s Studio tab calls {@code RenderStudioCharacter} to draw the 3D
 * character into an FBO texture. The real implementation needs GLES3 headers and a live GL
 * context, neither of which the host layout test has. This stub is the "GL unavailable" case the
 * renderer already handles: it returns 0 and the tab keeps showing the text fallback, just as it
 * does on a device where context creation fails. The real renderer is built by the app's NDK
 * build; the failure mode it returns is exercised here.
 */

#include "pl/menu/MenuCharacterPreview.hpp"

namespace pl::menu::preview {

unsigned int RenderStudioCharacter(float, float, float) { return 0u; }

}  // namespace pl::menu::preview
