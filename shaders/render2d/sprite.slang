#include "render2d/effect.slang"

struct SpriteVertexInput
{
    [[vk::location(0)]] float2 position : POSITION;
    [[vk::location(1)]] float2 uv : TEXCOORD0;
    [[vk::location(2)]] float4 tint : COLOR0;
};

struct SpriteVertexOutput
{
    float4 svPosition : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] float4 tint : COLOR0;
};

[shader("vertex")]
SpriteVertexOutput vertexMain(SpriteVertexInput input)
{
    SpriteVertexOutput output;
    float2 ndc = float2(input.position.x * (2.0 / wyrmRender2dPush.extent.x) - 1.0,
                        1.0 - input.position.y * (2.0 / wyrmRender2dPush.extent.y));
    output.svPosition = float4(ndc, 0.0, 1.0);
    output.uv = input.uv;
    output.tint = input.tint;
    return output;
}

[shader("fragment")]
float4 fragmentMain(SpriteVertexOutput input) : SV_Target0
{
    WyrmRender2dEffectInput effectInput;
    effectInput.uv = input.uv;
    effectInput.tint = input.tint;
    return wyrmRender2dSampleSprite(effectInput);
}
