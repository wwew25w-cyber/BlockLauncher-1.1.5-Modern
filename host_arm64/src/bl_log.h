#pragma once

#include <jni.h>
#include <string>

namespace blhost {

void InitLogger(const std::string& log_dir);
void InstallCrashHandler();
void LogInfo(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void LogWarn(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void LogError(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
std::string GetLogSnapshot();

// Stage 1, 2, 3 entry points
std::string RunStage1SelfTest(const std::string& mcpe_lib_dir);
std::string RunStage2ElfAndFmodTest(const std::string& mcpe_lib_dir,
                                    const std::string& bl_arm32_dir);
std::string RunStage3McpeInitAndJniTest(JavaVM* vm64,
                                        JNIEnv* env64,
                                        const std::string& mcpe_lib_dir);

}  // namespace blhost
