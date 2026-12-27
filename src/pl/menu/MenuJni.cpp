/**
 * @file MenuJni.cpp
 * @brief JNI surface for the in-game Mod Menu (org.chimeramc.client.preloader.PreloaderMenu).
 *
 * <p>Deliberately thin: the catalogue and the drained interactions cross as JSON, which keeps the
 * JNI to a handful of symbols and lets the menu's own C++ types stay in C++. The JSON shapes are
 * pinned by the Java-side tests, so a field rename on one side fails the build rather than the app.
 */

#include <jni.h>

#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "pl/Logger.hpp"
#include <cstdio>

#include "pl/menu/MenuHost.hpp"
#include "pl/menu/MenuTheme.hpp"
#include "pl/runtime/SafeJni.hpp"

namespace {

using nlohmann::json;

std::string JStringToUtf8(JNIEnv *env, jstring value) {
  if (value == nullptr) return {};
  const char *chars = env->GetStringUTFChars(value, nullptr);
  if (chars == nullptr) return {};
  std::string out(chars);
  env->ReleaseStringUTFChars(value, chars);
  return out;
}

pl::menu::MenuModuleRow ParseModule(const json &obj) {
  pl::menu::MenuModuleRow row;
  row.stableKey = obj.value("stable_key", std::string{});
  row.name = obj.value("name", std::string{});
  row.description = obj.value("description", std::string{});
  row.groupName = obj.value("group", std::string{});
  row.enabled = obj.value("enabled", false);
  row.favorite = obj.value("favorite", false);
  row.hasConfig = obj.value("has_config", false);
  row.unavailableReason = obj.value("unavailable", std::string{});
  row.riskWarning = obj.value("risk_warning", std::string{});
  row.riskAccepted = obj.value("risk_accepted", false);
  if (obj.contains("configs") && obj["configs"].is_array()) {
    for (const json &cfg : obj["configs"]) {
      pl::menu::MenuConfigRow config;
      config.key = cfg.value("key", std::string{});
      config.label = cfg.value("label", std::string{});
      config.value = cfg.value("value", std::string{});
      const std::string kind = cfg.value("kind", std::string{"toggle"});
      config.kind = kind == "slider"     ? pl::menu::MenuConfigKind::Slider
                    : kind == "readonly" ? pl::menu::MenuConfigKind::ReadOnly
                                         : pl::menu::MenuConfigKind::Toggle;
      config.floatValue = cfg.value("float_value", 0.0f);
      config.floatMin = cfg.value("float_min", 0.0f);
      config.floatMax = cfg.value("float_max", 1.0f);
      row.configs.push_back(std::move(config));
    }
  }
  return row;
}

} // namespace

