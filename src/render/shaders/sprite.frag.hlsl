// Samples the atlas and multiplies by the instance colour. SDL_GPU binding for the
// fragment stage: texture and sampler in (t0, s0, space2) = set 2, binding 0 in SPIR-V, where
// SDL expects a combined sampler.

[[vk::combinedImageSampler]] [[vk::binding(0, 2)]]
Texture2D<float4> atlas : register(t0, space2);
[[vk::combinedImageSampler]] [[vk::binding(0, 2)]]
SamplerState atlas_sampler : register(s0, space2);

// The same inputs, in the same order, as the vertex output (SV_Position included):
// Direct3D 12 requires the fragment's input signature to match the vertex's output
// signature register by register; without SV_Position, creating the pipeline fails with
// E_INVALIDARG (Vulkan, which links by location, tolerates it).
struct Input
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] float4 color : TEXCOORD1;
};

float4 main(Input input) : SV_Target0
{
    return atlas.Sample(atlas_sampler, input.uv) * input.color;
}
