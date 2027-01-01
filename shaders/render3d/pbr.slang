static const float kPi = 3.14159265358979323846;
static const float kInvPi = 0.31830988618379067154;

float3 fresnelSchlick(float cosTheta, float3 f0) {
    float f = pow(saturate(1.0 - cosTheta), 5.0);
    return f0 + (1.0 - f0) * f;
}

float3 fresnelSchlickRoughness(float cosTheta, float3 f0, float roughness) {
    float f = pow(saturate(1.0 - cosTheta), 5.0);
    return f0 + (max(float3(1.0 - roughness), f0) - f0) * f;
}

float distributionGgx(float nDotH, float roughness) {
    float alpha = roughness * roughness;
    float alpha2 = alpha * alpha;
    float d = nDotH * nDotH * (alpha2 - 1.0) + 1.0;
    return alpha2 / max(kPi * d * d, 1e-7);
}

float geometrySchlickGgx(float nDotV, float roughness) {
    float r = roughness + 1.0;
    float k = r * r * 0.125;
    return nDotV / max(nDotV * (1.0 - k) + k, 1e-6);
}

float3 evaluateDirectBrdf(float3 normal, float3 viewDirection, float3 lightDirection,
                          float3 albedo, float metallic, float roughness, uint toonSteps) {
    float nDotL = saturate(dot(normal, lightDirection));
    float nDotV = saturate(dot(normal, viewDirection));
    if (nDotL <= 0.0 || nDotV <= 0.0) return 0.0;
    float diffuseNdotL = nDotL;
    if (toonSteps >= 2u) {
        float levels = float(toonSteps);
        diffuseNdotL = min(floor(nDotL * levels), levels - 1.0) / (levels - 1.0);
    }
    float3 halfSum = viewDirection + lightDirection;
    if (dot(halfSum, halfSum) <= 1e-10) return 0.0;
    float3 halfVector = normalize(halfSum);
    float nDotH = saturate(dot(normal, halfVector));
    float vDotH = saturate(dot(viewDirection, halfVector));
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
    float3 fresnel = fresnelSchlick(vDotH, f0);
    float distribution = distributionGgx(nDotH, roughness);
    float geometry = geometrySchlickGgx(nDotV, roughness) * geometrySchlickGgx(nDotL, roughness);
    float3 specular = distribution * geometry * fresnel / max(4.0 * nDotV * nDotL, 1e-5);
    float3 diffuse = (1.0 - fresnel) * (1.0 - metallic) * albedo * kInvPi;
    return diffuse * diffuseNdotL + specular * nDotL;
}


float2 environmentLatLongUv(float3 direction) {
    float3 d = normalize(direction);
    return float2(atan2(d.z, d.x) * (0.5 / kPi) + 0.5,
                  asin(clamp(d.y, -1.0, 1.0)) * (1.0 / kPi) + 0.5);
}

// Apply current sky colors and light radiance after filtering the basis in
// ibl.slang. Only the direction of the sun affects the probe textures.
float3 sampleProbe(FrameData frame, uint textureId, uint samplerIndex, float2 uv, float lod) {
    float4 basis = kTextures2D[NonUniformResourceIndex(textureId)].SampleLevel(
        kSamplers[NonUniformResourceIndex(samplerIndex)], uv, lod);
    float3 sky = lerp(max(frame.skyZenithStarDensity.rgb, 0.0),
                      max(frame.skyHorizonStarScale.rgb, 0.0), basis.a);
    float3 sun = max(frame.directionalColor.rgb, 0.0) * frame.directionalDirectionIntensity.w;
    return sky + basis.rgb * sun;
}

float3 sampleAuthoredEnvironment(FrameData frame, float3 worldDirection, float lod) {
    float3 direction = environmentTextureDirection(frame, worldDirection);
    float2 uv = environmentTextureUv(direction);
    float3 radiance = kTextures2D[NonUniformResourceIndex(frame.iblTextureIds.w)].SampleLevel(
        kSamplers[NonUniformResourceIndex(frame.skyTexture.y)], uv, lod).rgb;
    return radiance * max(frame.skyTint.rgb, 0.0);
}

