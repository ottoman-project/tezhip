// tests/d3d11/switches.c's shaders, compiled with vkd3d-compiler 2.1 (tests/d3d11/switches.sh). They differ in which sets they
// read: constant buffers (none, one, two, nine) and textures (none, one, two) in each stage.
cbuffer A : register(b0) { float4 a; };
cbuffer B : register(b1) { float4 b; };
cbuffer C2 : register(b2) { float4 c2; };
cbuffer C3 : register(b3) { float4 c3; };
cbuffer C4 : register(b4) { float4 c4; };
cbuffer C5 : register(b5) { float4 c5; };
cbuffer C6 : register(b6) { float4 c6; };
cbuffer C7 : register(b7) { float4 c7; };
cbuffer C8 : register(b8) { float4 c8; };
Texture2D<float4> first : register(t0);
Texture2D<float4> second : register(t1);

// Which cell: a vertex buffer's, moved by nothing, one constant buffer, two, or a texel.
float4 vs_plain(float2 p : POSITION) : SV_Position { return float4(p, 0, 1); }
float4 vs_moved(float2 p : POSITION) : SV_Position { return float4(p + a.xy, 0, 1); }
float4 vs_twice(float2 p : POSITION) : SV_Position { return float4(p + a.xy + b.xy, 0, 1); }
float4 vs_fetch(float2 p : POSITION) : SV_Position { return float4(p + first.Load(int3(0, 0, 0)).xy, 0, 1); }

float4 ps_texture() : SV_Target { return first.Load(int3(0, 0, 0)); }
float4 ps_constant() : SV_Target { return a; }
float4 ps_tinted() : SV_Target { return first.Load(int3(0, 0, 0)) + a; }
float4 ps_twice() : SV_Target { return first.Load(int3(0, 0, 0)) + a + b; }
float4 ps_pair() : SV_Target { return first.Load(int3(0, 0, 0)) + second.Load(int3(0, 0, 0)) + b; }
float4 ps_many() : SV_Target { return a + b + c2 + c3 + c4 + c5 + c6 + c7 + c8; }
