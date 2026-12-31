// SV_Position in pixel shaders that run once a sample (tests/d3d11/centres.c): the pixel's centre, unless the position
// is sample-interpolated. Each writes |frac(position.xy) - 0.5| and its sample index.

float4 vs_main(uint id : SV_VertexID) : SV_Position { return float4(id == 2 ? 3.0 : -1.0, id == 1 ? 3.0 : -1.0, 0.5, 1); }

float4 ps_centre(float4 pos : SV_Position, uint s : SV_SampleIndex) : SV_Target { return float4(abs(frac(pos.xy) - 0.5), s, 1); }

float4 ps_centroid(centroid float4 pos : SV_Position, uint s : SV_SampleIndex) : SV_Target { return float4(abs(frac(pos.xy) - 0.5), s, 1); }

// centres.sh makes ps_sample from ps_centre (sample_position.py): `sample float4 pos : SV_Position`, which vkd3d-compiler
// does not take.
