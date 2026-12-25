#include "common.slang"
#include "environment.slang"

[[vk::push_constant]] ConstantBuffer<SkyPushConstants> skyPush;

struct SkyOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
SkyOutput sky_vertex(uint vertexID : SV_VertexID) {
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

// Fixed integer hash so that rotating the environment or crossing a frame
// boundary cannot reseed the stars. All four lanes return values in [0,1).
float4 celestialHash(uint4 key) {
    key ^= key >> 16u;
    key *= 0x7feb352du;
    key ^= key >> 15u;
    key *= 0x846ca68bu;
    key ^= key >> 16u;
    return float4(key >> 8u) * (1.0 / 16777216.0);
}

// Periodic in longitude, evaluated only near the tilted galactic plane.
float stellarNoise(float2 uv, uint period) {
    float2 p = uv * float(period);
    uint2 cell = uint2(floor(p));
    uint next = (cell.x + 1u) & (period - 1u);
    uint x = cell.x & (period - 1u);
    uint4 corners = uint4(x, next, x, next) + cell.y * 4096u + uint4(0u, 0u, 4096u, 4096u);
    float2 t = frac(p);
    t = t * t * (3.0 - 2.0 * t);
    float4 values = celestialHash(corners);
    float2 row = lerp(values.xz, values.yw, t.x);
    return lerp(row.x, row.y, t.y);
}

// Unresolved starlight follows a great circle. Obscuring dust in the same
// plane breaks up the disc. Neither component is an extra scene light.
float stellarDisc(float3 d, float longitude) {
    float latitude = dot(d, normalize(float3(0.29, 0.96, -0.026)));
    if (abs(latitude) > 0.32) return 0.0;
    float2 uv = float2(longitude, 0.5 + latitude * 0.26);
    float broad = stellarNoise(uv, 64u);
    float mid = stellarNoise(uv, 256u);
    float fine = stellarNoise(uv, 1024u);
    float column = broad * 0.39 + mid * 0.33 + fine * 0.28;
    float b = latitude + (column - 0.5) * 0.099;
    float envelope = exp(-130.0 * b * b) + exp(-780.0 * b * b);
    float dust = exp(-2300.0 * b * b) * (0.34 + 0.58 * mid);
    return envelope * (1.0 - dust) * smoothstep(0.25, 0.84, column);
}

float3 stellarRadiance(FrameData frame, float3 d, float2 spherical) {
    // Convolve angular Gaussians with a pixel footprint. Differentiate
    // the continuous ray rather than wrapped longitude, before diverging.
    float pixel = max(length(ddx(d)), length(ddy(d))) * (1480.0 / 6.28318531);
    if (d.y < -0.12) return 0.0;
    float density = saturate(frame.skyZenithStarDensity.w);
    float disc = stellarDisc(d, spherical.x);
    float2 grid = spherical * float2(1480.0, 740.0);
    uint2 cell = uint2(floor(grid));
    uint id = cell.x + 1480u * cell.y;
    float4 random = celestialHash(id + uint4(61441u, 1300021u, 2907211u, 4067231u));
    float2 local = frac(grid) - 0.5 - (random.zw - 0.5) * 0.18;
    float cosLatitude = length(d.xz);
    local.x *= max(cosLatitude, 0.75);
    float luminosity = random.y * random.y * random.y;
    float sigma = lerp(0.067, 0.124, luminosity);
    float variance = sigma * sigma + 0.32 * pixel * pixel;
    float point = exp(-0.5 * dot(local, local) / variance) * (sigma * sigma / variance);
    float coverage = density * (1.0 + 3.5 * disc) * cosLatitude;
    float visible = 1.0 - smoothstep(coverage * 0.7, coverage * 1.3 + 1e-7, random.x);
    float star = visible * point * (0.37 + 1.72 * luminosity);
    float3 unresolved = min(density, 0.04) * disc * float3(2.45, 3.65, 5.1);
    return frame.skyStarColor.rgb * (star + unresolved) * smoothstep(-0.12, 0.066, d.y);
}

float3 skyPointGlow(FrameData frame, float3 direction) {
    if (frame.renderFlags.y == 0) return 0.0;
    float3 glow = 0.0;
    [loop]
    for (uint i = 0; i < frame.pointLightCount; ++i) {
        PointLightData light = frame.pointLights[i];
        float radius = light.glowRadius.x;
        if (radius <= 0.0) continue;
        float3 cameraToLight = light.positionRange.xyz - frame.cameraPosition.xyz;
        float lightDepth = dot(cameraToLight, direction);
        if (lightDepth <= 0.0) continue;
        float closestDistance = length(cameraToLight - direction * lightDepth);
        float radialDistance = closestDistance / radius;
        float falloff = exp(-2.4 * radialDistance * radialDistance) / (1.0 + lightDepth * 0.025);
        float strength = min(max(light.colorIntensity.w, 0.0) * 0.02, 0.85);
        glow += light.colorIntensity.rgb * strength * falloff;
    }
    return glow;
}

[shader("fragment")]
float4 sky_fragment(SkyOutput input) : SV_Target0 {
    FrameData frame = *skyPush.frame;
    float2 ndc = float2(input.uv.x * 2.0 - 1.0, 1.0 - input.uv.y * 2.0);
    float3 direction = normalize(frame.skyForwardFogDensity.xyz
        + frame.skyRightTanHalfFov.xyz * ndc.x * frame.skyRightTanHalfFov.w * frame.skyUpAspect.w
        + frame.skyUpAspect.xyz * ndc.y * frame.skyRightTanHalfFov.w);

    float3 environmentDirection = rotateEnvironmentY(direction, -frame.iblParameters.y);
    float3 color;
    if (frame.skyTexture.x != 0xffffffffu) {
        float3 textureDirection = normalize(mul(frame.skyRotation, float4(direction, 0.0)).xyz);
        float2 uv = float2(atan2(textureDirection.x, textureDirection.z) * 0.15915494 + 0.5,
                           0.5 - asin(clamp(textureDirection.y, -1.0, 1.0)) * 0.31830989);
        float2 uvDx = ddx(uv);
        float2 uvDy = ddy(uv);
        // Longitude is periodic; remove only its whole-turn discontinuity
        // before selecting a mip level across the repeat seam.
        uvDx.x -= round(uvDx.x);
        uvDy.x -= round(uvDy.x);
        color = kTextures2D[NonUniformResourceIndex(frame.skyTexture.x)].SampleGrad(
            kSamplers[NonUniformResourceIndex(frame.skyTexture.y)], uv, uvDx, uvDy).rgb *
            frame.skyTint.rgb;
    } else {
        color = proceduralSky(frame, environmentDirection);
        float2 spherical = float2(atan2(environmentDirection.z, environmentDirection.x) * 0.15915494 + 0.5,
                                  asin(clamp(environmentDirection.y, -1.0, 1.0)) * 0.31830989 + 0.5);
        if (frame.skyZenithStarDensity.w > 0.0) {
            color += stellarRadiance(frame, environmentDirection, spherical);
        }
    }
    color += skyPointGlow(frame, direction);

    if (frame.renderFlags.z != 0) {
        float density = frame.skyForwardFogDensity.w;
        float upper = max(direction.y, 0.0);
        float amount = 1.0 - exp(-density * 68.0 / (1.0 + 370.0 * upper * upper));
        color = lerp(color, hazeRadiance(frame, direction, amount), amount);
    }
    // The renderFrame path leaves exposure/tone mapping and display encoding to post.
    return float4(max(color, 0.0), 1.0);
}
