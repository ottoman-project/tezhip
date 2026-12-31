/* Tezhip's D3D12 sample gate: WinPixEventRuntime's markers, which the samples place around their
 * work, mark nothing here. */
#ifndef TEZHIP_SAMPLES_PIX3_H
#define TEZHIP_SAMPLES_PIX3_H
#define PIXBeginEvent(...) ((void)0)
#define PIXEndEvent(...) ((void)0)
#define PIXSetMarker(...) ((void)0)
#define PIX_COLOR(r, g, b) ((UINT64)0)
#define PIX_COLOR_DEFAULT ((UINT64)0)
#define PIX_COLOR_INDEX(i) ((UINT64)(i))
#endif
