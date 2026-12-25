#include <jni.h>
#include <string>

#include "bl_log.h"

namespace {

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

JNIEXPORT void JNICALL
Java_net_zhuoweizhang_mcpelauncher_host_NativeHostBridge_nativeInit(
        JNIEnv* env, jclass /*clazz*/, jstring jLogDir) {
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
Java_net_zhuoweizhang_mcpelauncher_host_NativeHostBridge_nativeGetLogSnapshot(
        JNIEnv* env, jclass /*clazz*/) {
    std::string snap = blhost::GetLogSnapshot();
    return env->NewStringUTF(snap.c_str());
}

}  // extern "C"
