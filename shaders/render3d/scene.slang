#include "common.slang"
#include "environment.slang"
#include "pbr.slang"
#include "shadow.slang"

[[vk::push_constant]] ConstantBuffer<MeshPushConstants> pc;
[[vk::push_constant]] ConstantBuffer<DebugLinePushConstants> linePc;

struct VertexInput {
    [[vk::location(0)]] float3 position;
    [[vk::location(1)]] float3 normal;
    [[vk::location(2)]] float2 texCoord;
    [[vk::location(3)]] float4 tangent;
    [[vk::location(4)]] uint4 joints;
    [[vk::location(5)]] float4 weights;
};

struct VertexOutput {
    float4 position : SV_Position;
    float3 worldPosition : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 texCoord : TEXCOORD2;
    float4 worldTangent : TEXCOORD3;
    float worldHandedness : TEXCOORD4;
};

float4x4 skinMatrix(FrameData frame, ObjectData object, VertexInput input) {
    float4x4 result = float4x4(0.0);
    float totalWeight = 0.0;
    [unroll]
    for (uint influence = 0u; influence < 4u; ++influence) {
        float weight = max(input.weights[influence], 0.0);
        uint joint = input.joints[influence];
        if (weight > 0.0 && joint < object.extraTextureIds.z) {
            result += frame.jointMatrices[object.extraTextureIds.y + joint] * weight;
            totalWeight += weight;
        }
    }
    return totalWeight > 1.0e-6
               ? result / totalWeight
               : float4x4(1.0, 0.0, 0.0, 0.0,
                          0.0, 1.0, 0.0, 0.0,
                          0.0, 0.0, 1.0, 0.0,
                          0.0, 0.0, 0.0, 1.0);
}

float3 skinNormal(float4x4 skin, float3 normal, out float handedness) {
    float3x3 linear = (float3x3)skin;
    float3 axisX = mul(linear, float3(1.0, 0.0, 0.0));
    float3 axisY = mul(linear, float3(0.0, 1.0, 0.0));
    float3 axisZ = mul(linear, float3(0.0, 0.0, 1.0));
    float3 cofactorX = cross(axisY, axisZ);
    float3 cofactorY = cross(axisZ, axisX);
    float3 cofactorZ = cross(axisX, axisY);
    float determinant = dot(axisX, cofactorX);
    handedness = isfinite(determinant) && determinant < -1.0e-8 ? -1.0 : 1.0;
    bool nonsingular = isfinite(determinant) && abs(determinant) > 1.0e-8;
    float safeAbsDeterminant = max(isfinite(determinant) ? abs(determinant) : 0.0, 1.0e-8);
    float determinantSign = determinant < 0.0 ? -1.0 : 1.0;
    float3 inverseTransposeNormal =
        (cofactorX * normal.x + cofactorY * normal.y + cofactorZ * normal.z) *
        (determinantSign / safeAbsDeterminant);
    float3 fallback = mul(linear, normal);
    float fallbackLengthSquared = dot(fallback, fallback);
    fallback = fallbackLengthSquared > 1.0e-8
                   ? fallback * rsqrt(fallbackLengthSquared)
                   : normal;
    return select(nonsingular, inverseTransposeNormal, fallback);
}

float matrixHandedness(float3x3 linear) {
    float determinantValue = determinant(linear);
    return isfinite(determinantValue) && determinantValue < -1.0e-8 ? -1.0 : 1.0;
}

uint materialAlphaMode(ObjectData object) {
    return object.extraTextureIds.w & 0x3u;
}

bool singleSidedSkinned(ObjectData object) {
    return (object.extraTextureIds.w & 0x80000000u) != 0u;
}

struct TransformedVertex {
    float4 worldPosition;
    float3 worldNormal;
    float4 worldTangent;
    float worldHandedness;
};

