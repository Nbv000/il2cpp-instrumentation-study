#include <dlfcn.h>
#include <pthread.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>

#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <cstdlib>
#include <atomic>
#include <deque>
#include <utility>
#include <cerrno>
#include <ctime>

#include "runtime_bridge_api.h"

static const int BRIDGE_BOOT_DELAY_SEC = 20;
static const int BRIDGE_POLL_MS = 250;
static const int BRIDGE_POLL_MAX_ITER = 1200;
static const int BRIDGE_WAIT_DOMAIN_MS = 100;
static const int BRIDGE_WAIT_DOMAIN_ITER = 600;
static const int BRIDGE_INIT_WAIT_MS = 30000;

static const char* BRIDGE_LOG_PREFIX = "[bridge] ";
// Standard IL2CPP output binary name on Linux Unity builds. Override with
// the BRIDGE_TARGET_MODULE env var if the host process uses a different name.
static const char* kDefaultTargetModuleName = "GameAssembly.so";
static const char* g_target_module_name = kDefaultTargetModuleName;

static FILE* g_log_file = nullptr;
static pthread_mutex_t g_log_mutex = PTHREAD_MUTEX_INITIALIZER;
static std::atomic<bool> g_bootstrap_done{false};
static std::atomic<bool> g_bootstrap_failed{false};

static void* g_target_module_handle = nullptr;
static void* g_target_module_base = nullptr;
static thread_local Il2CppThread* t_il2cpp_thread = nullptr;

il2cppdomaingett gil2cppdomainget = nullptr;
il2cppdomaingetassembliest gil2cppdomaingetassemblies = nullptr;
il2cppassemblygetimaget gil2cppassemblygetimage = nullptr;
il2cppimagegetnamet gil2cppimagegetname = nullptr;
il2cppclassfromnamet gil2cppclassfromname = nullptr;
il2cppclassgetmethodfromnamet gil2cppclassgetmethodfromname = nullptr;
il2cppruntimeinvoket gil2cppruntimeinvoke = nullptr;
il2cppthreadattacht gil2cppthreadattach = nullptr;
il2cppthreaddetacht gil2cppthreaddetach = nullptr;
il2cppclassgetfieldfromnamet gil2cppclassgetfieldfromname = nullptr;
il2cppfieldstaticgetvaluet gil2cppfieldstaticgetvalue = nullptr;
il2cppfieldstaticsetvaluet gil2cppfieldstaticsetvalue = nullptr;
il2cppfieldgetvaluet gil2cppfieldgetvalue = nullptr;
il2cppfieldsetvaluet gil2cppfieldsetvalue = nullptr;
il2cppobjectgetclasst gil2cppobjectgetclass = nullptr;
il2cppclassgetnamet gil2cppclassgetname = nullptr;
il2cppclassgetnamespacet gil2cppclassgetnamespace = nullptr;
il2cppclassgettypet gil2cppclassgettype = nullptr;
il2cpptypegetobjectt gil2cpptypegetobject = nullptr;
il2cppstringnewt gil2cppstringnew = nullptr;
il2cppobjectnewt gil2cppobjectnew = nullptr;
il2cppvalueboxt gil2cppvaluebox = nullptr;
il2cppstringtoutf8t gil2cppstringtoutf8 = nullptr;
il2cppobjectunboxt gil2cppobjectunbox = nullptr;
il2cpparraylengtht gil2cpparraylength = nullptr;

// Function pointers for signature-based resolution.
il2cppclassgetmethodst gil2cppclassgetmethods = nullptr;
il2cppmethodgetreturntypet gil2cppmethodgetreturntype = nullptr;
il2cppmethodgetparamcountt gil2cppmethodgetparamcount = nullptr;
il2cppmethodgetparamt gil2cppmethodgetparam = nullptr;
il2cpptypegetnamet gil2cpptypegetname = nullptr;
il2cppmethodgetnamet gil2cppmethodgetname = nullptr;
il2cppimagegetclasscountt gil2cppimagegetclasscount = nullptr;
il2cppimagegetclasst gil2cppimagegetclass = nullptr;
// Class initialization (lazy method/field lists)
il2cppclassisinitedt gil2cppclassisinited = nullptr;
il2cppruntimeclassinitt gil2cppruntimeclassinit = nullptr;

static void bridgelogopen() {
    if (g_log_file) return;
    const char* path = std::getenv("BRIDGE_LOG");
    if (!path || !*path) path = "/tmp/runtime_bridge.log";
    g_log_file = std::fopen(path, "a");
    if (!g_log_file) g_log_file = stderr;
}

extern "C" void RuntimeBridgeVLog(const char* prefix, const char* fmt, va_list ap) {
    pthread_mutex_lock(&g_log_mutex);
    bridgelogopen();
    if (g_log_file) {
        std::fprintf(g_log_file, "%s", prefix ? prefix : BRIDGE_LOG_PREFIX);
        std::vfprintf(g_log_file, fmt, ap);
        std::fflush(g_log_file);
    }
    pthread_mutex_unlock(&g_log_mutex);
}

extern "C" void RuntimeBridgeLog(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    RuntimeBridgeVLog(BRIDGE_LOG_PREFIX, fmt, ap);
    va_end(ap);
}

