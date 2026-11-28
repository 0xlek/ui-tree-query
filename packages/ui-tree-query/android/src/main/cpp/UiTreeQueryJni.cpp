#include <jni.h>

#include <string>

#include "UiTreeQueryCore.h"

namespace {

std::string bytes(JNIEnv *env, jbyteArray arr) {
  if (!arr) return {};
  jsize len = env->GetArrayLength(arr);
  std::string out(size_t(len), '\0');
  env->GetByteArrayRegion(arr, 0, len, reinterpret_cast<jbyte *>(out.data()));
  return out;
}

} // namespace

extern "C" JNIEXPORT jbyteArray JNICALL
Java_expo_modules_uitreequery_UiTreeQueryCore_build(JNIEnv *env, jobject, jbyteArray cmd, jbyteArray params,
                                                    jbyteArray native, jbyteArray react, jbyteArray error) {
  std::string c = bytes(env, cmd), p = bytes(env, params), n = bytes(env, native), r = bytes(env, react),
              e = bytes(env, error);
  char *out = UiTreeQueryBuild(c.c_str(), p.c_str(), n.c_str(), r.c_str(), e.c_str());
  if (!out) return nullptr;
  std::string result(out);
  UiTreeQueryFree(out);
  jbyteArray arr = env->NewByteArray(jsize(result.size()));
  env->SetByteArrayRegion(arr, 0, jsize(result.size()), reinterpret_cast<const jbyte *>(result.data()));
  return arr;
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_fpsFrame(JNIEnv *, jobject, jdouble vsync, jdouble now) {
  UiTreeQueryFpsFrame(vsync, now);
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_fpsSetRefreshRate(JNIEnv *, jobject, jdouble hz) {
  UiTreeQueryFpsSetRefreshRate(hz);
}

extern "C" JNIEXPORT jdouble JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_fpsCurrent(JNIEnv *, jobject) {
  return UiTreeQueryFpsCurrent();
}

extern "C" JNIEXPORT jboolean JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_fpsNeedsFrames(JNIEnv *, jobject) {
  return UiTreeQueryFpsNeedsFrames() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jint JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_fpsPurge(JNIEnv *, jobject, jdouble now) {
  return UiTreeQueryFpsPurge(now);
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_fpsPause(JNIEnv *, jobject) {
  UiTreeQueryFpsPause();
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_fpsReset(JNIEnv *, jobject) {
  UiTreeQueryFpsReset();
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_fpsCommand(JNIEnv *env, jobject, jbyteArray params, jdouble now) {
  std::string p = bytes(env, params);
  char *out = UiTreeQueryFpsCommand(p.c_str(), now);
  if (!out) return nullptr;
  std::string result(out);
  UiTreeQueryFree(out);
  jbyteArray arr = env->NewByteArray(jsize(result.size()));
  env->SetByteArrayRegion(arr, 0, jsize(result.size()), reinterpret_cast<const jbyte *>(result.data()));
  return arr;
}
