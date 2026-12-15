// Shared host/shader ABI. C++ mirror: src/render3d/gpu.hpp.
// Keep fields and order in lockstep; host-side static assertions freeze offsets.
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

    float4x4 inverseViewProjection;
    uint4 iblTextureIds;
    // {prefiltered mip count, environment rotation radians, intensity, sampler ID}
    float4 iblParameters;
    // {ibl, ao, volume, bloom}; uint32 booleans
    uint4 effectFlags;
    // {aa, pointGlow, fog, DebugView ordinal}
    uint4 debugFlags;
    // {exposure EV, ToneMap ordinal, legacy display output (0/1), reserved}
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
};

struct ObjectData {
    float4x4 model;
    float4x4 normalMatrix;
    float4 baseColor;
    // {metallic, roughness, normalScale, occlusionStrength}
    float4 materialFactors;
    float4 emissive;
    // {base color, metallic-roughness, normal, emissive}
    uint4 textureIds;
    // {occlusion, reserved, reserved, reserved}
    uint4 extraTextureIds;
};

struct MeshPushConstants {
    FrameData* frame;
    ObjectData* object;
};
struct SkyPushConstants {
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
