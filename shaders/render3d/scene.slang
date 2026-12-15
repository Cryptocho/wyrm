#include "common.slang"
#include "environment.slang"
#include "pbr.slang"
#include "shadow.slang"

[[vk::push_constant]] ConstantBuffer<MeshPushConstants> pc;

struct VertexInput {
    [[vk::location(0)]] float3 position;
    [[vk::location(1)]] float3 normal;
    [[vk::location(2)]] float2 texCoord;
    [[vk::location(3)]] float4 tangent;
};

struct VertexOutput {
    float4 position : SV_Position;
    float3 worldPosition : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 texCoord : TEXCOORD2;
    float4 worldTangent : TEXCOORD3;
    float4 shadowPosition : TEXCOORD4;
};

[shader("vertex")]
VertexOutput scene_vertex(VertexInput input) {
    FrameData frame = *pc.frame;
    ObjectData object = *pc.object;
    float4 world = mul(object.model, float4(input.position, 1.0));
    VertexOutput output;
    output.position = mul(frame.viewProjection, world);
    output.worldPosition = world.xyz;
    output.worldNormal = normalize(mul((float3x3)object.normalMatrix, input.normal));
    float3 tangent = mul((float3x3)object.model, input.tangent.xyz);
    output.worldTangent = float4(tangent, input.tangent.w);
    output.texCoord = input.texCoord;
    output.shadowPosition = mul(frame.lightViewProjection, world);
    return output;
}

