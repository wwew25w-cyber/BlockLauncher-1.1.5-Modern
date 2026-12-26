#include <cstdint>
#include <jni.h>
#include <string>

#include "bl_log.h"
#include "mcpe_runtime.h"

namespace {

JavaVM* g_java_vm = nullptr;

constexpr uint64_t kAuthorTagHash = 0x83E142BD3C42EBF4ULL;
constexpr uint64_t kAuthorUrlHash = 0xD3E7EDDF394286E3ULL;

constexpr uint8_t kAuthorTagEnc[] = {
    0xF3, 0x8B, 0xCB, 0x36, 0x7B, 0x17, 0xE0, 0xDD, 0xFF,
    0x83, 0x61, 0x1E, 0x1F, 0xA8, 0xDA, 0xA5, 0x92, 0x6B
};
constexpr uint8_t kAuthorUrlEnc[] = {
    0x35, 0xF6, 0xD3, 0xBC, 0x82, 0x2C, 0x14, 0x4F, 0xF1, 0x84,
    0xA2, 0x91, 0x36, 0x49, 0x06, 0xFF, 0x9D, 0xA5, 0x8F
};

uint64_t Fnv1a64(const std::string& s) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : s) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ULL;
    }
    return h;
}

std::string DecodeObf(const uint8_t* data, size_t len, uint8_t seed) {
    std::string out(len, '\0');
    for (size_t i = 0; i < len; ++i) {
        out[i] = static_cast<char>(data[i] ^ static_cast<uint8_t>((seed + i * 37u) & 0xFFu));
    }
    return out;
}

bool VerifyNativeAttribution(std::string* tag_out, std::string* url_out) {
    std::string tag = DecodeObf(kAuthorTagEnc, sizeof(kAuthorTagEnc), 0xA7);
    std::string url = DecodeObf(kAuthorUrlEnc, sizeof(kAuthorUrlEnc), 0x5D);
    if (Fnv1a64(tag) != kAuthorTagHash || Fnv1a64(url) != kAuthorUrlHash) {
        return false;
    }
    if (tag_out) *tag_out = std::move(tag);
    if (url_out) *url_out = std::move(url);
    return true;
}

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
    std::string verified_tag;
    if (!VerifyNativeAttribution(&verified_tag, nullptr)) {
        blhost::LogError("Integrity check failed");
        return env->NewStringUTF("Integrity check failed");
    }
    blhost::LogInfo("[Host] Build attribution: %s", verified_tag.c_str());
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

JNIEXPORT jstring JNICALL
Java_net_zhuoweizhang_mcpelauncher_host_NativeHostBridge_nativeGetAuthorTag(
        JNIEnv* env, jclass /*clazz*/) {
    std::string tag;
    if (!VerifyNativeAttribution(&tag, nullptr)) {
        return env->NewStringUTF("");
    }
    return env->NewStringUTF(tag.c_str());
}

JNIEXPORT jstring JNICALL
Java_net_zhuoweizhang_mcpelauncher_host_NativeHostBridge_nativeGetAuthorUrl(
        JNIEnv* env, jclass /*clazz*/) {
    std::string url;
    if (!VerifyNativeAttribution(nullptr, &url)) {
        return env->NewStringUTF("");
    }
    return env->NewStringUTF(url.c_str());
}

JNIEXPORT jboolean JNICALL
Java_net_zhuoweizhang_mcpelauncher_host_NativeHostBridge_nativeVerifyAuthorTag(
        JNIEnv* env, jclass /*clazz*/, jstring jShownText) {
    if (!VerifyNativeAttribution(nullptr, nullptr)) {
        return JNI_FALSE;
    }
    std::string shown = JStringToStd(env, jShownText);
    return (Fnv1a64(shown) == kAuthorTagHash) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL
Java_net_zhuoweizhang_mcpelauncher_host_NativeHostBridge_nativeGetLiveFps(
        JNIEnv* /*env*/, jclass /*clazz*/) {
    auto* egl = blhost::McpeRuntime::Instance().EglGles();
    return egl ? static_cast<jint>(egl->LiveFps()) : 0;
}

JNIEXPORT jint JNICALL
Java_net_zhuoweizhang_mcpelauncher_host_NativeHostBridge_nativeGetLiveCps(
        JNIEnv* /*env*/, jclass /*clazz*/) {
    auto* a = blhost::McpeRuntime::Instance().Android();
    return a ? static_cast<jint>(a->LiveCps()) : 0;
}

JNIEXPORT jint JNICALL
Java_net_zhuoweizhang_mcpelauncher_host_NativeHostBridge_nativeGetPeakCps(
        JNIEnv* /*env*/, jclass /*clazz*/) {
    auto* a = blhost::McpeRuntime::Instance().Android();
    return a ? static_cast<jint>(a->PeakCps()) : 0;
}

JNIEXPORT void JNICALL
Java_net_zhuoweizhang_mcpelauncher_host_NativeHostBridge_nativeResetPeakCps(
        JNIEnv* /*env*/, jclass /*clazz*/) {
    auto* a = blhost::McpeRuntime::Instance().Android();
    if (a) a->ResetPeakCps();
}

JNIEXPORT void JNICALL
Java_net_zhuoweizhang_mcpelauncher_host_NativeHostBridge_nativeInjectKey(
        JNIEnv* /*env*/, jclass /*clazz*/, jint keyCode, jboolean down) {
    auto* a = blhost::McpeRuntime::Instance().Android();
    if (a) a->QueueSyntheticKey(static_cast<int32_t>(keyCode), down == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_net_zhuoweizhang_mcpelauncher_host_NativeHostBridge_nativeSetHitColor(
        JNIEnv* /*env*/, jclass /*clazz*/, jboolean enabled, jint argb) {
    auto* egl = blhost::McpeRuntime::Instance().EglGles();
    if (egl) egl->SetCustomHitColor(enabled == JNI_TRUE, static_cast<uint32_t>(argb));
}

JNIEXPORT void JNICALL
Java_net_zhuoweizhang_mcpelauncher_host_NativeHostBridge_nativeSetWewMcpeUiEnabled(
        JNIEnv* /*env*/, jclass /*clazz*/, jboolean enabled) {
    auto* a = blhost::McpeRuntime::Instance().Android();
    if (a) a->SetWewMcpeUiEnabled(enabled == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_net_zhuoweizhang_mcpelauncher_host_NativeHostBridge_nativeSetCameraAntiJump(
        JNIEnv* /*env*/, jclass /*clazz*/, jboolean enabled) {
    auto* a = blhost::McpeRuntime::Instance().Android();
    if (a) a->SetCameraAntiJumpEnabled(enabled == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_net_zhuoweizhang_mcpelauncher_host_NativeHostBridge_nativeSetWewUiCacheDir(
        JNIEnv* env, jclass /*clazz*/, jstring dir) {
    auto* a = blhost::McpeRuntime::Instance().Android();
    if (!a) return;
    std::string path;
    if (dir) {
        const char* utf = env->GetStringUTFChars(dir, nullptr);
        if (utf) {
            path = utf;
            env->ReleaseStringUTFChars(dir, utf);
        }
    }
    a->SetWewUiCacheDir(path);
}

}  // extern "C"