static void bridgelog(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    RuntimeBridgeVLog(BRIDGE_LOG_PREFIX, fmt, ap);
    va_end(ap);
}

static bool bridgefindmoduleinmaps(const char* modulename) {
    int fd = open("/proc/self/maps", O_RDONLY);
    if (fd < 0) {
        bridgelog("maps: open failed\n");
        return false;
    }

    char buf[8192];
    ssize_t n = 0;
    bool found = false;
    while ((n = read(fd, buf, sizeof(buf) - 1)) > 0) {
        buf[n] = 0;
        if (std::strstr(buf, modulename)) {
            found = true;
            break;
        }
    }

    close(fd);
    return found;
}

static bool bridgeloadil2cppapi() {
    auto loadsym = [&](const char* name) -> void* {
        dlerror();
        void* p = dlsym(g_target_module_handle, name);
        const char* err = dlerror();
        if (err) {
            bridgelog("dlsym(%s) failed: %s\n", name, err);
            return nullptr;
        }
        bridgelog("dlsym(%s) = %p\n", name, p);
        return p;
    };

    gil2cppdomainget               = (il2cppdomaingett)loadsym("il2cpp_domain_get");
    gil2cppdomaingetassemblies     = (il2cppdomaingetassembliest)loadsym("il2cpp_domain_get_assemblies");
    gil2cppassemblygetimage        = (il2cppassemblygetimaget)loadsym("il2cpp_assembly_get_image");
    gil2cppimagegetname            = (il2cppimagegetnamet)loadsym("il2cpp_image_get_name");
    gil2cppclassfromname           = (il2cppclassfromnamet)loadsym("il2cpp_class_from_name");
    gil2cppclassgetmethodfromname  = (il2cppclassgetmethodfromnamet)loadsym("il2cpp_class_get_method_from_name");
    gil2cppruntimeinvoke           = (il2cppruntimeinvoket)loadsym("il2cpp_runtime_invoke");
    gil2cppthreadattach            = (il2cppthreadattacht)loadsym("il2cpp_thread_attach");
    gil2cppthreaddetach            = (il2cppthreaddetacht)loadsym("il2cpp_thread_detach");
    gil2cppclassgetfieldfromname   = (il2cppclassgetfieldfromnamet)loadsym("il2cpp_class_get_field_from_name");
    gil2cppfieldstaticgetvalue     = (il2cppfieldstaticgetvaluet)loadsym("il2cpp_field_static_get_value");
    gil2cppfieldstaticsetvalue     = (il2cppfieldstaticsetvaluet)loadsym("il2cpp_field_static_set_value");
    gil2cppfieldgetvalue           = (il2cppfieldgetvaluet)loadsym("il2cpp_field_get_value");
    gil2cppfieldsetvalue           = (il2cppfieldsetvaluet)loadsym("il2cpp_field_set_value");
    gil2cppobjectgetclass          = (il2cppobjectgetclasst)loadsym("il2cpp_object_get_class");
    gil2cppclassgetname            = (il2cppclassgetnamet)loadsym("il2cpp_class_get_name");
    gil2cppclassgetnamespace       = (il2cppclassgetnamespacet)loadsym("il2cpp_class_get_namespace");
    gil2cppclassgettype            = (il2cppclassgettypet)loadsym("il2cpp_class_get_type");
    gil2cpptypegetobject           = (il2cpptypegetobjectt)loadsym("il2cpp_type_get_object");
    gil2cppstringnew               = (il2cppstringnewt)loadsym("il2cpp_string_new");
    gil2cppobjectnew               = (il2cppobjectnewt)loadsym("il2cpp_object_new");
    gil2cppvaluebox                = (il2cppvalueboxt)loadsym("il2cpp_value_box");
    gil2cppstringtoutf8            = (il2cppstringtoutf8t)loadsym("il2cpp_string_to_utf8");
    gil2cppobjectunbox             = (il2cppobjectunboxt)loadsym("il2cpp_object_unbox");
    gil2cpparraylength             = (il2cpparraylengtht)loadsym("il2cpp_array_length");

    // Signature-based resolution exports -- not critical to core bridge
    // functionality, but the resolver disables itself if any of these eight
    // is missing (they must all be present or none of them are useful).
    gil2cppclassgetmethods         = (il2cppclassgetmethodst)loadsym("il2cpp_class_get_methods");
    gil2cppmethodgetreturntype     = (il2cppmethodgetreturntypet)loadsym("il2cpp_method_get_return_type");
    gil2cppmethodgetparamcount     = (il2cppmethodgetparamcountt)loadsym("il2cpp_method_get_param_count");
    gil2cppmethodgetparam          = (il2cppmethodgetparamt)loadsym("il2cpp_method_get_param");
    gil2cpptypegetname             = (il2cpptypegetnamet)loadsym("il2cpp_type_get_name");
    gil2cppmethodgetname           = (il2cppmethodgetnamet)loadsym("il2cpp_method_get_name");
    gil2cppimagegetclasscount      = (il2cppimagegetclasscountt)loadsym("il2cpp_image_get_class_count");
    gil2cppimagegetclass           = (il2cppimagegetclasst)loadsym("il2cpp_image_get_class");
    // Class initialization (lazy method/field lists)
    gil2cppclassisinited           = (il2cppclassisinitedt)loadsym("il2cpp_class_is_inited");
    gil2cppruntimeclassinit        = (il2cppruntimeclassinitt)loadsym("il2cpp_runtime_class_init");

    if (!gil2cppdomainget || !gil2cppdomaingetassemblies || !gil2cppassemblygetimage ||
        !gil2cppimagegetname || !gil2cppclassfromname || !gil2cppclassgetmethodfromname ||
        !gil2cppruntimeinvoke || !gil2cppthreadattach || !gil2cppvaluebox || !gil2cppobjectunbox) {
        bridgelog("api: missing required il2cpp exports\n");
        return false;
    }

    if (!gil2cppstringtoutf8) {
        gil2cppstringtoutf8 = (il2cppstringtoutf8t)dlsym(g_target_module_handle, "il2cpp_string_chars_utf8");
        if (gil2cppstringtoutf8) {
            bridgelog("api: using il2cpp_string_chars_utf8 alias\n");
        } else {
            bridgelog("api: il2cpp_string_to_utf8 not available (optional)\n");
        }
    }

    Dl_info info{};
    if (!dladdr((void*)gil2cppdomainget, &info) || !info.dli_fbase) {
        bridgelog("api: dladdr failed\n");
        return false;
    }

    g_target_module_base = info.dli_fbase;
    bridgelog("api: target module base=%p\n", g_target_module_base);
    return true;
}

