#include "render2d/effect.slang"

float4 fragmentMain(WyrmRender2dEffectInput input) : SV_Target0
{
    float auxiliaryScale = wyrmRender2dParameter(1);
    if (auxiliaryScale == 0.0)
    {
        return asuint(auxiliaryScale) == 0x80000000u
            ? float4(0.0, 1.0, 0.0, 1.0)
            : float4(1.0, 0.0, 0.0, 1.0);
    }
    return wyrmRender2dSampleSprite(input) * wyrmRender2dParameter(0) +
           wyrmRender2dSampleAdditional(input.uv) * auxiliaryScale;
}
