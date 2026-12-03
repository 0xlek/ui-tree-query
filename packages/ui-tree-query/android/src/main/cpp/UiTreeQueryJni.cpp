#include <jni.h>

#include <algorithm>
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

extern "C" JNIEXPORT jlong JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_reactWalk(JNIEnv *env, jobject, jlong runtime, jstring cmd) {
  const char *c = env->GetStringUTFChars(cmd, nullptr);
  void *w = UiTreeQueryReactWalk(reinterpret_cast<void *>(runtime), c);
  env->ReleaseStringUTFChars(cmd, c);
  return reinterpret_cast<jlong>(w);
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_reactAction(JNIEnv *env, jobject, jlong runtime, jbyteArray params) {
  std::string p = bytes(env, params);
  char *out = UiTreeQueryReactAction(reinterpret_cast<void *>(runtime), p.c_str());
  if (!out) return nullptr;
  std::string result(out);
  UiTreeQueryFree(out);
  jbyteArray arr = env->NewByteArray(jsize(result.size()));
  env->SetByteArrayRegion(arr, 0, jsize(result.size()), reinterpret_cast<const jbyte *>(result.data()));
  return arr;
}

static jbyteArray ownedBytes(JNIEnv *env, char *out) {
  if (!out) return nullptr;
  std::string result(out);
  UiTreeQueryFree(out);
  jbyteArray arr = env->NewByteArray(jsize(result.size()));
  env->SetByteArrayRegion(arr, 0, jsize(result.size()), reinterpret_cast<const jbyte *>(result.data()));
  return arr;
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_perfCommand(JNIEnv *env, jobject, jlong runtime, jbyteArray params) {
  std::string p = bytes(env, params);
  return ownedBytes(env, UiTreeQueryPerfCommand(reinterpret_cast<void *>(runtime), p.c_str()));
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_perfConfigure(JNIEnv *env, jobject, jbyteArray dir) {
  std::string d = bytes(env, dir);
  UiTreeQueryPerfConfigure(d.c_str());
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_perfFlushRaw(JNIEnv *env, jobject, jint timeoutMs) {
  return ownedBytes(env, UiTreeQueryPerfFlush(int(timeoutMs)));
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_perfNextChunkRaw(JNIEnv *env, jobject, jint timeoutMs) {
  return ownedBytes(env, UiTreeQueryPerfNextChunk(int(timeoutMs)));
}

extern "C" JNIEXPORT jint JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_perfAck(JNIEnv *env, jobject, jbyteArray message) {
  std::string m = bytes(env, message);
  return UiTreeQueryPerfAck(m.c_str());
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_perfResend(JNIEnv *, jobject) { UiTreeQueryPerfResend(); }

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_perfUnmark(JNIEnv *, jobject, jlong id) {
  UiTreeQueryPerfUnmark((unsigned long long)id);
}

extern "C" JNIEXPORT jlong JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_perfMark(JNIEnv *env, jobject, jstring what) {
  const char *c = env->GetStringUTFChars(what, nullptr);
  unsigned long long id = UiTreeQueryPerfMark(c);
  env->ReleaseStringUTFChars(what, c);
  return jlong(id);
}

extern "C" JNIEXPORT jboolean JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_perfActive(JNIEnv *, jobject) {
  return UiTreeQueryPerfActive() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jdouble JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_perfNowMs(JNIEnv *, jobject) { return UiTreeQueryPerfNowMs(); }

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_perfJsProbe(JNIEnv *, jobject, jdouble sent) { UiTreeQueryPerfJsProbe(sent); }

extern "C" JNIEXPORT jdouble JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_reactWalkMs(JNIEnv *, jobject, jlong walk) {
  return UiTreeQueryReactWalkMs(reinterpret_cast<void *>(walk));
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_reactWalkFree(JNIEnv *, jobject, jlong walk) {
  UiTreeQueryReactWalkFree(reinterpret_cast<void *>(walk));
}

extern "C" JNIEXPORT jbyteArray JNICALL
Java_expo_modules_uitreequery_UiTreeQueryCore_buildWalk(JNIEnv *env, jobject, jbyteArray cmd, jbyteArray params, jbyteArray native, jlong walk, jbyteArray error) {
  std::string c = bytes(env, cmd), p = bytes(env, params), n = bytes(env, native), e = bytes(env, error);
  char *out = UiTreeQueryBuildWalk(c.c_str(), p.c_str(), n.c_str(), reinterpret_cast<void *>(walk), e.c_str());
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

// ---- frame timing -----------------------------------------------------------------------------------

extern "C" JNIEXPORT jboolean JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_framesRunning(JNIEnv *, jobject) {
  return UiTreeQueryFramesRunning() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_framesAdd(JNIEnv *env, jobject, jint kind, jdoubleArray values, jint lost) {
  if (!values) return;
  jsize n = env->GetArrayLength(values);
  if (n <= 0 || n > 32) return;
  jdouble buf[32];
  env->GetDoubleArrayRegion(values, 0, n, buf);
  UiTreeQueryFramesAdd(kind, buf, int(n), lost);
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_framesSetRefreshRate(JNIEnv *, jobject, jdouble hz) {
  UiTreeQueryFramesSetRefreshRate(hz);
}

extern "C" JNIEXPORT jint JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_framesPurge(JNIEnv *, jobject, jdouble now) {
  return UiTreeQueryFramesPurge(now);
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_framesCommand(JNIEnv *env, jobject, jbyteArray params, jdouble now, jdouble mono) {
  std::string p = bytes(env, params);
  char *out = UiTreeQueryFramesCommand(p.c_str(), now, mono);
  if (!out) return nullptr;
  std::string result(out);
  UiTreeQueryFree(out);
  jbyteArray arr = env->NewByteArray(jsize(result.size()));
  env->SetByteArrayRegion(arr, 0, jsize(result.size()), reinterpret_cast<const jbyte *>(result.data()));
  return arr;
}

// ---- trace recorder ---------------------------------------------------------------------------------

namespace {

JavaVM *gVm = nullptr;
jclass gCoreClass = nullptr;
jmethodID gWakeMethod = nullptr;

jbyteArray toBytes(JNIEnv *env, char *out) {
  if (!out) return nullptr;
  std::string result(out);
  UiTreeQueryFree(out);
  jbyteArray arr = env->NewByteArray(jsize(result.size()));
  env->SetByteArrayRegion(arr, 0, jsize(result.size()), reinterpret_cast<const jbyte *>(result.data()));
  return arr;
}

// Runs on whichever thread started the recording (the JS thread, a Java thread): it only posts to main.
void wakeJava() {
  if (!gVm || !gCoreClass || !gWakeMethod) return;
  JNIEnv *env = nullptr;
  bool attached = false;
  if (gVm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) != JNI_OK) {
    if (gVm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
    attached = true;
  }
  env->CallStaticVoidMethod(gCoreClass, gWakeMethod);
  if (env->ExceptionCheck()) env->ExceptionClear();
  if (attached) gVm->DetachCurrentThread();
}

} // namespace

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_traceInit(JNIEnv *env, jobject self) {
  env->GetJavaVM(&gVm);
  if (!gCoreClass) gCoreClass = static_cast<jclass>(env->NewGlobalRef(env->GetObjectClass(self)));
  gWakeMethod = env->GetStaticMethodID(gCoreClass, "onTraceWake", "()V");
  UiTreeQueryTraceSetWake(wakeJava);
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_traceInstall(JNIEnv *, jobject, jlong runtime) {
  UiTreeQueryTraceInstall(reinterpret_cast<void *>(runtime));
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_traceSetMainThread(JNIEnv *, jobject) {
  UiTreeQueryTraceSetMainThread();
}

extern "C" JNIEXPORT jboolean JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_traceRunning(JNIEnv *, jobject) {
  return UiTreeQueryTraceRunning() != 0;
}

extern "C" JNIEXPORT jint JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_traceWatchVersion(JNIEnv *, jobject) {
  return jint(UiTreeQueryTraceWatchVersion());
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_tracePatterns(JNIEnv *env, jobject) {
  return toBytes(env, UiTreeQueryTracePatterns());
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_traceCommand(JNIEnv *env, jobject, jbyteArray params, jdouble now) {
  std::string p = bytes(env, params);
  return toBytes(env, UiTreeQueryTraceCommand(p.c_str(), now));
}

// Returns (props << 32) | index, or -1.
extern "C" JNIEXPORT jlong JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_traceResolve(JNIEnv *env, jobject, jstring testID) {
  const char *s = env->GetStringUTFChars(testID, nullptr);
  unsigned props = 0;
  int idx = UiTreeQueryTraceResolve(s, &props);
  env->ReleaseStringUTFChars(testID, s);
  return idx < 0 ? -1 : (jlong(props) << 32) | jlong(uint32_t(idx));
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_traceSample(JNIEnv *env, jobject, jint index, jdoubleArray values) {
  double v[32];
  jsize n = std::min<jsize>(env->GetArrayLength(values), 32);
  env->GetDoubleArrayRegion(values, 0, n, v);
  UiTreeQueryTraceSample(index, v);
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_traceSetScreen(JNIEnv *, jobject, jdouble w, jdouble h) {
  UiTreeQueryTraceSetScreen(w, h);
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_traceSamplerCost(JNIEnv *, jobject, jdouble ns) {
  UiTreeQueryTraceSamplerCost(ns);
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_traceSetPixel(JNIEnv *, jobject, jdouble pt) {
  UiTreeQueryTraceSetPixel(pt);
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_traceMounted(JNIEnv *, jobject, jint index) {
  UiTreeQueryTraceMounted(index);
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_traceUnmounted(JNIEnv *, jobject, jint index) {
  UiTreeQueryTraceUnmounted(index);
}

extern "C" JNIEXPORT jlong JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_gestureCreate(JNIEnv *env, jobject, jstring json) {
  const char *c = env->GetStringUTFChars(json, nullptr);
  char *error = nullptr;
  void *g = UiTreeQueryGestureCreate(c, &error);
  env->ReleaseStringUTFChars(json, c);
  if (!g) {
    jclass ex = env->FindClass("java/lang/IllegalArgumentException");
    env->ThrowNew(ex, error ? error : "invalid gesture");
    if (error) UiTreeQueryFree(error);
    return 0;
  }
  return reinterpret_cast<jlong>(g);
}

extern "C" JNIEXPORT jstring JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_gestureStep(JNIEnv *env, jobject, jlong handle, jdouble elapsedMs) {
  char *r = UiTreeQueryGestureStep(reinterpret_cast<void *>(handle), elapsedMs);
  jstring out = env->NewStringUTF(r ? r : "{\"actions\":[],\"done\":true}");
  UiTreeQueryFree(r);
  return out;
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_gestureFree(JNIEnv *, jobject, jlong handle) {
  UiTreeQueryGestureFree(reinterpret_cast<void *>(handle));
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_traceToolRead(JNIEnv *env, jobject, jstring what, jdouble uiMs, jdouble jsMs) {
  const char *c = env->GetStringUTFChars(what, nullptr);
  UiTreeQueryTraceToolRead(c, uiMs, jsMs);
  env->ReleaseStringUTFChars(what, c);
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_traceNativeEvent(JNIEnv *env, jobject, jint index, jstring name, jstring json) {
  const char *n = env->GetStringUTFChars(name, nullptr);
  const char *j = env->GetStringUTFChars(json, nullptr);
  UiTreeQueryTraceNativeEvent(index, n, j);
  env->ReleaseStringUTFChars(json, j);
  env->ReleaseStringUTFChars(name, n);
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_startupMark(JNIEnv *env, jobject, jstring name, jdouble t) {
  const char *c = env->GetStringUTFChars(name, nullptr);
  UiTreeQueryStartupMark(c, t);
  env->ReleaseStringUTFChars(name, c);
}

extern "C" JNIEXPORT void JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_startupAttach(JNIEnv *, jobject, jlong runtime) {
  UiTreeQueryStartupAttach(reinterpret_cast<void *>(runtime));
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_expo_modules_uitreequery_UiTreeQueryCore_startupDumpRaw(JNIEnv *env, jobject) {
  return ownedBytes(env, UiTreeQueryStartupDump());
}
