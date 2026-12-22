struct LegacyPushConstants
{
    uint textureId;
    uint samplerId;
    float2 extent;
};

[[vk::push_constant]] LegacyPushConstants legacyPush;
[[vk::binding(0, 0)]] Texture2D legacyTextures[];
[[vk::binding(1, 0)]] SamplerState legacySamplers[];

struct LegacyFragmentInput
{
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] float4 tint : COLOR0;
};

float4 fragmentMain(LegacyFragmentInput input) : SV_Target0
{
    float4 sampled = legacyTextures[legacyPush.textureId].Sample(
        legacySamplers[legacyPush.samplerId], input.uv);
    float alpha = sampled.a * input.tint.a;
    return float4(sampled.rgb * input.tint.rgb * alpha, alpha);
}
