// Tezhip's D3D12 sample gate (tests/samples/README.md, "D3D12"): Tezhip signals the samples' fence
// and frame-latency events through the runtime's SetEvent (tests/samples/compat/runtime.cpp),
// set once libtezhip_d3d12 and libtezhip_dxgi are loaded.
#include <tezhip/d3d12.h>

extern "C" HRESULT tezhip_samples_signal_event(HANDLE handle);

namespace {
struct Signals {
    Signals() {
        tezhip_d3d12_set_event_signal(tezhip_samples_signal_event);
        tezhip_dxgi_set_event_signal(tezhip_samples_signal_event);
    }
} signals;
}  // namespace
