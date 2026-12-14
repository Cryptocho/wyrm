struct PushConstants
{
    uint textureId;
    uint samplerId;
    float2 extent;
};

[[vk::push_constant]] PushConstants pc;
[[vk::binding(0, 0)]] Texture2D kTextures2D[];
[[vk::binding(1, 0)]] SamplerState kSamplers[];

struct SpriteVertexInput
{
    [[vk::location(0)]] float2 position : POSITION;
    [[vk::location(1)]] float2 uv : TEXCOORD0;
    [[vk::location(2)]] float4 tint : COLOR0;
};

struct SpriteVertexOutput
{
    float4 svPosition : SV_Position;
    float2 uv : TEXCOORD0;
    float4 tint : COLOR0;
};

[shader("vertex")]
SpriteVertexOutput vertexMain(SpriteVertexInput input)
{
    SpriteVertexOutput output;
    float2 ndc = float2(input.position.x * (2.0 / pc.extent.x) - 1.0,
                        1.0 - input.position.y * (2.0 / pc.extent.y));
    output.svPosition = float4(ndc, 0.0, 1.0);
    output.uv = input.uv;
    output.tint = input.tint;
    return output;
}

[shader("fragment")]
float4 fragmentMain(SpriteVertexOutput input) : SV_Target0
{
    // Push constants select one texture/sampler pair for the entire draw run.
    float4 sampled = kTextures2D[pc.textureId].Sample(kSamplers[pc.samplerId], input.uv);
    float sourceAlpha = sampled.a * input.tint.a;
    float3 premultipliedRgb = sampled.rgb * input.tint.rgb * sourceAlpha;
    return float4(premultipliedRgb, sourceAlpha);
}
