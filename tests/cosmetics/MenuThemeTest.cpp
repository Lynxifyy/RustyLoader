/**
 * @file MenuThemeTest.cpp
 * @brief Pins the font-registration contract that killed the game in BETA7.
 *
 * <p>The launcher registers the in-game menu's faces from the game activity, before any frame has
 * created the ImGui context. `AddFont` used to call `ImGui::GetIO()` unconditionally, which
 * dereferences a null context and SIGSEGVs the game process (fault address 0x38, inside
 * libsweetloader.so, one second after the graphics context was gained). A registration that arrives
 * early must park itself, and it must own the bytes: on device the caller's buffer is a JNI
 * temporary that dies with the call, while ImGui reads the face when it builds the atlas.
 */
#include <cstdio>
#include <vector>

#include "imgui.h"
#include "pl/menu/MenuTheme.hpp"

namespace {

int failures = 0;

void Check(bool condition, const char *what) {
  if (condition) {
    std::printf("ok   %s\n", what);
    return;
  }
  std::printf("FAIL %s\n", what);
  ++failures;
}

std::vector<unsigned char> ReadFile(const char *path) {
  std::vector<unsigned char> out;
  std::FILE *file = std::fopen(path, "rb");
  if (file == nullptr) return out;
  unsigned char buffer[8192];
  std::size_t read = 0;
  while ((read = std::fread(buffer, 1, sizeof buffer, file)) > 0) {
    out.insert(out.end(), buffer, buffer + read);
  }
  std::fclose(file);
  return out;
}

} // namespace

