#include <jni.h>
#include <dlfcn.h>
#include <stdint.h>
#include <android/log.h>

#include "mcpelauncher.h"
#include "modscript_structs.h"

#define WEW_LOG(...) __android_log_print(ANDROID_LOG_INFO, "WEW-PVP", __VA_ARGS__)

namespace {

volatile bool g_no_hurt_cam = false;
volatile bool g_fullbright = false;
volatile bool g_low_fire = false;
volatile bool g_time_changer_on = false;
volatile int g_custom_time = 6000;
volatile bool g_no_weather = false;
volatile bool g_hit_color_on = false;
volatile float g_hit_r = 0.22f;
volatile float g_hit_g = 0.74f;
volatile float g_hit_b = 0.97f;
volatile float g_hit_a = 0.45f;

// 1. No Hurt Cam: LevelRendererPlayer::bobHurt(Matrix&, float)
static void (*orig_bobHurt)(void*, void*, float) = nullptr;
static void hook_bobHurt(void* self, void* matrix, float partialTicks) {
    if (g_no_hurt_cam) return;
    if (orig_bobHurt) orig_bobHurt(self, matrix, partialTicks);
}

// 2A. Fullbright: Options::getGamma() const
static float (*orig_getGamma)(void*) = nullptr;
static float hook_getGamma(void* self) {
    if (g_fullbright) return 10.0f;
    return orig_getGamma ? orig_getGamma(self) : 0.5f;
}

// 2B. Fullbright: LevelRendererPlayer::getNightVisionScale(Mob const&, float)
static float (*orig_getNightVisionScale)(void*, const void*, float) = nullptr;
static float hook_getNightVisionScale(void* self, const void* mob, float partialTicks) {
    if (g_fullbright) return 1.0f;
    return orig_getNightVisionScale ? orig_getNightVisionScale(self, mob, partialTicks) : 0.0f;
}

// 3A. Low Fire (2-arg): ItemInHandRenderer::renderFire(Entity&, float)
static void (*orig_renderFire2)(void*, void*, float) = nullptr;
static void hook_renderFire2(void* self, void* ent, float partialTicks) {
    if (g_low_fire) return;
    if (orig_renderFire2) orig_renderFire2(self, ent, partialTicks);
}

// 3B. Low Fire (3-arg): ItemInHandRenderer::renderFire(ScreenContext&, Entity&, float)
static void (*orig_renderFire3)(void*, void*, void*, float) = nullptr;
static void hook_renderFire3(void* self, void* screenCtx, void* ent, float partialTicks) {
    if (g_low_fire) return;
    if (orig_renderFire3) orig_renderFire3(self, screenCtx, ent, partialTicks);
}

// 4. Time Changer: Dimension::getTimeOfDay(int, float) const
static float (*orig_getTimeOfDay)(void*, int, float) = nullptr;
static float hook_getTimeOfDay(void* self, int time, float partialTicks) {
    if (g_time_changer_on) {
        int t = g_custom_time % 24000;
        if (t < 0) t += 24000;
        float f = (static_cast<float>(t) / 24000.0f) - 0.25f;
        if (f < 0.0f) f += 1.0f;
        if (f > 1.0f) f -= 1.0f;
        return f;
    }
    return orig_getTimeOfDay ? orig_getTimeOfDay(self, time, partialTicks) : 0.0f;
}

// 5A. Weather Changer: Weather::getRainLevel(float) const
static float (*orig_getRainLevel)(void*, float) = nullptr;
static float hook_getRainLevel(void* self, float a) {
    if (g_no_weather) return 0.0f;
    return orig_getRainLevel ? orig_getRainLevel(self, a) : 0.0f;
}

// 5B. Weather Changer: Weather::getLightningLevel(float) const
static float (*orig_getLightningLevel)(void*, float) = nullptr;
static float hook_getLightningLevel(void* self, float a) {
    if (g_no_weather) return 0.0f;
    return orig_getLightningLevel ? orig_getLightningLevel(self, a) : 0.0f;
}

// 6. Custom Hit Color: MobRenderer::_getOverlayColor(Entity&, float) const
static Color (*orig_getOverlayColor)(void*, void*, float) = nullptr;
static Color hook_getOverlayColor(void* self, void* ent, float partialTicks) {
    Color c = orig_getOverlayColor ? orig_getOverlayColor(self, ent, partialTicks) : Color{0, 0, 0, 0};
    if (g_hit_color_on && c.a > 0.01f) {
        c.r = g_hit_r;
        c.g = g_hit_g;
        c.b = g_hit_b;
        c.a = g_hit_a;
    }
    return c;
}

static void* resolveSym(void* handle, const char* name) {
    void* p = handle ? dlsym(handle, name) : nullptr;
    if (!p) p = dlsym(RTLD_DEFAULT, name);
    return p;
}

}  // namespace

