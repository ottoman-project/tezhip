cbuffer Params : register(b0) {
    double base_val;
    double scale_val;
};

ByteAddressBuffer input_buf : register(t0);
RWByteAddressBuffer output_buf : register(u0);

[numthreads(32, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    uint lane = tid.x;
    uint lo = input_buf.Load(lane * 8u);
    uint hi = input_buf.Load(lane * 8u + 4u);
    double v = asdouble(lo, hi);
    double acc = mad(v, scale_val, base_val);
    double sum = WaveActiveSum(acc);
    double diff = abs(sum - acc);
    uint alo, ahi, slo, shi, dlo, dhi;
    asuint(acc, alo, ahi);
    asuint(sum, slo, shi);
    asuint(diff, dlo, dhi);
    uint base_off = lane * 24u;
    output_buf.Store2(base_off, uint2(alo, ahi));
    output_buf.Store2(base_off + 8u, uint2(slo, shi));
    output_buf.Store2(base_off + 16u, uint2(dlo, dhi));
}
