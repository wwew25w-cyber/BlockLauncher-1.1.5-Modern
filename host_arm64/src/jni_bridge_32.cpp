#include "jni_bridge_32.h"
#include "bl_log.h"

#include <algorithm>
#include <cstring>

namespace blhost {

namespace {

inline float BitsToFloat(uint32_t u) {
    float f;
    std::memcpy(&f, &u, sizeof(f));
    return f;
}

inline uint32_t FloatToBits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, sizeof(u));
    return u;
}

inline void DoubleToRegs(double d, uint32_t& lo, uint32_t& hi) {
    uint64_t u;
    std::memcpy(&u, &d, sizeof(u));
    lo = static_cast<uint32_t>(u & 0xFFFFFFFFu);
    hi = static_cast<uint32_t>(u >> 32);
}

void ParseJniSignature(const std::string& sig, std::vector<char>& args_out, char& ret_out) {
    args_out.clear();
    ret_out = 'V';
    size_t i = 0;
    if (i < sig.size() && sig[i] == '(') ++i;
    while (i < sig.size() && sig[i] != ')') {
        char c = sig[i];
        if (c == 'L') {
            args_out.push_back('L');
            while (i < sig.size() && sig[i] != ';') ++i;
            if (i < sig.size()) ++i;
        } else if (c == '[') {
            args_out.push_back('L');
            while (i < sig.size() && sig[i] == '[') ++i;
            if (i < sig.size() && sig[i] == 'L') {
                while (i < sig.size() && sig[i] != ';') ++i;
                if (i < sig.size()) ++i;
            } else if (i < sig.size()) {
                ++i;
            }
        } else {
            args_out.push_back(c);
            ++i;
        }
    }
    if (i < sig.size() && sig[i] == ')') ++i;
    if (i < sig.size()) {
        ret_out = (sig[i] == '[') ? 'L' : sig[i];
    }
}

}  // namespace

JniBridge32::JniBridge32(JavaVM* vm64, JNIEnv* init_env64, GuestMemory& memory, ThunkRegistry& thunks)
    : vm64_(vm64), memory_(memory), thunks_(thunks) {
    // Capture the app ClassLoader so FindClass works from any background pthread!
    if (init_env64) {
        jclass anchor = init_env64->FindClass("net/zhuoweizhang/mcpelauncher/host/NativeHostBridge");
        if (anchor) {
            jclass class_cls = init_env64->FindClass("java/lang/Class");
            jmethodID get_cl = init_env64->GetMethodID(class_cls, "getClassLoader", "()Ljava/lang/ClassLoader;");
            if (get_cl) {
                jobject cl = init_env64->CallObjectMethod(anchor, get_cl);
                if (cl) {
                    app_classloader_ = init_env64->NewGlobalRef(cl);
                    jclass cl_cls = init_env64->GetObjectClass(cl);
                    load_class_mid_ = init_env64->GetMethodID(cl_cls, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
                    init_env64->DeleteLocalRef(cl_cls);
                    init_env64->DeleteLocalRef(cl);
                }
            }
            init_env64->DeleteLocalRef(class_cls);
            init_env64->DeleteLocalRef(anchor);
        }
        if (init_env64->ExceptionCheck()) init_env64->ExceptionClear();
    }

    vm32_addr_ = GuestMemory::kJniRegionBase;
    vm32_vtable_addr_ = GuestMemory::kJniRegionBase + 0x10u;
    env32_addr_ = GuestMemory::kJniRegionBase + 0x100u;
    env32_vtable_addr_ = GuestMemory::kJniRegionBase + 0x200u;

    SetupVm32Table();
    SetupEnv32Table();
}

JniBridge32::~JniBridge32() {
    JNIEnv* env = GetHostEnv();
    if (env) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& kv : obj_handles_) {
            if (kv.second) env->DeleteGlobalRef(kv.second);
        }
        obj_handles_.clear();
        if (app_classloader_) {
            env->DeleteGlobalRef(app_classloader_);
            app_classloader_ = nullptr;
        }
    }
}

namespace {
struct ThreadJniAutoDetach {
    JavaVM* vm = nullptr;
    ~ThreadJniAutoDetach() {
        if (vm) {
            vm->DetachCurrentThread();
            vm = nullptr;
        }
    }
};
thread_local ThreadJniAutoDetach tl_jni_auto_detach;
}  // namespace

JNIEnv* JniBridge32::GetHostEnv() {
    if (!vm64_) return nullptr;
    JNIEnv* env = nullptr;
    jint st = vm64_->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
    if (st == JNI_EDETACHED) {
        if (vm64_->AttachCurrentThread(&env, nullptr) != JNI_OK) {
            return nullptr;
        }
        tl_jni_auto_detach.vm = vm64_;
    }
    return env;
}

uint32_t JniBridge32::WrapObject(JNIEnv* env64, jobject obj64) {
    if (!obj64 || !env64) return 0;
    jobject gref = env64->NewGlobalRef(obj64);
    std::lock_guard<std::mutex> lock(mutex_);
    uint32_t h = next_obj_handle_++;
    obj_handles_[h] = gref;
    return h;
}

void JniBridge32::ReleaseObject(JNIEnv* env64, uint32_t handle32) {
    if (!handle32) return;
    jobject gref = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = obj_handles_.find(handle32);
        if (it != obj_handles_.end()) {
            gref = it->second;
            obj_handles_.erase(it);
        }
    }
    if (gref) {
        JNIEnv* env = env64 ? env64 : GetHostEnv();
        if (env) env->DeleteGlobalRef(gref);
    }
}

jobject JniBridge32::UnwrapObject(uint32_t handle32) const {
    if (handle32 == 0) return nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = obj_handles_.find(handle32);
    return it != obj_handles_.end() ? it->second : nullptr;
}

jclass JniBridge32::FindClassSafe(JNIEnv* env64, const std::string& internal_name) {
    if (!env64) return nullptr;
    // First try standard FindClass
    jclass cls = env64->FindClass(internal_name.c_str());
    if (cls && !env64->ExceptionCheck()) {
        return cls;
    }
    if (env64->ExceptionCheck()) env64->ExceptionClear();

    // Fallback to captured app ClassLoader.loadClass("a.b.C") for app classes from any thread
    if (app_classloader_ && load_class_mid_) {
        std::string dotted = internal_name;
        std::replace(dotted.begin(), dotted.end(), '/', '.');
        jstring jname = env64->NewStringUTF(dotted.c_str());
        jobject loaded = env64->CallObjectMethod(app_classloader_, load_class_mid_, jname);
        env64->DeleteLocalRef(jname);
        if (loaded && !env64->ExceptionCheck()) {
            return reinterpret_cast<jclass>(loaded);
        }
        if (env64->ExceptionCheck()) env64->ExceptionClear();
    }
    return nullptr;
}

uint32_t JniBridge32::RegisterMethod(jmethodID mid, const std::string& name, const std::string& sig) {
    if (!mid) return 0;
    MethodEntry entry;
    entry.mid = mid;
    entry.name = name;
    entry.sig = sig;
    ParseJniSignature(sig, entry.arg_types, entry.ret_type);
    std::lock_guard<std::mutex> lock(mutex_);
    uint32_t h = next_mid_handle_++;
    method_handles_[h] = std::move(entry);
    return h;
}

uint32_t JniBridge32::RegisterField(jfieldID fid, const std::string& name, const std::string& sig) {
    if (!fid) return 0;
    std::lock_guard<std::mutex> lock(mutex_);
    uint32_t h = next_fid_handle_++;
    field_handles_[h] = FieldEntry{fid, name, sig};
    return h;
}

const JniBridge32::MethodEntry* JniBridge32::LookupMethod(uint32_t mid32) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = method_handles_.find(mid32);
    return it != method_handles_.end() ? &it->second : nullptr;
}

const JniBridge32::FieldEntry* JniBridge32::LookupField(uint32_t fid32) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = field_handles_.find(fid32);
    return it != field_handles_.end() ? &it->second : nullptr;
}