extern "C" {

void wew_pvp_setup_hooks(void* mcpelibhandle) {
    WEW_LOG("Installing WEW CLIENT Stage 2 native PvP hooks...");

    // 1. No Hurt Cam
    void* sym = resolveSym(mcpelibhandle, "_ZN19LevelRendererPlayer7bobHurtER6Matrixf");
    if (!sym) sym = resolveSym(mcpelibhandle, "_ZN12GameRenderer7bobHurtER6Matrixf");
    if (sym) {
        mcpelauncher_hook(sym, (void*) &hook_bobHurt, (void**) &orig_bobHurt);
        WEW_LOG("hook bobHurt: OK (%p)", sym);
    } else {
        WEW_LOG("hook bobHurt: MISS");
    }

    // 2A. Fullbright (Options::getGamma)
    sym = resolveSym(mcpelibhandle, "_ZNK7Options8getGammaEv");
    if (sym) {
        mcpelauncher_hook(sym, (void*) &hook_getGamma, (void**) &orig_getGamma);
        WEW_LOG("hook Options::getGamma: OK (%p)", sym);
    } else {
        WEW_LOG("hook Options::getGamma: MISS");
    }

    // 2B. Fullbright (LevelRendererPlayer::getNightVisionScale)
    sym = resolveSym(mcpelibhandle, "_ZN19LevelRendererPlayer19getNightVisionScaleERK3Mobf");
    if (!sym) sym = resolveSym(mcpelibhandle, "_ZNK19LevelRendererPlayer19getNightVisionScaleERK3Mobf");
    if (sym) {
        mcpelauncher_hook(sym, (void*) &hook_getNightVisionScale, (void**) &orig_getNightVisionScale);
        WEW_LOG("hook getNightVisionScale: OK (%p)", sym);
    } else {
        WEW_LOG("hook getNightVisionScale: MISS");
    }

    // 3. Low Fire
    sym = resolveSym(mcpelibhandle, "_ZN18ItemInHandRenderer10renderFireER6Entityf");
    if (sym) {
        mcpelauncher_hook(sym, (void*) &hook_renderFire2, (void**) &orig_renderFire2);
        WEW_LOG("hook ItemInHandRenderer::renderFire(2): OK (%p)", sym);
    } else {
        sym = resolveSym(mcpelibhandle, "_ZN18ItemInHandRenderer10renderFireER13ScreenContextR6Entityf");
        if (sym) {
            mcpelauncher_hook(sym, (void*) &hook_renderFire3, (void**) &orig_renderFire3);
            WEW_LOG("hook ItemInHandRenderer::renderFire(3): OK (%p)", sym);
        } else {
            WEW_LOG("hook ItemInHandRenderer::renderFire: MISS");
        }
    }

    // 4. Time Changer
    sym = resolveSym(mcpelibhandle, "_ZNK9Dimension12getTimeOfDayEif");
    if (sym) {
        mcpelauncher_hook(sym, (void*) &hook_getTimeOfDay, (void**) &orig_getTimeOfDay);
        WEW_LOG("hook Dimension::getTimeOfDay: OK (%p)", sym);
    } else {
        WEW_LOG("hook Dimension::getTimeOfDay: MISS");
    }

    // 5. Weather Changer
    sym = resolveSym(mcpelibhandle, "_ZNK7Weather12getRainLevelEf");
    if (sym) {
        mcpelauncher_hook(sym, (void*) &hook_getRainLevel, (void**) &orig_getRainLevel);
        WEW_LOG("hook Weather::getRainLevel: OK (%p)", sym);
    } else {
        WEW_LOG("hook Weather::getRainLevel: MISS");
    }

    sym = resolveSym(mcpelibhandle, "_ZNK7Weather17getLightningLevelEf");
    if (sym) {
        mcpelauncher_hook(sym, (void*) &hook_getLightningLevel, (void**) &orig_getLightningLevel);
        WEW_LOG("hook Weather::getLightningLevel: OK (%p)", sym);
    } else {
        WEW_LOG("hook Weather::getLightningLevel: MISS");
    }

    // 6. Custom Hit Color
    sym = resolveSym(mcpelibhandle, "_ZNK11MobRenderer16_getOverlayColorER6Entityf");
    if (!sym) sym = resolveSym(mcpelibhandle, "_ZNK14EntityRenderer16_getOverlayColorER6Entityf");
    if (sym) {
        mcpelauncher_hook(sym, (void*) &hook_getOverlayColor, (void**) &orig_getOverlayColor);
        WEW_LOG("hook _getOverlayColor: OK (%p)", sym);
    } else {
        WEW_LOG("hook _getOverlayColor: MISS");
    }
}

JNIEXPORT void JNICALL Java_net_zhuoweizhang_mcpelauncher_ScriptManager_nativeSetWewVisuals
  (JNIEnv* /*env*/, jclass /*clazz*/,
   jboolean noHurtCam,
   jboolean fullbright,
   jboolean lowFire,
   jboolean timeChangerOn,
   jint customTime,
   jboolean noWeather,
   jboolean customHitColorOn,
   jint hitColorArgb) {
    g_no_hurt_cam = (noHurtCam != 0);
    g_fullbright = (fullbright != 0);
    g_low_fire = (lowFire != 0);
    g_time_changer_on = (timeChangerOn != 0);
    g_custom_time = static_cast<int>(customTime);
    g_no_weather = (noWeather != 0);
    g_hit_color_on = (customHitColorOn != 0);
    uint32_t c = static_cast<uint32_t>(hitColorArgb);
    g_hit_r = static_cast<float>((c >> 16) & 0xFFu) / 255.0f;
    g_hit_g = static_cast<float>((c >> 8) & 0xFFu) / 255.0f;
    g_hit_b = static_cast<float>(c & 0xFFu) / 255.0f;
    g_hit_a = 0.45f;
}

}  // extern "C"
