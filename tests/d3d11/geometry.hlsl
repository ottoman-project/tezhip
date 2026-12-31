// tests/d3d11/geometry.c's shaders, compiled with vkd3d-compiler 2.1 (tests/d3d11/geometry.sh).

// Positions shifted by the vertex stage's constant buffer's xy, red and green its zw.
cbuffer VertexConstants : register(b0) { float4 shift; };

struct Varyings {
    float4 position : SV_Position;
    float4 color : COLOR;
};

Varyings vs_main(float2 position : POSITION) {
    Varyings o;
    o.position = float4(position + shift.xy, 0, 1);
    o.color = float4(shift.zw, 0, 1);
    return o;
}

struct Outputs {
    float4 position : SV_Position;
    float4 color : COLOR;
    uint viewport : SV_ViewportArrayIndex;
    uint layer : SV_RenderTargetArrayIndex;
};

// Each triangle as it is, blue the geometry stage's constant buffer's x, to viewport and layer 0.
cbuffer GeometryConstants : register(b1) { float4 tint; };

[maxvertexcount(3)]
void gs_pass(triangle Varyings v[3], inout TriangleStream<Outputs> stream) {
    for (uint i = 0; i < 3; ++i) {
        Outputs o;
        o.position = v[i].position;
        o.color = float4(v[i].color.xy, tint.x, 1);
        o.viewport = 0;
        o.layer = 0;
        stream.Append(o);
    }
}

// Each triangle twice: to viewport and layer 0, then 1, blue the copy's number.
[maxvertexcount(6)]
void gs_twice(triangle Varyings v[3], inout TriangleStream<Outputs> stream) {
    for (uint k = 0; k < 2; ++k) {
        for (uint i = 0; i < 3; ++i) {
            Outputs o;
            o.position = v[i].position;
            o.color = float4(v[i].color.xy, k, 1);
            o.viewport = k;
            o.layer = k;
            stream.Append(o);
        }
        stream.RestartStrip();
    }
}

// The colour; alpha 2 + the viewport index + 4 * the layer.
float4 ps_main(Outputs i) : SV_Target { return float4(i.color.xyz, 2 + i.viewport + 4 * i.layer); }

// Tessellation of triangle patches into one triangle each (factors 1), the domain stage reading
// its constant buffer (b2) into blue.
struct Factors {
    float edges[3] : SV_TessFactor;
    float inside : SV_InsideTessFactor;
};

Factors hs_factors(InputPatch<Varyings, 3> patch) {
    Factors f;
    f.edges[0] = 1;
    f.edges[1] = 1;
    f.edges[2] = 1;
    f.inside = 1;
    return f;
}

[domain("tri")]
[partitioning("integer")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(3)]
[patchconstantfunc("hs_factors")]
Varyings hs_main(InputPatch<Varyings, 3> patch, uint i : SV_OutputControlPointID) { return patch[i]; }

cbuffer DomainConstants : register(b2) { float4 domain_tint; };

[domain("tri")]
Varyings ds_main(Factors f, float3 uvw : SV_DomainLocation, const OutputPatch<Varyings, 3> patch) {
    Varyings o;
    o.position = patch[0].position * uvw.x + patch[1].position * uvw.y + patch[2].position * uvw.z;
    o.color = float4(patch[0].color.xy, domain_tint.x, 1);
    return o;
}

// The pixel stage of draws without a geometry stage.
float4 ps_plain(Varyings i) : SV_Target { return float4(i.color.xyz, 2); }

// Each triangle twice, to viewports 0 and 1 alone (no layer), and the pixel stage reading the
// viewport index alone, as X2's multiple_viewports draws.
struct ViewportOutputs {
    float4 position : SV_Position;
    uint viewport : SV_ViewportArrayIndex;
};

[maxvertexcount(6)]
void gs_viewports(triangle Varyings v[3], inout TriangleStream<ViewportOutputs> stream) {
    for (uint k = 0; k < 2; ++k) {
        for (uint i = 0; i < 3; ++i) {
            ViewportOutputs o;
            o.position = v[i].position;
            o.viewport = k;
            stream.Append(o);
        }
        stream.RestartStrip();
    }
}

float4 ps_viewport(float4 position : SV_Position, uint viewport : SV_ViewportArrayIndex) : SV_Target { return float4(viewport, 3, 0, 1); }

// A vertex stage choosing its layer, which only geometry stages may (Tezhip reports no
// VPAndRTArrayIndexFromAnyShaderFeedingRasterizer).
struct LayerOutputs {
    float4 position : SV_Position;
    uint layer : SV_RenderTargetArrayIndex;
};

LayerOutputs vs_layer(float2 position : POSITION) {
    LayerOutputs o;
    o.position = float4(position, 0, 1);
    o.layer = 1;
    return o;
}

// Quad patches (the strip's four vertices), as X2's quad_tessellation draws them: the hull stage's
// factors from its constant buffer (b3), or 1; one clockwise triangle pair each.
cbuffer HullConstants : register(b3) { float4 quad_edges; float2 quad_inside; };

struct QuadFactors {
    float edges[4] : SV_TessFactor;
    float inside[2] : SV_InsideTessFactor;
};

QuadFactors quad_factors(InputPatch<Varyings, 4> patch) {
    QuadFactors f;
    f.edges[0] = quad_edges.x;
    f.edges[1] = quad_edges.y;
    f.edges[2] = quad_edges.z;
    f.edges[3] = quad_edges.w;
    f.inside[0] = quad_inside.x;
    f.inside[1] = quad_inside.y;
    return f;
}

QuadFactors quad_ones(InputPatch<Varyings, 4> patch) {
    QuadFactors f;
    f.edges[0] = 1;
    f.edges[1] = 1;
    f.edges[2] = 1;
    f.edges[3] = 1;
    f.inside[0] = 1;
    f.inside[1] = 1;
    return f;
}

[domain("quad")]
[partitioning("integer")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(4)]
[patchconstantfunc("quad_factors")]
Varyings hs_quad(InputPatch<Varyings, 4> patch, uint i : SV_OutputControlPointID) { return patch[i]; }

[domain("quad")]
[partitioning("integer")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(4)]
[patchconstantfunc("quad_ones")]
Varyings hs_quad_ones(InputPatch<Varyings, 4> patch, uint i : SV_OutputControlPointID) { return patch[i]; }

[domain("quad")]
Varyings ds_quad(QuadFactors f, float2 uv : SV_DomainLocation, const OutputPatch<Varyings, 4> patch) {
    Varyings o;
    float4 a = lerp(patch[0].position, patch[1].position, uv.x);
    float4 b = lerp(patch[2].position, patch[3].position, uv.x);
    o.position = lerp(a, b, uv.y);
    o.color = float4(patch[0].color.xy, domain_tint.x, 1);
    return o;
}
