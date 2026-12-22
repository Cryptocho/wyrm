#include "render2d/effect.slang"

[[vk::binding(0, 2)]] Texture2D overlay;
[[vk::binding(1, 2)]] SamplerState overlaySampler;

float4 fragmentMain(WyrmRender2dEffectInput input) : SV_Target0
{
    float4 sprite = wyrmRender2dSampleSprite(input);
    float4 additional = wyrmRender2dSampleAdditional(input.uv);
    float parameter = wyrmRender2dParameter(0);
    return sprite * parameter + additional + overlay.Sample(overlaySampler, input.uv);
}
