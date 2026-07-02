// runtime_bridge_api.h -- public C API of the IL2CPP runtime bridge.
//
// Loaded into an IL2CPP-hosted process (typical Unity game runtime) via
// LD_PRELOAD. Exposes a stable C ABI that lets an external controller
// enumerate assemblies, resolve classes and methods, invoke them, and read
// or write fields on live managed objects -- without having to build against
// il2cpp headers or link against GameAssembly.so.
//
// All exported symbols are C-linkage with default visibility (BRIDGE_API).
// Internal typedefs mirror the function signatures of the il2cpp_* runtime
// exports we dlsym at startup.
//
// See src/runtime_bridge.cpp for the implementation and docs/DESIGN.md for
// the rationale behind the signature-based resolver and the main-thread
// job queue.

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdarg>

#define BRIDGE_API __attribute__((visibility("default")))

extern "C" {

// Opaque IL2CPP runtime types. We never dereference them ourselves; we only
// pass them back to il2cpp_* functions we resolved via dlsym.
struct Il2CppDomain;
struct Il2CppAssembly;
struct Il2CppImage;
struct Il2CppClass;
struct Il2CppObject;
struct Il2CppString;
struct Il2CppArray;
struct Il2CppType;
struct Il2CppReflectionType;
struct MethodInfo;
struct FieldInfo;
struct Il2CppThread;

// ---------------------------------------------------------------------------
// il2cpp_* export signatures (resolved via dlsym at bootstrap).
// ---------------------------------------------------------------------------

typedef Il2CppDomain* (*il2cppdomaingett)();
typedef const Il2CppAssembly** (*il2cppdomaingetassembliest)(Il2CppDomain*, size_t*);
typedef Il2CppImage* (*il2cppassemblygetimaget)(const Il2CppAssembly*);
typedef const char* (*il2cppimagegetnamet)(Il2CppImage*);

typedef Il2CppClass* (*il2cppclassfromnamet)(Il2CppImage*, const char*, const char*);
typedef const MethodInfo* (*il2cppclassgetmethodfromnamet)(Il2CppClass*, const char*, int);
typedef FieldInfo* (*il2cppclassgetfieldfromnamet)(Il2CppClass*, const char*);
typedef const char* (*il2cppclassgetnamet)(Il2CppClass*);
typedef const char* (*il2cppclassgetnamespacet)(Il2CppClass*);
typedef const Il2CppType* (*il2cppclassgettypet)(Il2CppClass*);

typedef Il2CppObject* (*il2cpptypegetobjectt)(const Il2CppType*);
typedef Il2CppObject* (*il2cppruntimeinvoket)(const MethodInfo*, void*, void**, Il2CppObject**);

typedef Il2CppThread* (*il2cppthreadattacht)(Il2CppDomain*);
typedef void (*il2cppthreaddetacht)(Il2CppThread*);

typedef void (*il2cppfieldstaticgetvaluet)(FieldInfo*, void*);
typedef void (*il2cppfieldstaticsetvaluet)(FieldInfo*, void*);
typedef void (*il2cppfieldgetvaluet)(Il2CppObject*, FieldInfo*, void*);
typedef void (*il2cppfieldsetvaluet)(Il2CppObject*, FieldInfo*, void*);

typedef Il2CppClass* (*il2cppobjectgetclasst)(Il2CppObject*);
typedef Il2CppString* (*il2cppstringnewt)(const char*);
typedef Il2CppObject* (*il2cppobjectnewt)(Il2CppClass*);
typedef Il2CppObject* (*il2cppvalueboxt)(Il2CppClass*, void*);
typedef char* (*il2cppstringtoutf8t)(Il2CppString*);
typedef void* (*il2cppobjectunboxt)(Il2CppObject*);

typedef uint32_t (*il2cpparraylengtht)(Il2CppArray*);

// Signature-based reflection: iterate methods and enumerate their types.
// Needed because il2cpp_class_from_name() misses obfuscated classes with an
// empty namespace, and because we want to survive symbol renames across
// target rebuilds by matching on shape rather than name.
typedef const MethodInfo* (*il2cppclassgetmethodst)(Il2CppClass*, void**);
typedef const Il2CppType* (*il2cppmethodgetreturntypet)(const MethodInfo*);
typedef uint32_t (*il2cppmethodgetparamcountt)(const MethodInfo*);
typedef const Il2CppType* (*il2cppmethodgetparamt)(const MethodInfo*, uint32_t);
typedef const char* (*il2cpptypegetnamet)(const Il2CppType*);
typedef const char* (*il2cppmethodgetnamet)(const MethodInfo*);
typedef size_t (*il2cppimagegetclasscountt)(const Il2CppImage*);
typedef Il2CppClass* (*il2cppimagegetclasst)(const Il2CppImage*, size_t);

// Lazy class init. il2cpp_class_get_methods() returns an empty iterator for
// classes whose method list has not been built yet; il2cpp_runtime_class_init
// forces build (runs .cctor as a side effect, so it MUST be called on the
// main thread). il2cpp_class_is_inited is a cheap probe to avoid re-forcing.
typedef bool (*il2cppclassisinitedt)(Il2CppClass*);
typedef void (*il2cppruntimeclassinitt)(Il2CppClass*);

// Field enumeration -- used to walk instance/static layouts of obfuscated
// classes when discovering singleton chains.
typedef const char* (*il2cppfieldgetnamet)(void*);
typedef const Il2CppType* (*il2cppfieldgettypet)(void*);
typedef int64_t (*il2cppfieldgetoffsett)(void*);
typedef void* (*il2cppclassgetfieldst)(void*, void**);

// ---------------------------------------------------------------------------
// Function pointers, populated by bootstrap dlsym.
// ---------------------------------------------------------------------------

extern il2cppdomaingett gil2cppdomainget;
extern il2cppdomaingetassembliest gil2cppdomaingetassemblies;
extern il2cppassemblygetimaget gil2cppassemblygetimage;
extern il2cppimagegetnamet gil2cppimagegetname;
extern il2cppclassfromnamet gil2cppclassfromname;
extern il2cppclassgetmethodfromnamet gil2cppclassgetmethodfromname;
extern il2cppclassgetfieldfromnamet gil2cppclassgetfieldfromname;
extern il2cppclassgetnamet gil2cppclassgetname;
extern il2cppclassgetnamespacet gil2cppclassgetnamespace;
extern il2cppclassgettypet gil2cppclassgettype;
extern il2cpptypegetobjectt gil2cpptypegetobject;
extern il2cppruntimeinvoket gil2cppruntimeinvoke;
extern il2cppthreadattacht gil2cppthreadattach;
extern il2cppthreaddetacht gil2cppthreaddetach;
extern il2cppfieldstaticgetvaluet gil2cppfieldstaticgetvalue;
extern il2cppfieldstaticsetvaluet gil2cppfieldstaticsetvalue;
extern il2cppfieldgetvaluet gil2cppfieldgetvalue;
extern il2cppfieldsetvaluet gil2cppfieldsetvalue;
extern il2cppobjectgetclasst gil2cppobjectgetclass;
extern il2cppstringnewt gil2cppstringnew;
extern il2cppobjectnewt gil2cppobjectnew;
extern il2cppvalueboxt gil2cppvaluebox;
extern il2cppstringtoutf8t gil2cppstringtoutf8;
extern il2cppobjectunboxt gil2cppobjectunbox;
extern il2cpparraylengtht gil2cpparraylength;

extern il2cppclassgetmethodst gil2cppclassgetmethods;
extern il2cppmethodgetreturntypet gil2cppmethodgetreturntype;
extern il2cppmethodgetparamcountt gil2cppmethodgetparamcount;
extern il2cppmethodgetparamt gil2cppmethodgetparam;
extern il2cpptypegetnamet gil2cpptypegetname;
extern il2cppmethodgetnamet gil2cppmethodgetname;
extern il2cppimagegetclasscountt gil2cppimagegetclasscount;
extern il2cppimagegetclasst gil2cppimagegetclass;
extern il2cppclassisinitedt gil2cppclassisinited;
extern il2cppruntimeclassinitt gil2cppruntimeclassinit;

extern il2cppclassgetfieldst gil2cppclassgetfields;
extern il2cppfieldgetnamet gil2cppfieldgetname;
extern il2cppfieldgettypet gil2cppfieldgettype;
extern il2cppfieldgetoffsett gil2cppfieldgetoffset;

// ---------------------------------------------------------------------------
// Public bridge API.
// ---------------------------------------------------------------------------
//
// Every non-static bridge function calls BridgeInit() first. If bootstrap
// has not finished yet, BridgeInit() blocks up to ~30s waiting for it.
// If bootstrap failed, BridgeInit() returns false and every subsequent call
// returns a zero/null/false without dereferencing anything.

BRIDGE_API bool BridgeInit();
BRIDGE_API bool BridgePing();
BRIDGE_API void* BridgeGetTargetModuleBase();

// The main-thread queue is populated from any thread and drained by whoever
// registered itself as the main thread. Managed code invocations that touch
// Unity state (rendering, input, scene graph) MUST be dispatched via
// BridgeSubmitMainThread / BridgeRunOnMainThread.
BRIDGE_API bool BridgeGetMainThreadRegistered();
BRIDGE_API uint32_t BridgeGetPendingMainThreadJobs();

BRIDGE_API Il2CppImage* BridgeFindImage(const char* assemblyname);
BRIDGE_API Il2CppClass* BridgeFindClass(const char* assemblyname,
                                       const char* namespaze,
                                       const char* classname);
BRIDGE_API const MethodInfo* BridgeFindMethod(Il2CppClass* klass,
                                              const char* methodname,
                                              int argcount);

// il2cpp_class_from_name() misses obfuscated classes whose namespace is
// empty. BridgeFindClassByName walks the image via il2cpp_image_get_class +
// il2cpp_class_get_name and compares the class name directly. Safe on a
// background thread: reads only metadata, does not force class init.
BRIDGE_API Il2CppClass* BridgeFindClassByName(Il2CppImage* image,
                                              const char* classname);

// Force class init so that method / field lists are built. The underlying
// il2cpp_runtime_class_init MAY run managed .cctor code, so this MUST be
// called on the main thread. Returns true if the class is (or becomes)
// initialized.
BRIDGE_API bool BridgeEnsureClassInit(Il2CppClass* klass);

// ---------------------------------------------------------------------------
// Signature-based resolution.
//
// Type names are the strings returned by il2cpp_type_get_name -- fully
// qualified with namespace ("UnityEngine.Vector2", "System.Byte"). Out
// parameters carry the "&" suffix ("UnityEngine.Vector2&").
//
// The resolver walks the class methods and returns the first one whose
// return type and parameter list match. This is deliberately robust to
// symbol renames that happen every time the target binary is rebuilt:
// short obfuscated names churn on every build, but the
// managed signature (return type + parameter types + arity) is stable.
// ---------------------------------------------------------------------------

// param_type_names == nullptr means "0 parameters".
// Returns nullptr on no match. On multiple matches returns the first and
// logs a warning.
BRIDGE_API const MethodInfo* BridgeFindMethodBySignature(
    Il2CppClass* klass,
    const char* return_type_name,
    const char* const* param_type_names,
    int param_count);

// Same as above, plus a name_hint used to disambiguate multiple matches.
// If name_hint is set AND one of the matches has that name, it wins.
// If name_hint is set but no match has it, falls back to the first match
// with a warning.
BRIDGE_API const MethodInfo* BridgeFindMethodBySignatureNamed(
    Il2CppClass* klass,
    const char* return_type_name,
    const char* const* param_type_names,
    int param_count,
    const char* name_hint);

// Find a static method with the given arg count whose return type is the
// given class. Handy for locating factory / singleton getters when the
// return type is stable but the method name is obfuscated.
BRIDGE_API const MethodInfo* BridgeFindStaticMethodReturning(
    Il2CppClass* klass,
    Il2CppClass* return_klass,
    int arg_count);

// Iterate every class in an image. Visitor returns true to continue,
// false to stop.
typedef bool (*BridgeClassVisitor)(Il2CppClass* klass, void* ctx);
BRIDGE_API uint32_t BridgeIterateImageClasses(
    Il2CppImage* image, BridgeClassVisitor visit, void* ctx);

// Iterate every method of a class. Visitor gets (method, name, return-type
// name, param count, ctx). Return type name may be nullptr if the runtime
// export was not available.
typedef bool (*BridgeMethodVisitor)(const MethodInfo* method, const char* name,
                                    const char* return_type_name,
                                    int param_count, void* ctx);
BRIDGE_API uint32_t BridgeEnumClassMethods(
    Il2CppClass* klass, BridgeMethodVisitor visit, void* ctx);

// Iterate every field of a class (instance + static).
// Visitor: (field_ptr, name, type-name, offset, is_static, ctx).
// Safe on a background thread -- reads only metadata.
typedef bool (*BridgeFieldVisitor)(void* field, const char* name,
                                   const char* type_name, int64_t offset,
                                   bool is_static, void* ctx);
BRIDGE_API uint32_t BridgeIterateClassFields(
    Il2CppClass* klass, BridgeFieldVisitor visit, void* ctx);

// ---------------------------------------------------------------------------
// Invocation.
// ---------------------------------------------------------------------------

BRIDGE_API bool BridgeInvokeDirect(const MethodInfo* method, void* obj,
                                   void** args, Il2CppObject** outresult);

BRIDGE_API bool BridgeInvokeStatic(const char* assemblyname,
                                   const char* namespaze,
                                   const char* classname,
                                   const char* methodname,
                                   int argcount, void** args,
                                   Il2CppObject** outresult);

BRIDGE_API bool BridgeInvokeInstance(Il2CppObject* obj, const char* methodname,
                                     int argcount, void** args,
                                     Il2CppObject** outresult);

BRIDGE_API bool BridgeInvokeStaticOnClass(Il2CppClass* klass,
                                          const char* methodname,
                                          int argcount, void** args,
                                          Il2CppObject** outresult);

BRIDGE_API Il2CppObject* BridgeGetStaticProperty(const char* assemblyname,
                                                  const char* namespaze,
                                                  const char* classname,
                                                  const char* propname);

// ---------------------------------------------------------------------------
// Field access.
// ---------------------------------------------------------------------------

BRIDGE_API bool BridgeReadStaticFieldValue(Il2CppClass* klass,
                                           const char* fieldname,
                                           void* outvalue);
BRIDGE_API bool BridgeWriteStaticFieldValue(Il2CppClass* klass,
                                            const char* fieldname,
                                            void* value);
BRIDGE_API bool BridgeReadInstanceFieldValue(Il2CppObject* obj,
                                             const char* fieldname,
                                             void* outvalue);
BRIDGE_API bool BridgeWriteInstanceFieldValue(Il2CppObject* obj,
                                              const char* fieldname,
                                              void* value);

// ---------------------------------------------------------------------------
// Basic value / string / array helpers.
// ---------------------------------------------------------------------------

BRIDGE_API Il2CppString* BridgeStringNew(const char* utf8);
BRIDGE_API Il2CppObject* BridgeBoxValue(Il2CppClass* klass, void* data);
BRIDGE_API void* BridgeObjectUnbox(Il2CppObject* obj);

BRIDGE_API Il2CppArray* BridgeFindObjectsOfType(Il2CppClass* element_class);
BRIDGE_API uint32_t BridgeArrayLength(Il2CppArray* arr);
BRIDGE_API Il2CppObject* BridgeArrayGetObject(Il2CppArray* arr, uint32_t index);

// ---------------------------------------------------------------------------
// Logging and main-thread dispatch.
// ---------------------------------------------------------------------------

BRIDGE_API void RuntimeBridgeVLog(const char* prefix, const char* fmt, va_list ap);
BRIDGE_API void RuntimeBridgeLog(const char* fmt, ...);
BRIDGE_API void BridgeLogException(const char* tag, Il2CppObject* exc);

// Fire-and-forget vs. blocking dispatch of a callable onto the registered
// main thread. The main thread must periodically call BridgeDrainMainThreadQueue().
typedef void (*BridgeMainThreadFn)(void* ctx);
BRIDGE_API void BridgeNoteMainThread();
BRIDGE_API bool BridgeIsMainThread();
BRIDGE_API bool BridgeSubmitMainThread(BridgeMainThreadFn fn, void* ctx);
BRIDGE_API bool BridgeRunOnMainThread(BridgeMainThreadFn fn, void* ctx,
                                       int timeout_ms);
BRIDGE_API uint32_t BridgeDrainMainThreadQueue();

} // extern "C"
