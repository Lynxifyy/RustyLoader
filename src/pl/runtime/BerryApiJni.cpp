/**
 * @file BerryApiJni.cpp
 * @brief JNI surface for the BerryAPI bridge (see BerryApiBridge.h).
 *
 * <p>Every entry is a thin copy of a cached reading; nothing here blocks or allocates beyond one
 * short string for the version and summary. The launcher calls these from the Diagnostics screen and
 * once at launch, not from a per-frame path.
 */

#include <jni.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include <string>

#include "pl/runtime/BerryApiBridge.h"
#include "pl/runtime/InputInjection.h"

namespace {

jstring NewJString(JNIEnv *env, const std::string &value) {
  return env->NewStringUTF(value.c_str());
}

std::string JStringToUtf8(JNIEnv *env, jstring value) {
  if (value == nullptr) return std::string();
  const char *chars = env->GetStringUTFChars(value, nullptr);
  if (chars == nullptr) return std::string();
  std::string out(chars);
  env->ReleaseStringUTFChars(value, chars);
  return out;
}

} // namespace

extern "C" {

JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeEnsureLoaded(JNIEnv *, jclass) {
  return pl::berry::EnsureLoaded() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeIsAvailable(JNIEnv *, jclass) {
  return pl::berry::Available() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeIsAttached(JNIEnv *, jclass) {
  return pl::berry::Attached() ? JNI_TRUE : JNI_FALSE;
}

namespace {

/**
 * @brief Caches the injector's Java sink, then installs the injector.
 *
 * <p>Runs on a Java thread (these entry points are called from `BerryApi`), which is the only place
 * `FindClass` resolves against the app's class loader; a thread this code attached itself would
 * search the system loader and find nothing. A missing class is not fatal: the injector then
 * reports every press as not delivered, which is the honest answer.
 */
void BindInputSink(JNIEnv *env) {
  if (env == nullptr) return;
  jclass sink = env->FindClass("org/chimeramc/client/core/berry/BerryInputBridge");
  if (sink == nullptr) {
    env->ExceptionClear();
    return;
  }
  pl::berry::SetInputSink(env, sink);
  env->DeleteLocalRef(sink);
  pl::berry::InstallInputInjector();
}

} // namespace

JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeEnsureAttached(JNIEnv *env, jclass) {
  const bool attached = pl::berry::EnsureAttached();
  if (attached) BindInputSink(env);
  return attached ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeEnsureAttachedWithConfig(
    JNIEnv *env, jclass, jstring scriptDirectory, jstring anchorKey, jboolean devMode,
    jstring dataDirectory, jlong localPlayerId) {
  const bool attached = pl::berry::EnsureAttachedWithConfig(
      JStringToUtf8(env, scriptDirectory), JStringToUtf8(env, anchorKey), devMode == JNI_TRUE,
      JStringToUtf8(env, dataDirectory), static_cast<std::uint64_t>(localPlayerId));
  if (attached) BindInputSink(env);
  return attached ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeVersion(JNIEnv *env, jclass) {
  return NewJString(env, pl::berry::Version());
}

JNIEXPORT jstring JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeRecentLog(JNIEnv *env, jclass) {
  return NewJString(env, pl::berry::RecentLog());
}

/** Pumps BerryAPI's frame and 20 Hz tick from the game's frame pump. */
JNIEXPORT void JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativePumpFrame(JNIEnv *, jclass, jdouble dtSeconds) {
  pl::berry::PumpFrame(dtSeconds);
}

/** The live script-host state as `key=value` lines, so Java parses without a shared struct. */
JNIEXPORT jstring JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeScriptStatus(JNIEnv *env, jclass) {
  const pl::berry::ScriptState state = pl::berry::ScriptStatus();
  std::string out;
  out += "loaded=";
  out += state.loaded ? "1" : "0";
  out += "\nsuspended=";
  out += state.suspended ? "1" : "0";
  out += "\nname=";
  out += state.name;
  out += "\nversion=";
  out += state.version;
  out += "\nerror=";
  out += state.lastError;
  out += "\nticks=";
  out += std::to_string(state.ticks);
  out += "\nframes=";
  out += std::to_string(state.frames);
  return NewJString(env, out);
}

/** Runs one pending reload check; true when a new revision was accepted. */
JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeScriptReload(JNIEnv *, jclass) {
  return pl::berry::ScriptReload() ? JNI_TRUE : JNI_FALSE;
}

/** The capability mask as a plain int, so the Java side maps bits without a shared enum. */
JNIEXPORT jint JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeCapabilities(JNIEnv *, jclass) {
  return static_cast<jint>(static_cast<std::uint32_t>(pl::berry::Capabilities()));
}

JNIEXPORT jstring JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeSummary(JNIEnv *env, jclass) {
  return NewJString(env, pl::berry::Summary());
}

JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeBindWorldSeam(JNIEnv *, jclass) {
  return pl::berry::BindWorldSeam() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeWorldSeamBound(JNIEnv *, jclass) {
  return pl::berry::WorldSeamBound() ? JNI_TRUE : JNI_FALSE;
}

} // extern "C"

// --- Replay surface -------------------------------------------------------------------------
//
// The launcher's replay screen drives these. Each is a thin call onto the resolved surface; a
// missing library or a missing ABI answers the fail-closed default (false / -1 / empty), so the
// screen can show "not available" rather than crash.

#include "pl/runtime/BerryReplayMirror.hpp"

namespace {

const pl::berry::ReplayApiMirror *Replay() { return pl::berry::ReplayApi(); }

} // namespace

extern "C" {

/** True when the replay surface resolved and passed its ABI check. */
JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeReplayAvailable(JNIEnv *, jclass) {
  return pl::berry::ReplayAvailable() ? JNI_TRUE : JNI_FALSE;
}

/** True when a replay is loaded. */
JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeReplayLoaded(JNIEnv *, jclass) {
  const pl::berry::ReplayApiMirror *api = Replay();
  return (api != nullptr && api->loaded != nullptr && api->loaded() != 0) ? JNI_TRUE : JNI_FALSE;
}

/**
 * The replay summary as {loaded, first_tick, last_tick, section_count, record_count,
 * payload_bytes, build_id, protocol_version}, or an empty array when the surface is absent. The
 * ticks are narrowed to jlong, which is exact for any tick this build can reach.
 */
JNIEXPORT jlongArray JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeReplayInfo(JNIEnv *env, jclass) {
  const pl::berry::ReplayApiMirror *api = Replay();
  if (api == nullptr || api->info == nullptr) return env->NewLongArray(0);
  pl::berry::ReplayInfoMirror info{};
  if (api->info(&info) != 0) return env->NewLongArray(0);
  jlong values[8] = {
      info.loaded,
      static_cast<jlong>(info.first_tick),
      static_cast<jlong>(info.last_tick),
      info.section_count,
      info.record_count,
      static_cast<jlong>(info.payload_bytes),
      info.build_id,
      info.protocol_version,
  };
  jlongArray out = env->NewLongArray(8);
  if (out != nullptr) env->SetLongArrayRegion(out, 0, 8, values);
  return out;
}

/** The playback state as {active, playing, active_world, tick, speed_bits}, or empty. */
JNIEXPORT jlongArray JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeReplayPlayback(JNIEnv *env, jclass) {
  const pl::berry::ReplayApiMirror *api = Replay();
  if (api == nullptr || api->playback == nullptr) return env->NewLongArray(0);
  pl::berry::ReplayPlaybackMirror pb{};
  api->playback(&pb);
  float speed = pb.speed;
  std::uint32_t bits = 0;
  static_assert(sizeof(bits) == sizeof(speed), "speed is a 32-bit float");
  std::memcpy(&bits, &speed, sizeof(bits));
  jlong values[5] = {
      pb.active,
      pb.playing,
      pb.active_world,
      static_cast<jlong>(pb.tick),
      static_cast<jlong>(bits),
  };
  jlongArray out = env->NewLongArray(5);
  if (out != nullptr) env->SetLongArrayRegion(out, 0, 5, values);
  return out;
}

/** Decodes a replay from bytes. Returns the status code (0 = ok). */
JNIEXPORT jint JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeReplayLoad(JNIEnv *env, jclass,
                                                              jbyteArray bytes) {
  const pl::berry::ReplayApiMirror *api = Replay();
  if (api == nullptr || api->load == nullptr) {
    return static_cast<jint>(pl::berry::ReplayStatus::NotAttached);
  }
  if (bytes == nullptr) return static_cast<jint>(pl::berry::ReplayStatus::BadArgument);
  const jsize len = env->GetArrayLength(bytes);
  if (len <= 0) return static_cast<jint>(pl::berry::ReplayStatus::BadArgument);
  jbyte *raw = env->GetByteArrayElements(bytes, nullptr);
  if (raw == nullptr) return static_cast<jint>(pl::berry::ReplayStatus::BadArgument);
  const jint status = api->load(raw, static_cast<std::size_t>(len));
  env->ReleaseByteArrayElements(bytes, raw, JNI_ABORT);
  return status;
}

/** Starts playback. Returns the status code. */
JNIEXPORT jint JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeReplayPlay(JNIEnv *, jclass) {
  const pl::berry::ReplayApiMirror *api = Replay();
  if (api == nullptr || api->play == nullptr) {
    return static_cast<jint>(pl::berry::ReplayStatus::NotAttached);
  }
  return api->play();
}

/** Seeks to an absolute tick. Returns the status code. */
JNIEXPORT jint JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeReplaySeek(JNIEnv *, jclass, jlong tick) {
  const pl::berry::ReplayApiMirror *api = Replay();
  if (api == nullptr || api->seek == nullptr) {
    return static_cast<jint>(pl::berry::ReplayStatus::NotAttached);
  }
  return api->seek(static_cast<std::uint64_t>(tick));
}

/** Sets the playback speed when the surface provides it; a no-op otherwise. */
JNIEXPORT void JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeReplaySetSpeed(JNIEnv *, jclass, jfloat speed) {
  const pl::berry::ReplayApiMirror *api = Replay();
  if (api != nullptr && api->set_speed != nullptr) api->set_speed(speed);
}

/** Stops playback and releases the world. */
JNIEXPORT void JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeReplayStop(JNIEnv *, jclass) {
  const pl::berry::ReplayApiMirror *api = Replay();
  if (api != nullptr && api->stop != nullptr) api->stop();
}

/** Pauses playback. */
JNIEXPORT void JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeReplayPause(JNIEnv *, jclass) {
  const pl::berry::ReplayApiMirror *api = Replay();
  if (api != nullptr && api->pause != nullptr) api->pause();
}

/** Drops the loaded replay. */
JNIEXPORT void JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeReplayUnload(JNIEnv *, jclass) {
  const pl::berry::ReplayApiMirror *api = Replay();
  if (api != nullptr && api->unload != nullptr) api->unload();
}

/** The library's status line, or "" when unavailable. */
JNIEXPORT jstring JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeReplayStatus(JNIEnv *env, jclass) {
  const pl::berry::ReplayApiMirror *api = Replay();
  if (api == nullptr || api->status == nullptr) return env->NewStringUTF("");
  const char *s = api->status();
  return env->NewStringUTF(s != nullptr ? s : "");
}

/**
 * Encodes the loaded replay (or the capture the library holds) to container bytes.
 *
 * <p>This is the recorder half: BerryAPI's replay service keeps a capture of the live stream, and
 * its {@code save} exports it — the loaded replay when one is loaded, the capture otherwise. The
 * launcher writes those bytes to a {@code .glowreplay} file, so a recording made inside the game
 * becomes a replay the launcher can list and hand back to BerryAPI to play.
 *
 * <p>Fail-closed: a missing surface, a null {@code save}, or a {@code save} that returns null all
 * answer an empty array, which the Java side reads as "no replay to save" rather than a crash.
 */
JNIEXPORT jbyteArray JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeReplaySave(JNIEnv *env, jclass) {
  const pl::berry::ReplayApiMirror *api = Replay();
  if (api == nullptr || api->save == nullptr) return env->NewByteArray(0);
  std::size_t len = 0;
  const void *bytes = api->save(&len);
  if (bytes == nullptr || len == 0) return env->NewByteArray(0);
  jbyteArray out = env->NewByteArray(static_cast<jsize>(len));
  if (out != nullptr) {
    env->SetByteArrayRegion(out, 0, static_cast<jsize>(len),
                            reinterpret_cast<const jbyte *>(bytes));
  }
  return out;
}

// --- Replay capture (ABI v2) ----------------------------------------------------------------
//
// The recorder half: a host that can see the game's network stream records it here. A Bedrock
// session's entity spawns, movement, block updates and inventory all arrive as packets, so the
// packet stream is the world data - no game-memory offset is needed to reconstruct it. These are
// thin calls onto the resolved surface; a library built before the capture ABI answers the
// fail-closed default rather than being driven through a null pointer.

/** True when the surface provides the packet capture (ABI v2). */
JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeReplayCaptureAvailable(JNIEnv *, jclass) {
  const pl::berry::ReplayApiMirror *api = Replay();
  return (api != nullptr && pl::berry::ReplayCaptureUsable(*api)) ? JNI_TRUE : JNI_FALSE;
}

/** Begins a capture session. Returns the ABI status (0 = ok). */
JNIEXPORT jint JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeReplayCaptureStart(JNIEnv *, jclass) {
  const pl::berry::ReplayApiMirror *api = Replay();
  if (api == nullptr || api->capture_start == nullptr) {
    return static_cast<jint>(pl::berry::ReplayStatus::NotAttached);
  }
  return api->capture_start();
}

/** Ends a capture session, keeping the captured replay for save. Returns the ABI status. */
JNIEXPORT jint JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeReplayCaptureStop(JNIEnv *, jclass) {
  const pl::berry::ReplayApiMirror *api = Replay();
  if (api == nullptr || api->capture_stop == nullptr) {
    return static_cast<jint>(pl::berry::ReplayStatus::NotAttached);
  }
  return api->capture_stop();
}

/** The capture state: 0 idle, 1 recording, 2 throttled, 3 stopped, or -1 when unavailable. */
JNIEXPORT jint JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeReplayCaptureState(JNIEnv *, jclass) {
  const pl::berry::ReplayApiMirror *api = Replay();
  if (api == nullptr || api->capture_state == nullptr) return -1;
  return api->capture_state();
}

/**
 * Records one packet. `dir` is 0 inbound, 1 outbound; `payload` is the body verbatim.
 * Returns the ABI status (0 = stored).
 */
JNIEXPORT jint JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeReplayCapturePacket(
    JNIEnv *env, jclass, jint dir, jint id, jbyteArray payload, jlong tick) {
  const pl::berry::ReplayApiMirror *api = Replay();
  if (api == nullptr || api->capture_packet == nullptr) {
    return static_cast<jint>(pl::berry::ReplayStatus::NotAttached);
  }
  if (payload == nullptr) return static_cast<jint>(pl::berry::ReplayStatus::BadArgument);
  const jsize len = env->GetArrayLength(payload);
  if (len <= 0) return static_cast<jint>(pl::berry::ReplayStatus::BadArgument);
  jbyte *raw = env->GetByteArrayElements(payload, nullptr);
  if (raw == nullptr) return static_cast<jint>(pl::berry::ReplayStatus::BadArgument);
  const jint status = api->capture_packet(static_cast<std::int32_t>(dir),
                                          static_cast<std::uint32_t>(id), raw,
                                          static_cast<std::size_t>(len),
                                          static_cast<std::uint64_t>(tick));
  env->ReleaseByteArrayElements(payload, raw, JNI_ABORT);
  return status;
}

} // extern "C"

// --- Governor surface -----------------------------------------------------------------------
//
// The launcher's FPS diagnostics read the adaptive quality governor through these. A missing
// library or a missing ABI answers the fail-closed default, so the screen shows "not available".

#include "pl/runtime/BerryGovernorMirror.hpp"

namespace {

const pl::berry::GovernorApiMirror *Governor() { return pl::berry::GovernorApi(); }

/** The raw 32 bits of a float, so a value in [0, 1) crosses JNI intact. */
std::uint32_t FloatBits(float value) {
  std::uint32_t bits = 0;
  std::memcpy(&bits, &value, sizeof(bits));
  return bits;
}

} // namespace

extern "C" {

/** True when the governor surface resolved and passed its ABI check. */
JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeGovernorAvailable(JNIEnv *, jclass) {
  return pl::berry::GovernorAvailable() ? JNI_TRUE : JNI_FALSE;
}

/**
 * The governor reading as {quality x6, thermal, thermallyLimited, platform, ceilingBits,
 * renderDistanceChunks, maxParticles, entityDistanceBits, animationDistanceBits,
 * cullFarEntities, lightingUpdatesPerTick, targetFps}, or an empty array when unavailable. Every
 * float (the six quality knobs, ceiling, entity and animation distance) crosses as its bit
 * pattern; a plain jlong cast would truncate each [0, 1) value to 0.
 */
JNIEXPORT jlongArray JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeGovernorStatus(JNIEnv *env, jclass) {
  const pl::berry::GovernorApiMirror *api = Governor();
  if (api == nullptr || api->status == nullptr) return env->NewLongArray(0);
  pl::berry::GovernorStatusMirror st{};
  api->status(&st);
  jlong values[17] = {
      static_cast<jlong>(FloatBits(st.quality[0])),
      static_cast<jlong>(FloatBits(st.quality[1])),
      static_cast<jlong>(FloatBits(st.quality[2])),
      static_cast<jlong>(FloatBits(st.quality[3])),
      static_cast<jlong>(FloatBits(st.quality[4])),
      static_cast<jlong>(FloatBits(st.quality[5])),
      st.thermal, st.thermally_limited, st.platform,
      static_cast<jlong>(FloatBits(st.ceiling)),
      st.render_distance_chunks, st.max_particles,
      static_cast<jlong>(FloatBits(st.entity_distance)),
      static_cast<jlong>(FloatBits(st.animation_distance)),
      st.cull_far_entities, st.lighting_updates_per_tick, st.target_fps,
  };
  jlongArray out = env->NewLongArray(17);
  if (out != nullptr) env->SetLongArrayRegion(out, 0, 17, values);
  return out;
}

/** Reports platform thermal pressure. Returns the action taken, or -1 when unavailable. */
JNIEXPORT jint JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeGovernorSetThermal(JNIEnv *, jclass,
                                                                      jint state) {
  const pl::berry::GovernorApiMirror *api = Governor();
  if (api == nullptr || api->set_thermal == nullptr) return -1;
  return api->set_thermal(state);
}

/** Sets the device class the governor tunes for; a no-op when unavailable. */
JNIEXPORT void JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeGovernorSetPlatform(JNIEnv *, jclass,
                                                                       jint platform) {
  const pl::berry::GovernorApiMirror *api = Governor();
  if (api != nullptr && api->set_platform != nullptr) api->set_platform(platform);
}

/** Sets a hard ceiling; a no-op when unavailable. */
JNIEXPORT void JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeGovernorSetCeiling(JNIEnv *, jclass,
                                                                      jfloat ceiling) {
  const pl::berry::GovernorApiMirror *api = Governor();
  if (api != nullptr && api->set_ceiling != nullptr) api->set_ceiling(ceiling);
}

} // extern "C"

// --- Cosmetics surface ----------------------------------------------------------------------
//
// The launcher's cosmetics screen drives BerryAPI's own cosmetics system through these: the
// catalog, the local loadout, the wardrobe presets, the remote-render gate and the service
// counters. A missing library or a missing ABI answers the fail-closed default, so the screen shows
// "not available" rather than crashing. The player-model hook is installed by the sweetloader itself
// (see CosmeticHook.cpp) once the game's player-render target is resolved; these JNI entries only
// expose its state, so Java never has to own a raw game pointer.

#include "pl/runtime/BerryCosmeticMirror.hpp"

namespace {

const pl::berry::CosmeticApiMirror *Cosmetic() { return pl::berry::CosmeticApi(); }

/** Reads a fixed-size C string into a Java string, stopping at the buffer's NUL. */
jstring FixedString(JNIEnv *env, const char *value, std::size_t cap) {
  if (value == nullptr) return env->NewStringUTF("");
  std::size_t len = 0;
  while (len < cap && value[len] != '\0') ++len;
  std::string s(value, len);
  return env->NewStringUTF(s.c_str());
}

} // namespace

extern "C" {

/** True when the cosmetics surface resolved and passed its ABI check. */
JNIEXPORT jboolean JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeCosmeticAvailable(JNIEnv *, jclass) {
  return pl::berry::CosmeticAvailable() ? JNI_TRUE : JNI_FALSE;
}

/**
 * Reloads the catalog from a pack directory and an asset directory. Returns the number of assets
 * registered, or 0 when the surface is absent or the load was refused.
 */
JNIEXPORT jint JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeCosmeticReload(JNIEnv *env, jclass,
                                                                 jstring packDir, jstring assetDir) {
  const pl::berry::CosmeticApiMirror *api = Cosmetic();
  if (api == nullptr || api->reload_packs == nullptr) return 0;
  const char *pack = packDir != nullptr ? env->GetStringUTFChars(packDir, nullptr) : nullptr;
  const char *asset = assetDir != nullptr ? env->GetStringUTFChars(assetDir, nullptr) : nullptr;
  const std::uint32_t count = api->reload_packs(pack, asset);
  if (pack != nullptr) env->ReleaseStringUTFChars(packDir, pack);
  if (asset != nullptr) env->ReleaseStringUTFChars(assetDir, asset);
  return static_cast<jint>(count);
}

/** The number of registered assets, or 0 when unavailable. */
JNIEXPORT jint JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeCosmeticRegistryCount(JNIEnv *, jclass) {
  const pl::berry::CosmeticApiMirror *api = Cosmetic();
  if (api == nullptr || api->registry_count == nullptr) return 0;
  return static_cast<jint>(api->registry_count());
}

/**
 * The catalog as an array of String[20] records, or an empty array when unavailable. Each record is
 * one asset, every field rendered as text so no numeric width crosses the boundary:
 * {id, slot, bone, geometry, texture, offsetX, offsetY, offsetZ, pitch, yaw, roll, scale,
 *  tintR, tintG, tintB, trail, animation, animationSpeed, pack, author}.
 */
JNIEXPORT jobjectArray JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeCosmeticCatalog(JNIEnv *env, jclass) {
  const pl::berry::CosmeticApiMirror *api = Cosmetic();
  jclass stringClass = env->FindClass("java/lang/String");
  // The Java signature is String[][]: the outer array's elements are String[],
  // not String. Storing a String[] into a String-element array throws
  // ArrayStoreException on the first asset.
  jclass rowClass = env->FindClass("[Ljava/lang/String;");
  // Every early exit goes through here so the FindClass refs never outlive the call.
  auto emptyArray = [&]() -> jobjectArray {
    jclass element = rowClass != nullptr ? rowClass
                     : (stringClass != nullptr ? stringClass : env->FindClass("java/lang/Object"));
    jobjectArray empty = env->NewObjectArray(0, element, nullptr);
    if (element != rowClass && element != stringClass) env->DeleteLocalRef(element);
    if (stringClass != nullptr) env->DeleteLocalRef(stringClass);
    if (rowClass != nullptr) env->DeleteLocalRef(rowClass);
    return empty;
  };
  if (api == nullptr || api->list == nullptr || stringClass == nullptr || rowClass == nullptr) {
    return emptyArray();
  }
  const std::uint32_t count = api->registry_count != nullptr ? api->registry_count() : 0;
  if (count == 0) return emptyArray();
  std::vector<pl::berry::CosmeticAssetMirror> records(count);
  std::size_t written = 0;
  if (api->list(records.data(), records.size(), &written) != 0) {
    return emptyArray();
  }
  constexpr jsize kFields = 20;
  jobjectArray out = env->NewObjectArray(static_cast<jsize>(written), rowClass, nullptr);
  if (out == nullptr) return emptyArray();
  auto num = [](double v) { char b[32]; std::snprintf(b, sizeof(b), "%g", v); return std::string(b); };
  for (jsize i = 0; i < static_cast<jsize>(written); ++i) {
    const pl::berry::CosmeticAssetMirror &r = records[static_cast<std::size_t>(i)];
    std::string fields[kFields] = {
        std::string(r.id), num(r.slot), num(r.bone), num(static_cast<double>(r.geometry)),
        num(static_cast<double>(r.texture)), num(r.offset_x), num(r.offset_y), num(r.offset_z),
        num(r.rotation_pitch), num(r.rotation_yaw), num(r.rotation_roll), num(r.scale),
        num(r.tint_r), num(r.tint_g), num(r.tint_b), num(r.trail), std::string(r.animation),
        num(r.animation_speed), std::string(r.pack), std::string(r.author)};
    jobjectArray record = env->NewObjectArray(kFields, stringClass, nullptr);
    if (record == nullptr) continue;
    for (jsize f = 0; f < kFields; ++f) {
      jstring s = env->NewStringUTF(fields[f].c_str());
      if (s != nullptr) {
        env->SetObjectArrayElement(record, f, s);
        // The array now holds its own reference; release the local one so a large catalog stays
        // within the 512-entry local reference table instead of aborting the VM mid-build.
        env->DeleteLocalRef(s);
      }
    }
    env->SetObjectArrayElement(out, i, record);
    env->DeleteLocalRef(record);
  }
  env->DeleteLocalRef(stringClass);
  env->DeleteLocalRef(rowClass);
  return out;
}

/** Equips an asset on the local player. Returns the ABI status (0 = ok). */
JNIEXPORT jint JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeCosmeticEquip(JNIEnv *env, jclass, jstring id) {
  const pl::berry::CosmeticApiMirror *api = Cosmetic();
  if (api == nullptr || api->equip == nullptr) {
    return static_cast<jint>(pl::berry::CosmeticStatus::NotAttached);
  }
  if (id == nullptr) return static_cast<jint>(pl::berry::CosmeticStatus::BadArgument);
  const char *asset = env->GetStringUTFChars(id, nullptr);
  if (asset == nullptr) return static_cast<jint>(pl::berry::CosmeticStatus::BadArgument);
  const jint status = api->equip(asset);
  env->ReleaseStringUTFChars(id, asset);
  return status;
}

/** Removes whatever is in a slot. Returns the ABI status. */
JNIEXPORT jint JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeCosmeticUnequip(JNIEnv *, jclass, jint slot) {
  const pl::berry::CosmeticApiMirror *api = Cosmetic();
  if (api == nullptr || api->unequip == nullptr) {
    return static_cast<jint>(pl::berry::CosmeticStatus::NotAttached);
  }
  return api->unequip(slot);
}

/** The asset id equipped in a slot, or "" when empty or unavailable. */
JNIEXPORT jstring JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeCosmeticEquipped(JNIEnv *env, jclass, jint slot) {
  const pl::berry::CosmeticApiMirror *api = Cosmetic();
  if (api == nullptr || api->equipped == nullptr) return env->NewStringUTF("");
  char buf[pl::berry::kCosmeticMaxId];
  if (api->equipped(slot, buf, sizeof(buf)) != 0) return env->NewStringUTF("");
  return env->NewStringUTF(buf);
}

/** Empties the local loadout. Returns the ABI status. */
JNIEXPORT jint JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeCosmeticClearLoadout(JNIEnv *, jclass) {
  const pl::berry::CosmeticApiMirror *api = Cosmetic();
  if (api == nullptr || api->clear_loadout == nullptr) {
    return static_cast<jint>(pl::berry::CosmeticStatus::NotAttached);
  }
  return api->clear_loadout();
}

/** Saves the current loadout as a preset. Returns the ABI status. */
JNIEXPORT jint JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeCosmeticSavePreset(JNIEnv *env, jclass,
                                                                     jstring name) {
  const pl::berry::CosmeticApiMirror *api = Cosmetic();
  if (api == nullptr || api->save_preset == nullptr) {
    return static_cast<jint>(pl::berry::CosmeticStatus::NotAttached);
  }
  if (name == nullptr) return static_cast<jint>(pl::berry::CosmeticStatus::BadArgument);
  const char *n = env->GetStringUTFChars(name, nullptr);
  if (n == nullptr) return static_cast<jint>(pl::berry::CosmeticStatus::BadArgument);
  const jint status = api->save_preset(n);
  env->ReleaseStringUTFChars(name, n);
  return status;
}

/** Replaces the loadout with a preset. Returns the ABI status. */
JNIEXPORT jint JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeCosmeticApplyPreset(JNIEnv *env, jclass,
                                                                      jstring name) {
  const pl::berry::CosmeticApiMirror *api = Cosmetic();
  if (api == nullptr || api->apply_preset == nullptr) {
    return static_cast<jint>(pl::berry::CosmeticStatus::NotAttached);
  }
  if (name == nullptr) return static_cast<jint>(pl::berry::CosmeticStatus::BadArgument);
  const char *n = env->GetStringUTFChars(name, nullptr);
  if (n == nullptr) return static_cast<jint>(pl::berry::CosmeticStatus::BadArgument);
  const jint status = api->apply_preset(n);
  env->ReleaseStringUTFChars(name, n);
  return status;
}

/** 1 when a preset exists, 0 when not, -1 when unavailable. */
JNIEXPORT jint JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeCosmeticHasPreset(JNIEnv *env, jclass,
                                                                    jstring name) {
  const pl::berry::CosmeticApiMirror *api = Cosmetic();
  if (api == nullptr || api->has_preset == nullptr) return -1;
  if (name == nullptr) return -1;
  const char *n = env->GetStringUTFChars(name, nullptr);
  if (n == nullptr) return -1;
  const jint has = api->has_preset(n);
  env->ReleaseStringUTFChars(name, n);
  return has;
}

/** The preset names as a String[], or an empty array when unavailable. */
JNIEXPORT jobjectArray JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeCosmeticPresetNames(JNIEnv *env, jclass) {
  jclass stringClass = env->FindClass("java/lang/String");
  const pl::berry::CosmeticApiMirror *api = Cosmetic();
  // Every early exit goes through here so the FindClass ref never outlives the call.
  auto emptyArray = [&]() -> jobjectArray {
    jclass element = stringClass != nullptr ? stringClass : env->FindClass("java/lang/Object");
    jobjectArray empty = env->NewObjectArray(0, element, nullptr);
    if (element != stringClass) env->DeleteLocalRef(element);
    if (stringClass != nullptr) env->DeleteLocalRef(stringClass);
    return empty;
  };
  if (api == nullptr || api->preset_names == nullptr) {
    return emptyArray();
  }
  const std::uint32_t presetCount = api->stats != nullptr ? [&] {
    pl::berry::CosmeticStatsMirror st{};
    api->stats(&st);
    return st.preset_count;
  }() : 0;
  if (presetCount == 0) return emptyArray();
  constexpr std::size_t kNameCap = 128;
  std::vector<char> names(static_cast<std::size_t>(presetCount) * kNameCap, '\0');
  std::size_t written = 0;
  if (api->preset_names(names.data(), kNameCap, presetCount, &written) != 0) {
    return emptyArray();
  }
  jobjectArray out = env->NewObjectArray(static_cast<jsize>(written), stringClass, nullptr);
  if (out == nullptr) return emptyArray();
  for (jsize i = 0; i < static_cast<jsize>(written); ++i) {
    jstring s = FixedString(env, names.data() + static_cast<std::size_t>(i) * kNameCap, kNameCap);
    if (s != nullptr) {
      env->SetObjectArrayElement(out, i, s);
      env->DeleteLocalRef(s);
    }
  }
  env->DeleteLocalRef(stringClass);
  return out;
}

/** Sets the local-only render gate. Returns the ABI status. */
JNIEXPORT jint JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeCosmeticSetLocalOnly(JNIEnv *, jclass,
                                                                        jboolean localOnly) {
  const pl::berry::CosmeticApiMirror *api = Cosmetic();
  if (api == nullptr || api->set_local_only == nullptr) {
    return static_cast<jint>(pl::berry::CosmeticStatus::NotAttached);
  }
  return api->set_local_only(localOnly == JNI_TRUE ? 1 : 0);
}

/** The local-only render gate (1/0), or -1 when unavailable. */
JNIEXPORT jint JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeCosmeticLocalOnly(JNIEnv *, jclass) {
  const pl::berry::CosmeticApiMirror *api = Cosmetic();
  if (api == nullptr || api->local_only == nullptr) return -1;
  return api->local_only();
}

/**
 * The service counters as long[8]: {frames, submitted, skippedNoBone, skippedNotOwned, cacheHits,
 * cacheMisses, registryCount, presetCount}, or an empty array when unavailable.
 */
JNIEXPORT jlongArray JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeCosmeticStats(JNIEnv *env, jclass) {
  const pl::berry::CosmeticApiMirror *api = Cosmetic();
  if (api == nullptr || api->stats == nullptr) return env->NewLongArray(0);
  pl::berry::CosmeticStatsMirror st{};
  api->stats(&st);
  jlong values[8] = {
      static_cast<jlong>(st.frames), static_cast<jlong>(st.submitted),
      static_cast<jlong>(st.skipped_no_bone), static_cast<jlong>(st.skipped_not_owned),
      static_cast<jlong>(st.cache_hits), static_cast<jlong>(st.cache_misses),
      static_cast<jlong>(st.registry_count), static_cast<jlong>(st.preset_count)};
  jlongArray out = env->NewLongArray(8);
  if (out != nullptr) env->SetLongArrayRegion(out, 0, 8, values);
  return out;
}

/** 1 when a player-model hook is installed, 0 when not, -1 when unavailable. */
JNIEXPORT jint JNICALL
Java_org_chimeramc_client_preloader_BerryApi_nativeCosmeticHasPlayerModelHook(JNIEnv *, jclass) {
  const pl::berry::CosmeticApiMirror *api = Cosmetic();
  if (api == nullptr || api->has_player_model_hook == nullptr) return -1;
  return api->has_player_model_hook();
}

} // extern "C"
