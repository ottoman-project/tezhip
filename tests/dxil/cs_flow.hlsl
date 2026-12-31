// A compute shader whose DXIL has loops, a continue, a switch, phis and an early return
// (tests/dxil/main.yugo; compiled by tests/suites/build_dxc.py's DXC:
// dxc -T cs_6_0 -E main -Qstrip_reflect -Qstrip_debug cs_flow.hlsl -Fo cs_flow.dxil).
RWStructuredBuffer<uint> output : register(u0);
cbuffer constants : register(b0) { uint count; uint mode; };

[numthreads(8, 1, 1)]
void main(uint id : SV_DispatchThreadID)
{
    uint total = 0;
    for (uint i = 0; i < count; ++i)
    {
        if ((i & mode) != 0)
            continue;
        switch (i % 3)
        {
            case 0: total += i; break;
            case 1: total ^= id; break;
            default:
                if (total > 100)
                {
                    output[id] = total;
                    return;
                }
                break;
        }
    }
    output[id] = total;
}
