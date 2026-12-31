#include "renderer.h"
#include <objc/runtime.h>
#include <unistd.h>

// D3D12's timestamps on Metal. Metal's counter samples land as their command buffer completes, not when
// the GPU passes them: a copy of them on the GPU, in the same command buffer or the next, read some as 0, or as what the sample
// held before. So a resolve is written on the CPU once its command buffer has completed, by whoever finds that first: the poll
// that retires the submission, before any fence's value shows, or Metal's completion handler.

// A command buffer with a landing carries a block that does it, for the poll (a class would be in every library's copy).
static const char mark_key = 0;

std::shared_ptr<TzLandings> tezhip_landings_create(id<MTLDevice> gpu) {
    auto made = std::make_shared<TzLandings>();
    made->event = [gpu newSharedEvent];
    // An Apple GPU's timestamps are its command buffers' times in nanoseconds.
    made->comparable = [gpu supportsFamily:MTLGPUFamilyApple7];
    return made->event ? made : nullptr;
}

static id<MTLCounterSampleBuffer> make_samples(id<MTLDevice> gpu, id<MTLCounterSet> set) {
    MTLCounterSampleBufferDescriptor *desc = [MTLCounterSampleBufferDescriptor new];
    desc.counterSet = set;
    desc.storageMode = MTLStorageModeShared;
    desc.sampleCount = tezhip_samples_each;
    NSError *error = nil;
    return [gpu newCounterSampleBufferWithDescriptor:desc error:&error];
}

// Another counter sample buffer's slots, free. With the lock held.
static bool grow(TzTurns &turns) {
    id<MTLCounterSampleBuffer> made = make_samples(turns.gpu, turns.set);
    if (!made)
        return false;
    const uint32_t first = uint32_t(turns.reads.size());
    [turns.samples addObject:made];
    turns.reads.resize(first + tezhip_samples_each, 0);
    turns.retired.resize(first + tezhip_samples_each, false);
    turns.after.resize(first + tezhip_samples_each, 0);
    for (uint32_t k = 0; k < tezhip_samples_each; ++k)
        turns.free.push_back(first + k);
    return true;
}

std::shared_ptr<TzTurns> tezhip_turns_create(std::shared_ptr<TzLandings> landings, id<MTLDevice> gpu, id<MTLCounterSet> set, uint32_t count) {
    auto turns = std::make_shared<TzTurns>();
    turns->landings = std::move(landings);
    turns->gpu = gpu;
    turns->set = set;
    turns->samples = [NSMutableArray new];
    turns->current.assign(count, -1);
    while (turns->reads.size() < count)
        if (!grow(*turns))
            return nullptr;
    return turns;
}

uint32_t tezhip_turn_take(TzLanding &landing, const std::shared_ptr<TzTurns> &turns, uint32_t index) {
    std::lock_guard<std::mutex> held(turns->landings->lock);
    const int64_t old = turns->current[index];
    if (turns->free.empty() && !grow(*turns))
        return uint32_t(old >= 0 ? old : index);   // out of Metal's counter buffers: the query's own slot again
    const uint32_t slot = turns->free.front();
    turns->free.pop_front();
    turns->current[index] = slot;
    turns->after[slot] = turns->landings->ended;
    if (old >= 0)
        landing.retired.push_back({turns, uint32_t(old)});
    return slot;
}

void tezhip_landing_read(TzLanding &landing, const std::shared_ptr<TzTurns> &turns, uint32_t first, uint32_t count, id<MTLBuffer> to,
                         uint64_t offset) {
    std::lock_guard<std::mutex> held(turns->landings->lock);
    TzLanding::Read read{turns, {}, to, offset};
    read.slots.reserve(count);
    for (uint32_t k = 0; k < count; ++k) {
        const int64_t slot = turns->current[first + k];
        read.slots.push_back(slot);
        if (slot >= 0)
            turns->reads[slot]++;
    }
    landing.reads.push_back(std::move(read));
}

