#pragma once

#include <string>

namespace blhost {

void InitLogger(const std::string& log_dir);
void InstallCrashHandler();
void LogInfo(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void LogWarn(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void LogError(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
std::string GetLogSnapshot();

// Stage 1 self-test entry points (implemented in dynarmic_selftest.cpp)
std::string RunStage1SelfTest(const std::string& mcpe_lib_dir);

}  // namespace blhost
