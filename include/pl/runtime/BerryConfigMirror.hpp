#pragma once

/**
 * @file BerryConfigMirror.hpp
 * @brief Host-side mirror of BerryAPI's `BerryConfigC` (BERRY_ABI_VERSION 9).
 *
 * <p>The bundled `libBerryAPI.so` is not linked at build time, so the launcher cannot include its
 * `berry/config.h`. The C ABI validates `size` and `abi_version` on every call, but it cannot check
 * that the host wrote the field at the offset the library reads. This mirror is the host's half of
 * that contract: the `static_assert`s pin the size and every offset the bridge writes, so a BerryAPI
 * config growth becomes a compile error here instead of a silently ignored `script_directory`.
 *
 * <p>Layout source: BerryAPI `bc4a267`, `include/berry/config.h`, 64-bit Android (LP64).
 */

#include <cstddef>
#include <cstdint>

namespace pl::berry {

/** The ABI version this mirror matches (`BERRY_ABI_VERSION`). */
constexpr std::uint32_t kBerryAbiVersion = 9;

struct BerryConfigMirror {
  std::uint32_t size;
  std::uint32_t abi_version;
  std::int32_t log_level;
  std::int32_t capture_log;
  std::int32_t auto_attach_modules;
  std::int32_t enable_render;
  std::int32_t enable_client;
  std::int32_t dev_mode;
  const char *script_directory;
  const char *script_anchor_key;
  std::uint64_t local_player_id;
  std::int32_t enable_cosmetic_sync;
  const char *sync_verify_key;
  const char *sync_self_id;
  const char *sync_sign_secret;
  std::int32_t sync_use_hmac;
  const char *sync_relay_host;
  unsigned short sync_relay_port;
  const char *sync_room;
  const char *sync_room_secret;
  std::int32_t enable_voice;
  const char *voice_self_id;
  const char *voice_identity_seed;
  const char *voice_peer_keys;
  const char *voice_room_key;
  const char *voice_group;
  unsigned short voice_port;
  const char *voice_relay_host;
  unsigned short voice_relay_port;
  const char *voice_room;
  const char *voice_room_secret;
  const char *lan_iface;
  const char *script_data_directory;
  const char *cosmetic_pack_directory;
  const char *cosmetic_asset_directory;
};

static_assert(sizeof(BerryConfigMirror) == 248,
              "BerryConfigC changed size; re-check include/berry/config.h at the bundled ABI");
static_assert(offsetof(BerryConfigMirror, script_directory) == 32, "script_directory moved");
static_assert(offsetof(BerryConfigMirror, script_anchor_key) == 40, "script_anchor_key moved");
static_assert(offsetof(BerryConfigMirror, local_player_id) == 48, "local_player_id moved");
static_assert(offsetof(BerryConfigMirror, script_data_directory) == 224,
              "script_data_directory moved");

} // namespace pl::berry