std::vector<jvalue> JniBridge32::MarshalArgs(GuestCpu& cpu, const MethodEntry& m, int mode, uint32_t arg_src) {
    std::vector<jvalue> out(m.arg_types.size());
    if (m.arg_types.empty()) return out;

    if (mode == 2) {
        // jvalue32 array: each jvalue union is 8 bytes on ARM32
        for (size_t i = 0; i < m.arg_types.size(); ++i) {
            uint32_t addr = arg_src + static_cast<uint32_t>(i * 8);
            jvalue v{};
            switch (m.arg_types[i]) {
                case 'Z': v.z = cpu.Memory().Read8(addr) != 0 ? JNI_TRUE : JNI_FALSE; break;
                case 'B': v.b = static_cast<jbyte>(cpu.Memory().Read8(addr)); break;
                case 'C': v.c = static_cast<jchar>(cpu.Memory().Read16(addr)); break;
                case 'S': v.s = static_cast<jshort>(cpu.Memory().Read16(addr)); break;
                case 'I': v.i = static_cast<jint>(cpu.Memory().Read32(addr)); break;
                case 'J': v.j = static_cast<jlong>(cpu.Memory().Read64(addr)); break;
                case 'F': v.f = BitsToFloat(cpu.Memory().Read32(addr)); break;
                case 'D': {
                    uint64_t u = cpu.Memory().Read64(addr);
                    std::memcpy(&v.d, &u, 8);
                    break;
                }
                case 'L': v.l = UnwrapObject(cpu.Memory().Read32(addr)); break;
                default: v.i = static_cast<jint>(cpu.Memory().Read32(addr)); break;
            }
            out[i] = v;
        }
        return out;
    }

    // mode 0 = AAPCS varargs starting at register index `arg_src`; mode 1 = guest va_list pointer `arg_src`
    GuestVarArgs va = (mode == 0) ? GuestVarArgs(cpu, arg_src) : GuestVarArgs(cpu, arg_src, true);
    for (size_t i = 0; i < m.arg_types.size(); ++i) {
        jvalue v{};
        switch (m.arg_types[i]) {
            case 'Z': v.z = (va.NextU32() != 0) ? JNI_TRUE : JNI_FALSE; break;
            case 'B': v.b = static_cast<jbyte>(va.NextU32()); break;
            case 'C': v.c = static_cast<jchar>(va.NextU32()); break;
            case 'S': v.s = static_cast<jshort>(va.NextU32()); break;
            case 'I': v.i = static_cast<jint>(va.NextU32()); break;
            case 'J': v.j = static_cast<jlong>(va.NextU64()); break;
            case 'F': v.f = static_cast<jfloat>(va.NextDouble()); break;  // C varargs promote float -> double!
            case 'D': v.d = va.NextDouble(); break;
            case 'L': v.l = UnwrapObject(va.NextU32()); break;
            default: v.i = static_cast<jint>(va.NextU32()); break;
        }
        out[i] = v;
    }
    return out;
}

std::vector<std::string> JniBridge32::FoundClasses() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return found_classes_;
}

std::vector<RegisteredNativeMethod> JniBridge32::RegisteredNatives() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return registered_natives_;
}

void JniBridge32::SetupVm32Table() {
    memory_.Write32(vm32_addr_, vm32_vtable_addr_);
    for (uint32_t i = 0; i < 8; ++i) {
        memory_.Write32(vm32_vtable_addr_ + i * 4u, 0);
    }

    auto set_vm = [&](uint32_t idx, const char* name, ThunkRegistry::ThunkFn fn) {
        uint32_t addr = thunks_.RegisterAnonymousThunk(name, std::move(fn));
        memory_.Write32(vm32_vtable_addr_ + idx * 4u, addr);
    };

    // 3: DestroyJavaVM
    set_vm(3, "JavaVM::DestroyJavaVM", [](GuestCpu& cpu) {
        cpu.Regs()[0] = JNI_OK;
        return true;
    });
    // 4: AttachCurrentThread(vm, **p_env, thr_args)
    set_vm(4, "JavaVM::AttachCurrentThread", [this](GuestCpu& cpu) {
        GetHostEnv();
        if (cpu.Regs()[1]) cpu.Memory().Write32(cpu.Regs()[1], env32_addr_);
        cpu.Regs()[0] = JNI_OK;
        return true;
    });
    // 5: DetachCurrentThread
    set_vm(5, "JavaVM::DetachCurrentThread", [this](GuestCpu& cpu) {
        if (vm64_ && tl_jni_auto_detach.vm == vm64_) {
            tl_jni_auto_detach.vm = nullptr;
            vm64_->DetachCurrentThread();
        }
        cpu.Regs()[0] = JNI_OK;
        return true;
    });
    // 6: GetEnv(vm, **p_env, version)
    set_vm(6, "JavaVM::GetEnv", [this](GuestCpu& cpu) {
        GetHostEnv();
        if (cpu.Regs()[1]) cpu.Memory().Write32(cpu.Regs()[1], env32_addr_);
        cpu.Regs()[0] = JNI_OK;
        return true;
    });
    // 7: AttachCurrentThreadAsDaemon
    set_vm(7, "JavaVM::AttachCurrentThreadAsDaemon", [this](GuestCpu& cpu) {
        GetHostEnv();
        if (cpu.Regs()[1]) cpu.Memory().Write32(cpu.Regs()[1], env32_addr_);
        cpu.Regs()[0] = JNI_OK;
        return true;
    });
}

void JniBridge32::SetEnvSlot(uint32_t index, const char* name, ThunkRegistry::ThunkFn fn) {
    uint32_t addr = thunks_.RegisterAnonymousThunk(name, [this, fn = std::move(fn)](GuestCpu& cpu) {
        total_jni_calls_++;
        return fn(cpu);
    });
    memory_.Write32(env32_vtable_addr_ + index * 4u, addr);
}

