/**
 * @file MenuAppearanceTest.cpp
 * @brief Host test for the Mod Menu's appearance settings: the saved form, the clamps, and the rule
 * that picks light or dark text.
 */

#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <string>

#include "imgui.h"
#include "pl/menu/MenuTheme.hpp"

namespace theme = pl::menu::theme;

namespace {

int checks = 0;

void expect(bool condition, const char *what) {
  ++checks;
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::abort();
  }
}

} // namespace

int main() {
  theme::Appearance &ap = theme::GetAppearance();

  // The defaults reproduce the original navy menu.
  expect(ap.accentRgb == 0x4A78FF && ap.panelRgb == 0x0C1638 && !ap.glassOn, "defaults are the original look");
  expect(theme::PanelAlpha() == 238, "glass off keeps the original panel opacity");
  expect(theme::UsesLightText(), "the default navy panel gets light text");

  // Round trip.
  ap.accentRgb = 0xF5A742;
  ap.panelRgb = 0x101820;
  ap.glassOn = true;
  ap.glassPercent = 70;
  ap.textMode = 1;
  const std::string saved = theme::EncodeAppearance();
  expect(saved == "accent=F5A742;panel=101820;glass=70;on=1;text=1;fs=1;ms=1;cr=16;shd=0;ff=0",
         "the saved form is stable");
  ap = theme::Appearance{};
  expect(theme::DecodeAppearance(saved), "a saved form decodes");
  expect(ap.accentRgb == 0xF5A742 && ap.panelRgb == 0x101820 && ap.glassOn && ap.glassPercent == 70 &&
             ap.textMode == 1,
         "every field survives the round trip");

  // Font and menu scale round-trip, and a damaged scale is clamped to its usable range.
  ap.fontScale = 1.25f;
  ap.menuScale = 0.9f;
  const std::string scaled = theme::EncodeAppearance();
  ap = theme::Appearance{};
  expect(theme::DecodeAppearance(scaled), "a scaled form decodes");
  expect(std::abs(ap.fontScale - 1.25f) < 0.001f && std::abs(ap.menuScale - 0.9f) < 0.001f,
         "font and menu scale survive the round trip");
  expect(theme::DecodeAppearance("fs=9;ms=0.1"), "an out-of-range scale still decodes");
  expect(ap.fontScale == 1.4f && ap.menuScale == 0.75f, "an out-of-range scale is clamped");

  // Corner radius and text shadow round-trip, and a damaged radius is clamped to its usable range.
  ap.cornerRadius = 20;
  ap.textShadow = true;
  const std::string rounded = theme::EncodeAppearance();
  ap = theme::Appearance{};
  expect(theme::DecodeAppearance(rounded), "a rounded form decodes");
  expect(ap.cornerRadius == 20 && ap.textShadow, "corner radius and text shadow survive the round trip");
  expect(theme::DecodeAppearance("cr=99;shd=0"), "an out-of-range radius still decodes");
  expect(ap.cornerRadius == 24, "an out-of-range radius is clamped");

  // Font family round-trips and a damaged family is clamped to a valid one.
  ap.fontFamily = 1;
  const std::string family = theme::EncodeAppearance();
  ap = theme::Appearance{};
  expect(theme::DecodeAppearance(family), "a family form decodes");
  expect(ap.fontFamily == 1, "the alternate family survives the round trip");
  expect(theme::DecodeAppearance("ff=9"), "an out-of-range family still decodes");
  expect(ap.fontFamily == 0, "an out-of-range family is clamped");

  // Clamps: a damaged file must not produce nonsense.
  expect(theme::DecodeAppearance("glass=999;text=7;accent=1FFFFFFF"), "out-of-range values still decode");
  expect(ap.glassPercent == 100 && ap.textMode == 2, "out-of-range values are clamped");
  expect(ap.accentRgb <= 0xFFFFFF, "a colour wider than 24 bits is masked");

  // Garbage changes nothing.
  const theme::Appearance before = ap;
  expect(!theme::DecodeAppearance("???"), "garbage is rejected");
  expect(!theme::DecodeAppearance(""), "an empty string is rejected");
  expect(ap.accentRgb == before.accentRgb && ap.textMode == before.textMode, "a rejected string changes nothing");

  // Text contrast.
  ap = theme::Appearance{};
  ap.panelRgb = 0xFFFFFF;
  ap.glassOn = false;
  ap.textMode = 0;
  expect(!theme::UsesLightText(), "auto picks dark text on a white panel");
  ap.panelRgb = 0x000000;
  expect(theme::UsesLightText(), "auto picks light text on a black panel");
  ap.panelRgb = 0xFFFFFF;
  ap.textMode = 1;
  expect(theme::UsesLightText(), "an explicit light mode wins over the panel");
  ap.textMode = 2;
  ap.panelRgb = 0x000000;
  expect(!theme::UsesLightText(), "an explicit dark mode wins over the panel");
  expect(theme::colour::Text() != theme::colour::Text2(), "the text roles stay distinct");

  // Glass lowers the opacity, never below the readable floor.
  ap = theme::Appearance{};
  ap.glassOn = true;
  ap.glassPercent = 100;
  expect(theme::PanelAlpha() == 110, "full glass bottoms out at the floor");
  ap.glassPercent = 0;
  expect(theme::PanelAlpha() == 238, "glass at zero is as opaque as off");

  std::printf("MenuAppearanceTest: %d checks passed\n", checks);
  return 0;
}