TransformedVertex transformVertex(FrameData frame, ObjectData object, VertexInput input) {
    float4 localPosition = float4(input.position, 1.0);
    float3 localNormal = input.normal;
    float3 localTangent = input.tangent.xyz;
    float skinHandedness = 1.0;
    if (object.extraTextureIds.z != 0u) {
        float4x4 skin = skinMatrix(frame, object, input);
        localPosition = mul(skin, localPosition);
        localNormal = skinNormal(skin, localNormal, skinHandedness);
        localTangent = mul((float3x3)skin, localTangent);
    }
    TransformedVertex output;
    output.worldPosition = mul(object.model, localPosition);
    output.worldNormal = normalize(mul((float3x3)object.normalMatrix, localNormal));
    output.worldTangent = float4(mul((float3x3)object.model, localTangent), input.tangent.w);
    output.worldHandedness = matrixHandedness((float3x3)object.model) * skinHandedness;
    return output;
}

float materialAlpha(FrameData frame, ObjectData object, float2 texCoord) {
    float alpha = object.baseColor.a;
    if (object.textureIds.x != 0xffffffffu) {
        alpha *= kTextures2D[NonUniformResourceIndex(object.textureIds.x)].Sample(
            kSamplers[NonUniformResourceIndex(frame.linearSampler)], texCoord).a;
    }
    return alpha;
}

bool discardMaterial(FrameData frame, ObjectData object, float2 texCoord) {
    uint alphaMode = materialAlphaMode(object);
    if (alphaMode == 2u) return true;
    if (alphaMode != 1u) return false;
    return materialAlpha(frame, object, texCoord) < object.emissive.w;
}

[shader("vertex")]
VertexOutput scene_vertex(VertexInput input) {
    FrameData frame = *pc.frame;
    ObjectData object = *pc.object;
    TransformedVertex transformed = transformVertex(frame, object, input);
    VertexOutput output;
    output.position = mul(frame.viewProjection, transformed.worldPosition);
    output.worldPosition = transformed.worldPosition.xyz;
    output.worldNormal = transformed.worldNormal;
    output.worldTangent = transformed.worldTangent;
    output.worldHandedness = transformed.worldHandedness;
    output.texCoord = input.texCoord;
    return output;
}

float3 applyNormalMap(FrameData frame, ObjectData object, VertexOutput input, float3 geometricNormal) {
    if (object.textureIds.z == 0xffffffffu) return geometricNormal;
    float3 tangentNormal = kTextures2D[NonUniformResourceIndex(object.textureIds.z)].Sample(
        kSamplers[NonUniformResourceIndex(frame.linearSampler)], input.texCoord).xyz * 2.0 - 1.0;
    tangentNormal.xy *= object.materialFactors.z;
    tangentNormal = normalize(tangentNormal);

    float3 tangent = input.worldTangent.xyz - geometricNormal * dot(geometricNormal, input.worldTangent.xyz);
    float handedness = input.worldTangent.w * input.worldHandedness;
    if (dot(tangent, tangent) > 1e-8 && abs(handedness) > 0.5) {
        tangent = normalize(tangent);
        float3 bitangent = normalize(cross(geometricNormal, tangent)) * handedness;
        return normalize(tangent * tangentNormal.x + bitangent * tangentNormal.y + geometricNormal * tangentNormal.z);
    }

    // Meshes without tangents retain a derivative-generated orthogonal basis.
    float3 dpdx = ddx(input.worldPosition);
    float3 dpdy = ddy(input.worldPosition);
    float2 duvdx = ddx(input.texCoord);
    float2 duvdy = ddy(input.texCoord);
    float determinantUv = duvdx.x * duvdy.y - duvdx.y * duvdy.x;
    if (abs(determinantUv) < 1e-8) return geometricNormal;
    float inverseDeterminant = rcp(determinantUv);
    float3 tangentCandidate = (dpdx * duvdy.y - dpdy * duvdx.y) * inverseDeterminant;
    float3 bitangentCandidate = (-dpdx * duvdy.x + dpdy * duvdx.x) * inverseDeterminant;
    float3 fallbackTangent = tangentCandidate - geometricNormal * dot(geometricNormal, tangentCandidate);
    if (dot(fallbackTangent, fallbackTangent) < 1e-8) return geometricNormal;
    fallbackTangent = normalize(fallbackTangent);
    float3 fallbackBitangent = normalize(cross(geometricNormal, fallbackTangent));
    fallbackBitangent *= dot(fallbackBitangent, bitangentCandidate) < 0.0 ? -1.0 : 1.0;
    return normalize(fallbackTangent * tangentNormal.x + fallbackBitangent * tangentNormal.y +
                     geometricNormal * tangentNormal.z);
}