void JniBridge32::SetupEnv32Table() {
    memory_.Write32(env32_addr_, env32_vtable_addr_);

    // Pre-populate all 233 slots with diagnostic unimplemented stubs so any missing JNI call reports its exact slot!
    for (uint32_t i = 0; i <= 232; ++i) {
        std::string slot_name = "JNIEnv::slot_" + std::to_string(i);
        uint32_t stub = thunks_.RegisterAnonymousThunk(slot_name, [slot_name](GuestCpu& cpu) {
            char msg[192];
            snprintf(msg, sizeof(msg), "UNIMPLEMENTED %s called (LR=0x%08x)", slot_name.c_str(), cpu.Regs()[14]);
            cpu.HaltWithError(msg);
            return false;
        });
        memory_.Write32(env32_vtable_addr_ + i * 4u, stub);
    }

    // 4: GetVersion
    SetEnvSlot(4, "JNIEnv::GetVersion", [](GuestCpu& cpu) {
        cpu.Regs()[0] = JNI_VERSION_1_6;
        return true;
    });

    // 6: FindClass
    SetEnvSlot(6, "JNIEnv::FindClass", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        std::string name = cpu.Memory().ReadCString(cpu.Regs()[1], 512);
        jclass cls = FindClassSafe(env, name);
        uint32_t h = WrapObject(env, cls);
        if (cls) {
            env->DeleteLocalRef(cls);
            std::lock_guard<std::mutex> lk(mutex_);
            class_names_[h] = name;
            found_classes_.push_back(name);
            LogInfo("[JNI32] FindClass('%s') -> 0x%08x", name.c_str(), h);
        } else {
            LogWarn("[JNI32] FindClass('%s') -> NOT FOUND (0)", name.c_str());
        }
        cpu.Regs()[0] = h;
        return true;
    });

    // 10: GetSuperclass
    SetEnvSlot(10, "JNIEnv::GetSuperclass", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jclass sub = reinterpret_cast<jclass>(UnwrapObject(cpu.Regs()[1]));
        jclass sup = (env && sub) ? env->GetSuperclass(sub) : nullptr;
        cpu.Regs()[0] = WrapObject(env, sup);
        if (sup) env->DeleteLocalRef(sup);
        return true;
    });

    // 11: IsAssignableFrom
    SetEnvSlot(11, "JNIEnv::IsAssignableFrom", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jclass c1 = reinterpret_cast<jclass>(UnwrapObject(cpu.Regs()[1]));
        jclass c2 = reinterpret_cast<jclass>(UnwrapObject(cpu.Regs()[2]));
        cpu.Regs()[0] = (env && c1 && c2 && env->IsAssignableFrom(c1, c2)) ? 1u : 0u;
        return true;
    });

    // 13..18: Exceptions
    SetEnvSlot(13, "JNIEnv::Throw", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jthrowable ex = reinterpret_cast<jthrowable>(UnwrapObject(cpu.Regs()[1]));
        cpu.Regs()[0] = (env && ex) ? static_cast<uint32_t>(env->Throw(ex)) : static_cast<uint32_t>(-1);
        return true;
    });
    SetEnvSlot(14, "JNIEnv::ThrowNew", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jclass cls = reinterpret_cast<jclass>(UnwrapObject(cpu.Regs()[1]));
        std::string msg = cpu.Memory().ReadCString(cpu.Regs()[2], 1024);
        cpu.Regs()[0] = (env && cls) ? static_cast<uint32_t>(env->ThrowNew(cls, msg.c_str())) : static_cast<uint32_t>(-1);
        return true;
    });
    SetEnvSlot(15, "JNIEnv::ExceptionOccurred", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jthrowable ex = env ? env->ExceptionOccurred() : nullptr;
        cpu.Regs()[0] = WrapObject(env, ex);
        if (ex) env->DeleteLocalRef(ex);
        return true;
    });
    SetEnvSlot(16, "JNIEnv::ExceptionDescribe", [this](GuestCpu&) {
        JNIEnv* env = GetHostEnv();
        if (env) env->ExceptionDescribe();
        return true;
    });
    SetEnvSlot(17, "JNIEnv::ExceptionClear", [this](GuestCpu&) {
        JNIEnv* env = GetHostEnv();
        if (env) env->ExceptionClear();
        return true;
    });
    SetEnvSlot(18, "JNIEnv::FatalError", [](GuestCpu& cpu) {
        std::string msg = cpu.Memory().ReadCString(cpu.Regs()[1], 512);
        cpu.HaltWithError("JNI FatalError: " + msg);
        return false;
    });
    SetEnvSlot(228, "JNIEnv::ExceptionCheck", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        cpu.Regs()[0] = (env && env->ExceptionCheck()) ? 1u : 0u;
        return true;
    });

    // 19..26: Refs & Local frames
    SetEnvSlot(19, "JNIEnv::PushLocalFrame", [](GuestCpu& cpu) { cpu.Regs()[0] = 0; return true; });
    SetEnvSlot(20, "JNIEnv::PopLocalFrame", [](GuestCpu& cpu) { cpu.Regs()[0] = cpu.Regs()[1]; return true; });
    auto dup_ref = [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jobject obj = UnwrapObject(cpu.Regs()[1]);
        cpu.Regs()[0] = WrapObject(env, obj);
        return true;
    };
    SetEnvSlot(21, "JNIEnv::NewGlobalRef", dup_ref);
    SetEnvSlot(25, "JNIEnv::NewLocalRef", dup_ref);
    SetEnvSlot(226, "JNIEnv::NewWeakGlobalRef", dup_ref);

    auto del_ref = [this](GuestCpu& cpu) {
        uint32_t h = cpu.Regs()[1];
        if (!h) return true;
        jobject obj = nullptr;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            auto it = obj_handles_.find(h);
            if (it != obj_handles_.end()) {
                obj = it->second;
                obj_handles_.erase(it);
            }
        }
        JNIEnv* env = GetHostEnv();
        if (env && obj) env->DeleteGlobalRef(obj);
        return true;
    };
    SetEnvSlot(22, "JNIEnv::DeleteGlobalRef", del_ref);
    SetEnvSlot(23, "JNIEnv::DeleteLocalRef", del_ref);
    SetEnvSlot(227, "JNIEnv::DeleteWeakGlobalRef", del_ref);

    SetEnvSlot(24, "JNIEnv::IsSameObject", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jobject a = UnwrapObject(cpu.Regs()[1]);
        jobject b = UnwrapObject(cpu.Regs()[2]);
        cpu.Regs()[0] = (env && env->IsSameObject(a, b)) ? 1u : 0u;
        return true;
    });
    SetEnvSlot(26, "JNIEnv::EnsureLocalCapacity", [](GuestCpu& cpu) { cpu.Regs()[0] = 0; return true; });

    // 27..32: Object allocation & class queries
    SetEnvSlot(27, "JNIEnv::AllocObject", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jclass cls = reinterpret_cast<jclass>(UnwrapObject(cpu.Regs()[1]));
        jobject obj = (env && cls) ? env->AllocObject(cls) : nullptr;
        cpu.Regs()[0] = WrapObject(env, obj);
        if (obj) env->DeleteLocalRef(obj);
        return true;
    });
    auto log_and_clear_java_exc = [](JNIEnv* env, const char* where) -> bool {
        if (!env || !env->ExceptionCheck()) return false;
        jthrowable ex = env->ExceptionOccurred();
        env->ExceptionClear();
        std::string desc = "<unknown>";
        if (ex) {
            jclass cls = env->GetObjectClass(ex);
            if (cls) {
                jmethodID mid = env->GetMethodID(cls, "toString", "()Ljava/lang/String;");
                if (mid) {
                    auto jstr = reinterpret_cast<jstring>(env->CallObjectMethod(ex, mid));
                    if (env->ExceptionCheck()) {
                        env->ExceptionClear();
                    } else if (jstr) {
                        const char* chars = env->GetStringUTFChars(jstr, nullptr);
                        if (chars) {
                            desc = chars;
                            env->ReleaseStringUTFChars(jstr, chars);
                        }
                        env->DeleteLocalRef(jstr);
                    }
                }
                env->DeleteLocalRef(cls);
            }
            env->DeleteLocalRef(ex);
        }
        LogError("[JNI32] Java EXCEPTION in %s: %s", where, desc.c_str());
        return true;
    };

    auto do_new_object = [this, log_and_clear_java_exc](GuestCpu& cpu, int mode) {
        JNIEnv* env = GetHostEnv();
        jclass cls = reinterpret_cast<jclass>(UnwrapObject(cpu.Regs()[1]));
        const MethodEntry* m = LookupMethod(cpu.Regs()[2]);
        if (!env || !cls || !m) { cpu.Regs()[0] = 0; return true; }
        auto args = MarshalArgs(cpu, *m, mode, mode == 0 ? 3u : cpu.Regs()[3]);
        jobject obj = env->NewObjectA(cls, m->mid, args.empty() ? nullptr : args.data());
        if (log_and_clear_java_exc(env, ("NewObject " + m->name + m->sig).c_str())) {
            obj = nullptr;
        }
        cpu.Regs()[0] = WrapObject(env, obj);
        if (obj) env->DeleteLocalRef(obj);
        return true;
    };
    SetEnvSlot(28, "JNIEnv::NewObject", [do_new_object](GuestCpu& c) { return do_new_object(c, 0); });
    SetEnvSlot(29, "JNIEnv::NewObjectV", [do_new_object](GuestCpu& c) { return do_new_object(c, 1); });
    SetEnvSlot(30, "JNIEnv::NewObjectA", [do_new_object](GuestCpu& c) { return do_new_object(c, 2); });

    SetEnvSlot(31, "JNIEnv::GetObjectClass", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jobject obj = UnwrapObject(cpu.Regs()[1]);
        jclass cls = (env && obj) ? env->GetObjectClass(obj) : nullptr;
        cpu.Regs()[0] = WrapObject(env, cls);
        if (cls) env->DeleteLocalRef(cls);
        return true;
    });
    SetEnvSlot(32, "JNIEnv::IsInstanceOf", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jobject obj = UnwrapObject(cpu.Regs()[1]);
        jclass cls = reinterpret_cast<jclass>(UnwrapObject(cpu.Regs()[2]));
        cpu.Regs()[0] = (env && obj && cls && env->IsInstanceOf(obj, cls)) ? 1u : 0u;
        return true;
    });

    // 33, 113: GetMethodID / GetStaticMethodID
    SetEnvSlot(33, "JNIEnv::GetMethodID", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jclass cls = reinterpret_cast<jclass>(UnwrapObject(cpu.Regs()[1]));
        std::string name = cpu.Memory().ReadCString(cpu.Regs()[2], 256);
        std::string sig = cpu.Memory().ReadCString(cpu.Regs()[3], 512);
        jmethodID mid = (env && cls) ? env->GetMethodID(cls, name.c_str(), sig.c_str()) : nullptr;
        if (env && env->ExceptionCheck()) env->ExceptionClear();
        if (!mid) {
            LogWarn("[JNI32] GetMethodID('%s', '%s') -> NULL", name.c_str(), sig.c_str());
        }
        cpu.Regs()[0] = RegisterMethod(mid, name, sig);
        return true;
    });
    SetEnvSlot(113, "JNIEnv::GetStaticMethodID", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jclass cls = reinterpret_cast<jclass>(UnwrapObject(cpu.Regs()[1]));
        std::string name = cpu.Memory().ReadCString(cpu.Regs()[2], 256);
        std::string sig = cpu.Memory().ReadCString(cpu.Regs()[3], 512);
        jmethodID mid = (env && cls) ? env->GetStaticMethodID(cls, name.c_str(), sig.c_str()) : nullptr;
        if (env && env->ExceptionCheck()) env->ExceptionClear();
        if (!mid) {
            LogWarn("[JNI32] GetStaticMethodID('%s', '%s') -> NULL", name.c_str(), sig.c_str());
        }
        cpu.Regs()[0] = RegisterMethod(mid, name, sig);
        return true;
    });

    // 34..63: Call*Method / V / A
    auto register_call_family = [&](uint32_t base_slot, bool is_static) {
        const char* ret_kinds = "LZBCSIJFDV";
        for (int k = 0; k < 10; ++k) {
            char rk = ret_kinds[k];
            for (int mode = 0; mode < 3; ++mode) {
                uint32_t slot = base_slot + static_cast<uint32_t>(k * 3 + mode);
                SetEnvSlot(slot, is_static ? "JNIEnv::CallStaticMethod" : "JNIEnv::CallMethod",
                    [this, is_static, rk, mode, log_and_clear_java_exc](GuestCpu& cpu) {
                        JNIEnv* env = GetHostEnv();
                        jobject target = UnwrapObject(cpu.Regs()[1]);
                        const MethodEntry* m = LookupMethod(cpu.Regs()[2]);
                        if (!env || !target || !m) {
                            cpu.Regs()[0] = 0;
                            cpu.Regs()[1] = 0;
                            return true;
                        }
                        static std::atomic<int> jni_call_log_cnt{0};
                        static std::atomic<int> audio_write_log_cnt{0};
                        static std::atomic<int> bl_cb_log_cnt{0};
                        const bool is_audio_write = (m->name == "write" && m->sig == "([BI)V");
                        const bool is_bl_cb = is_static && (
                                m->name == "frameCallback" ||
                                m->name == "selectLevelCallback" ||
                                m->name == "setLevelCallback" ||
                                m->name == "useItemOnCallback" ||
                                m->name == "chatCallback" ||
                                m->name == "leaveGameCallback");
                        if (is_bl_cb) {
                            int bi = bl_cb_log_cnt.fetch_add(1);
                            if (bi < 25) {
                                LogInfo("[JNI32/BL] #%d CallStatic.%s%s (tls=0x%08x)",
                                        bi, m->name.c_str(), m->sig.c_str(), cpu.TlsAddr());
                            }
                        } else if (is_audio_write) {
                            if (audio_write_log_cnt.fetch_add(1) < 2) {
                                LogInfo("[JNI32] Call.write([BI)V (suppressing further audio writes)");
                            }
                        } else if (m->name != "tickCallback") {
                            int ci = jni_call_log_cnt.fetch_add(1);
                            if (ci < 120) {
                                LogInfo("[JNI32] #%d %s.%s%s (tls=0x%08x)",
                                        ci,
                                        is_static ? "CallStatic" : "Call",
                                        m->name.c_str(), m->sig.c_str(), cpu.TlsAddr());
                            }
                        }
                        auto args = MarshalArgs(cpu, *m, mode, mode == 0 ? 3u : cpu.Regs()[3]);
                        const jvalue* jp = args.empty() ? nullptr : args.data();
                        jclass cls = reinterpret_cast<jclass>(target);
                        switch (rk) {
                            case 'L': {
                                jobject r = is_static ? env->CallStaticObjectMethodA(cls, m->mid, jp)
                                                      : env->CallObjectMethodA(target, m->mid, jp);
                                if (log_and_clear_java_exc(env, (m->name + m->sig).c_str())) r = nullptr;
                                cpu.Regs()[0] = WrapObject(env, r);
                                if (r) env->DeleteLocalRef(r);
                                break;
                            }
                            case 'Z': {
                                jboolean r = is_static ? env->CallStaticBooleanMethodA(cls, m->mid, jp) : env->CallBooleanMethodA(target, m->mid, jp);
                                if (log_and_clear_java_exc(env, (m->name + m->sig).c_str())) r = JNI_FALSE;
                                cpu.Regs()[0] = r ? 1u : 0u;
                                break;
                            }
                            case 'B': {
                                jbyte r = is_static ? env->CallStaticByteMethodA(cls, m->mid, jp) : env->CallByteMethodA(target, m->mid, jp);
                                if (log_and_clear_java_exc(env, (m->name + m->sig).c_str())) r = 0;
                                cpu.Regs()[0] = static_cast<uint32_t>(r);
                                break;
                            }
                            case 'C': {
                                jchar r = is_static ? env->CallStaticCharMethodA(cls, m->mid, jp) : env->CallCharMethodA(target, m->mid, jp);
                                if (log_and_clear_java_exc(env, (m->name + m->sig).c_str())) r = 0;
                                cpu.Regs()[0] = static_cast<uint32_t>(r);
                                break;
                            }
                            case 'S': {
                                jshort r = is_static ? env->CallStaticShortMethodA(cls, m->mid, jp) : env->CallShortMethodA(target, m->mid, jp);
                                if (log_and_clear_java_exc(env, (m->name + m->sig).c_str())) r = 0;
                                cpu.Regs()[0] = static_cast<uint32_t>(r);
                                break;
                            }
                            case 'I': {
                                jint r = is_static ? env->CallStaticIntMethodA(cls, m->mid, jp) : env->CallIntMethodA(target, m->mid, jp);
                                if (log_and_clear_java_exc(env, (m->name + m->sig).c_str())) r = 0;
                                cpu.Regs()[0] = static_cast<uint32_t>(r);
                                break;
                            }
                            case 'J': {
                                uint64_t r = static_cast<uint64_t>(is_static ? env->CallStaticLongMethodA(cls, m->mid, jp) : env->CallLongMethodA(target, m->mid, jp));
                                if (log_and_clear_java_exc(env, (m->name + m->sig).c_str())) r = 0;
                                cpu.Regs()[0] = static_cast<uint32_t>(r & 0xFFFFFFFFu);
                                cpu.Regs()[1] = static_cast<uint32_t>(r >> 32);
                                break;
                            }
                            case 'F': {
                                float r = is_static ? env->CallStaticFloatMethodA(cls, m->mid, jp) : env->CallFloatMethodA(target, m->mid, jp);
                                if (log_and_clear_java_exc(env, (m->name + m->sig).c_str())) r = 0.0f;
                                cpu.Regs()[0] = FloatToBits(r);
                                break;
                            }
                            case 'D': {
                                double r = is_static ? env->CallStaticDoubleMethodA(cls, m->mid, jp) : env->CallDoubleMethodA(target, m->mid, jp);
                                if (log_and_clear_java_exc(env, (m->name + m->sig).c_str())) r = 0.0;
                                DoubleToRegs(r, cpu.Regs()[0], cpu.Regs()[1]);
                                break;
                            }
                            case 'V':
                                if (is_static) env->CallStaticVoidMethodA(cls, m->mid, jp);
                                else env->CallVoidMethodA(target, m->mid, jp);
                                log_and_clear_java_exc(env, (m->name + m->sig).c_str());
                                break;
                        }
                        return true;
                    });
            }
        }
    };
    register_call_family(34, false);   // 34..63: Call*Method*
    register_call_family(114, true);   // 114..143: CallStatic*Method*

    // 94, 144: GetFieldID / GetStaticFieldID
    SetEnvSlot(94, "JNIEnv::GetFieldID", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jclass cls = reinterpret_cast<jclass>(UnwrapObject(cpu.Regs()[1]));
        std::string name = cpu.Memory().ReadCString(cpu.Regs()[2], 256);
        std::string sig = cpu.Memory().ReadCString(cpu.Regs()[3], 256);
        jfieldID fid = (env && cls) ? env->GetFieldID(cls, name.c_str(), sig.c_str()) : nullptr;
        if (env && env->ExceptionCheck()) env->ExceptionClear();
        if (!fid) {
            LogWarn("[JNI32] GetFieldID('%s', '%s') -> NULL", name.c_str(), sig.c_str());
        }
        cpu.Regs()[0] = RegisterField(fid, name, sig);
        return true;
    });
    SetEnvSlot(144, "JNIEnv::GetStaticFieldID", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jclass cls = reinterpret_cast<jclass>(UnwrapObject(cpu.Regs()[1]));
        std::string name = cpu.Memory().ReadCString(cpu.Regs()[2], 256);
        std::string sig = cpu.Memory().ReadCString(cpu.Regs()[3], 256);
        jfieldID fid = (env && cls) ? env->GetStaticFieldID(cls, name.c_str(), sig.c_str()) : nullptr;
        if (env && env->ExceptionCheck()) env->ExceptionClear();
        if (!fid) {
            LogWarn("[JNI32] GetStaticFieldID('%s', '%s') -> NULL", name.c_str(), sig.c_str());
        }
        cpu.Regs()[0] = RegisterField(fid, name, sig);
        return true;
    });

    // 95..112 & 145..162: Get/Set instance & static fields
    auto register_field_family = [&](uint32_t get_base, uint32_t set_base, bool is_static) {
        const char* kinds = "LZBCSIJFD";
        for (int k = 0; k < 9; ++k) {
            char fk = kinds[k];
            SetEnvSlot(get_base + k, is_static ? "JNIEnv::GetStaticField" : "JNIEnv::GetField",
                [this, is_static, fk](GuestCpu& cpu) {
                    JNIEnv* env = GetHostEnv();
                    jobject target = UnwrapObject(cpu.Regs()[1]);
                    const FieldEntry* f = LookupField(cpu.Regs()[2]);
                    if (!env || !target || !f) { cpu.Regs()[0] = 0; return true; }
                    jclass cls = reinterpret_cast<jclass>(target);
                    switch (fk) {
                        case 'L': {
                            jobject r = is_static ? env->GetStaticObjectField(cls, f->fid) : env->GetObjectField(target, f->fid);
                            cpu.Regs()[0] = WrapObject(env, r);
                            if (r) env->DeleteLocalRef(r);
                            break;
                        }
                        case 'Z': cpu.Regs()[0] = (is_static ? env->GetStaticBooleanField(cls, f->fid) : env->GetBooleanField(target, f->fid)) ? 1u : 0u; break;
                        case 'B': cpu.Regs()[0] = static_cast<uint32_t>(is_static ? env->GetStaticByteField(cls, f->fid) : env->GetByteField(target, f->fid)); break;
                        case 'C': cpu.Regs()[0] = static_cast<uint32_t>(is_static ? env->GetStaticCharField(cls, f->fid) : env->GetCharField(target, f->fid)); break;
                        case 'S': cpu.Regs()[0] = static_cast<uint32_t>(is_static ? env->GetStaticShortField(cls, f->fid) : env->GetShortField(target, f->fid)); break;
                        case 'I': cpu.Regs()[0] = static_cast<uint32_t>(is_static ? env->GetStaticIntField(cls, f->fid) : env->GetIntField(target, f->fid)); break;
                        case 'J': {
                            uint64_t r = static_cast<uint64_t>(is_static ? env->GetStaticLongField(cls, f->fid) : env->GetLongField(target, f->fid));
                            cpu.Regs()[0] = static_cast<uint32_t>(r & 0xFFFFFFFFu);
                            cpu.Regs()[1] = static_cast<uint32_t>(r >> 32);
                            break;
                        }
                        case 'F': cpu.Regs()[0] = FloatToBits(is_static ? env->GetStaticFloatField(cls, f->fid) : env->GetFloatField(target, f->fid)); break;
                        case 'D': DoubleToRegs(is_static ? env->GetStaticDoubleField(cls, f->fid) : env->GetDoubleField(target, f->fid), cpu.Regs()[0], cpu.Regs()[1]); break;
                    }
                    return true;
                });
            SetEnvSlot(set_base + k, is_static ? "JNIEnv::SetStaticField" : "JNIEnv::SetField",
                [this, is_static, fk](GuestCpu& cpu) {
                    JNIEnv* env = GetHostEnv();
                    jobject target = UnwrapObject(cpu.Regs()[1]);
                    const FieldEntry* f = LookupField(cpu.Regs()[2]);
                    if (!env || !target || !f) return true;
                    jclass cls = reinterpret_cast<jclass>(target);
                    uint32_t v32 = cpu.Regs()[3];
                    switch (fk) {
                        case 'L': {
                            jobject val = UnwrapObject(v32);
                            if (is_static) env->SetStaticObjectField(cls, f->fid, val);
                            else env->SetObjectField(target, f->fid, val);
                            break;
                        }
                        case 'Z': if (is_static) env->SetStaticBooleanField(cls, f->fid, v32 != 0); else env->SetBooleanField(target, f->fid, v32 != 0); break;
                        case 'B': if (is_static) env->SetStaticByteField(cls, f->fid, static_cast<jbyte>(v32)); else env->SetByteField(target, f->fid, static_cast<jbyte>(v32)); break;
                        case 'C': if (is_static) env->SetStaticCharField(cls, f->fid, static_cast<jchar>(v32)); else env->SetCharField(target, f->fid, static_cast<jchar>(v32)); break;
                        case 'S': if (is_static) env->SetStaticShortField(cls, f->fid, static_cast<jshort>(v32)); else env->SetShortField(target, f->fid, static_cast<jshort>(v32)); break;
                        case 'I': if (is_static) env->SetStaticIntField(cls, f->fid, static_cast<jint>(v32)); else env->SetIntField(target, f->fid, static_cast<jint>(v32)); break;
                        case 'J': {
                            // ARM32 AAPCS: 4th arg (64-bit) is 8-byte aligned on stack [SP+0..SP+7]
                            uint64_t v64 = cpu.Memory().Read64(cpu.Regs()[13]);
                            if (is_static) env->SetStaticLongField(cls, f->fid, static_cast<jlong>(v64));
                            else env->SetLongField(target, f->fid, static_cast<jlong>(v64));
                            break;
                        }
                        case 'F': if (is_static) env->SetStaticFloatField(cls, f->fid, BitsToFloat(v32)); else env->SetFloatField(target, f->fid, BitsToFloat(v32)); break;
                        case 'D': {
                            uint64_t u = cpu.Memory().Read64(cpu.Regs()[13]);
                            double d;
                            std::memcpy(&d, &u, 8);
                            if (is_static) env->SetStaticDoubleField(cls, f->fid, d);
                            else env->SetDoubleField(target, f->fid, d);
                            break;
                        }
                    }
                    return true;
                });
        }
    };
    register_field_family(95, 104, false);
    register_field_family(145, 154, true);

    // 163..170: Strings
    SetEnvSlot(163, "JNIEnv::NewString", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jsize len = static_cast<jsize>(cpu.Regs()[2]);
        std::vector<jchar> chars(len > 0 ? static_cast<size_t>(len) : 1);
        if (len > 0) cpu.Memory().ReadBytes(cpu.Regs()[1], chars.data(), static_cast<size_t>(len) * 2);
        jstring s = env ? env->NewString(chars.data(), len) : nullptr;
        cpu.Regs()[0] = WrapObject(env, s);
        if (s) env->DeleteLocalRef(s);
        return true;
    });
    SetEnvSlot(164, "JNIEnv::GetStringLength", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jstring s = reinterpret_cast<jstring>(UnwrapObject(cpu.Regs()[1]));
        cpu.Regs()[0] = (env && s) ? static_cast<uint32_t>(env->GetStringLength(s)) : 0u;
        return true;
    });
    SetEnvSlot(165, "JNIEnv::GetStringChars", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jstring s = reinterpret_cast<jstring>(UnwrapObject(cpu.Regs()[1]));
        if (!env || !s) { cpu.Regs()[0] = 0; return true; }
        jsize len = env->GetStringLength(s);
        const jchar* ch = env->GetStringChars(s, nullptr);
        uint32_t g = cpu.Memory().GuestMalloc(static_cast<size_t>(len + 1) * 2, 4);
        if (g && ch) {
            cpu.Memory().WriteBytes(g, ch, static_cast<size_t>(len) * 2);
            cpu.Memory().Write16(g + static_cast<uint32_t>(len * 2), 0);
        }
        if (ch) env->ReleaseStringChars(s, ch);
        if (cpu.Regs()[2]) cpu.Memory().Write8(cpu.Regs()[2], 1);
        cpu.Regs()[0] = g;
        return true;
    });
    SetEnvSlot(166, "JNIEnv::ReleaseStringChars", [](GuestCpu& cpu) {
        if (cpu.Regs()[2]) cpu.Memory().GuestFree(cpu.Regs()[2]);
        return true;
    });
    SetEnvSlot(167, "JNIEnv::NewStringUTF", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        std::string str = cpu.Memory().ReadCString(cpu.Regs()[1], 65536);
        jstring js = env ? env->NewStringUTF(str.c_str()) : nullptr;
        cpu.Regs()[0] = WrapObject(env, js);
        if (js) env->DeleteLocalRef(js);
        return true;
    });
    SetEnvSlot(168, "JNIEnv::GetStringUTFLength", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jstring s = reinterpret_cast<jstring>(UnwrapObject(cpu.Regs()[1]));
        cpu.Regs()[0] = (env && s) ? static_cast<uint32_t>(env->GetStringUTFLength(s)) : 0u;
        return true;
    });
    SetEnvSlot(169, "JNIEnv::GetStringUTFChars", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jstring s = reinterpret_cast<jstring>(UnwrapObject(cpu.Regs()[1]));
        if (!env || !s) { cpu.Regs()[0] = 0; return true; }
        const char* utf = env->GetStringUTFChars(s, nullptr);
        uint32_t g = utf ? cpu.Memory().WriteCStringToHeap(utf) : 0;
        if (utf) env->ReleaseStringUTFChars(s, utf);
        if (cpu.Regs()[2]) cpu.Memory().Write8(cpu.Regs()[2], 1);
        cpu.Regs()[0] = g;
        return true;
    });
    SetEnvSlot(170, "JNIEnv::ReleaseStringUTFChars", [](GuestCpu& cpu) {
        if (cpu.Regs()[2]) cpu.Memory().GuestFree(cpu.Regs()[2]);
        return true;
    });

    // 171..174: Arrays (basic + byte/int/float regions)
    SetEnvSlot(171, "JNIEnv::GetArrayLength", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jarray arr = reinterpret_cast<jarray>(UnwrapObject(cpu.Regs()[1]));
        cpu.Regs()[0] = (env && arr) ? static_cast<uint32_t>(env->GetArrayLength(arr)) : 0u;
        return true;
    });
    SetEnvSlot(172, "JNIEnv::NewObjectArray", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jsize len = static_cast<jsize>(cpu.Regs()[1]);
        jclass cls = reinterpret_cast<jclass>(UnwrapObject(cpu.Regs()[2]));
        jobject init = UnwrapObject(cpu.Regs()[3]);
        jobjectArray a = (env && cls) ? env->NewObjectArray(len, cls, init) : nullptr;
        cpu.Regs()[0] = WrapObject(env, a);
        if (a) env->DeleteLocalRef(a);
        return true;
    });
    SetEnvSlot(173, "JNIEnv::GetObjectArrayElement", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jobjectArray a = reinterpret_cast<jobjectArray>(UnwrapObject(cpu.Regs()[1]));
        jobject el = (env && a) ? env->GetObjectArrayElement(a, static_cast<jsize>(cpu.Regs()[2])) : nullptr;
        cpu.Regs()[0] = WrapObject(env, el);
        if (el) env->DeleteLocalRef(el);
        return true;
    });
    SetEnvSlot(174, "JNIEnv::SetObjectArrayElement", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jobjectArray a = reinterpret_cast<jobjectArray>(UnwrapObject(cpu.Regs()[1]));
        jobject el = UnwrapObject(cpu.Regs()[3]);
        if (env && a) env->SetObjectArrayElement(a, static_cast<jsize>(cpu.Regs()[2]), el);
        return true;
    });
    // 175..214: All primitive array New / GetElements / ReleaseElements / GetRegion / SetRegion
    auto register_prim_array = [&](uint32_t offset, auto new_fn, auto get_reg_fn, auto set_reg_fn, size_t elem_sz) {
        SetEnvSlot(175 + offset, "JNIEnv::NewPrimArray", [this, new_fn](GuestCpu& cpu) {
            JNIEnv* env = GetHostEnv();
            jobject a = env ? new_fn(env, static_cast<jsize>(cpu.Regs()[1])) : nullptr;
            cpu.Regs()[0] = WrapObject(env, a);
            if (a) env->DeleteLocalRef(a);
            return true;
        });
        SetEnvSlot(183 + offset, "JNIEnv::GetPrimArrayElements", [this, get_reg_fn, elem_sz](GuestCpu& cpu) {
            JNIEnv* env = GetHostEnv();
            jarray a = reinterpret_cast<jarray>(UnwrapObject(cpu.Regs()[1]));
            if (!env || !a) { cpu.Regs()[0] = 0; return true; }
            jsize len = env->GetArrayLength(a);
            size_t bytes = static_cast<size_t>(len > 0 ? len : 1) * elem_sz;
            uint32_t g = cpu.Memory().GuestMalloc(bytes, 8);
            if (len > 0 && g) {
                std::vector<uint8_t> tmp(bytes);
                get_reg_fn(env, a, 0, len, tmp.data());
                cpu.Memory().WriteBytes(g, tmp.data(), bytes);
            }
            if (cpu.Regs()[2]) cpu.Memory().Write8(cpu.Regs()[2], 1);
            cpu.Regs()[0] = g;
            return true;
        });
        SetEnvSlot(191 + offset, "JNIEnv::ReleasePrimArrayElements", [this, set_reg_fn, elem_sz](GuestCpu& cpu) {
            JNIEnv* env = GetHostEnv();
            jarray a = reinterpret_cast<jarray>(UnwrapObject(cpu.Regs()[1]));
            uint32_t g = cpu.Regs()[2];
            int mode = static_cast<int>(cpu.Regs()[3]);
            if (env && a && g && mode != JNI_ABORT) {
                jsize len = env->GetArrayLength(a);
                if (len > 0) {
                    size_t bytes = static_cast<size_t>(len) * elem_sz;
                    std::vector<uint8_t> tmp(bytes);
                    cpu.Memory().ReadBytes(g, tmp.data(), bytes);
                    set_reg_fn(env, a, 0, len, tmp.data());
                }
            }
            if (g && mode != JNI_COMMIT) cpu.Memory().GuestFree(g);
            return true;
        });
        SetEnvSlot(199 + offset, "JNIEnv::GetPrimArrayRegion", [this, get_reg_fn, elem_sz](GuestCpu& cpu) {
            JNIEnv* env = GetHostEnv();
            jarray a = reinterpret_cast<jarray>(UnwrapObject(cpu.Regs()[1]));
            jsize start = static_cast<jsize>(cpu.Regs()[2]);
            jsize len = static_cast<jsize>(cpu.Regs()[3]);
            uint32_t dst = cpu.Memory().Read32(cpu.Regs()[13]);
            if (env && a && len > 0 && dst) {
                size_t bytes = static_cast<size_t>(len) * elem_sz;
                std::vector<uint8_t> tmp(bytes);
                get_reg_fn(env, a, start, len, tmp.data());
                cpu.Memory().WriteBytes(dst, tmp.data(), bytes);
            }
            return true;
        });
        SetEnvSlot(207 + offset, "JNIEnv::SetPrimArrayRegion", [this, set_reg_fn, elem_sz](GuestCpu& cpu) {
            JNIEnv* env = GetHostEnv();
            jarray a = reinterpret_cast<jarray>(UnwrapObject(cpu.Regs()[1]));
            jsize start = static_cast<jsize>(cpu.Regs()[2]);
            jsize len = static_cast<jsize>(cpu.Regs()[3]);
            uint32_t src = cpu.Memory().Read32(cpu.Regs()[13]);
            if (env && a && len > 0 && src) {
                size_t bytes = static_cast<size_t>(len) * elem_sz;
                std::vector<uint8_t> tmp(bytes);
                cpu.Memory().ReadBytes(src, tmp.data(), bytes);
                set_reg_fn(env, a, start, len, tmp.data());
            }
            return true;
        });
    };

    register_prim_array(0,
        +[](JNIEnv* e, jsize n) -> jobject { return e->NewBooleanArray(n); },
        +[](JNIEnv* e, jarray a, jsize s, jsize l, void* b) { e->GetBooleanArrayRegion(reinterpret_cast<jbooleanArray>(a), s, l, static_cast<jboolean*>(b)); },
        +[](JNIEnv* e, jarray a, jsize s, jsize l, const void* b) { e->SetBooleanArrayRegion(reinterpret_cast<jbooleanArray>(a), s, l, static_cast<const jboolean*>(b)); },
        sizeof(jboolean));
    register_prim_array(1,
        +[](JNIEnv* e, jsize n) -> jobject { return e->NewByteArray(n); },
        +[](JNIEnv* e, jarray a, jsize s, jsize l, void* b) { e->GetByteArrayRegion(reinterpret_cast<jbyteArray>(a), s, l, static_cast<jbyte*>(b)); },
        +[](JNIEnv* e, jarray a, jsize s, jsize l, const void* b) { e->SetByteArrayRegion(reinterpret_cast<jbyteArray>(a), s, l, static_cast<const jbyte*>(b)); },
        sizeof(jbyte));
    register_prim_array(2,
        +[](JNIEnv* e, jsize n) -> jobject { return e->NewCharArray(n); },
        +[](JNIEnv* e, jarray a, jsize s, jsize l, void* b) { e->GetCharArrayRegion(reinterpret_cast<jcharArray>(a), s, l, static_cast<jchar*>(b)); },
        +[](JNIEnv* e, jarray a, jsize s, jsize l, const void* b) { e->SetCharArrayRegion(reinterpret_cast<jcharArray>(a), s, l, static_cast<const jchar*>(b)); },
        sizeof(jchar));
    register_prim_array(3,
        +[](JNIEnv* e, jsize n) -> jobject { return e->NewShortArray(n); },
        +[](JNIEnv* e, jarray a, jsize s, jsize l, void* b) { e->GetShortArrayRegion(reinterpret_cast<jshortArray>(a), s, l, static_cast<jshort*>(b)); },
        +[](JNIEnv* e, jarray a, jsize s, jsize l, const void* b) { e->SetShortArrayRegion(reinterpret_cast<jshortArray>(a), s, l, static_cast<const jshort*>(b)); },
        sizeof(jshort));
    register_prim_array(4,
        +[](JNIEnv* e, jsize n) -> jobject { return e->NewIntArray(n); },
        +[](JNIEnv* e, jarray a, jsize s, jsize l, void* b) { e->GetIntArrayRegion(reinterpret_cast<jintArray>(a), s, l, static_cast<jint*>(b)); },
        +[](JNIEnv* e, jarray a, jsize s, jsize l, const void* b) { e->SetIntArrayRegion(reinterpret_cast<jintArray>(a), s, l, static_cast<const jint*>(b)); },
        sizeof(jint));
    register_prim_array(5,
        +[](JNIEnv* e, jsize n) -> jobject { return e->NewLongArray(n); },
        +[](JNIEnv* e, jarray a, jsize s, jsize l, void* b) { e->GetLongArrayRegion(reinterpret_cast<jlongArray>(a), s, l, static_cast<jlong*>(b)); },
        +[](JNIEnv* e, jarray a, jsize s, jsize l, const void* b) { e->SetLongArrayRegion(reinterpret_cast<jlongArray>(a), s, l, static_cast<const jlong*>(b)); },
        sizeof(jlong));
    register_prim_array(6,
        +[](JNIEnv* e, jsize n) -> jobject { return e->NewFloatArray(n); },
        +[](JNIEnv* e, jarray a, jsize s, jsize l, void* b) { e->GetFloatArrayRegion(reinterpret_cast<jfloatArray>(a), s, l, static_cast<jfloat*>(b)); },
        +[](JNIEnv* e, jarray a, jsize s, jsize l, const void* b) { e->SetFloatArrayRegion(reinterpret_cast<jfloatArray>(a), s, l, static_cast<const jfloat*>(b)); },
        sizeof(jfloat));
    register_prim_array(7,
        +[](JNIEnv* e, jsize n) -> jobject { return e->NewDoubleArray(n); },
        +[](JNIEnv* e, jarray a, jsize s, jsize l, void* b) { e->GetDoubleArrayRegion(reinterpret_cast<jdoubleArray>(a), s, l, static_cast<jdouble*>(b)); },
        +[](JNIEnv* e, jarray a, jsize s, jsize l, const void* b) { e->SetDoubleArrayRegion(reinterpret_cast<jdoubleArray>(a), s, l, static_cast<const jdouble*>(b)); },
        sizeof(jdouble));

    // 215..232: RegisterNatives, Monitor, GetJavaVM, Critical, DirectByteBuffer
    SetEnvSlot(215, "JNIEnv::RegisterNatives", [this](GuestCpu& cpu) {
        uint32_t cls_handle = cpu.Regs()[1];
        uint32_t methods_addr = cpu.Regs()[2];
        int count = static_cast<int>(cpu.Regs()[3]);
        std::string cname;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            auto it = class_names_.find(cls_handle);
            cname = (it != class_names_.end()) ? it->second : "<unknown>";
        }
        for (int i = 0; i < count; ++i) {
            uint32_t base = methods_addr + static_cast<uint32_t>(i * 12);
            std::string mname = cpu.Memory().ReadCString(cpu.Memory().Read32(base + 0), 256);
            std::string msig = cpu.Memory().ReadCString(cpu.Memory().Read32(base + 4), 512);
            uint32_t fn_ptr = cpu.Memory().Read32(base + 8);
            {
                std::lock_guard<std::mutex> lk(mutex_);
                registered_natives_.push_back(RegisteredNativeMethod{cname, mname, msig, fn_ptr});
            }
            LogInfo("[JNI32] RegisterNatives: %s.%s%s -> 0x%08x",
                    cname.c_str(), mname.c_str(), msig.c_str(), fn_ptr);
        }
        cpu.Regs()[0] = JNI_OK;
        return true;
    });
    SetEnvSlot(216, "JNIEnv::UnregisterNatives", [](GuestCpu& cpu) { cpu.Regs()[0] = JNI_OK; return true; });
    SetEnvSlot(217, "JNIEnv::MonitorEnter", [](GuestCpu& cpu) { cpu.Regs()[0] = JNI_OK; return true; });
    SetEnvSlot(218, "JNIEnv::MonitorExit", [](GuestCpu& cpu) { cpu.Regs()[0] = JNI_OK; return true; });
    SetEnvSlot(219, "JNIEnv::GetJavaVM", [this](GuestCpu& cpu) {
        if (cpu.Regs()[1]) cpu.Memory().Write32(cpu.Regs()[1], vm32_addr_);
        cpu.Regs()[0] = JNI_OK;
        return true;
    });
    SetEnvSlot(220, "JNIEnv::GetStringRegion", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jstring s = reinterpret_cast<jstring>(UnwrapObject(cpu.Regs()[1]));
        jsize start = static_cast<jsize>(cpu.Regs()[2]);
        jsize len = static_cast<jsize>(cpu.Regs()[3]);
        uint32_t dst = cpu.Memory().Read32(cpu.Regs()[13]);
        if (env && s && len > 0 && dst) {
            std::vector<jchar> tmp(static_cast<size_t>(len));
            env->GetStringRegion(s, start, len, tmp.data());
            cpu.Memory().WriteBytes(dst, tmp.data(), static_cast<size_t>(len) * sizeof(jchar));
        }
        return true;
    });
    SetEnvSlot(221, "JNIEnv::GetStringUTFRegion", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jstring s = reinterpret_cast<jstring>(UnwrapObject(cpu.Regs()[1]));
        jsize start = static_cast<jsize>(cpu.Regs()[2]);
        jsize len = static_cast<jsize>(cpu.Regs()[3]);
        uint32_t dst = cpu.Memory().Read32(cpu.Regs()[13]);
        if (env && s && len > 0 && dst) {
            std::vector<char> tmp(static_cast<size_t>(len) * 3 + 4, 0);
            env->GetStringUTFRegion(s, start, len, tmp.data());
            cpu.Memory().WriteBytes(dst, tmp.data(), std::strlen(tmp.data()) + 1);
        }
        return true;
    });
    SetEnvSlot(222, "JNIEnv::GetPrimitiveArrayCritical", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jarray a = reinterpret_cast<jarray>(UnwrapObject(cpu.Regs()[1]));
        if (!env || !a) { cpu.Regs()[0] = 0; return true; }
        jsize len = env->GetArrayLength(a);
        // Copy via host critical pointer (works for any primitive array type!)
        void* host_p = env->GetPrimitiveArrayCritical(a, nullptr);
        if (!host_p) { cpu.Regs()[0] = 0; return true; }
        // Conservative size: assume up to 4 bytes/elem if unknown; byte/int arrays are most common
        size_t bytes = static_cast<size_t>(len > 0 ? len : 1) * 4u;
        uint32_t g = cpu.Memory().GuestMalloc(bytes, 8);
        if (g && len > 0) cpu.Memory().WriteBytes(g, host_p, static_cast<size_t>(len));
        env->ReleasePrimitiveArrayCritical(a, host_p, JNI_ABORT);
        if (cpu.Regs()[2]) cpu.Memory().Write8(cpu.Regs()[2], 1);
        cpu.Regs()[0] = g;
        return true;
    });
    SetEnvSlot(223, "JNIEnv::ReleasePrimitiveArrayCritical", [](GuestCpu& cpu) {
        if (cpu.Regs()[2] && static_cast<int>(cpu.Regs()[3]) != JNI_COMMIT) {
            cpu.Memory().GuestFree(cpu.Regs()[2]);
        }
        return true;
    });
    SetEnvSlot(224, "JNIEnv::GetStringCritical", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jstring s = reinterpret_cast<jstring>(UnwrapObject(cpu.Regs()[1]));
        if (!env || !s) { cpu.Regs()[0] = 0; return true; }
        jsize len = env->GetStringLength(s);
        const jchar* chars = env->GetStringChars(s, nullptr);
        uint32_t g = cpu.Memory().GuestMalloc(static_cast<size_t>(len + 1) * 2u, 4);
        if (chars && len > 0) cpu.Memory().WriteBytes(g, chars, static_cast<size_t>(len) * 2u);
        cpu.Memory().Write16(g + static_cast<uint32_t>(len) * 2u, 0);
        if (chars) env->ReleaseStringChars(s, chars);
        if (cpu.Regs()[2]) cpu.Memory().Write8(cpu.Regs()[2], 1);
        cpu.Regs()[0] = g;
        return true;
    });
    SetEnvSlot(225, "JNIEnv::ReleaseStringCritical", [](GuestCpu& cpu) {
        if (cpu.Regs()[2]) cpu.Memory().GuestFree(cpu.Regs()[2]);
        return true;
    });
    SetEnvSlot(229, "JNIEnv::NewDirectByteBuffer", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        uint32_t g_addr = cpu.Regs()[1];
        // ARM32 AAPCS: R0=env, R1=addr, R2:R3=capacity(jlong)
        jlong cap = static_cast<jlong>(static_cast<uint64_t>(cpu.Regs()[2]) | (static_cast<uint64_t>(cpu.Regs()[3]) << 32));
        void* host_p = g_addr ? cpu.Memory().GuestToHost(g_addr) : nullptr;
        jobject buf = (env && host_p && cap > 0) ? env->NewDirectByteBuffer(host_p, cap) : nullptr;
        cpu.Regs()[0] = WrapObject(env, buf);
        if (buf) env->DeleteLocalRef(buf);
        return true;
    });
    SetEnvSlot(230, "JNIEnv::GetDirectBufferAddress", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jobject buf = UnwrapObject(cpu.Regs()[1]);
        void* host_p = (env && buf) ? env->GetDirectBufferAddress(buf) : nullptr;
        jlong cap = (env && buf) ? env->GetDirectBufferCapacity(buf) : 0;
        if (!host_p || cap <= 0) {
            cpu.Regs()[0] = 0;
            return true;
        }
        uint32_t g = cpu.Memory().GuestMalloc(static_cast<size_t>(cap), 8);
        if (g) cpu.Memory().WriteBytes(g, host_p, static_cast<size_t>(cap));
        cpu.Regs()[0] = g;
        return true;
    });
    SetEnvSlot(231, "JNIEnv::GetDirectBufferCapacity", [this](GuestCpu& cpu) {
        JNIEnv* env = GetHostEnv();
        jobject buf = UnwrapObject(cpu.Regs()[1]);
        jlong cap = (env && buf) ? env->GetDirectBufferCapacity(buf) : -1;
        uint64_t u = static_cast<uint64_t>(cap);
        cpu.Regs()[0] = static_cast<uint32_t>(u & 0xFFFFFFFFu);
        cpu.Regs()[1] = static_cast<uint32_t>(u >> 32);
        return true;
    });
    SetEnvSlot(232, "JNIEnv::GetObjectRefType", [](GuestCpu& cpu) {
        cpu.Regs()[0] = cpu.Regs()[1] ? JNIGlobalRefType : JNIInvalidRefType;
        return true;
    });
}

}  // namespace blhost
