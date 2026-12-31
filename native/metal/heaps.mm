#include "renderer.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <new>
#include <os/lock.h>
#include <unordered_map>
#include <vector>

// D3D12's descriptor heaps and residency on Metal.

// A D3D12 device's residency: one MTLResidencySet on its queue (macOS 15), holding every
// allocation its shaders may reach through descriptor heaps, so no pass or draw declares them.
// Each allocation is counted, as buffers placed in one memory share its MTLBuffer; changes take
// effect at the next submission (tezhip_residency_commit).
struct TzDescriptorHeap;
struct TzResidency {
    id set = nil;   // id<MTLResidencySet>
    os_unfair_lock lock = OS_UNFAIR_LOCK_INIT;
    std::unordered_map<void *, uint32_t> counts;
    std::atomic<bool> dirty{false};
    std::vector<TzDescriptorHeap *> heaps;   // the device's of views (not samplers), for tezhip_descriptor_heaps_replace
};

TzResidency *tezhip_residency_create(id<MTLDevice> gpu, id<MTLCommandQueue> queue) {
    if (@available(macOS 15.0, *)) {
        @autoreleasepool {
            MTLResidencySetDescriptor *desc = [MTLResidencySetDescriptor new];
            desc.label = @"Tezhip D3D12";
            desc.initialCapacity = 256;
            NSError *error = nil;
            id<MTLResidencySet> set = [gpu newResidencySetWithDescriptor:desc error:&error];
            if (!set)
                return nullptr;
            auto residency = new (std::nothrow) TzResidency;
            if (!residency)
                return nullptr;
            residency->set = set;
            [queue addResidencySet:set];
            return residency;
        }
    }
    return nullptr;
}

void tezhip_residency_destroy(TzResidency *residency, id<MTLCommandQueue> queue) {
    if (!residency)
        return;
    if (@available(macOS 15.0, *)) {
        [queue removeResidencySet:residency->set];
    }
    delete residency;
}

void tezhip_residency_change(TzResidency *residency, id allocation, bool add) {
    if (!residency || !allocation)
        return;
    if (@available(macOS 15.0, *)) {
        id<MTLResidencySet> set = residency->set;
        void *key = (__bridge void *)allocation;
        os_unfair_lock_lock(&residency->lock);
        if (add) {
            if (residency->counts[key]++ == 0) {
                [set addAllocation:allocation];
                residency->dirty.store(true, std::memory_order_relaxed);
            }
        } else {
            auto found = residency->counts.find(key);
            if (found != residency->counts.end() && --found->second == 0) {
                residency->counts.erase(found);
                [set removeAllocation:allocation];
                residency->dirty.store(true, std::memory_order_relaxed);
            }
        }
        os_unfair_lock_unlock(&residency->lock);
    }
}

void tezhip_residency_commit(TzResidency *residency) {
    if (!residency || !residency->dirty.load(std::memory_order_relaxed))
        return;
    if (@available(macOS 15.0, *)) {
        id<MTLResidencySet> set = residency->set;
        os_unfair_lock_lock(&residency->lock);
        if (residency->dirty.exchange(false, std::memory_order_relaxed))
            [set commit];
        os_unfair_lock_unlock(&residency->lock);
    }
}

// A shader-visible descriptor heap: `entries`, a shared buffer of a 16-byte header, whose first
// word is the last entry's index (what rumi_last reads 16 bytes before an array's elements),
// then 32-byte entries (Rumi's heap mode: an MTLResourceID or a buffer's GPU address, its aux,
// counter and flat words); and its page, 2 KiB of the entries' address in every word, which binds
// as a TzBinding::Uniform set at a stage layout's heap set: whatever binding a variable has, both
// parts of its slot are the entries'.
struct TzDescriptorHeap {
    id<MTLBuffer> entries = nil;
    id<MTLBuffer> page = nil;
    TzSet set;
    uint32_t count = 0;
    bool visible = true;   // the GPU reads it
    TzResidency *residency = nullptr;
    ~TzDescriptorHeap() {
        tezhip_residency_change(residency, entries, false);
        if (!residency)
            return;
        os_unfair_lock_lock(&residency->lock);
        auto &heaps = residency->heaps;
        heaps.erase(std::remove(heaps.begin(), heaps.end(), this), heaps.end());
        os_unfair_lock_unlock(&residency->lock);
    }
};

