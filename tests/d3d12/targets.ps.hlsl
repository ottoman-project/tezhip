// Two render targets: the rectangle's color, and its depth as a float.
cbuffer rectangle : register(b0)
{
    float x0;
    float x1;
    float z;
    float unused;
    float4 color;
};

void main(float4 position : SV_Position, out float4 color0 : SV_Target0, out float depth1 : SV_Target1)
{
    color0 = color;
    depth1 = z;
}