static bool BridgeEnsureAttachedForCurrentThread() {
    if (t_il2cpp_thread) return true;
    if (!gil2cppdomainget || !gil2cppthreadattach) return false;

    Il2CppDomain* dom = gil2cppdomainget();
    if (!dom) return false;

    t_il2cpp_thread = gil2cppthreadattach(dom);
    return t_il2cpp_thread != nullptr;
}

static bool bridgewaitfordomain() {
    for (int i = 0; i < BRIDGE_WAIT_DOMAIN_ITER; ++i) {
        Il2CppDomain* dom = gil2cppdomainget ? gil2cppdomainget() : nullptr;
        if (dom) {
            bridgelog("wait_domain: domain=%p after %d iters\n", (void*)dom, i);
            return true;
        }
        usleep(BRIDGE_WAIT_DOMAIN_MS * 1000);
    }

    bridgelog("wait_domain: timeout\n");
    return false;
}

static Il2CppImage* bridgefindimagebyname(const char* wantedname) {
    if (!wantedname || !*wantedname || !BridgeEnsureAttachedForCurrentThread()) return nullptr;

    Il2CppDomain* dom = gil2cppdomainget();
    if (!dom) return nullptr;

    size_t count = 0;
    const Il2CppAssembly** asms = gil2cppdomaingetassemblies(dom, &count);
    if (!asms) return nullptr;

    for (size_t i = 0; i < count; ++i) {
        Il2CppImage* img = gil2cppassemblygetimage(asms[i]);
        const char* name = img ? gil2cppimagegetname(img) : nullptr;
        if (name && std::strcmp(name, wantedname) == 0) return img;
    }

    return nullptr;
}

static Il2CppClass* bridgefindclass(const char* assemblyname, const char* namespaze, const char* classname) {
    Il2CppImage* img = bridgefindimagebyname(assemblyname);
    if (!img) return nullptr;
    return gil2cppclassfromname(img, namespaze ? namespaze : "", classname ? classname : "");
}

static const MethodInfo* bridgefindmethod(Il2CppClass* klass, const char* methodname, int argcount) {
    if (!klass || !BridgeEnsureAttachedForCurrentThread()) return nullptr;
    return gil2cppclassgetmethodfromname(klass, methodname, argcount);
}

static bool bridgeinvokedirect(const MethodInfo* method, void* obj, void** args, Il2CppObject** outresult, Il2CppObject** outexc) {
    if (!BridgeEnsureAttachedForCurrentThread() || !method) return false;

    Il2CppObject* exc = nullptr;
    Il2CppObject* res = gil2cppruntimeinvoke(method, obj, args, &exc);

    if (outresult) *outresult = res;
    if (outexc) *outexc = exc;

    if (exc) {
        BridgeLogException("invoke", exc);
    }

    return exc == nullptr;
}

extern "C" void BridgeLogException(const char* tag, Il2CppObject* exc) {
    if (!exc) return;
    const char* t = tag ? tag : "?";

    Il2CppClass* k = (gil2cppobjectgetclass) ? gil2cppobjectgetclass(exc) : nullptr;
    const char* ns = (k && gil2cppclassgetnamespace) ? gil2cppclassgetnamespace(k) : "";
    const char* nm = (k && gil2cppclassgetname) ? gil2cppclassgetname(k) : "?";

    char buf_msg[256];
    buf_msg[0] = 0;
    if (k && gil2cppclassgetmethodfromname && gil2cppruntimeinvoke && gil2cppstringtoutf8) {
        const MethodInfo* m = gil2cppclassgetmethodfromname(k, "get_Message", 0);
        if (m) {
            Il2CppObject* exc2 = nullptr;
            Il2CppObject* res = gil2cppruntimeinvoke(m, exc, nullptr, &exc2);
            if (res && !exc2) {
                char* utf = gil2cppstringtoutf8(reinterpret_cast<Il2CppString*>(res));
                if (utf) {
                    std::snprintf(buf_msg, sizeof(buf_msg), " msg=\"%.200s\"", utf);
                }
            }
        }
    }

    bridgelog("exception[%s]: %s%s%s%s\n",
              t,
              (ns && *ns) ? ns : "",
              (ns && *ns) ? "." : "",
              nm ? nm : "?",
              buf_msg);
}

