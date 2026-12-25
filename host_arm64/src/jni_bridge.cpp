#include <jni.h>
#include <string>

#include "bl_log.h"
#include "mcpe_runtime.h"

namespace {

JavaVM* g_java_vm = nullptr;

std::string JStringToStd(JNIEnv* env, jstring jstr) {
    if (!jstr) return {};
    const char* chars = env->GetStringUTFChars(jstr, nullptr);
    if (!chars) return {};
    std::string out(chars);
    env->ReleaseStringUTFChars(jstr, chars);
    return out;
}

}  // namespace

extern "C" {

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void* /*reserved*/) {
    g_java_vm = vm;
    return JNI_VERSION_1_6;
}

JNIEXPORT void JNICALL
Java_net_zhuoweizhang_mcpelauncher_host_NativeHostBridge_nativeInit(
        JNIEnv* env, jclass /*clazz*/, jstring jLogDir) {
    if (!g_java_vm && env) env->GetJavaVM(&g_java_vm);
    blhost::InitLogger(JStringToStd(env, jLogDir));
}

JNIEXPORT jstring JNICALL
Java_net_zhuoweizhang_mcpelauncher_host_NativeHostBridge_nativeRunSelfTest(
        JNIEnv* env, jclass /*clazz*/, jstring jMcpeLibDir) {
    std::string report = blhost::RunStage1SelfTest(JStringToStd(env, jMcpeLibDir));
    return env->NewStringUTF(report.c_str());
}

JNIEXPORT jstring JNICALL
Java_net_zhuoweizhang_mcpelauncher_host_NativeHostBridge_nativeRunStage2Test(
        JNIEnv* env, jclass /*clazz*/, jstring jMcpeLibDir, jstring jBlArm32Dir) {
    std::string report = blhost::RunStage2ElfAndFmodTest(
            JStringToStd(env, jMcpeLibDir),
            JStringToStd(env, jBlArm32Dir));
    return env->NewStringUTF(report.c_str());
}

JNIEXPORT jstring JNICALL
Java_net_zhuoweizhang_mcpelauncher_host_NativeHostBridge_nativeRunStage3Test(
        JNIEnv* env, jclass /*clazz*/, jstring jMcpeLibDir) {
    if (!g_java_vm && env) env->GetJavaVM(&g_java_vm);
    std::string report = blhost::RunStage3McpeInitAndJniTest(
            g_java_vm, env, JStringToStd(env, jMcpeLibDir));
    return env->NewStringUTF(report.c_str());
}

JNIEXPORT jstring JNICALL
Java_net_zhuoweizhang_mcpelauncher_host_NativeHostBridge_nativeBootMcpeRuntime(
        JNIEnv* env,
        jclass /*clazz*/,
        jobject activityObj,
        jstring jMcpeLibDir,
        jstring jMcpeApkPath,
        jstring jMcpeSoOverride,
        jstring jBlLibDir,
        jboolean enableBlMods) {
    if (!g_java_vm && env) env->GetJavaVM(&g_java_vm);
    std::string err;
    bool ok = blhost::McpeRuntime::Instance().Boot(
            g_java_vm,
            env,
            activityObj,
            JStringToStd(env, jMcpeLibDir),
            JStringToStd(env, jMcpeApkPath),
            JStringToStd(env, jMcpeSoOverride),
            JStringToStd(env, jBlLibDir),
            enableBlMods == JNI_TRUE,
            &err);
    return env->NewStringUTF(ok ? "OK" : err.c_str());
}

JNIEXPORT jboolean JNICALL
Java_net_zhuoweizhang_mcpelauncher_host_NativeHostBridge_nativeIsBlLoaded(
        JNIEnv* /*env*/, jclass /*clazz*/) {
    return blhost::McpeRuntime::Instance().IsBlLoaded() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_net_zhuoweizhang_mcpelauncher_host_NativeHostBridge_nativeGetLogSnapshot(
        JNIEnv* env, jclass /*clazz*/) {
    std::string snap = blhost::GetLogSnapshot();
    return env->NewStringUTF(snap.c_str());
}

}  // extern "C"
