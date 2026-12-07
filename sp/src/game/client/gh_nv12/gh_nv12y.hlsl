// -ghrender: the frame's luma, four pixels a texel in memory order (BT.709, 16..235).
// Drawn by gh_demo_render.h (ReadNv12) through the engine's screenspace_general.
sampler Frame : register(s0);
// Texels across the target, texel rows of this pass, 1/frame width, 1/frame height.
float4 Size : register(c0);

static const float3 Y = float3(0.2126, 0.7152, 0.0722) * (219.0 / 255.0);

// No byte of the answer is 0: screenspace_general's alpha test would drop the texel.
float4 main(float2 at : TEXCOORD0) : COLOR
{
    // This texel's column and row: floor() holds whichever half-pixel rule the card has.
    float2 cell = floor(at * Size.xy);
    float2 uv = float2(cell.x * 4.0 + 0.5, cell.y + 0.5) * Size.zw;
    float4 y;
    y.b = dot(tex2D(Frame, uv).rgb, Y);
    y.g = dot(tex2D(Frame, uv + float2(Size.z, 0)).rgb, Y);
    y.r = dot(tex2D(Frame, uv + float2(Size.z * 2.0, 0)).rgb, Y);
    y.a = dot(tex2D(Frame, uv + float2(Size.z * 3.0, 0)).rgb, Y);
    return y + 16.0 / 255.0;
}