struct MainThreadCmd {
    BridgeMainThreadFn fn;
    void* ctx;
    bool* done_flag;
    pthread_mutex_t* done_mu;
    pthread_cond_t* done_cv;
};

static pthread_mutex_t g_mt_mutex = PTHREAD_MUTEX_INITIALIZER;
static std::deque<MainThreadCmd> g_mt_queue;
static std::atomic<bool> g_main_thread_set{false};
static pthread_t g_main_thread_id;

extern "C" void BridgeNoteMainThread() {
    pthread_t self = pthread_self();
    if (g_main_thread_set.load() && pthread_equal(g_main_thread_id, self)) return;
    g_main_thread_id = self;
    g_main_thread_set.store(true);
    bridgelog("main_thread: registered tid=%lu\n", (unsigned long)self);
}

extern "C" bool BridgeIsMainThread() {
    if (!g_main_thread_set.load()) return false;
    return pthread_equal(g_main_thread_id, pthread_self()) != 0;
}

extern "C" bool BridgeGetMainThreadRegistered() {
    return g_main_thread_set.load();
}

extern "C" uint32_t BridgeGetPendingMainThreadJobs() {
    pthread_mutex_lock(&g_mt_mutex);
    uint32_t n = static_cast<uint32_t>(g_mt_queue.size());
    pthread_mutex_unlock(&g_mt_mutex);
    return n;
}

extern "C" bool BridgeSubmitMainThread(BridgeMainThreadFn fn, void* ctx) {
    if (!fn) return false;

    if (BridgeIsMainThread()) {
        fn(ctx);
        return true;
    }

    pthread_mutex_lock(&g_mt_mutex);
    g_mt_queue.push_back(MainThreadCmd{fn, ctx, nullptr, nullptr, nullptr});
    uint32_t qsize = static_cast<uint32_t>(g_mt_queue.size());
    pthread_mutex_unlock(&g_mt_mutex);
    bridgelog("submit_main: queued job, size=%u\n", qsize);
    return false;
}

extern "C" bool BridgeRunOnMainThread(BridgeMainThreadFn fn, void* ctx, int timeout_ms) {
    if (!fn) return false;

    if (!g_main_thread_set.load()) {
        bridgelog("run_on_main: main thread not registered yet, executing inline\n");
        fn(ctx);
        return true;
    }

    if (BridgeIsMainThread()) {
        fn(ctx);
        return true;
    }

    bool done = false;
    pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t cv = PTHREAD_COND_INITIALIZER;

    pthread_mutex_lock(&g_mt_mutex);
    g_mt_queue.push_back(MainThreadCmd{fn, ctx, &done, &mu, &cv});
    uint32_t qsize = static_cast<uint32_t>(g_mt_queue.size());
    pthread_mutex_unlock(&g_mt_mutex);
    bridgelog("run_on_main: queued blocking job, size=%u timeout_ms=%d\n", qsize, timeout_ms);

    pthread_mutex_lock(&mu);
    if (!done) {
        if (timeout_ms <= 0) {
            while (!done) pthread_cond_wait(&cv, &mu);
        } else {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_sec  += timeout_ms / 1000;
            ts.tv_nsec += (timeout_ms % 1000) * 1000000L;
            if (ts.tv_nsec >= 1000000000L) { ts.tv_sec += 1; ts.tv_nsec -= 1000000000L; }
            while (!done) {
                if (pthread_cond_timedwait(&cv, &mu, &ts) != 0) break;
            }
        }
    }
    bool result = done;
    pthread_mutex_unlock(&mu);

    if (!result) {
        // Timeout: remove the job from the queue before destroying mu/cv.
        // Without this, drain_main could still touch destroyed mu/cv -- UB.
        pthread_mutex_lock(&g_mt_mutex);
        for (auto it = g_mt_queue.begin(); it != g_mt_queue.end(); ++it) {
            if (it->done_flag == &done) {
                g_mt_queue.erase(it);
                break;
            }
        }
        pthread_mutex_unlock(&g_mt_mutex);
        bridgelog("run_on_main: timeout after %d ms\n", timeout_ms);
    }

    pthread_mutex_destroy(&mu);
    pthread_cond_destroy(&cv);

    return result;
}

