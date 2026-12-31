#include "shader.h"
#import <Foundation/Foundation.h>
#include <string_view>

// Whether `source` holds a float constant that is infinite or NaN (Rumi writes float constants as
// as_type<float>(0x........u)): Metal's default fast math assumes neither, and folds arithmetic on such a
// constant into anything (KHR-GLES3's number_parsing overflows to infinity).
static bool tezhip_nonfinite_constant(std::string_view source) {
    const std::string_view mark = "as_type<float>(0x";
    for (size_t at = source.find(mark); at != std::string_view::npos; at = source.find(mark, at)) {
        at += mark.size();
        if (at + 8 > source.size())
            return false;
        uint32_t bits = 0;
        bool hex = true;
        for (size_t k = 0; k < 8 && hex; ++k) {
            const char c = source[at + k];
            const uint32_t digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 16;
            hex = digit < 16;
            bits = bits << 4 | (digit & 15);
        }
        if (hex && (bits & 0x7f800000u) == 0x7f800000u)
            return true;
    }
    return false;
}

// What a source asks of its compile, found once: every new shader is searched on the application's thread, and NSString
// searches took 0.3 ms of it.
struct TzSourceNeeds {
    // MSL's newest version: the source uses what MSL has had only since 3.1 (texture atomics, fences, coherent memory, ray
    // tracing's newer parts) or has code of its own for a version.
    bool newest = false;
    // An output is [[position, invariant]].
    bool invariant = false;
    // IEEE math: a float constant is infinite or NaN (tezhip_nonfinite_constant), or Rumi ended the source with a
    // `// precise` line (GLSL's qualifier).
    bool ieee = false;
};
static TzSourceNeeds tezhip_metal_needs(std::string_view source) {
    const auto has = [source](std::string_view text) { return source.find(text) != std::string_view::npos; };
    return {has("__METAL_VERSION__") || has("atomic_thread_fence") || has("coherent") || has(".atomic_") || has("metal_raytracing"),
            has("[[position, invariant]]"),
            (source.size() >= 11 && source.substr(source.size() - 11) == "// precise\n") || tezhip_nonfinite_constant(source)};
}

// Compile options for a source with `needs`. MSL 3.0, unless it asks for the newest: texture types cost Metal's front end
// about 45 ms each from 3.2 on, whatever the shader does with them, and 10 in 3.0 (macOS 26.3), most of a shader's compile.
// Preserving invariance when an output is [[position, invariant]] (Rumi writes it for SPIR-V's and GLSL's invariant
// positions): Metal honors [[invariant]] only under preserveInvariance, which costs some optimizations. IEEE math where
// the source needs it, fast math otherwise.
static MTLCompileOptions *tezhip_metal_options(TzSourceNeeds needs) {
    if (needs.newest && !needs.invariant && !needs.ieee)
        return nil;
    MTLCompileOptions *options = [MTLCompileOptions new];
    if (!needs.newest)
        options.languageVersion = MTLLanguageVersion3_0;
    if (needs.invariant)
        options.preserveInvariance = YES;
    if (needs.ieee)
        tezhip_metal_safe_math(options);
    return options;
}

static id<MTLLibrary> tezhip_metal_library(id<MTLDevice> gpu, NSString *source, TzSourceNeeds needs, NSError *__strong *error) {
    NSError *failed = nil;
    id<MTLLibrary> library = [gpu newLibraryWithSource:source options:tezhip_metal_options(needs) error:&failed];
    if (!library && !needs.newest) {
        needs.newest = true;
        library = [gpu newLibraryWithSource:source options:tezhip_metal_options(needs) error:&failed];
    }
    *error = failed;
    return library;
}
id<MTLLibrary> tezhip_metal_library(id<MTLDevice> gpu, NSString *source, NSError *__strong *error) {
    return tezhip_metal_library(gpu, source, tezhip_metal_needs(source.UTF8String), error);
}
int32_t tezhip_metal_source(id<MTLDevice> gpu, const uint8_t *bytes, intptr_t size, id<MTLFunction> __strong *out) {
    NSString *source = [[NSString alloc] initWithBytes:bytes length:size encoding:NSUTF8StringEncoding];
    NSError *error = nil;
    id<MTLLibrary> library = tezhip_metal_library(gpu, source, tezhip_metal_needs({reinterpret_cast<const char *>(bytes), size_t(size)}), &error);
    if (!library) {
        NSLog(@"Rumi Metal shader: %@", error);
        return TEZHIP_TARGET_ERROR;
    }
    *out = [library newFunctionWithName:@"main0"];
    return *out ? TEZHIP_OK : TEZHIP_TARGET_ERROR;
}

void TzPendingFunction::start() {
    std::function<void()> call;
    {
        std::lock_guard<std::mutex> hold(mutex);
        call.swap(begin);
    }
    if (call)
        call();
}
id<MTLFunction> TzPendingFunction::wait() {
    start();
    std::unique_lock<std::mutex> hold(mutex);
    done.wait(hold, [this] { return ready; });
    return function;
}
id<MTLFunction> TzPendingFunction::named(NSString *name) {
    start();
    std::unique_lock<std::mutex> hold(mutex);
    done.wait(hold, [this] { return ready; });
    return library ? [library newFunctionWithName:name] : nil;
}
void TzPendingFunction::then(std::function<void(id<MTLFunction>)> next) {
    start();
    {
        std::lock_guard<std::mutex> hold(mutex);
        if (!ready) {
            waiting.push_back(std::move(next));
            return;
        }
    }
    next(function);
}
void TzPendingFunction::finish(id<MTLFunction> value, id<MTLLibrary> from) {
    std::vector<std::function<void(id<MTLFunction>)>> next;
    {
        std::lock_guard<std::mutex> hold(mutex);
        function = value;
        library = from;
        ready = true;
        next.swap(waiting);
    }
    done.notify_all();
    for (auto &call : next)
        call(value);
}

// Compiles `source` into `pending`; one that MSL 3.0 does not take compiles again as the newest version's.
static void tezhip_metal_compile(id<MTLDevice> gpu, NSString *source, TzFunction pending, TzSourceNeeds needs) {
    [gpu newLibraryWithSource:source options:tezhip_metal_options(needs) completionHandler:^(id<MTLLibrary> library, NSError *error) {
        if (!library && !needs.newest) {
            tezhip_metal_compile(gpu, source, pending, {true, needs.invariant, needs.ieee});
            return;
        }
        // A tessellation module has no main0 of its own (named() finds its functions).
        id<MTLFunction> function = library ? [library newFunctionWithName:@"main0"] : nil;
        if (!library)
            NSLog(@"Rumi Metal shader: %@", error);
        pending->finish(function, library);
    }];
}

TzFunction tezhip_metal_source_async(id<MTLDevice> gpu, const uint8_t *bytes, intptr_t size, bool later) {
    NSString *source = [[NSString alloc] initWithBytes:bytes length:size encoding:NSUTF8StringEncoding];
    if (!source)
        return nullptr;
    const auto needs = tezhip_metal_needs({reinterpret_cast<const char *>(bytes), size_t(size)});
    TzFunction pending;
    try {
        pending = std::make_shared<TzPendingFunction>();
        if (later) {
            // Weak: whoever starts it holds it, and it would otherwise hold itself.
            pending->begin_with([gpu, source, needs, itself = std::weak_ptr<TzPendingFunction>(pending)] {
                if (auto held = itself.lock())
                    tezhip_metal_compile(gpu, source, held, needs);
            });
            return pending;
        }
    } catch (...) {
        return nullptr;
    }
    tezhip_metal_compile(gpu, source, pending, needs);
    return pending;
}
