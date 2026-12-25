#pragma once

#include "guest_cpu.h"
#include "guest_memory.h"
#include "thunk_registry.h"

#include <jni.h>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace blhost {

struct RegisteredNativeMethod {
    std::string class_name;
    std::string method_name;
    std::string signature;
    uint32_t guest_fn_ptr = 0;
};

class JniBridge32 {
public:
    JniBridge32(JavaVM* vm64, JNIEnv* init_env64, GuestMemory& memory, ThunkRegistry& thunks);
    ~JniBridge32();

    JniBridge32(const JniBridge32&) = delete;
    JniBridge32& operator=(const JniBridge32&) = delete;

    uint32_t GuestJavaVmAddr() const { return vm32_addr_; }
    uint32_t GuestJniEnvAddr() const { return env32_addr_; }

    // Wraps a 64-bit ART jobject into a 32-bit guest handle (0 for null).
    uint32_t WrapObject(JNIEnv* env64, jobject obj64);
    jobject UnwrapObject(uint32_t handle32) const;
    void ReleaseObject(JNIEnv* env64, uint32_t handle32);

    // Diagnostic summaries for Stage 3 log output
    std::vector<std::string> FoundClasses() const;
    std::vector<RegisteredNativeMethod> RegisteredNatives() const;
    size_t TotalJniCalls() const { return total_jni_calls_; }

private:
    struct MethodEntry {
        jmethodID mid = nullptr;
        std::string name;
        std::string sig;
        std::vector<char> arg_types;  // Z, B, C, S, I, J, F, D, L
        char ret_type = 'V';
    };

    struct FieldEntry {
        jfieldID fid = nullptr;
        std::string name;
        std::string sig;
    };

    JNIEnv* GetHostEnv();
    jclass FindClassSafe(JNIEnv* env64, const std::string& internal_name);
    uint32_t RegisterMethod(jmethodID mid, const std::string& name, const std::string& sig);
    uint32_t RegisterField(jfieldID fid, const std::string& name, const std::string& sig);
    const MethodEntry* LookupMethod(uint32_t mid32) const;
    const FieldEntry* LookupField(uint32_t fid32) const;

    // Reads ARM32 call arguments according to MethodEntry::arg_types into 64-bit jvalue array.
    // mode: 0 = direct AAPCS varargs starting at first_reg, 1 = guest va_list ptr, 2 = guest jvalue32* array
    std::vector<jvalue> MarshalArgs(GuestCpu& cpu, const MethodEntry& m, int mode, uint32_t arg_src);

    void SetupVm32Table();
    void SetupEnv32Table();
    void SetEnvSlot(uint32_t index, const char* name, ThunkRegistry::ThunkFn fn);

    JavaVM* vm64_ = nullptr;
    jobject app_classloader_ = nullptr;
    jmethodID load_class_mid_ = nullptr;

    GuestMemory& memory_;
    ThunkRegistry& thunks_;

    uint32_t vm32_addr_ = 0;
    uint32_t vm32_vtable_addr_ = 0;
    uint32_t env32_addr_ = 0;
    uint32_t env32_vtable_addr_ = 0;

    mutable std::mutex mutex_;
    uint32_t next_obj_handle_ = 0x70000001u;
    uint32_t next_mid_handle_ = 0x74000001u;
    uint32_t next_fid_handle_ = 0x78000001u;

    std::unordered_map<uint32_t, jobject> obj_handles_;
    std::unordered_map<uint32_t, std::string> class_names_;
    std::unordered_map<uint32_t, MethodEntry> method_handles_;
    std::unordered_map<uint32_t, FieldEntry> field_handles_;

    std::vector<std::string> found_classes_;
    std::vector<RegisteredNativeMethod> registered_natives_;
    size_t total_jni_calls_ = 0;
};

}  // namespace blhost
