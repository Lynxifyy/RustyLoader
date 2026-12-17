/**
 * @brief The Java sink for BerryAPI's input-injection seam. See InputInjection.h.
 */

#include "pl/runtime/InputInjection.h"

#include <atomic>
#include <cstring>
#include <mutex>

#include "pl/Logger.hpp"
#include "pl/runtime/JavaRuntime.h"

namespace pl::berry {
namespace {

/** The static entry point on the sink class. Kept next to the name it belongs to. */
constexpr const char *kSinkMethod = "requestUse";
constexpr const char *kSinkSignature = "(I)Z";

std::mutex g_sinkMutex;
jclass g_sinkClass = nullptr;
std::atomic<bool> g_failureLogged{false};

} // namespace

void SetInputSink(JNIEnv *env, jclass cls) {
  if (env == nullptr || cls == nullptr) return;
  std::lock_guard<std::mutex> lock(g_sinkMutex);
  if (g_sinkClass != nullptr) return;
  g_sinkClass = static_cast<jclass>(env->NewGlobalRef(cls));
}

bool HasInputSink() {
  std::lock_guard<std::mutex> lock(g_sinkMutex);
  return g_sinkClass != nullptr;
}

std::int32_t DeliverUseInput(const char *action, std::int32_t arg) {
  if (action == nullptr || std::strcmp(action, "use_input") != 0) return 0;

  jclass cls = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_sinkMutex);
    cls = g_sinkClass;
  }
  if (cls == nullptr) return 0;

  pl::runtime::ScopedJniEnv scope;
  if (!scope.valid()) return 0;
  JNIEnv *env = scope.env();

  // Resolved per call rather than cached: this path is capped at 32 presses a second by the
  // library, so a lookup is free here, and a stale jmethodID after a class reload cannot happen.
  jmethodID method = env->GetStaticMethodID(cls, kSinkMethod, kSinkSignature);
  if (method == nullptr) {
    if (!g_failureLogged.exchange(true, std::memory_order_relaxed)) {
      env->ExceptionClear();
      rustyLoaderLogger.warn("the BerryAPI input sink has no {}{}; use presses are not delivered",
                             kSinkMethod, kSinkSignature);
    }
    env->ExceptionClear();
    return 0;
  }

  const jboolean accepted = env->CallStaticBooleanMethod(cls, method, static_cast<jint>(arg));
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    if (!g_failureLogged.exchange(true, std::memory_order_relaxed)) {
      rustyLoaderLogger.warn("the BerryAPI input sink threw; use presses are not delivered");
    }
    return 0;
  }
  return accepted == JNI_TRUE ? 1 : 0;
}

} // namespace pl::berry
