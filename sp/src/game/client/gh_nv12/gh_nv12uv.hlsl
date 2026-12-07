// -ghrender: the frame's chroma, U V U V a texel in memory order: two 2x2 blocks of pixels
// (BT.709, 16..240). Drawn by gh_demo_render.h (ReadNv12) through the engine's screenspace_general.
sampler Frame : register(s0);
// Texels across the target, texel rows of this pass, 1/frame width, 1/frame height.
float4 Size : register(c0);

static const float3 U = float3(-0.114572, -0.385428, 0.5) * (224.0 / 255.0 / 4.0);
static const float3 V = float3(0.5, -0.454153, -0.045847) * (224.0 / 255.0 / 4.0);

float3 Block(float2 uv)
{
    return tex2D(Frame, uv).rgb + tex2D(Frame, uv + float2(Size.z, 0)).rgb
        + tex2D(Frame, uv + float2(0, Size.w)).rgb + tex2D(Frame, uv + Size.zw).rgb;
}

// No byte of the answer is 0: screenspace_general's alpha test would drop the texel.
float4 main(float2 at : TEXCOORD0) : COLOR
{
    // This texel's column and row: floor() holds whichever half-pixel rule the card has.
    float2 cell = floor(at * Size.xy);
    float2 uv = float2(cell.x * 4.0 + 0.5, cell.y * 2.0 + 0.5) * Size.zw;
    float3 a = Block(uv), b = Block(uv + float2(Size.z * 2.0, 0));
    float4 c;
    c.b = dot(a, U);
    c.g = dot(a, V);
    c.r = dot(b, U);
    c.a = dot(b, V);
    return c + 128.0 / 255.0;
}