float3 evaluateIndirectIbl(FrameData frame, float3 normal, float3 viewDirection,
                           float3 albedo, float metallic, float roughness) {
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
    float nDotV = max(saturate(dot(normal, viewDirection)), 1e-4);
    // Authored, non-directional bounce is independent of the sky probe.
    // Disabling IBL removes only the probe, not this ambient term.
    float3 ambient = max(frame.ambientColor.rgb, 0.0) * albedo * (1.0 - metallic);
    if (frame.effectFlags.x == 0 || frame.iblTextureIds.x == 0xffffffffu ||
        frame.iblTextureIds.y == 0xffffffffu || frame.iblTextureIds.z == 0xffffffffu) {
        return ambient;
    }

    uint samplerIndex = uint(max(frame.iblParameters.w, 0.0) + 0.5);
    float rotation = -frame.iblParameters.y;
    float3 rotatedNormal = rotateEnvironmentY(normal, rotation);
    float3 reflection = reflect(-viewDirection, normal);
    float3 rotatedReflection = rotateEnvironmentY(reflection, rotation);
    float2 irradianceUv = environmentLatLongUv(rotatedNormal);
    float2 specularUv = environmentLatLongUv(rotatedReflection);

    float3 irradiance = sampleProbe(frame, frame.iblTextureIds.x, samplerIndex, irradianceUv, 0.0);
    float mipCount = max(frame.iblParameters.x, 1.0);
    // Inverse of the alpha spacing in ibl.cpp; only the prefilter uses
    // this mapping. The split-sum LUT is indexed by perceptual roughness.
    float lod = log2(1.0 + roughness * roughness * (exp2(mipCount - 1.0) - 1.0));
    float3 prefiltered;
    if (frame.iblTextureIds.w != 0xffffffffu) {
        uint width = 1u;
        uint height = 1u;
        uint sourceMipCount = 1u;
        kTextures2D[NonUniformResourceIndex(frame.iblTextureIds.w)].GetDimensions(
            0u, width, height, sourceMipCount);
        float sourceAngularTexel = max(6.28318531 / float(max(width, 1u)),
                                       3.14159265 / float(max(height, 1u)));
        // GGX alpha = roughness^2; use its angular footprint rather than the
        // arbitrary number of source mips so equal-angle maps blur identically.
        float angularFootprint = roughness * roughness * 1.57079633;
        float maxSourceLod = float(max(sourceMipCount, 1u) - 1u);
        float sourceLod = clamp(log2(max(angularFootprint / sourceAngularTexel, 1.0)),
                                0.0, maxSourceLod);
        prefiltered = sampleAuthoredEnvironment(frame, reflection, sourceLod);
    } else {
        prefiltered = sampleProbe(frame, frame.iblTextureIds.y, samplerIndex, specularUv, lod);
    }
    uint lutWidth = 1u;
    uint lutHeight = 1u;
    kTextures2D[NonUniformResourceIndex(frame.iblTextureIds.z)].GetDimensions(lutWidth, lutHeight);
    float2 lutTexelSize = rcp(max(float2(lutWidth, lutHeight), float2(1.0, 1.0)));
    float2 lutUv = clamp(float2(nDotV, roughness), 0.5 * lutTexelSize,
                         1.0 - 0.5 * lutTexelSize);
    float2 brdf = kTextures2D[NonUniformResourceIndex(frame.iblTextureIds.z)].SampleLevel(
        kSamplers[NonUniformResourceIndex(samplerIndex)], lutUv, 0.0).rg;

    float3 fresnel = fresnelSchlickRoughness(nDotV, f0, roughness);
    float3 diffuse = irradiance * albedo * (1.0 - fresnel) * (1.0 - metallic);
    float3 specular = prefiltered * (f0 * brdf.x + brdf.y);
    return ambient + max(diffuse + specular, 0.0) * max(frame.iblParameters.z, 0.0);
}
