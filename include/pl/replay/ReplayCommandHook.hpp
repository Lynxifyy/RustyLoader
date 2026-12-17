#pragma once

/**
 * @file ReplayCommandHook.hpp
 * @brief Makes `/replay` a client-side command: it is answered here and never sent to the server.
 *
 * <p>The game builds a `CommandRequestPacket` for anything the player types into chat, and
 * `LoopbackPacketSender::sendToServer` is the last point before it leaves the process. Detouring
 * that one function lets a client-only command exist without a server mod: the packet is dropped
 * after it is answered, so a Realms world, a private world and someone else's server all behave
 * the same way — none of them ever sees `/replay`.
 *
 * <p>Fail closed. The target has no exported symbol, so it is resolved from a byte signature in the
 * build's rules; when that signature is missing or does not match, the hook is not installed and the
 * reason is returned. A detour on a guessed address would fault the network thread, and silently
 * doing nothing would leave a player typing a command that goes to the server as an unknown one.
 */

#include <string>

namespace pl::replay {

/** Installs the detour. False with @p error when the build has no usable signature. */
bool InstallReplayCommandHook(std::string &error);

/** Removes the detour. Safe to call when it was never installed. */
void RemoveReplayCommandHook();

/** True while the detour is installed. */
bool IsReplayCommandHookInstalled();

}  // namespace pl::replay
