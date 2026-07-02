// inspect_target.cpp -- example client of runtime_bridge.so.
//
// This is a walkthrough of how the bridge is used from a co-loaded native
// consumer (a "domain layer" that lives inside the same target process,
// alongside the bridge, and knows what to do with the exposed managed API).
//
// Build this as a second .so and LD_PRELOAD both:
//     g++ -std=c++17 -shared -fPIC examples/inspect_target.cpp -o inspect_target.so -ldl -lpthread
//     LD_PRELOAD=./runtime_bridge.so:./inspect_target.so ./target_binary
//
// The bridge exports plain C symbols; we resolve them via dlsym(RTLD_DEFAULT, ...)
// because the bridge was loaded with RTLD_GLOBAL, so its exports are visible
// to us without knowing its path.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>
#include <pthread.h>

// Match the ABI from runtime_bridge_api.h (kept in sync manually here so this
// example has no include dependency; a real consumer would #include the
// header from the bridge headers directory).
struct Il2CppImage;
struct Il2CppClass;
struct MethodInfo;
struct Il2CppObject;
struct Il2CppArray;

typedef bool (*BridgePingFn)();
typedef Il2CppImage* (*BridgeFindImageFn)(const char*);
typedef Il2CppClass* (*BridgeFindClassFn)(const char*, const char*, const char*);
typedef const MethodInfo* (*BridgeFindMethodFn)(Il2CppClass*, const char*, int);
typedef bool (*BridgeInvokeStaticFn)(const char*, const char*, const char*,
                                     const char*, int, void**, Il2CppObject**);

typedef bool (*BridgeMethodVisitor)(const MethodInfo*, const char*, const char*,
                                     int, void*);
typedef uint32_t (*BridgeEnumMethodsFn)(Il2CppClass*, BridgeMethodVisitor, void*);

// Optional: main-thread dispatch, for calls that touch Unity state.
typedef void (*BridgeMainFn)(void*);
typedef bool (*BridgeRunOnMainFn)(BridgeMainFn, void*, int);

static void* sym(const char* name) {
    void* p = dlsym(RTLD_DEFAULT, name);
    if (!p) std::fprintf(stderr, "[inspect] dlsym(%s) failed: %s\n",
                          name, dlerror() ? dlerror() : "(no error)");
    return p;
}

static bool method_visitor(const MethodInfo* /*m*/, const char* name,
                           const char* rt_name, int pc, void* ctx) {
    int* count = static_cast<int*>(ctx);
    std::fprintf(stderr, "[inspect]   %-30s  returns=%-30s  argc=%d\n",
                 name ? name : "?", rt_name ? rt_name : "?", pc);
    if (++(*count) >= 20) return false;  // cap output
    return true;
}

static void run_inspection(void* /*ctx*/) {
    auto find_class   = (BridgeFindClassFn)  sym("BridgeFindClass");
    auto find_image   = (BridgeFindImageFn)  sym("BridgeFindImage");
    auto enum_methods = (BridgeEnumMethodsFn)sym("BridgeEnumClassMethods");
    if (!find_class || !find_image || !enum_methods) return;

    Il2CppImage* mscorlib = find_image("mscorlib.dll");
    std::fprintf(stderr, "[inspect] mscorlib image: %p\n", (void*)mscorlib);

    Il2CppClass* env = find_class("mscorlib.dll", "System", "Environment");
    if (!env) {
        std::fprintf(stderr, "[inspect] Environment not found\n");
        return;
    }

    int count = 0;
    std::fprintf(stderr, "[inspect] first methods of System.Environment:\n");
    enum_methods(env, method_visitor, &count);
    std::fprintf(stderr, "[inspect] total shown: %d\n", count);
}

__attribute__((constructor))
static void inspect_ctor() {
    // The bridge takes a moment to finish its own bootstrap. Its BridgePing
    // is a blocking wait -- calling it returns only when the runtime is up.
    pthread_t th;
    pthread_create(&th, nullptr, +[](void*) -> void* {
        auto ping    = (BridgePingFn)      sym("BridgePing");
        auto run_mt  = (BridgeRunOnMainFn) sym("BridgeRunOnMainThread");
        if (!ping || !ping()) {
            std::fprintf(stderr, "[inspect] bridge did not come up\n");
            return nullptr;
        }
        if (run_mt) {
            run_mt(run_inspection, nullptr, 5000);
        } else {
            run_inspection(nullptr);
        }
        return nullptr;
    }, nullptr);
    pthread_detach(th);
}