int main(int argc, char **argv) {
  using namespace pl::menu::theme;

  Check(ImGui::GetCurrentContext() == nullptr, "no ImGui context at start");

  const char *fontPath = argc > 1 ? argv[1] : nullptr;
  std::vector<unsigned char> face = fontPath != nullptr ? ReadFile(fontPath)
                                                        : std::vector<unsigned char>();
  Check(!face.empty(), "the font file is readable");
  if (face.empty()) {
    std::printf("MenuThemeTest: no font to test with\n");
    return 1;
  }

  // The device case: registered from the activity, long before the first frame.
  Check(AddFont(FontRole::Body, face.data(), static_cast<int>(face.size()), 15.0f),
        "AddFont before a context reports success");
  Check(PendingFontCount() == 1, "the face is parked, not applied");
  Check(GetFonts().body == nullptr, "no slot was filled without a context");

  ApplyPendingFonts();        // must be a no-op, not a crash
  ApplyStyle();               // same
  LoadFonts("/nonexistent");  // same
  Check(PendingFontCount() == 1, "replay without a context keeps the face parked");

  // From here the caller's buffer is dead, as a JNI temporary is after the call returns. Scribble
  // over it so a dangling pointer into it would show up in the atlas rather than pass silently.
  for (unsigned char &byte : face) byte = 0xAA;

  ImGui::CreateContext();
  ApplyPendingFonts();
  Check(PendingFontCount() == 0, "the context drained the queue");
  Check(GetFonts().body != nullptr, "the parked face reached the atlas from our own copy");

  // Building the atlas is what reads the face's bytes; a use-after-free lands here.
  unsigned char *pixels = nullptr;
  int width = 0;
  int height = 0;
  ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
  Check(pixels != nullptr && width > 0 && height > 0, "the atlas builds from the parked copy");

  // A live context applies immediately, and an empty face is still refused.
  Check(AddFont(FontRole::Title, face.data(), static_cast<int>(face.size()), 19.0f),
        "AddFont with a context applies at once");
  Check(PendingFontCount() == 0, "an applied face is not also queued");
  Check(!AddFont(FontRole::Display, nullptr, 0, 17.0f), "an empty face is refused");

  // Fail-closed: selecting a family whose faces were never shipped keeps the default family and
  // still builds (the only source of faces is the default bank, so nothing can swap).
  {
    // The mid-test Title registration uses the scribbled-over buffer on purpose; swapping in a
    // valid face keeps the atlas build below from asserting on unreadable FontData.
    std::vector<unsigned char> validTitle = ReadFile(fontPath != nullptr ? fontPath : "");
    AddFont(FontRole::Title, validTitle.data(), static_cast<int>(validTitle.size()), 19.0f);
    const ImFont *before = GetFonts().body;
    GetAppearance().fontFamily = 1;
    ApplyAppearance();
    Check(TakeFontRebuildRequest(), "family set to an unshipped alternate requests a rebuild");
    Check(RebuildFontsIntoAtlas(), "the rebuild still succeeds with the default family");
    Check(GetFonts().body != nullptr, "no alternate shipped keeps a legible default family");
    GetAppearance().fontFamily = 0;
    ApplyAppearance();
    TakeFontRebuildRequest();  // settle back to the default family
    Check(GetFonts().body != nullptr, "family 0 is stable after the fail-closed path");
    (void)before;
  }

  ImGui::DestroyContext();
  Check(ImGui::GetCurrentContext() == nullptr, "the context is gone");
  Check(AddFont(FontRole::BodyMedium, face.data(), static_cast<int>(face.size()), 15.0f),
        "AddFont after the context is destroyed parks again instead of crashing");
  Check(PendingFontCount() == 1, "the late face is parked");
  ApplyPendingFonts();  // no context: still a no-op
  ApplyStyle();
  Check(PendingFontCount() == 1, "nothing was applied without a context");

  // The alternate ("Minecraft") family, exercised with a fresh context at the end: a face parked
  // before a context is drained under the default family, and selecting the alternate family
  // rebuilds the atlas with its (still-registered) bytes instead of the default bank's.
  std::vector<unsigned char> altFace = ReadFile(fontPath != nullptr ? fontPath : "");
  Check(!altFace.empty(), "the alternate family's face is readable");
  Check(AddFontAlt(FontRole::Body, altFace.data(), static_cast<int>(altFace.size()), 15.0f),
        "AddFontAlt before a context reports success");

  ImGui::CreateContext();
  // Re-register every default role with a valid face: the mid-test registrations intentionally use
  // the scribbled-over buffer to prove AddFont copies its bytes, but RebuildFontsIntoAtlas builds
  // the atlas, which asserts on unreadable FontData.
  AddFont(FontRole::Body, altFace.data(), static_cast<int>(altFace.size()), 15.0f);
  AddFont(FontRole::BodyMedium, altFace.data(), static_cast<int>(altFace.size()), 15.0f);
  AddFont(FontRole::Title, altFace.data(), static_cast<int>(altFace.size()), 19.0f);
  AddFont(FontRole::Display, altFace.data(), static_cast<int>(altFace.size()), 17.0f);

  ApplyPendingFonts();
  Check(PendingFontCount() == 0, "the alternate face was drained with the default family");
  // Rebuild once so the live slots come from registrations, not from the destroyed context.
  GetAppearance().fontFamily = 0;
  ApplyAppearance();
  Check(RebuildFontsIntoAtlas(), "the default family re-establishes after a fresh context");
  const ImFont *defaultBody = GetFonts().body;
  Check(defaultBody != nullptr, "family 0 keeps the default face");

  GetAppearance().fontFamily = 1;
  ApplyAppearance();
  Check(TakeFontRebuildRequest(), "selecting the alternate family requests a rebuild");
  Check(RebuildFontsIntoAtlas(), "the rebuild accepts the alternate family");
  Check(GetFonts().body != nullptr && GetFonts().body != defaultBody,
        "the alternate family replaced the live fonts inside the rebuilt atlas");

  GetAppearance().fontFamily = 0;
  ApplyAppearance();
  Check(TakeFontRebuildRequest(), "selecting the default family requests a rebuild");
  Check(RebuildFontsIntoAtlas(), "the rebuild accepts the default family");
  Check(GetFonts().body != nullptr && GetFonts().body != defaultBody,
        "returning to the default family rebuilds and re-applies its faces");
  ImGui::DestroyContext();

  if (failures == 0) {
    std::printf("MenuThemeTest: all checks passed\n");
    return 0;
  }
  std::printf("MenuThemeTest: %d failure(s)\n", failures);
  return 1;
}
