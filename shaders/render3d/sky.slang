struct FrameData {
    float4x4 viewProjection;
    float4x4 lightViewProjection;
    float4 cameraPosition;
    float4 ambientColor;
    float4 directionalDirectionIntensity;
    float4 directionalColor;
    float4 pointPositionRange[4];
    float4 pointColorIntensity[4];
    float4 pointGlowRadius;
    uint pointLightCount;
    uint shadowTexture;
    uint linearSampler;
    uint shadowMapSize;
    float4 environmentZenith;
    float4 environmentHorizon;
    float4 environmentFogDensity;
    float4 skyRightTanHalfFov;
    float4 skyUpAspect;
    float4 skyForwardFogDensity;
    float4 skyZenithStarDensity;
    float4 skyHorizonStarScale;
    float4 skyStarColor;
    float4 skyFogColor;
};

struct SkyPushConstants {
    FrameData* frame;
};
[[vk::push_constant]] ConstantBuffer<SkyPushConstants> skyPush;

struct SkyOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
SkyOutput skyVertexMain(uint vertexID : SV_VertexID) {
    float2 positions[3] = {
        float2(-1.0, -1.0),
        float2(3.0, -1.0),
        float2(-1.0, 3.0)
    };
    SkyOutput output;
    float2 position = positions[vertexID];
    output.position = float4(position, 1.0, 1.0);
    output.uv = position * 0.5 + 0.5;
    return output;
}

float hash21(float2 point) {
    return frac(sin(dot(point, float2(127.1, 311.7))) * 43758.5453);
}

[shader("fragment")]
float4 skyFragmentMain(SkyOutput input) : SV_Target0 {
    FrameData frame = *skyPush.frame;
    float2 ndc = float2(input.uv.x * 2.0 - 1.0, 1.0 - input.uv.y * 2.0);
    float3 direction = normalize(frame.skyForwardFogDensity.xyz
        + frame.skyRightTanHalfFov.xyz * ndc.x * frame.skyRightTanHalfFov.w * frame.skyUpAspect.w
        + frame.skyUpAspect.xyz * ndc.y * frame.skyRightTanHalfFov.w);

    // Blend toward the atmospheric band by angular distance from the actual horizon.
    float horizonBand = exp(-abs(direction.y) * 5.5);
    float3 color = lerp(frame.skyZenithStarDensity.rgb, frame.skyHorizonStarScale.rgb, horizonBand);

    float2 spherical = float2(atan2(direction.z, direction.x) * 0.15915494 + 0.5,
                              asin(clamp(direction.y, -1.0, 1.0)) * 0.31830989 + 0.5);
    float2 starGrid = spherical * float2(1100.0, 550.0);
    float2 cell = floor(starGrid);
    float2 local = frac(starGrid) - 0.5;
    float seed = hash21(cell);
    float size = lerp(0.035, 0.16, hash21(cell + 31.0));
    float point = 1.0 - smoothstep(size * 0.45, size, length(local));
    float star = step(1.0 - frame.skyZenithStarDensity.w, seed) * point;
    color += frame.skyStarColor.rgb * star;

    // The sky is at infinity, so there is no opaque surface in front of these lights.
    for (uint i = 0; i < min(frame.pointLightCount, 4u); ++i) {
        float radius = frame.pointGlowRadius[i];
        if (radius <= 0.0) continue;
        float3 cameraToLight = frame.pointPositionRange[i].xyz - frame.cameraPosition.xyz;
        float lightDepth = dot(cameraToLight, direction);
        if (lightDepth <= 0.0) continue;
        float closestDistance = length(cameraToLight - direction * lightDepth);
        float radialDistance = closestDistance / radius;
        float falloff = exp(-2.4 * radialDistance * radialDistance) / (1.0 + lightDepth * 0.025);
        float strength = min(max(frame.pointColorIntensity[i].w, 0.0) * 0.02, 0.85);
        color += frame.pointColorIntensity[i].rgb * strength * falloff;
    }

    float horizonFog = exp(-abs(direction.y) * 12.0) * saturate(frame.skyForwardFogDensity.w * 14.0);
    color = lerp(color, frame.skyFogColor.rgb, horizonFog * 0.38);
    color = color / (color + 1.0);
    color = pow(max(color, 0.0), 1.0 / 2.2);
    return float4(color, 1.0);
}