float3 applyNormalMap(FrameData frame, ObjectData object, VertexOutput input, float3 geometricNormal) {
    if (object.textureIds.z == 0xffffffffu) return geometricNormal;
    float3 tangentNormal = kTextures2D[NonUniformResourceIndex(object.textureIds.z)].Sample(
        kSamplers[NonUniformResourceIndex(frame.linearSampler)], input.texCoord).xyz * 2.0 - 1.0;
    tangentNormal.xy *= object.materialFactors.z;
    tangentNormal = normalize(tangentNormal);

    float3 tangent = input.worldTangent.xyz - geometricNormal * dot(geometricNormal, input.worldTangent.xyz);
    float handedness = input.worldTangent.w;
    if (dot(tangent, tangent) > 1e-8 && abs(handedness) > 0.5) {
        tangent = normalize(tangent);
        float modelSign = determinant((float3x3)object.model) < 0.0 ? -1.0 : 1.0;
        float3 bitangent = normalize(cross(geometricNormal, tangent)) * handedness * modelSign;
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

// Both raster pipelines use CullMode_None. Flip the *mapped* normal as a
// whole: changing just N before reconstructing TBN also mirrors the map.
float surfaceSide(ObjectData object, bool frontFace) {
    bool mirrored = determinant((float3x3)object.model) < 0.0;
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
    if (frame.debugFlags.y == 0 && frame.outputParams.z <= 0.5) return 0.0;
    float3 cameraToSurface = worldPosition - frame.cameraPosition.xyz;
    float surfaceDepth = length(cameraToSurface);
    float3 rayDirection = cameraToSurface / max(surfaceDepth, 1e-5);
    float3 glow = 0.0;
    for (uint i = 0; i < min(frame.pointLightCount, 4u); ++i) {
        float radius = frame.pointGlowRadius[i];
        if (radius <= 0.0) continue;
        float3 cameraToLight = frame.pointPositionRange[i].xyz - frame.cameraPosition.xyz;
        float lightDepth = dot(cameraToLight, rayDirection);
        // A visible opaque surface in front of the source blocks its halo.
        if (lightDepth <= 0.0 || surfaceDepth + max(radius * 0.08, 0.015) < lightDepth) continue;
        float closestDistance = length(cameraToLight - rayDirection * lightDepth);
        float radialDistance = closestDistance / radius;
        float falloff = exp(-2.4 * radialDistance * radialDistance) / (1.0 + lightDepth * 0.025);
        float strength = min(max(frame.pointColorIntensity[i].w, 0.0) * 0.02, 0.85);
        glow += frame.pointColorIntensity[i].rgb * strength * falloff;
    }
    return glow;
}

float linearizeDepth(FrameData frame, float depth) {
    float nearPlane = max(frame.cameraPlanes.x, 1e-4);
    float farPlane = max(frame.cameraPlanes.y, nearPlane + 1e-3);
    return nearPlane * farPlane / max(farPlane - depth * (farPlane - nearPlane), 1e-5);
}

float4 sceneOutput(FrameData frame, float3 color) {
    if (frame.outputParams.z > 0.5) color = legacyDisplayEncode(color, frame.outputParams.x);
    return float4(max(color, 0.0), 1.0);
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
    float side = surfaceSide(object, frontFace);
    geometricNormal *= side;
    normal *= side;
    uint debugView = frame.debugFlags.w;
    if (debugView == 2u) return sceneOutput(frame, normal * 0.5 + 0.5);
    float3 viewDirection = normalize(frame.cameraPosition.xyz - input.worldPosition);
    float3 directDirection = normalize(-frame.directionalDirectionIntensity.xyz);
    float shadow = surfaceShadowVisibility(frame, input.worldPosition, geometricNormal);
    float3 radiance = max(frame.directionalColor.rgb, 0.0) * max(frame.directionalDirectionIntensity.w, 0.0);
    float3 directLighting = evaluateDirectBrdf(normal, viewDirection, directDirection, albedo, metallic, roughness) * radiance * shadow;

    for (uint i = 0; i < min(frame.pointLightCount, 4u); ++i) {
        float3 toLight = frame.pointPositionRange[i].xyz - input.worldPosition;
        float distanceToLight = length(toLight);
        float range = max(frame.pointPositionRange[i].w, 0.001);
        float attenuation = pow(saturate(1.0 - distanceToLight / range), 2.0) /
                            max(distanceToLight * distanceToLight, 0.25);
        float3 pointRadiance = max(frame.pointColorIntensity[i].rgb, 0.0) *
                               max(frame.pointColorIntensity[i].w, 0.0) * attenuation;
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
    if (frame.debugFlags.z != 0 || frame.outputParams.z > 0.5) {
        float distanceToCamera = length(frame.cameraPosition.xyz - input.worldPosition);
        float fogAmount = 1.0 - exp(-max(frame.environmentFogDensity.w, 0.0) * max(distanceToCamera - 4.0, 0.0));
        float3 haze = frame.outputParams.z > 0.5 ? frame.environmentFogDensity.rgb
                                                 : hazeRadiance(frame, -viewDirection, fogAmount);
        color = lerp(color, haze, saturate(fogAmount));
    }

    if (debugView == 3u) return sceneOutput(frame, roughness.xxx);
    if (debugView == 4u) return sceneOutput(frame, (linearizeDepth(frame, input.position.z) / max(frame.cameraPlanes.y, 1e-3)).xxx);
    if (debugView == 5u) return sceneOutput(frame, shadow.xxx);
    if (debugView == 6u) return sceneOutput(frame, globalAo.xxx);
    if (debugView == 8u) return sceneOutput(frame, metallic.xxx);
    if (debugView == 9u) return sceneOutput(frame, albedo);
    // Final and linear debug values remain linear HDR for the shared tone/output stage.
    return sceneOutput(frame, color);
}

struct PrepassOutput {
    float4 position : SV_Position;
    float3 worldPosition : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 texCoord : TEXCOORD2;
    float4 worldTangent : TEXCOORD3;
};

[shader("vertex")]
PrepassOutput prepass_vertex(VertexInput input) {
    FrameData frame = *pc.frame;
    ObjectData object = *pc.object;
    float4 world = mul(object.model, float4(input.position, 1.0));
    PrepassOutput output;
    output.position = mul(frame.viewProjection, world);
    output.worldPosition = world.xyz;
    output.worldNormal = normalize(mul((float3x3)object.normalMatrix, input.normal));
    output.worldTangent = float4(mul((float3x3)object.model, input.tangent.xyz), input.tangent.w);
    output.texCoord = input.texCoord;
    return output;
}

[shader("fragment")]
float4 prepass_fragment(PrepassOutput input, bool frontFace : SV_IsFrontFace) : SV_Target0 {
    FrameData frame = *pc.frame;
    ObjectData object = *pc.object;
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
    surface.shadowPosition = 0.0;
    float3 normal = applyNormalMap(frame, object, surface, normalize(input.worldNormal));
    return float4(normal * surfaceSide(object, frontFace), roughness);
}

[shader("vertex")]
float4 shadowVertexMain([[vk::location(0)]] float3 position) : SV_Position {
    FrameData frame = *pc.frame;
    ObjectData object = *pc.object;
    return mul(frame.lightViewProjection, mul(object.model, float4(position, 1.0)));
}