extern "C" void *tezhip_mtl_heap_entries(const TzDescriptorHeap *heap);

constexpr uint64_t heap_header = 16, heap_entry = 32, heap_page = 2048;

TzDescriptorHeap *tezhip_descriptor_heap(id<MTLDevice> gpu, TzResidency *residency, uint32_t count, uint32_t kind) {
    if (!residency || count == 0)
        return nullptr;
    @autoreleasepool {
        auto heap = std::unique_ptr<TzDescriptorHeap>(new (std::nothrow) TzDescriptorHeap);
        if (!heap)
            return nullptr;
        const uint64_t bytes = heap_header + heap_entry * count;
        heap->entries = [gpu newBufferWithLength:bytes options:MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked];
        heap->page = [gpu newBufferWithLength:heap_page options:MTLResourceStorageModeShared];
        if (!heap->entries || !heap->page)
            return nullptr;
        // Null entries throughout (handle 0, which reads as a null descriptor).
        memset(heap->entries.contents, 0, bytes);
        static_cast<uint32_t *>(heap->entries.contents)[0] = count - 1;
        const uint64_t address = heap->entries.gpuAddress + heap_header;
        uint64_t *words = static_cast<uint64_t *>(heap->page.contents);
        for (uint64_t k = 0; k < heap_page / 8; ++k)
            words[k] = address;
        heap->set.kind = TzBinding::Uniform;
        heap->set.buffer = heap->page;
        heap->set.length = heap_page;
        heap->count = count;
        heap->residency = residency;
        heap->visible = kind == 0;
        tezhip_residency_change(residency, heap->entries, true);
        if (kind != 1) {
            os_unfair_lock_lock(&residency->lock);
            residency->heaps.push_back(heap.get());
            os_unfair_lock_unlock(&residency->lock);
        }
        return heap.release();
    }
}

// Gives every descriptor of the textures `from` the one at the same place in `to`, in the device's shader-visible heaps, or its
// others. A program may write other entries, or the same ones, meanwhile: a word changes only while it still names the old
// texture. An image's entry alone has its flat word set, so a buffer's address is never taken for a texture.
void tezhip_descriptor_heaps_replace(TzResidency *residency, bool visible, const std::vector<uint64_t> &from, const std::vector<uint64_t> &to) {
    std::unordered_map<uint64_t, uint64_t> renamed;
    for (size_t k = 0; k < from.size(); ++k) renamed.emplace(from[k], to[k]);
    os_unfair_lock_lock(&residency->lock);
    for (const TzDescriptorHeap *heap : residency->heaps) {
        if (heap->visible != visible)
            continue;
        auto words = static_cast<uint64_t *>(tezhip_mtl_heap_entries(heap));
        for (uint32_t k = 0; k < heap->count; ++k, words += heap_entry / 8) {
            if (words[3] == 0)
                continue;
            for (uint32_t word : {0u, 3u})
                if (auto found = renamed.find(words[word]); found != renamed.end()) {
                    uint64_t was = found->first;
                    __atomic_compare_exchange_n(&words[word], &was, found->second, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
                }
        }
    }
    os_unfair_lock_unlock(&residency->lock);
}

extern "C" void tezhip_mtl_heap_drop(TzDescriptorHeap *heap) { delete heap; }
// The set a bind_set packet names for the heap (its page).
extern "C" TzSet *tezhip_mtl_heap_set(TzDescriptorHeap *heap) { return &heap->set; }
// The entries, for the host's writes and copies (entry i at 32 * i).
extern "C" void *tezhip_mtl_heap_entries(const TzDescriptorHeap *heap) {
    return static_cast<uint8_t *>(heap->entries.contents) + heap_header;
}
// The entries' GPU address (D3D12's GPU descriptor handles start there).
extern "C" uint64_t tezhip_mtl_heap_address(const TzDescriptorHeap *heap) { return heap->entries.gpuAddress + heap_header; }
// The heap's entry count.
extern "C" uint32_t tezhip_mtl_heap_count(const TzDescriptorHeap *heap) { return heap->count; }