extern "C" uint32_t BridgeDrainMainThreadQueue() {
    if (!g_main_thread_set.load()) {
        BridgeNoteMainThread();
    }

    uint32_t executed = 0;
    // Drain at most 24 jobs per tick. Rationale: with a producer batching up
    // to ~20 async jobs, one tick clears the queue (an earlier value of 8
    // required three ticks and added ~300ms of latency). Blocking jobs
    // (BridgeRunOnMainThread with a done_flag) are rare and always fit into
    // the next tick under a bound of 24.
    constexpr uint32_t kMaxDrainPerTick = 24;
    for (uint32_t limit = 0; limit < kMaxDrainPerTick; ++limit) {
        MainThreadCmd cmd{};
        pthread_mutex_lock(&g_mt_mutex);
        if (g_mt_queue.empty()) {
            pthread_mutex_unlock(&g_mt_mutex);
            break;
        }
        cmd = g_mt_queue.front();
        g_mt_queue.pop_front();
        pthread_mutex_unlock(&g_mt_mutex);

        if (cmd.fn) {
            cmd.fn(cmd.ctx);
            ++executed;
        }

        if (cmd.done_flag && cmd.done_mu && cmd.done_cv) {
            pthread_mutex_lock(cmd.done_mu);
            *cmd.done_flag = true;
            pthread_cond_broadcast(cmd.done_cv);
            pthread_mutex_unlock(cmd.done_mu);
        }
    }
    if (executed > 0) {
        bridgelog("drain_main: executed=%u\n", executed);
    }
    return executed;
}

static void* bridgeworker(void*) {
    bridgelog("stage: worker entered\n");
    sleep(BRIDGE_BOOT_DELAY_SEC);

    bool found = false;
    for (int i = 0; i < BRIDGE_POLL_MAX_ITER; ++i) {
        if (bridgefindmoduleinmaps(g_target_module_name)) {
            found = true;
            break;
        }
        usleep(BRIDGE_POLL_MS * 1000);
    }

    if (!found) {
        bridgelog("stage: target module '%s' not found in maps\n", g_target_module_name);
        g_bootstrap_failed = true;
        g_bootstrap_done = true;
        return nullptr;
    }

    g_target_module_handle = dlopen(g_target_module_name, RTLD_NOW | RTLD_NOLOAD | RTLD_GLOBAL);
    if (!g_target_module_handle) {
        bridgelog("stage: dlopen RTLD_NOLOAD failed\n");
        g_bootstrap_failed = true;
        g_bootstrap_done = true;
        return nullptr;
    }

    if (!bridgeloadil2cppapi() || !bridgewaitfordomain() || !BridgeEnsureAttachedForCurrentThread()) {
        g_bootstrap_failed = true;
        g_bootstrap_done = true;
        return nullptr;
    }

    g_bootstrap_done = true;
    bridgelog("stage: bootstrap finished successfully\n");
    return nullptr;
}

__attribute__((constructor))
static void bridgector() {
    pthread_t th;
    if (pthread_create(&th, nullptr, bridgeworker, nullptr) != 0) {
        g_bootstrap_failed = true;
        g_bootstrap_done = true;
        return;
    }
    pthread_detach(th);
}

extern "C" bool BridgeInit() {
    if (g_bootstrap_failed.load()) return false;

    int waited = 0;
    while (!g_bootstrap_done.load() && waited < BRIDGE_INIT_WAIT_MS) {
        usleep(100 * 1000);
        waited += 100;
    }

    if (!g_bootstrap_done.load() || g_bootstrap_failed.load()) return false;
    return BridgeEnsureAttachedForCurrentThread();
}

extern "C" bool BridgePing() {
    return BridgeInit();
}

extern "C" void* BridgeGetTargetModuleBase() {
    return BridgeInit() ? g_target_module_base : nullptr;
}

extern "C" Il2CppImage* BridgeFindImage(const char* assemblyname) {
    return BridgeInit() ? bridgefindimagebyname(assemblyname) : nullptr;
}

extern "C" Il2CppClass* BridgeFindClass(const char* assemblyname, const char* namespaze, const char* classname) {
    return BridgeInit() ? bridgefindclass(assemblyname, namespaze, classname) : nullptr;
}

extern "C" const MethodInfo* BridgeFindMethod(Il2CppClass* klass, const char* methodname, int argcount) {
    return BridgeInit() ? bridgefindmethod(klass, methodname, argcount) : nullptr;
}

// Force build of the class's method and field lists. Some obfuscated classes
// (empty-namespace types with short generated names) return an empty iterator
// from il2cpp_class_get_methods until they are lazy-initialized.
// il2cpp_runtime_class_init may run managed .cctor code, so this MUST run
// on the main thread -- callers from the signature resolver are already on
// main when they reach this path.
extern "C" bool BridgeEnsureClassInit(Il2CppClass* klass) {
    if (!BridgeInit() || !klass) return false;
    if (gil2cppclassisinited && gil2cppclassisinited(klass)) return true;
    if (!gil2cppruntimeclassinit) {
        bridgelog("ensure_class_init: il2cpp_runtime_class_init not loaded\n");
        return false;
    }
    gil2cppruntimeclassinit(klass);
    // Re-check after init (treat "is_inited unavailable" as success).
    return gil2cppclassisinited ? gil2cppclassisinited(klass) : true;
}

// Signature-based method / class resolution.
// These functions are pure metadata walks in C++ and never touch Unity
// runtime state, so they can be called from any thread.

extern "C" const MethodInfo* BridgeFindMethodBySignature(
    Il2CppClass* klass,
    const char* return_type_name,
    const char* const* param_type_names,
    int param_count)
{
    return BridgeFindMethodBySignatureNamed(klass, return_type_name,
                                            param_type_names, param_count,
                                            nullptr);
}