uint64_t tezhip_landing_push(std::unique_ptr<TzLanding> landing, id<MTLCommandBuffer> command) {
    std::shared_ptr<TzLandings> landings = landing->landings;
    uint64_t number;
    {
        std::lock_guard<std::mutex> held(landings->lock);
        number = ++landings->pushed;
        landing->command = command;
        landings->waiting.push_back(std::move(landing));
    }
    void (^land)(void) = ^{ landings->land(number); };
    objc_setAssociatedObject(command, &mark_key, land, OBJC_ASSOCIATION_COPY);
    [command addCompletedHandler:^(id<MTLCommandBuffer>) { land(); }];
    return number;
}

static void release_slot(TzTurns &turns, uint32_t slot) {
    if (turns.retired[slot] && turns.reads[slot] == 0) {
        turns.retired[slot] = false;
        turns.free.push_back(slot);
    }
}

// A read's values, written where they go. A sample not there yet (zero, or no later than the work completed before it was
// asked for: its slot's last use) is read again, every 50 us for up to 10 ms; one lost answers the last value read.
static void land_read(TzLanding::Read &read, bool failed) {
    TzTurns &turns = *read.turns;
    uint64_t *to = reinterpret_cast<uint64_t *>(static_cast<uint8_t *>(read.to.contents) + read.offset);
    const size_t count = read.slots.size();
    for (size_t k = 0; k < count;) {
        if (read.slots[k] < 0) {
            to[k++] = 0;
            continue;
        }
        const uint32_t slot = uint32_t(read.slots[k]);
        size_t run = 1;
        while (k + run < count && read.slots[k + run] == int64_t(slot + run) && (slot + run) % tezhip_samples_each != 0)
            ++run;
        for (uint32_t attempt = 0;; ++attempt) {
            @autoreleasepool {
                NSData *data = [turns.samples[slot / tezhip_samples_each] resolveCounterRange:NSMakeRange(slot % tezhip_samples_each, run)];
                const auto *values = data.length >= run * sizeof(MTLCounterResultTimestamp) ?
                    static_cast<const MTLCounterResultTimestamp *>(data.bytes) : nullptr;
                const bool last = failed || attempt == 200;
                bool landed = true;
                for (size_t j = 0; j < run; ++j) {
                    const uint64_t value = values ? values[j].timestamp : 0;
                    const bool there = value != 0 && value != MTLCounterErrorValue && value > turns.after[slot + j];
                    landed &= there;
                    if (there)
                        turns.last = std::max(turns.last, value);
                    if (there || last)
                        to[k + j] = there ? value : turns.last;
                }
                if (landed || last)
                    break;
            }
            usleep(50);
        }
        k += run;
    }
    for (const int64_t slot : read.slots)
        if (slot >= 0) {
            turns.reads[slot]--;
            release_slot(turns, uint32_t(slot));
        }
}

// Every landing up to `through`, in order: a queue's command buffers complete in order.
void TzLandings::land(uint64_t through) {
    std::lock_guard<std::mutex> held(lock);
    if (done >= through)
        return;
    while (!waiting.empty() && done < through) {
        std::unique_ptr<TzLanding> landing = std::move(waiting.front());
        waiting.pop_front();
        const bool failed = landing->command.status == MTLCommandBufferStatusError;
        for (TzLanding::Read &read : landing->reads)
            land_read(read, failed);
        if (comparable && !failed)
            ended = std::max(ended, uint64_t(landing->command.GPUEndTime * 1e9));
        for (const TzLanding::Retired &retired : landing->retired) {
            retired.turns->retired[retired.slot] = true;
            release_slot(*retired.turns, retired.slot);
        }
        ++done;
    }
    event.signaledValue = done;
}

bool tezhip_landing_marked(id<MTLCommandBuffer> command) { return objc_getAssociatedObject(command, &mark_key) != nil; }
void tezhip_land_completed(id<MTLCommandBuffer> command) {
    void (^land)(void) = objc_getAssociatedObject(command, &mark_key);
    if (land)
        land();
}
