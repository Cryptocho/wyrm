struct IncompleteEffectPush
{
    uint textureId;
};

[[vk::push_constant]] IncompleteEffectPush incompletePush;

float4 fragmentMain() : SV_Target0
{
    return float4(float(incompletePush.textureId) / 255.0, 0.0, 0.0, 1.0);
}
