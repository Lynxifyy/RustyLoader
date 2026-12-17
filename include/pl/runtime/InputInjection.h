#pragma once

#include <jni.h>

#include <cstdint>

/**
 * @file InputInjection.h
 * @brief The Java sink for BerryAPI's input-injection seam.
 *
 * <p>BerryAPI validates a script's {@code intent.request("use_input")} and then calls the injector
 * the embedder installed. A press is a real {@code MotionEvent}, so the embedder for it is Java
 * ({@code org.chimeramc.client.core.berry.BerryInputBridge}), reached through JNI. The class is
 * cached as a global reference from a Java-originated call: {@code FindClass} on a thread this code
 * attached itself resolves against the system loader, which cannot see app classes.
 */

namespace pl::berry {

/**
 * @brief Caches the Java sink's class. Idempotent; the first class wins.
 *
 * <p>Must be called with an `env` obtained on a Java thread (for example from a JNI entry point),
 * so the lookup uses the app's class loader.
 */
void SetInputSink(JNIEnv *env, jclass cls);

/** True when a sink class has been cached, so a press can be delivered at all. */
bool HasInputSink();

/**
 * @brief Delivers one press to the game, on the calling thread.
 *
 * <p>Runs on BerryAPI's script worker. The sink posts to the main thread, so the answer is
 * "accepted", not "delivered": 1 when the sink queued the press, 0 when no sink is cached, the
 * action is not a use press, the JVM cannot be reached, or the game refused the press.
 *
 * @param action the intent name; only {@code "use_input"} is delivered today
 * @param arg    reserved (a future slot index); ignored
 */
std::int32_t DeliverUseInput(const char *action, std::int32_t arg);

} // namespace pl::berry
