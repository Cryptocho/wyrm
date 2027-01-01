// Shared host/shader ABI. C++ mirror: src/render3d/gpu.hpp.
// Keep fields and order in lockstep; host-side static assertions freeze offsets.
struct PointLightData {
    float4 positionRange;
    float4 colorIntensity;
    float4 glowRadius;
};

struct FrameData {
    float4x4 viewProjection;
    float4x4 lightViewProjection[4];
    float4 cameraPosition;
    float4 ambientColor;
    float4 directionalDirectionIntensity;
    float4 directionalColor;
    // Device addresses of the per-frame light and joint-palette storage arrays.
    PointLightData* pointLights;
    float4x4* jointMatrices;
    uint pointLightCount;
    uint cascadeCount;
    uint linearSampler;
    uint shadowMapSize;
    // Ascending view-distance split thresholds; the final cascade ends at farPlane.
    float4 cascadeSplits;
    // One sampled depth texture for each active cascade.
    uint4 shadowTextureIds;
    float4 environmentFogDensity;
    float4 skyRightTanHalfFov;
    float4 skyUpAspect;
    float4 skyForwardFogDensity;
    float4 skyZenithStarDensity;
    float4 skyHorizonStarScale;
    float4 skyStarColor;

    float4x4 inverseViewProjection;
    uint4 iblTextureIds;
    // {prefiltered mip count, environment rotation radians, intensity, sampler ID}
    float4 iblParameters;
    // {ibl, ao, volume, bloom}; uint32 booleans
    uint4 effectFlags;
    // {aa, pointGlow, fog, toon diffuse steps}; 0 disables toon shading
    uint4 renderFlags;
    // {exposure EV, ToneMap ordinal, target is sRGB attachment, reserved}
    float4 outputParams;
    // {near, far, width, height}
    float4 cameraPlanes;
    // {threshold, soft knee, intensity, reserved}
    float4 bloomParameters;
    // {world-space radius, intensity, depth bias, denoise strength}
    float4 aoParameters;
    // {density, start distance, march steps, maximum distance}
    float4 volumeParameters;
    // {resolved AO, prepass depth, prepass normal, reserved}
    uint4 screenTextureIds;
    // Sampler descriptor IDs for the 16 min/mag/mip/address option variants.
    uint materialSamplers[16];
    float4x4 skyRotation;
    float4 skyTint;
    // {equirectangular texture ID, sampler ID, reserved, reserved}
    uint4 skyTexture;
};

struct ObjectData {
    float4x4 model;
    float4x4 normalMatrix;
    float4 baseColor;
    // {metallic, roughness, normalScale, occlusionStrength}
    float4 materialFactors;
    // RGB emission; alphaCutoff in .w.
    float4 emissive;
    // {base color, metallic-roughness, normal, emissive}
    uint4 textureIds;
    // {occlusion texture, joint palette base, joint count, AlphaMode ordinal;
    //  high bit marks single-sided skinned objects}
    uint4 extraTextureIds;
};

struct MeshPushConstants {
    FrameData* frame;
    ObjectData* object;
    // Index of the directional shadow map rendered by the current depth pass.
    uint shadowCascadeIndex;
    uint padding;
};
struct SkyPushConstants {
    FrameData* frame;
};
struct DebugLinePushConstants {
    FrameData* frame;
};

// Shared 48-byte push ABI for all fullscreen post/AO/volume passes.
struct FullscreenPushConstants {
    FrameData* frame;
    uint op;
    uint level;
    uint4 src;
    float4 texelSize;
};

// Set 0, binding 0 is LVK's variable sampled-image table. Textures listed in
// cmdBeginRendering.sampledImages are indexed by these uint IDs in pass pushes.
[[vk::binding(0, 0)]] Texture2D<float4> kTextures2D[];
[[vk::binding(1, 0)]] SamplerState kSamplers[];

uint materialTextureIndex(uint textureBinding) {
    return textureBinding & 0x0fffffffu;
}

float4 sampleMaterialTexture(FrameData frame, uint textureBinding, float2 texCoord) {
    uint samplerIndex = frame.materialSamplers[textureBinding >> 28u];
    return kTextures2D[NonUniformResourceIndex(materialTextureIndex(textureBinding))].Sample(
        kSamplers[NonUniformResourceIndex(samplerIndex)], texCoord);
}
