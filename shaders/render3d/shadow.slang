// Requires common.slang to define FrameData and kTextures2D.
// DirectionalLight.direction points along the rays; L points toward the source.

uint shadowCascadeForPosition(FrameData frame, float3 worldPosition) {
    uint count = clamp(frame.cascadeCount, 1u, 4u);
    if (count == 1u) return 0u;
    float viewDistance = dot(worldPosition - frame.cameraPosition.xyz, frame.skyForwardFogDensity.xyz);
    [unroll]
    for (uint cascade = 0u; cascade < 3u; ++cascade) {
        if (cascade + 1u >= count) break;
        if (viewDistance <= frame.cascadeSplits[cascade]) return cascade;
    }
    return count - 1u;
}

float shadowPcf(FrameData frame, float3 worldPosition, float receiverBias) {
    uint cascade = shadowCascadeForPosition(frame, worldPosition);
    uint textureId = frame.shadowTextureIds[cascade];
    if (textureId == 0xffffffffu || frame.shadowMapSize == 0u) return 1.0;
    float4 shadowPosition = mul(frame.lightViewProjection[cascade], float4(worldPosition, 1.0));
    if (shadowPosition.w <= 1e-6) return 1.0;
    float3 projected = shadowPosition.xyz / shadowPosition.w;
    float2 uv = projected.xy * 0.5 + 0.5;
    if (any(uv < 0.0) || any(uv >= 1.0) || projected.z < 0.0 || projected.z > 1.0) return 1.0;

    uint size = max(frame.shadowMapSize, 1u);
    int2 center = int2(floor(uv * float(size)));
    float receiver = projected.z - receiverBias;
    float lit = 0.0;
    [unroll]
    for (int y = -1; y <= 1; ++y) {
        [unroll]
        for (int x = -1; x <= 1; ++x) {
            int2 pixel = center + int2(x, y);
            // Treat PCF taps beyond the map as lit instead of repeating an edge blocker.
            if (any(pixel < 0) || any(pixel >= int(size))) {
                lit += 1.0;
                continue;
            }
            float depth = kTextures2D[NonUniformResourceIndex(textureId)].Load(int3(pixel, 0)).r;
            lit += receiver <= depth ? 1.0 : 0.0;
        }
    }
    return lit * (1.0 / 9.0);
}

float surfaceShadowVisibility(FrameData frame, float3 worldPosition, float3 worldNormal) {
    float3 lightDirection = normalize(-frame.directionalDirectionIntensity.xyz);
    float ndotl = saturate(dot(normalize(worldNormal), lightDirection));
    // A small constant floor prevents acne; slope-dependent bias avoids grazing-angle stripes.
    float bias = 0.00012 + 0.00075 * (1.0 - ndotl);
    return shadowPcf(frame, worldPosition, bias);
}

float airShadowVisibility(FrameData frame, float3 worldPosition) {
    // March samples have no surface normal; use a small stable depth-space floor.
    return shadowPcf(frame, worldPosition, 0.00018);
}
