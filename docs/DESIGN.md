# Design notes

Runtime instrumentation of an IL2CPP application from a preloaded native
library. The bridge lives inside the target process, walks the IL2CPP
metadata graph, invokes managed methods, and reads or writes managed field
values -- without depending on any generated headers from the target.

This document explains the parts that took the longest to get right. The
code is `src/runtime_bridge.cpp`; the exported ABI is `include/runtime_bridge_api.h`.

## Why not just link against il2cpp?

Two reasons.

First, Unity does not ship IL2CPP as a public library. On a Linux build the
runtime is baked into the game binary alongside the generated C++ from
managed assemblies -- there is no `libil2cpp.so` you can develop against.
The `il2cpp_*` symbols are exported from `GameAssembly.so` (or its target-
specific equivalent), and they are stable enough across IL2CPP versions to
be usable, but only via `dlsym`.

Second, we want the bridge to work against builds whose C# side we did
*not* build. We can't include a generated header for their assemblies
because we don't have one. Every access has to happen through the
introspection API (`il2cpp_class_from_name`, `il2cpp_class_get_methods`,
`il2cpp_runtime_invoke`, etc.).

## Bootstrap

The bridge is loaded via `LD_PRELOAD`. Its constructor spawns a background
thread and returns immediately (the linker doesn't like preload constructors
that block or do heavy work).

```
LD_PRELOAD -> constructor -> spawn worker -> return
                                         \
                                          -> sleep 20s
                                          -> poll /proc/self/maps for target module
                                          -> dlopen(target, RTLD_NOW | RTLD_NOLOAD | RTLD_GLOBAL)
                                          -> dlsym every il2cpp_* export
                                          -> il2cpp_thread_attach
                                          -> mark bootstrap_done
```

The 20-second delay is the ugliest part. Some IL2CPP hosts start
initializing their runtime late in their own startup sequence: the target
module is loaded but `il2cpp_domain_get()` returns nullptr for a while.
Pinning the delay avoids racing early into an uninitialized domain. In a
research setting this is acceptable; a production version would poll
`il2cpp_domain_get` directly with backoff instead.

`RTLD_NOLOAD` matters. The target module is already loaded by the process;
we just want a handle to it for `dlsym`. `RTLD_NOW` forces immediate
resolution so `dlsym` failures show up here rather than at first use.
`RTLD_GLOBAL` promotes the symbols into the global namespace, which is
what makes subsequent `dlsym(nullptr, ...)` fall through to them if we ever
lose the handle.

Every public function first calls `BridgeInit()`, which blocks for up to
30 seconds on the bootstrap-done flag. If bootstrap fails, all bridge calls
degrade to a null / false / zero result rather than crashing. This is
important because external clients speak to the bridge over IPC and can't
know when it's ready.

## Signature-based resolution

Managed side of the target application is minified. Class names look like
`x9`, method names like `d`, `Q`, `zz`. Every rebuild reshuffles them.
Resolving by name works exactly until the next patch.

The fix is to resolve by *shape*. Given a class, walk its methods, and
match on the tuple `(return type name, parameter type names, parameter
count)`. Type names come from `il2cpp_type_get_name`, which produces
fully-qualified strings like `"UnityEngine.Vector2"`, `"System.Byte"`,
and `"UnityEngine.Vector2&"` for out-parameters.

`BridgeFindMethodBySignature` does exactly that. In practice, several
methods can share a shape. Two disambiguators:

- `BridgeFindMethodBySignatureNamed(..., name_hint)` -- if a name hint is
  supplied and one of the matches has that name, pick it. If the hint isn't
  present at all, fall back to the first match and warn.
- `BridgeFindStaticMethodReturning(klass, return_klass, arg_count)` -- for
  static factories or singleton getters where the return type alone is
  enough of a discriminator.

The resolver walks metadata only (`il2cpp_class_get_methods`,
`il2cpp_method_get_return_type`, `il2cpp_method_get_param_count`,
`il2cpp_method_get_param`, `il2cpp_type_get_name`). It never invokes
managed code, so it's safe on any thread.

### Lazy class init trap

`il2cpp_class_get_methods` returns an empty iterator for classes that have
not yet been initialized. The first time you touch such a class you get
zero methods and think the class is empty. The fix is
`il2cpp_runtime_class_init`, which triggers full initialization -- but that
runs the managed `.cctor`, so it MUST happen on the main thread.

`BridgeEnsureClassInit` centralizes this: check `il2cpp_class_is_inited`
(cheap), and only call `il2cpp_runtime_class_init` if the class hasn't been
initialized yet.

### Empty-namespace classes

`il2cpp_class_from_name(image, "", "x9")` sometimes returns nullptr for
short-name classes whose namespace is empty, even when the class is
present in the image. `BridgeFindClassByName` walks
`il2cpp_image_get_class(image, i)` from `0` to `il2cpp_image_get_class_count`
and compares names directly. This is safe on a background thread because
`il2cpp_class_get_name` reads only the metadata name, without forcing
class init.

## Main-thread dispatch

Some IL2CPP calls require the main thread. Unity's rendering, input, and
scene APIs will assert or crash if invoked off-main. Metadata calls are
generally fine off-main. The rule the bridge enforces: anything that ends
in `il2cpp_runtime_invoke` on a live Unity object MUST run on main.

The bridge exposes:

- `BridgeSubmitMainThread(fn, ctx)` -- fire-and-forget. Returns
  immediately after enqueuing.
- `BridgeRunOnMainThread(fn, ctx, timeout_ms)` -- blocking. The caller
  waits on a per-job `pthread_cond_t` broadcast by the drain loop.
- `BridgeDrainMainThreadQueue()` -- called by whoever is the main thread.

The drain loop is bounded to 24 jobs per tick. Producer bursts of up to
about twenty async jobs still fit in one tick; larger bursts trickle over
a few ticks without starving anyone.

### Timeout cleanup

`BridgeRunOnMainThread` allocates a `pthread_mutex_t` and `pthread_cond_t`
on the caller's stack and passes pointers to them into the job. If the
caller times out and returns before the drain thread has picked up the
job, the mutex and cond get destroyed but the drain thread still holds
pointers to them.

Fix: on timeout, the caller re-enters the queue and removes its own job
before destroying the sync objects. The queue mutex serializes this
against the drain thread, so we can guarantee the drain thread either
already ran the job (and broadcast on the cond) or it will never touch it.

## Logging

`bridgelog` writes to a per-process log file (default `/tmp/runtime_bridge.log`,
override via `BRIDGE_LOG` env). One `pthread_mutex_t` around fprintf so log
lines from different threads don't interleave mid-line.

The public `RuntimeBridgeLog` / `RuntimeBridgeVLog` are re-exported so
higher-level domain code loaded alongside the bridge can log through the
same channel without pulling in a separate logger.

## What is deliberately not here

- Runtime hot-reload of the target module. `dlclose` + `dlopen` on
  GameAssembly.so does not do what you want; the process would need to be
  restarted anyway.
- Cross-target portability. This is a Linux-only research setup, driven
  by `LD_PRELOAD` and `/proc/self/maps`. macOS would need `DYLD_INSERT_LIBRARIES`
  and a different module discovery path.
- A managed proxy generator. External clients pass class names, method
  names, and argument arrays raw. A future iteration could generate
  typed C stubs from a metadata dump, but that would tie the bridge to
  a specific target build and defeat the signature-resolution design.
