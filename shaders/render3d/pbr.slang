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
                          float3 albedo, float metallic, float roughness) {
    float nDotL = saturate(dot(normal, lightDirection));
    float nDotV = saturate(dot(normal, viewDirection));
    if (nDotL <= 0.0 || nDotV <= 0.0) return 0.0;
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
    return (diffuse + specular) * nDotL;
}


float2 environmentLatLongUv(float3 direction) {
    float3 d = normalize(direction);
    return float2(atan2(d.z, d.x) * (0.5 / kPi) + 0.5,
                  asin(clamp(d.y, -1.0, 1.0)) * (1.0 / kPi) + 0.5);
}

float3 evaluateIndirectIbl(FrameData frame, float3 normal, float3 viewDirection,
                           float3 albedo, float metallic, float roughness) {
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
    float nDotV = max(saturate(dot(normal, viewDirection)), 1e-4);
    if (frame.outputParams.z > 0.5) {
        // Preserve the independent legacy draw() appearance while routing its display output through ACES/sRGB.
        float3 reflected = reflect(-viewDirection, normal);
        float3 environment = lerp(frame.environmentHorizon.rgb, frame.environmentZenith.rgb,
                                  saturate(reflected.y * 0.5 + 0.5));
        float3 fresnel = fresnelSchlick(nDotV, f0);
        return frame.ambientColor.rgb * albedo * (1.0 - metallic) * 0.7 +
               environment * fresnel * (1.0 - roughness * 0.78) * 0.65;
    }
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

    float3 irradiance = kTextures2D[NonUniformResourceIndex(frame.iblTextureIds.x)].SampleLevel(
        kSamplers[NonUniformResourceIndex(samplerIndex)], irradianceUv, 0.0).rgb;
    float mipCount = max(frame.iblParameters.x, 1.0);
    // Inverse of the alpha spacing in ibl.cpp; only the prefilter uses
    // this mapping. The split-sum LUT is indexed by perceptual roughness.
    float lod = log2(1.0 + roughness * roughness * (exp2(mipCount - 1.0) - 1.0));
    float3 prefiltered = kTextures2D[NonUniformResourceIndex(frame.iblTextureIds.y)].SampleLevel(
        kSamplers[NonUniformResourceIndex(samplerIndex)], specularUv, lod).rgb;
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
