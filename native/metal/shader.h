#pragma once
#import <Metal/Metal.h>
#include <tezhip/shader.h>

// Only binaries that can run on macOS 14 need the deprecated fallback.
inline void tezhip_metal_safe_math(MTLCompileOptions *options) {
    if (@available(macOS 15.0, *))
        options.mathMode = MTLMathModeSafe;
#if __MAC_OS_X_VERSION_MIN_REQUIRED < __MAC_15_0
    else
        options.fastMathEnabled = NO;
#endif
}

// A library of MSL `source`, compiled in the version that costs least (tezhip_metal_options); nil with `error` when it fails.
id<MTLLibrary> tezhip_metal_library(id<MTLDevice> gpu, NSString *source, NSError *__strong *error);
int32_t tezhip_metal_source(id<MTLDevice>, const uint8_t *, intptr_t, id<MTLFunction> __strong *);

#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

// A Metal function compiling in the background. wait() returns it, or nil when
// compilation failed; the error is logged. named() returns another function of its library (a
// tessellation module's kernel and post-tessellation vertex function), or nil. then() calls `next` with it once it is
// there: now, or on the thread that finishes it. One made with `begin` starts compiling when first asked for by any of them.
class TzPendingFunction {
public:
    id<MTLFunction> wait();
    id<MTLFunction> named(NSString *name);
    void then(std::function<void(id<MTLFunction>)> next);
    void finish(id<MTLFunction>, id<MTLLibrary>);
    // Before it is shared: what starts its compile.
    void begin_with(std::function<void()> start) { begin = std::move(start); }
private:
    void start();
    std::mutex mutex;
    std::condition_variable done;
    bool ready = false;
    id<MTLFunction> function = nil;
    id<MTLLibrary> library = nil;
    std::function<void()> begin;
    std::vector<std::function<void(id<MTLFunction>)>> waiting;
};
using TzFunction = std::shared_ptr<TzPendingFunction>;
// Starts compiling MSL on Metal's compiler threads. The completion handler keeps
// the pending state alive, so the caller may drop its reference at any time.
// Returns null only when the request could not be made. With `later`, the compile waits until the function is asked for.
TzFunction tezhip_metal_source_async(id<MTLDevice>, const uint8_t *, intptr_t, bool later = false);