extern "C" const MethodInfo* BridgeFindMethodBySignatureNamed(
    Il2CppClass* klass,
    const char* return_type_name,
    const char* const* param_type_names,
    int param_count,
    const char* name_hint)
{
    if (!BridgeInit() || !klass || !return_type_name) return nullptr;
    if (!gil2cppclassgetmethods || !gil2cppmethodgetreturntype ||
        !gil2cppmethodgetparamcount || !gil2cppmethodgetparam ||
        !gil2cpptypegetname) {
        bridgelog("find_method_by_sig: missing il2cpp APIs\n");
        return nullptr;
    }

    const MethodInfo* first_match = nullptr;
    const MethodInfo* named_match = nullptr;
    int found_count = 0;
    const char* first_name = "?";

    void* iter = nullptr;
    while (true) {
        const MethodInfo* m = gil2cppclassgetmethods(klass, &iter);
        if (!m) break;

        uint32_t pc = gil2cppmethodgetparamcount(m);
        if ((int)pc != param_count) continue;

        const Il2CppType* rt = gil2cppmethodgetreturntype(m);
        if (!rt) continue;
        const char* rt_name = gil2cpptypegetname(rt);
        if (!rt_name || std::strcmp(rt_name, return_type_name) != 0) continue;

        bool ok = true;
        for (int i = 0; i < param_count; ++i) {
            const Il2CppType* pt = gil2cppmethodgetparam(m, i);
            if (!pt) { ok = false; break; }
            const char* pt_name = gil2cpptypegetname(pt);
            if (!pt_name || std::strcmp(pt_name, param_type_names[i]) != 0) {
                ok = false; break;
            }
        }
        if (!ok) continue;

        const char* mname = gil2cppmethodgetname ? gil2cppmethodgetname(m) : "?";
        if (!first_match) {
            first_match = m;
            first_name = mname;
        }
        if (name_hint && !named_match &&
            mname && std::strcmp(mname, name_hint) == 0) {
            named_match = m;
        }
        found_count++;
    }

    if (found_count == 0) {
        bridgelog("find_method_by_sig: no match for return='%s' params=%d%s%s\n",
                  return_type_name, param_count,
                  name_hint ? " hint=" : "", name_hint ? name_hint : "");
        return nullptr;
    }

    if (name_hint && named_match) {
        bridgelog("find_method_by_sig: matched by hint '%s' (return='%s', params=%d, "
                  "%d total candidates)\n",
                  name_hint, return_type_name, param_count, found_count);
        return named_match;
    }
    if (name_hint && !named_match) {
        bridgelog("find_method_by_sig: WARN hint '%s' not found among %d matches "
                  "(return='%s' params=%d) — fallback to first ('%s')\n",
                  name_hint, found_count, return_type_name, param_count, first_name);
        return first_match;
    }
    if (found_count > 1) {
        bridgelog("find_method_by_sig: WARN %d matches for return='%s' params=%d, "
                  "taking first ('%s')\n",
                  found_count, return_type_name, param_count, first_name);
    } else {
        bridgelog("find_method_by_sig: matched '%s' (return='%s', params=%d)\n",
                  first_name, return_type_name, param_count);
    }
    return first_match;
}

extern "C" const MethodInfo* BridgeFindStaticMethodReturning(
    Il2CppClass* klass,
    Il2CppClass* return_klass,
    int arg_count)
{
    if (!BridgeInit() || !klass || !return_klass) return nullptr;
    if (!gil2cppclassgetmethods || !gil2cppmethodgetreturntype ||
        !gil2cppmethodgetparamcount || !gil2cpptypegetname ||
        !gil2cppclassgettype) {
        return nullptr;
    }

    // Resolve the expected return-type name via il2cpp_class_get_type +
    // il2cpp_type_get_name so we match on the same string form that
    // il2cpp_method_get_return_type produces per method.
    const Il2CppType* expected_type = gil2cppclassgettype(return_klass);
    if (!expected_type) return nullptr;
    const char* expected_name = gil2cpptypegetname(expected_type);
    if (!expected_name) return nullptr;

    const MethodInfo* found = nullptr;
    int found_count = 0;
    void* iter = nullptr;
    while (true) {
        const MethodInfo* m = gil2cppclassgetmethods(klass, &iter);
        if (!m) break;
        if ((int)gil2cppmethodgetparamcount(m) != arg_count) continue;
        const Il2CppType* rt = gil2cppmethodgetreturntype(m);
        if (!rt) continue;
        const char* rt_name = gil2cpptypegetname(rt);
        if (!rt_name || std::strcmp(rt_name, expected_name) != 0) continue;
        if (!found) found = m;
        found_count++;
    }
    if (found_count > 1) {
        bridgelog("find_static_returning: WARN %d matches for return='%s' args=%d, "
                  "taking first\n", found_count, expected_name, arg_count);
    }
    return found;
}

extern "C" uint32_t BridgeIterateImageClasses(
    Il2CppImage* image, BridgeClassVisitor visit, void* ctx)
{
    if (!BridgeInit() || !image || !visit) return 0;
    if (!gil2cppimagegetclasscount || !gil2cppimagegetclass) {
        bridgelog("iterate_classes: missing image APIs\n");
        return 0;
    }
    size_t n = gil2cppimagegetclasscount(image);
    uint32_t visited = 0;
    for (size_t i = 0; i < n; ++i) {
        Il2CppClass* k = gil2cppimagegetclass(image, i);
        if (!k) continue;
        visited++;
        if (!visit(k, ctx)) break;
    }
    return visited;
}

