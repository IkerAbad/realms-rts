// Instanced quads: each instance is a sprite; the 6 vertices of the quad come from
// SV_VertexID, with no vertex buffer. SDL_GPU binding conventions (SDL_gpu.h,
// SDL_CreateGPUShader): vertex uniforms in (b0, space1) = set 1 in SPIR-V;
// attributes with TEXCOORD0..N semantics and the same location in SPIR-V.

cbuffer ViewUniforms : register(b0, space1)
{
    float2 screen_size;  // pixels of the window
    float2 unused;
};

struct Input
{
    [[vk::location(0)]] float2 pos : TEXCOORD0;    // top-left corner, pixels
    [[vk::location(1)]] float2 size : TEXCOORD1;   // pixels
    [[vk::location(2)]] float4 uv : TEXCOORD2;     // u0, v0, u1, v1 normalised
    [[vk::location(3)]] float4 color : TEXCOORD3;  // normalised RGBA, multiplies the texel
    uint vertex_id : SV_VertexID;
};

struct Output
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] float4 color : TEXCOORD1;
};

static const float2 kCorners[6] = {
    float2(0.0, 0.0), float2(1.0, 0.0), float2(0.0, 1.0),
    float2(0.0, 1.0), float2(1.0, 0.0), float2(1.0, 1.0),
};

Output main(Input input)
{
    const float2 k = kCorners[input.vertex_id];
    const float2 p = input.pos + input.size * k;
    Output output;
    // SDL_GPU uses NDC with +Y up on every backend (it converts on Vulkan).
    output.position = float4(p.x / screen_size.x * 2.0 - 1.0, 1.0 - p.y / screen_size.y * 2.0, 0.0, 1.0);
    output.uv = lerp(input.uv.xy, input.uv.zw, k);
    output.color = input.color;
    return output;
}
