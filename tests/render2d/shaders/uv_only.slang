struct UvOnlyInput
{
    [[vk::location(0)]] float2 uv : TEXCOORD0;
};

float4 fragmentMain(UvOnlyInput input) : SV_Target0
{
    return float4(input.uv, 0.0, 1.0);
}