extern "C" {

JNIEXPORT void JNICALL
Java_org_chimeramc_client_preloader_PreloaderMenu_nativeInstallMenu(JNIEnv *, jclass) {
  pl::menu::InstallMenu();
}

JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_PreloaderMenu_nativeSetLastWorld(
    JNIEnv *env, jclass, jboolean present, jstring name, jstring line1, jstring line2, jint width,
    jint height, jbyteArray rgba) {
  std::vector<unsigned char> pixels;
  if (rgba != nullptr) {
    const jint length = env->GetArrayLength(rgba);
    // The size is checked by SetLastWorld against width x height; this only bounds the copy so a
    // bad length cannot make a huge allocation.
    if (length > 0 && length <= 512 * 512 * 4) {
      pixels.resize(static_cast<std::size_t>(length));
      env->GetByteArrayRegion(rgba, 0, length, reinterpret_cast<jbyte *>(pixels.data()));
    }
  }
  const bool ok = pl::menu::SetLastWorld(present == JNI_TRUE, JStringToUtf8(env, name),
                                         JStringToUtf8(env, line1), JStringToUtf8(env, line2),
                                         static_cast<int>(width), static_cast<int>(height), pixels);
  return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_PreloaderMenu_nativeSetCosmetics(JNIEnv *env, jclass,
                                                                     jstring jsonText) {
  const std::string text = JStringToUtf8(env, jsonText);
  std::vector<pl::menu::MenuCosmeticRow> cosmetics;
  try {
    const json parsed = json::parse(text.empty() ? "{}" : text);
    if (parsed.contains("cosmetics") && parsed["cosmetics"].is_array()) {
      for (const json &entry : parsed["cosmetics"]) {
        pl::menu::MenuCosmeticRow row;
        row.stableKey = entry.value("key", std::string{});
        row.name = entry.value("name", std::string{});
        row.category = entry.value("category", std::string{});
        row.equipped = entry.value("equipped", false);
        cosmetics.push_back(std::move(row));
      }
    }
  } catch (const std::exception &e) {
    plRuntimeLogger.warn("Mod Menu: cosmetics JSON rejected: {}", e.what());
    return JNI_FALSE;
  }
  pl::menu::SetCosmetics(std::move(cosmetics));
  return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_org_chimeramc_client_preloader_PreloaderMenu_nativeSetControllerState(
    JNIEnv *env, jclass, jboolean connected, jstring profileName, jobjectArray profiles,
    jint activeIndex) {
  std::vector<std::string> names;
  if (profiles != nullptr) {
    const jsize count = env->GetArrayLength(profiles);
    names.reserve(static_cast<std::size_t>(count));
    for (jsize i = 0; i < count; ++i) {
      auto element = static_cast<jstring>(env->GetObjectArrayElement(profiles, i));
      names.push_back(JStringToUtf8(env, element));
      if (element != nullptr) env->DeleteLocalRef(element);
    }
  }
  pl::menu::SetControllerState(connected == JNI_TRUE, JStringToUtf8(env, profileName),
                               std::move(names), static_cast<int>(activeIndex));
}

JNIEXPORT void JNICALL
Java_org_chimeramc_client_preloader_PreloaderMenu_nativeSetProfiles(JNIEnv *env, jclass,
                                                                    jobjectArray names,
                                                                    jint activeIndex) {
  std::vector<std::string> out;
  if (names != nullptr) {
    const jsize count = env->GetArrayLength(names);
    out.reserve(static_cast<std::size_t>(count));
    for (jsize i = 0; i < count; ++i) {
      auto element = static_cast<jstring>(env->GetObjectArrayElement(names, i));
      out.push_back(JStringToUtf8(env, element));
      if (element != nullptr) env->DeleteLocalRef(element);
    }
  }
  pl::menu::SetProfiles(std::move(out), static_cast<int>(activeIndex));
}

JNIEXPORT void JNICALL
Java_org_chimeramc_client_preloader_PreloaderMenu_nativeSetVoiceState(
    JNIEnv *, jclass, jboolean enabled, jboolean micEnabled, jfloat volume01, jfloat range01) {
  pl::menu::SetVoiceState(enabled == JNI_TRUE, micEnabled == JNI_TRUE,
                          static_cast<float>(volume01), static_cast<float>(range01));
}

JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_PreloaderMenu_nativeSetAppearance(JNIEnv *env, jclass,
                                                                      jstring encoded) {
  if (encoded == nullptr) return JNI_FALSE;
  const char *chars = env->GetStringUTFChars(encoded, nullptr);
  if (chars == nullptr) return JNI_FALSE;
  const bool ok = pl::menu::SetAppearance(chars);
  env->ReleaseStringUTFChars(encoded, chars);
  return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_org_chimeramc_client_preloader_PreloaderMenu_nativeMenuStatus(JNIEnv *env, jclass) {
  const pl::menu::MenuStatus s = pl::menu::GetStatus();
  // The reason strings are fixed literals with no quote or backslash, so they embed as-is.
  char buffer[512];
  std::snprintf(buffer, sizeof buffer,
                "{\"wanted\":%s,\"hook\":%s,\"imgui\":%s,\"live\":%s,\"open\":%s,"
                "\"presents\":%llu,\"frames\":%llu,\"w\":%d,\"h\":%d,\"reason\":\"%s\"}",
                s.wanted ? "true" : "false", s.presentHookLive ? "true" : "false",
                s.imguiReady ? "true" : "false", s.live ? "true" : "false",
                s.open ? "true" : "false", static_cast<unsigned long long>(s.presents),
                static_cast<unsigned long long>(s.menuFrames), s.viewportWidth, s.viewportHeight,
                s.reason);
  return env->NewStringUTF(buffer);
}

JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_PreloaderMenu_nativeIsMenuLive(JNIEnv *, jclass) {
  return pl::menu::IsMenuLive() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_org_chimeramc_client_preloader_PreloaderMenu_nativeSetMenuOpen(JNIEnv *, jclass,
                                                                    jboolean open) {
  pl::menu::SetOpen(open == JNI_TRUE);
}

JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_PreloaderMenu_nativeIsMenuOpen(JNIEnv *, jclass) {
  return pl::menu::IsOpen() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_org_chimeramc_client_preloader_PreloaderMenu_nativePushTouch(
    JNIEnv *, jclass, jint action, jfloat x, jfloat y, jfloat viewportWidth,
    jfloat viewportHeight) {
  pl::menu::TouchInput touch;
  touch.action = static_cast<int>(action);
  touch.x = static_cast<float>(x);
  touch.y = static_cast<float>(y);
  touch.viewportWidth = static_cast<float>(viewportWidth);
  touch.viewportHeight = static_cast<float>(viewportHeight);
  pl::menu::PushTouch(touch);
}

JNIEXPORT void JNICALL
Java_org_chimeramc_client_preloader_PreloaderMenu_nativePushPadButton(JNIEnv *, jclass,
                                                                      jint button, jboolean down) {
  pl::menu::PushPadButton(static_cast<int>(button), down == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_org_chimeramc_client_preloader_PreloaderMenu_nativePushPadStick(JNIEnv *, jclass, jfloat x,
                                                                     jfloat y) {
  pl::menu::PushPadStick(static_cast<float>(x), static_cast<float>(y));
}

JNIEXPORT void JNICALL
Java_org_chimeramc_client_preloader_PreloaderMenu_nativePushBack(JNIEnv *, jclass) {
  pl::menu::PushBack();
}

JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_PreloaderMenu_nativeSetCatalogue(JNIEnv *env, jclass,
                                                                     jstring jsonText) {
  const std::string text = JStringToUtf8(env, jsonText);
  std::vector<pl::menu::MenuModuleRow> modules;
  std::string emptyReason;
  try {
    const json parsed = json::parse(text.empty() ? "{}" : text);
    if (parsed.contains("modules") && parsed["modules"].is_array()) {
      for (const json &entry : parsed["modules"]) modules.push_back(ParseModule(entry));
    }
    emptyReason = parsed.value("empty_reason", std::string{});
  } catch (const std::exception &e) {
    // A malformed catalogue must not take the render thread down: log and show nothing.
    plRuntimeLogger.warn("Mod Menu: catalogue JSON rejected: {}", e.what());
    return JNI_FALSE;
  }
  pl::menu::SetCatalogue(std::move(modules), std::move(emptyReason));
  return JNI_TRUE;
}

JNIEXPORT jstring JNICALL
Java_org_chimeramc_client_preloader_PreloaderMenu_nativeDrainEvents(JNIEnv *env, jclass) {
  json array = json::array();
  for (const pl::menu::MenuEvent &event : pl::menu::DrainEvents()) {
    const char *kind = "close";
    switch (event.kind) {
    case pl::menu::MenuEventKind::ToggleModule: kind = "toggle_module"; break;
    case pl::menu::MenuEventKind::AcceptRisk: kind = "accept_risk"; break;
    case pl::menu::MenuEventKind::SetConfig: kind = "set_config"; break;
    case pl::menu::MenuEventKind::ToggleFavorite: kind = "toggle_favorite"; break;
    case pl::menu::MenuEventKind::Close: kind = "close"; break;
    case pl::menu::MenuEventKind::Appearance: kind = "appearance"; break;
    case pl::menu::MenuEventKind::EditHud: kind = "edit_hud"; break;
    case pl::menu::MenuEventKind::ToggleCosmetic: kind = "toggle_cosmetic"; break;
    case pl::menu::MenuEventKind::SetControllerProfile: kind = "controller_profile"; break;
    case pl::menu::MenuEventKind::SetProfile: kind = "set_profile"; break;
    case pl::menu::MenuEventKind::SaveProfile: kind = "save_profile"; break;
    case pl::menu::MenuEventKind::VoiceEnabled: kind = "voice_enabled"; break;
    case pl::menu::MenuEventKind::VoiceConfig: kind = "voice_config"; break;
    case pl::menu::MenuEventKind::HudConfig: kind = "hud_config"; break;
    }
    array.push_back({{"kind", kind}, {"key", event.stableKey}, {"value", event.value}});
  }
  return env->NewStringUTF(array.dump().c_str());
}

JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_PreloaderMenu_nativeRegisterFont(JNIEnv *env, jclass,
                                                                     jint role,
                                                                     jbyteArray data) {
  if (data == nullptr) return JNI_FALSE;
  const jsize length = env->GetArrayLength(data);
  if (length <= 0) return JNI_FALSE;
  std::vector<unsigned char> bytes(static_cast<std::size_t>(length));
  env->GetByteArrayRegion(data, 0, length,
                          reinterpret_cast<jbyte *>(bytes.data()));
  const auto fontRole = static_cast<pl::menu::theme::FontRole>(role);
  return pl::menu::RegisterFont(fontRole, bytes.data(), length) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_PreloaderMenu_nativeRegisterFontAlt(JNIEnv *env, jclass,
                                                                        jint role,
                                                                        jbyteArray data) {
  if (data == nullptr) return JNI_FALSE;
  const jsize length = env->GetArrayLength(data);
  if (length <= 0) return JNI_FALSE;
  std::vector<unsigned char> bytes(static_cast<std::size_t>(length));
  env->GetByteArrayRegion(data, 0, length,
                          reinterpret_cast<jbyte *>(bytes.data()));
  const auto fontRole = static_cast<pl::menu::theme::FontRole>(role);
  return pl::menu::RegisterFontAlt(fontRole, bytes.data(), length) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_PreloaderMenu_nativeSetHudWidgets(JNIEnv *env, jclass,
                                                                      jstring jsonText) {
  const std::string text = JStringToUtf8(env, jsonText);
  const json parsed = json::parse(text.empty() ? "{}" : text, nullptr, false);
  if (!parsed.is_object()) return JNI_FALSE;
  std::vector<std::string> mods;
  std::vector<float> xs, ys;
  std::vector<int> sizes, opacities;
  if (parsed["widgets"].is_array()) {
    for (const json &entry : parsed["widgets"]) {
      if (!entry.is_object()) continue;
      if (!entry["mod"].is_string()) continue;
      mods.push_back(entry["mod"].get<std::string>());
      xs.push_back(entry.value("x", 0.5f));
      ys.push_back(entry.value("y", 0.2f));
      sizes.push_back(entry.value("size", 40));
      opacities.push_back(entry.value("opacity", 80));
    }
  }
  pl::menu::SetHudWidgets(std::move(mods), std::move(xs), std::move(ys), std::move(sizes),
                          std::move(opacities));
  return JNI_TRUE;
}

} // extern "C"
