// Host-test stand-in for the Android-only JNI header.
//
// BerryApiJniLocalRefTest compiles the real src/pl/runtime/BerryApiJni.cpp on the build host, which
// includes <jni.h>. This shim declares the subset of JNIEnv that file uses and makes every
// reference-creating call allocate a distinguishable fake handle, so the test can count live local
// references and prove a builder releases the ones it creates.
#pragma once

#include <cstddef>
#include <cstdint>

typedef int32_t jint;
typedef int64_t jlong;
typedef uint8_t jbyte;
typedef float jfloat;
typedef double jdouble;
typedef int32_t jsize;
typedef uint8_t jboolean;
typedef void *jobject;
typedef void *jclass;
typedef void *jstring;
typedef void *jarray;
typedef void *jobjectArray;
typedef void *jbyteArray;
typedef void *jlongArray;
typedef void *jfloatArray;

#define JNIEXPORT
#define JNICALL
#define JNI_TRUE 1
#define JNI_FALSE 0
#define JNI_ABORT 2

namespace jnistub {

/** Counts the local references the code under test creates and releases. */
struct RefTracker {
  int live = 0;
  int created = 0;
  int deleted = 0;

  void *make() {
    ++live;
    ++created;
    return reinterpret_cast<void *>(static_cast<std::uintptr_t>(created) * 8u + 1u);
  }
  void drop(void *ref) {
    if (ref != nullptr) {
      --live;
      ++deleted;
    }
  }
  void reset() { live = created = deleted = 0; }
};

inline RefTracker &refs() {
  static RefTracker tracker;
  return tracker;
}

} // namespace jnistub

struct JNIEnv {
  jclass FindClass(const char *) { return static_cast<jclass>(jnistub::refs().make()); }
  jstring NewStringUTF(const char *) { return static_cast<jstring>(jnistub::refs().make()); }
  jobjectArray NewObjectArray(jsize, jclass, jobject) {
    return static_cast<jobjectArray>(jnistub::refs().make());
  }
  jbyteArray NewByteArray(jsize) { return static_cast<jbyteArray>(jnistub::refs().make()); }
  jlongArray NewLongArray(jsize) { return static_cast<jlongArray>(jnistub::refs().make()); }
  jfloatArray NewFloatArray(jsize) { return static_cast<jfloatArray>(jnistub::refs().make()); }

  void SetObjectArrayElement(jobjectArray, jsize, jobject) {}
  void DeleteLocalRef(jobject ref) { jnistub::refs().drop(ref); }
  void ExceptionClear() {}

  const char *GetStringUTFChars(jstring, jboolean *) { return ""; }
  void ReleaseStringUTFChars(jstring, const char *) {}

  jsize GetArrayLength(jarray) { return 0; }
  jbyte *GetByteArrayElements(jbyteArray, jboolean *) { return nullptr; }
  void ReleaseByteArrayElements(jbyteArray, jbyte *, jint) {}
  void SetByteArrayRegion(jbyteArray, jsize, jsize, const jbyte *) {}
  void SetLongArrayRegion(jlongArray, jsize, jsize, const jlong *) {}
  void SetFloatArrayRegion(jfloatArray, jsize, jsize, const jfloat *) {}
};
