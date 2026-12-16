#include "common.slang"
#include "environment.slang"

struct BakePush {
    float4 sunDirectionAlpha;
    float2 texelSize;
    uint diffuse;
};
[[vk::push_constant]] ConstantBuffer<BakePush> pc;

static const float kPi = 3.14159265358979323846;
static const uint kSamples = 256u;

// Hammersley sequence in polar coordinates (azimuth, radical inverse).
float2 hammersley(uint i) {
    return float2(2.0 * kPi * (float(i) / kSamples), float(reversebits(i)) * 2.3283064365386963e-10);
}

float3 sampleGgx(float2 xi, float alpha) {
    float cosTheta = sqrt((1.0 - xi.y) / (1.0 + (alpha * alpha - 1.0) * xi.y));
    float sinTheta = sqrt(saturate(1.0 - cosTheta * cosTheta));
    return float3(sinTheta * cos(xi.x), sinTheta * sin(xi.x), cosTheta);
}

float3 sampleCosine(float2 xi) {
    float radius = sqrt(xi.y);
    return float3(radius * cos(xi.x), radius * sin(xi.x), sqrt(1.0 - xi.y));
}

// Convolution is linear: store the tinted response to unit sunlight in
// RGB and the sky's horizon weight in A. Stars only affect the visible sky.
float4 environmentBasis(float3 d) {
    float sunCos = dot(d, pc.sunDirectionAlpha.xyz);
    float3 coolPlane = normalize(float3(-0.68, 0.27, 0.68));
    float warm = asin(clamp(d.y, -1.0, 1.0)) / 0.047;
    float cool = asin(clamp(dot(d, coolPlane), -1.0, 1.0)) / 0.064;
    float disc = acos(clamp(sunCos, 0.0, 1.0)) / 0.035;
    float3 response = float3(1.0, 0.61, 0.32) * exp(-0.5 * warm * warm) * (1.0 + 0.45 * sunCos);
    response += float3(0.34, 0.44, 0.59) * exp(-0.5 * cool * cool) * smoothstep(-0.55, 0.15, d.y);
    response += exp(-0.5 * disc * disc);
    return float4(response, horizonProfile(d.y));
}

[shader("fragment")]
float4 probe_fragment(float4 position : SV_Position) : SV_Target0 {
    float2 angles = (position.xy * pc.texelSize - 0.5) * float2(2.0 * kPi, kPi);
    float3 normal = float3(cos(angles.y) * cos(angles.x), sin(angles.y), cos(angles.y) * sin(angles.x));
    float alpha = pc.sunDirectionAlpha.w;
    if (pc.diffuse == 0u && alpha == 0.0) return environmentBasis(normalize(normal));

    float3 up = abs(normal.y) < 0.999 ? float3(0, 1, 0) : float3(1, 0, 0);
    float3 tangent = normalize(cross(up, normal));
    float3 bitangent = cross(normal, tangent);
    float4 sum = 0.0;
    float weight = 0.0;
    for (uint i = 0; i < kSamples; ++i) {
        float2 xi = hammersley(i);
        float3 local = pc.diffuse != 0u ? sampleCosine(xi) : sampleGgx(xi, alpha);
        float3 direction = normalize(tangent * local.x + bitangent * local.y + normal * local.z);
        // Cosine sampling already yields irradiance / pi. For GGX the
        // sampled direction is the half vector and V = N = reflection.
        float w = 1.0;
        if (pc.diffuse == 0u) {
            direction = normalize(reflect(-normal, direction));
            w = saturate(dot(normal, direction));
        }
        sum += environmentBasis(direction) * w;
        weight += w;
    }
    return sum / max(weight, 1e-6);
}

[shader("fragment")]
float4 brdf_fragment(float4 position : SV_Position) : SV_Target0 {
    float2 uv = position.xy * pc.texelSize;
    float nDotV = max(uv.x, 1e-4);
    float alpha = uv.y * uv.y;
    float k = alpha * 0.5;
    float gV = nDotV / (nDotV * (1.0 - k) + k);
    float3 view = float3(sqrt(saturate(1.0 - nDotV * nDotV)), 0.0, nDotV);
    float2 splitSum = 0.0;
    for (uint i = 0; i < kSamples; ++i) {
        float3 h = normalize(sampleGgx(hammersley(i), alpha));
        float vDotH = saturate(dot(view, h));
        float nDotL = normalize(2.0 * vDotH * h - view).z;
        if (nDotL <= 0.0 || h.z <= 0.0) continue;
        float gL = nDotL / (nDotL * (1.0 - k) + k);
        float visibility = (gV * gL * vDotH) / max(h.z * nDotV, 1e-6);
        float fresnel = pow(1.0 - vDotH, 5.0);
        splitSum += float2(1.0 - fresnel, fresnel) * visibility;
    }
    return float4(splitSum / kSamples, 0.0, 1.0);
}
