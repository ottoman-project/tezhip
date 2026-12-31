// The effect tests/d3d10/effects.c reads (fx_4_0, compiled by shaders.sh and wrapped by fx10.py): numeric variables of
// each class with defaults, a string, views, a sampler, a shader variable and an inline shader, states, and a technique
// the test draws with.
cbuffer frame
{
    float4 tint = { 0.5, 0.25, 1.0, 1.0 };
    float2x3 spread = { 1, 2, 3, 4, 5, 6 };
    row_major float2x2 turn = { 1, 2, 3, 4 };
    int count = 3;
    bool flags[2] = { true, false };
}
float scale = 2.0;
string label = "tile";
Texture2D image;
Texture2D layers[3];
RenderTargetView target;
SamplerState point_sampler { Filter = MIN_MAG_MIP_POINT; };
RasterizerState no_cull { CullMode = NONE; };
BlendState add_blend { BlendEnable[0] = TRUE; SrcBlend = ONE; DestBlend = ONE; };
DepthStencilState no_depth { DepthEnable = FALSE; };

float4 vs(float4 position : POSITION) : SV_POSITION { return position * scale; }
float4 ps(float4 position : SV_POSITION) : SV_TARGET { return tint * image.Sample(point_sampler, position.xy) + count; }

VertexShader drawing = CompileShader(vs_4_0, vs());

technique10 draw < string purpose = "tests"; >
{
    pass p0
    {
        SetVertexShader(drawing);
        SetPixelShader(CompileShader(ps_4_0, ps()));
        SetGeometryShader(NULL);
    }
}

float4 vs_plain(float4 position : POSITION) : SV_POSITION { return position; }
float4 ps_solid(float4 position : SV_POSITION) : SV_TARGET { return tint; }

technique10 solid
{
    pass p0
    {
        SetVertexShader(CompileShader(vs_4_0, vs_plain()));
        SetPixelShader(CompileShader(ps_4_0, ps_solid()));
        SetGeometryShader(NULL);
        SetRasterizerState(no_cull);
        SetDepthStencilState(no_depth, 3);
        SetBlendState(NULL, float4(0.5, 0.5, 0.5, 0.5), 0xffffffff);
    }
}