// Flip the *mapped* normal as a whole: changing just N before reconstructing
// TBN also mirrors the map.
float surfaceSide(float worldHandedness, bool frontFace) {
    bool mirrored = worldHandedness < 0.0;
    return frontFace != mirrored ? 1.0 : -1.0;
}

float sampleFullResolutionAo(FrameData frame, float2 fragmentPosition) {
    if (frame.effectFlags.y == 0 || frame.screenTextureIds.x == 0xffffffffu) return 1.0;
    uint width = uint(max(frame.cameraPlanes.z, 1.0));
    uint height = uint(max(frame.cameraPlanes.w, 1.0));
    int2 pixel = int2(clamp(floor(fragmentPosition), float2(0.0, 0.0),
                            float2(width - 1u, height - 1u)));
    float ao = kTextures2D[NonUniformResourceIndex(frame.screenTextureIds.x)].Load(int3(pixel, 0)).r;
    return saturate(ao);
}

float3 pointGlow(FrameData frame, float3 worldPosition) {
    if (frame.renderFlags.y == 0) return 0.0;
    float3 cameraToSurface = worldPosition - frame.cameraPosition.xyz;
    float surfaceDepth = length(cameraToSurface);
    float3 rayDirection = cameraToSurface / max(surfaceDepth, 1e-5);
    float3 glow = 0.0;
    [loop]
    for (uint i = 0; i < frame.pointLightCount; ++i) {
        PointLightData light = frame.pointLights[i];
        float radius = light.glowRadius.x;
        if (radius <= 0.0) continue;
        float3 cameraToLight = light.positionRange.xyz - frame.cameraPosition.xyz;
        float lightDepth = dot(cameraToLight, rayDirection);
        // A visible opaque surface in front of the source blocks its halo.
        if (lightDepth <= 0.0 || surfaceDepth + max(radius * 0.08, 0.015) < lightDepth) continue;
        float closestDistance = length(cameraToLight - rayDirection * lightDepth);
        float radialDistance = closestDistance / radius;
        float falloff = exp(-2.4 * radialDistance * radialDistance) / (1.0 + lightDepth * 0.025);
        float strength = min(max(light.colorIntensity.w, 0.0) * 0.02, 0.85);
        glow += light.colorIntensity.rgb * strength * falloff;
    }
    return glow;
}

float4 sceneOutput(float3 color, float alpha) {
    return float4(max(color, 0.0), alpha);
}


