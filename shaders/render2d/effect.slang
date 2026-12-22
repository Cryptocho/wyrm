struct WyrmRender2dPushConstants
{
    uint textureId;
    uint samplerId;
    float2 extent;
    uint additionalTextureId;
    uint additionalSamplerId;
    uint sourcePremultiplied;
    uint additionalPremultiplied;
    float parameters[16];
};

[[vk::push_constant]] WyrmRender2dPushConstants wyrmRender2dPush;
[[vk::binding(0, 0)]] Texture2D wyrmRender2dTextures[];
[[vk::binding(1, 0)]] SamplerState wyrmRender2dSamplers[];

struct WyrmRender2dEffectInput
{
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] float4 tint : COLOR0;
};

// These helpers return premultiplied colors; sprite sampling also applies the draw tint.
float4 wyrmRender2dSampleSprite(WyrmRender2dEffectInput input)
{
    float4 sampled = wyrmRender2dTextures[wyrmRender2dPush.textureId].Sample(
        wyrmRender2dSamplers[wyrmRender2dPush.samplerId], input.uv);
    float alpha = sampled.a * input.tint.a;
    float3 rgb = wyrmRender2dPush.sourcePremultiplied != 0
        ? sampled.rgb * input.tint.rgb * input.tint.a
        : sampled.rgb * input.tint.rgb * alpha;
    return float4(rgb, alpha);
}

float4 wyrmRender2dSampleAdditional(float2 uv)
{
    float4 sampled = wyrmRender2dTextures[wyrmRender2dPush.additionalTextureId].Sample(
        wyrmRender2dSamplers[wyrmRender2dPush.additionalSamplerId], uv);
    float3 rgb = wyrmRender2dPush.additionalPremultiplied != 0
        ? sampled.rgb
        : sampled.rgb * sampled.a;
    return float4(rgb, sampled.a);
}

float wyrmRender2dParameter(uint index)
{
    return wyrmRender2dPush.parameters[index];
}

float4 wyrmRender2dPremultiply(float4 straightColor)
{
    return float4(straightColor.rgb * straightColor.a, straightColor.a);
}

float4 wyrmRender2dTintPremultiplied(float4 color, float4 tint)
{
    return float4(color.rgb * tint.rgb * tint.a, color.a * tint.a);
}