// Enumerate all methods of a class via the standard iterator.
// Used to survey obfuscated classes -- returns the full method list with
// name, return-type name, and parameter count for each entry.
// Safe on a background thread (metadata read only).
extern "C" uint32_t BridgeEnumClassMethods(
    Il2CppClass* klass, BridgeMethodVisitor visit, void* ctx)
{
    if (!BridgeInit() || !klass || !visit) return 0;
    if (!gil2cppclassgetmethods || !gil2cppmethodgetname ||
        !gil2cppmethodgetparamcount) {
        bridgelog("enum_class_methods: missing il2cpp APIs\n");
        return 0;
    }
    void* iter = nullptr;
    uint32_t n = 0;
    while (true) {
        const MethodInfo* m = gil2cppclassgetmethods(klass, &iter);
        if (!m) break;
        const char* nm = gil2cppmethodgetname(m);
        int pc = gil2cppmethodgetparamcount(m);
        const char* rtn = nullptr;
        if (gil2cppmethodgetreturntype && gil2cpptypegetname) {
            const Il2CppType* rt = gil2cppmethodgetreturntype(m);
            if (rt) rtn = gil2cpptypegetname(rt);
        }
        n++;
        if (!visit(m, nm, rtn, pc, ctx)) break;
    }
    return n;
}

// il2cpp_class_from_name() sometimes fails to locate obfuscated classes whose
// namespace is empty -- it returns nullptr even when the class is present.
// This scan iterates il2cpp_image_get_class + il2cpp_class_get_name and
// compares names directly.
//
// Safe on a background thread: il2cpp_class_get_name only touches metadata
// and does not require main-thread state (unlike il2cpp_class_get_methods,
// which crashed early versions of the resolver when called off-main).
extern "C" Il2CppClass* BridgeFindClassByName(
    Il2CppImage* image, const char* classname)
{
    if (!BridgeInit() || !image || !classname || !*classname) return nullptr;
    if (!gil2cppimagegetclasscount || !gil2cppimagegetclass || !gil2cppclassgetname) {
        bridgelog("find_class_by_name: missing image/name APIs\n");
        return nullptr;
    }
    size_t n = gil2cppimagegetclasscount(image);
    for (size_t i = 0; i < n; ++i) {
        Il2CppClass* k = gil2cppimagegetclass(image, i);
        if (!k) continue;
        const char* nm = gil2cppclassgetname(k);
        if (nm && strcmp(nm, classname) == 0) {
            return k;
        }
    }
    bridgelog("find_class_by_name: '%s' not in %zu classes\n", classname, n);
    return nullptr;
}

extern "C" bool BridgeInvokeDirect(const MethodInfo* method, void* obj, void** args, Il2CppObject** outresult) {
    Il2CppObject* exc = nullptr;
    bool ok = BridgeInit() && bridgeinvokedirect(method, obj, args, outresult, &exc);
    if (!ok) {
        bridgelog("invoke_direct: failed (method=%p exc=%p)\n", (void*)method, (void*)exc);
    }
    return ok;
}

extern "C" bool BridgeInvokeStaticOnClass(Il2CppClass* klass, const char* methodname,
                                          int argcount, void** args, Il2CppObject** outresult) {
    if (!BridgeInit() || !klass || !methodname) return false;
    const MethodInfo* m = bridgefindmethod(klass, methodname, argcount);
    if (!m) {
        bridgelog("invoke_static_on_class: method not found: %s/%d\n", methodname, argcount);
        return false;
    }
    Il2CppObject* exc = nullptr;
    return bridgeinvokedirect(m, nullptr, args, outresult, &exc);
}

extern "C" bool BridgeInvokeStatic(const char* assemblyname, const char* namespaze,
                                   const char* classname, const char* methodname,
                                   int argcount, void** args, Il2CppObject** outresult) {
    Il2CppClass* k = BridgeFindClass(assemblyname, namespaze, classname);
    if (!k) {
        bridgelog("invoke_static: class not found: %s::%s.%s\n",
                  assemblyname ? assemblyname : "?",
                  namespaze ? namespaze : "",
                  classname ? classname : "?");
        return false;
    }
    return BridgeInvokeStaticOnClass(k, methodname, argcount, args, outresult);
}

extern "C" bool BridgeInvokeInstance(Il2CppObject* obj, const char* methodname,
                                     int argcount, void** args, Il2CppObject** outresult) {
    if (!BridgeInit() || !obj || !methodname || !gil2cppobjectgetclass) return false;
    Il2CppClass* k = gil2cppobjectgetclass(obj);
    if (!k) return false;
    const MethodInfo* m = bridgefindmethod(k, methodname, argcount);
    if (!m) {
        bridgelog("invoke_instance: method not found on %s: %s/%d\n",
                  gil2cppclassgetname ? gil2cppclassgetname(k) : "?", methodname, argcount);
        return false;
    }
    Il2CppObject* exc = nullptr;
    return bridgeinvokedirect(m, obj, args, outresult, &exc);
}