[shader("fragment")]
float4 scene_fragment(VertexOutput input, bool frontFace : SV_IsFrontFace) : SV_Target0 {
    FrameData frame = *pc.frame;
    ObjectData object = *pc.object;
    float4 base = object.baseColor;
    if (object.textureIds.x != 0xffffffffu) {
        base *= kTextures2D[NonUniformResourceIndex(object.textureIds.x)].Sample(
            kSamplers[NonUniformResourceIndex(frame.linearSampler)], input.texCoord);
    }
    uint alphaMode = materialAlphaMode(object);
    if (alphaMode == 1u && base.a < object.emissive.w) discard;
    float3 albedo = max(base.rgb, 0.0);
    float metallic = saturate(object.materialFactors.x);
    float roughness = clamp(object.materialFactors.y, 0.045, 1.0);
    if (object.textureIds.y != 0xffffffffu) {
        float4 mr = kTextures2D[NonUniformResourceIndex(object.textureIds.y)].Sample(
            kSamplers[NonUniformResourceIndex(frame.linearSampler)], input.texCoord);
        roughness = clamp(roughness * mr.g, 0.045, 1.0);
        metallic = saturate(metallic * mr.b);
    }

    float3 geometricNormal = normalize(input.worldNormal);
    float3 normal = applyNormalMap(frame, object, input, geometricNormal);
    float side = surfaceSide(input.worldHandedness, frontFace);
    if (singleSidedSkinned(object) && side < 0.0) discard;
    geometricNormal *= side;
    normal *= side;
    float3 viewDirection = normalize(frame.cameraPosition.xyz - input.worldPosition);
    float3 directDirection = normalize(-frame.directionalDirectionIntensity.xyz);
    float shadow = surfaceShadowVisibility(frame, input.worldPosition, geometricNormal);
    float3 radiance = max(frame.directionalColor.rgb, 0.0) * max(frame.directionalDirectionIntensity.w, 0.0);
    float3 directLighting = evaluateDirectBrdf(normal, viewDirection, directDirection, albedo, metallic, roughness) * radiance * shadow;

    [loop]
    for (uint i = 0; i < frame.pointLightCount; ++i) {
        PointLightData light = frame.pointLights[i];
        float3 toLight = light.positionRange.xyz - input.worldPosition;
        float distanceToLight = length(toLight);
        float range = max(light.positionRange.w, 0.001);
        float attenuation = pow(saturate(1.0 - distanceToLight / range), 2.0) /
                            max(distanceToLight * distanceToLight, 0.25);
        float3 pointRadiance = max(light.colorIntensity.rgb, 0.0) *
                               max(light.colorIntensity.w, 0.0) * attenuation;
        directLighting += evaluateDirectBrdf(normal, viewDirection, toLight / max(distanceToLight, 1e-5),
                                             albedo, metallic, roughness) * pointRadiance;
    }

    float globalAo = sampleFullResolutionAo(frame, input.position.xy);
    float materialAo = 1.0;
    if (object.extraTextureIds.x != 0xffffffffu) {
        float mapAo = kTextures2D[NonUniformResourceIndex(object.extraTextureIds.x)].Sample(
            kSamplers[NonUniformResourceIndex(frame.linearSampler)], input.texCoord).r;
        materialAo = lerp(1.0, saturate(mapAo), saturate(object.materialFactors.w));
    }
    float3 indirectLighting = evaluateIndirectIbl(frame, normal, viewDirection, albedo, metallic, roughness);
    // Occlusion only modulates indirect ambient/environment energy, never direct lights or emission.
    indirectLighting *= saturate(globalAo * materialAo);

    float3 emission = max(object.emissive.rgb, 0.0);
    if (object.textureIds.w != 0xffffffffu) {
        emission *= kTextures2D[NonUniformResourceIndex(object.textureIds.w)].Sample(
            kSamplers[NonUniformResourceIndex(frame.linearSampler)], input.texCoord).rgb;
    }
    float3 color = directLighting + indirectLighting + emission + pointGlow(frame, input.worldPosition);
    if (frame.renderFlags.z != 0) {
        float distanceToCamera = length(frame.cameraPosition.xyz - input.worldPosition);
        float fogAmount = 1.0 - exp(-max(frame.environmentFogDensity.w, 0.0) * max(distanceToCamera - 4.0, 0.0));
        float3 haze = hazeRadiance(frame, -viewDirection, fogAmount);
        color = lerp(color, haze, saturate(fogAmount));
    }

    float alpha = alphaMode == 2u ? saturate(base.a) : 1.0;
    return sceneOutput(color, alpha);
}