extern "C" Il2CppObject* BridgeGetStaticProperty(const char* assemblyname, const char* namespaze,
                                                 const char* classname, const char* propname) {
    if (!propname) return nullptr;
    char getter[160];
    std::snprintf(getter, sizeof(getter), "get_%s", propname);

    Il2CppObject* res = nullptr;
    if (!BridgeInvokeStatic(assemblyname, namespaze, classname, getter, 0, nullptr, &res)) {
        return nullptr;
    }
    return res;
}

extern "C" bool BridgeReadStaticFieldValue(Il2CppClass* klass, const char* fieldname, void* outvalue) {
    if (!BridgeInit() || !klass || !fieldname || !outvalue ||
        !gil2cppclassgetfieldfromname || !gil2cppfieldstaticgetvalue) return false;

    FieldInfo* f = gil2cppclassgetfieldfromname(klass, fieldname);
    if (!f) return false;

    gil2cppfieldstaticgetvalue(f, outvalue);
    return true;
}

extern "C" bool BridgeWriteStaticFieldValue(Il2CppClass* klass, const char* fieldname, void* value) {
    if (!BridgeInit() || !klass || !fieldname || !value ||
        !gil2cppclassgetfieldfromname || !gil2cppfieldstaticsetvalue) return false;

    FieldInfo* f = gil2cppclassgetfieldfromname(klass, fieldname);
    if (!f) return false;

    gil2cppfieldstaticsetvalue(f, value);
    return true;
}

extern "C" bool BridgeReadInstanceFieldValue(Il2CppObject* obj, const char* fieldname, void* outvalue) {
    if (!BridgeInit() || !obj || !fieldname || !outvalue ||
        !gil2cppobjectgetclass || !gil2cppclassgetfieldfromname || !gil2cppfieldgetvalue) return false;

    Il2CppClass* klass = gil2cppobjectgetclass(obj);
    if (!klass) return false;

    FieldInfo* f = gil2cppclassgetfieldfromname(klass, fieldname);
    if (!f) return false;

    gil2cppfieldgetvalue(obj, f, outvalue);
    return true;
}

extern "C" bool BridgeWriteInstanceFieldValue(Il2CppObject* obj, const char* fieldname, void* value) {
    if (!BridgeInit() || !obj || !fieldname || !value ||
        !gil2cppobjectgetclass || !gil2cppclassgetfieldfromname || !gil2cppfieldsetvalue) return false;

    Il2CppClass* klass = gil2cppobjectgetclass(obj);
    if (!klass) return false;

    FieldInfo* f = gil2cppclassgetfieldfromname(klass, fieldname);
    if (!f) return false;

    gil2cppfieldsetvalue(obj, f, value);
    return true;
}

extern "C" Il2CppString* BridgeStringNew(const char* utf8) {
    return (BridgeInit() && gil2cppstringnew) ? gil2cppstringnew(utf8 ? utf8 : "") : nullptr;
}

extern "C" Il2CppObject* BridgeBoxValue(Il2CppClass* klass, void* data) {
    return (BridgeInit() && gil2cppvaluebox) ? gil2cppvaluebox(klass, data) : nullptr;
}

extern "C" void* BridgeObjectUnbox(Il2CppObject* obj) {
    return (BridgeInit() && gil2cppobjectunbox) ? gil2cppobjectunbox(obj) : nullptr;
}

extern "C" Il2CppArray* BridgeFindObjectsOfType(Il2CppClass* element_class) {
    if (!BridgeInit() || !element_class || !gil2cppclassgettype || !gil2cpptypegetobject) {
        return nullptr;
    }

    const Il2CppType* t = gil2cppclassgettype(element_class);
    if (!t) return nullptr;

    Il2CppObject* type_obj = gil2cpptypegetobject(t);
    if (!type_obj) return nullptr;

    Il2CppClass* unity_obj = bridgefindclass("UnityEngine.CoreModule.dll", "UnityEngine", "Object");
    if (!unity_obj) {
        unity_obj = bridgefindclass("UnityEngine.dll", "UnityEngine", "Object");
    }
    if (!unity_obj) {
        bridgelog("find_objects_of_type: UnityEngine.Object class not found\n");
        return nullptr;
    }

    const MethodInfo* m = bridgefindmethod(unity_obj, "FindObjectsOfType", 1);
    if (!m) {
        bridgelog("find_objects_of_type: FindObjectsOfType(Type) not found\n");
        return nullptr;
    }

    void* args[] = { type_obj };
    Il2CppObject* res = nullptr;
    Il2CppObject* exc = nullptr;
    if (!bridgeinvokedirect(m, nullptr, args, &res, &exc) || !res) {
        bridgelog("find_objects_of_type: invoke failed (exc=%p)\n", (void*)exc);
        return nullptr;
    }
    return reinterpret_cast<Il2CppArray*>(res);
}

extern "C" uint32_t BridgeArrayLength(Il2CppArray* arr) {
    if (!arr || !gil2cpparraylength) return 0;
    return gil2cpparraylength(arr);
}

extern "C" Il2CppObject* BridgeArrayGetObject(Il2CppArray* arr, uint32_t index) {
    if (!arr) return nullptr;
    if (index >= BridgeArrayLength(arr)) return nullptr;

    auto* base = reinterpret_cast<uint8_t*>(arr) + 0x20;
    auto* slot = reinterpret_cast<Il2CppObject**>(base) + index;
    return *slot;
}