struct PrepassOutput {
    float4 position : SV_Position;
    float3 worldPosition : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 texCoord : TEXCOORD2;
    float4 worldTangent : TEXCOORD3;
    float worldHandedness : TEXCOORD4;
};

[shader("vertex")]
PrepassOutput prepass_vertex(VertexInput input) {
    FrameData frame = *pc.frame;
    ObjectData object = *pc.object;
    TransformedVertex transformed = transformVertex(frame, object, input);
    PrepassOutput output;
    output.position = mul(frame.viewProjection, transformed.worldPosition);
    output.worldPosition = transformed.worldPosition.xyz;
    output.worldNormal = transformed.worldNormal;
    output.worldTangent = transformed.worldTangent;
    output.worldHandedness = transformed.worldHandedness;
    output.texCoord = input.texCoord;
    return output;
}

[shader("fragment")]
float4 prepass_fragment(PrepassOutput input, bool frontFace : SV_IsFrontFace) : SV_Target0 {
    FrameData frame = *pc.frame;
    ObjectData object = *pc.object;
    if (discardMaterial(frame, object, input.texCoord)) discard;
    float roughness = clamp(object.materialFactors.y, 0.045, 1.0);
    if (object.textureIds.y != 0xffffffffu) {
        float4 mr = kTextures2D[NonUniformResourceIndex(object.textureIds.y)].Sample(
            kSamplers[NonUniformResourceIndex(frame.linearSampler)], input.texCoord);
        roughness = clamp(roughness * mr.g, 0.045, 1.0);
    }
    VertexOutput surface;
    surface.position = input.position;
    surface.worldPosition = input.worldPosition;
    surface.worldNormal = input.worldNormal;
    surface.texCoord = input.texCoord;
    surface.worldTangent = input.worldTangent;
    surface.worldHandedness = input.worldHandedness;
    float3 normal = applyNormalMap(frame, object, surface, normalize(input.worldNormal));
    float side = surfaceSide(input.worldHandedness, frontFace);
    if (singleSidedSkinned(object) && side < 0.0) discard;
    return float4(normal * side, roughness);
}

struct ShadowVertexOutput {
    float4 position : SV_Position;
    float2 texCoord : TEXCOORD0;
    float worldHandedness : TEXCOORD1;
};

[shader("vertex")]
ShadowVertexOutput shadowVertexMain(VertexInput input) {
    FrameData frame = *pc.frame;
    ObjectData object = *pc.object;
    ShadowVertexOutput output;
    uint cascade = min(pc.shadowCascadeIndex, 3u);
    TransformedVertex transformed = transformVertex(frame, object, input);
    output.position = mul(frame.lightViewProjection[cascade], transformed.worldPosition);
    output.texCoord = input.texCoord;
    output.worldHandedness = transformed.worldHandedness;
    return output;
}

[shader("fragment")]
void shadow_fragment(ShadowVertexOutput input, bool frontFace : SV_IsFrontFace) {
    FrameData frame = *pc.frame;
    ObjectData object = *pc.object;
    if (discardMaterial(frame, object, input.texCoord)) discard;
    if (singleSidedSkinned(object) && surfaceSide(input.worldHandedness, frontFace) < 0.0) discard;
}

struct DebugLineInput {
    [[vk::location(0)]] float3 position;
    [[vk::location(1)]] float4 color;
};

struct DebugLineOutput {
    float4 position : SV_Position;
    float4 color : TEXCOORD0;
};

[shader("vertex")]
DebugLineOutput debugLineVertex(DebugLineInput input) {
    FrameData frame = *linePc.frame;
    DebugLineOutput output;
    output.position = mul(frame.viewProjection, float4(input.position, 1.0));
    output.color = input.color;
    return output;
}

[shader("fragment")]
float4 debugLineFragment(DebugLineOutput input) : SV_Target0 {
    return float4(max(input.color.rgb, 0.0), saturate(input.color.a));
}
