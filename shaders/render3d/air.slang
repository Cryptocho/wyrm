#include "common.slang"
#include "shadow.slang"
#include "ao.slang"
#include "volume.slang"

[[vk::push_constant]] ConstantBuffer<FullscreenPushConstants> pc;

[shader("vertex")]
float4 air_vertex(uint vertexId : SV_VertexID) : SV_Position {
    if (vertexId == 0) return float4(-1.0, -1.0, 0.0, 1.0);
    if (vertexId == 1) return float4( 3.0, -1.0, 0.0, 1.0);
    return float4(-1.0, 3.0, 0.0, 1.0);
}

[shader("fragment")]
float4 ao_fragment(float4 position : SV_Position) : SV_Target0 {
    FrameData frame = *pc.frame;
    if (frame.effectFlags.y == 0u) return float4(1.0, 1.0, 1.0, 1.0);
    float ao = evaluateSceneAo(frame, int2(position.xy), pc.src.x, pc.src.y);
    return float4(ao, ao, ao, 1.0);
}

[shader("fragment")]
float4 ao_denoise_fragment(float4 position : SV_Position) : SV_Target0 {
    FrameData frame = *pc.frame;
    if (frame.effectFlags.y == 0u) return float4(1.0, 1.0, 1.0, 1.0);
    float2 uv = position.xy * pc.texelSize.zw;
    // Denoise the half-resolution estimate while reconstructing a full-resolution
    // AO field. Depth and normals prevent cross-silhouette filtering.
    float ao = denoiseSceneAo(frame, uv, pc.src.x, pc.src.y, pc.src.z);
    return float4(ao, ao, ao, 1.0);
}

[shader("fragment")]
float4 scatter_fragment(float4 position : SV_Position) : SV_Target0 {
    FrameData frame = *pc.frame;
    if (frame.effectFlags.z == 0u) return float4(0.0, 0.0, 0.0, 0.0);
    uint depthWidth;
    uint depthHeight;
    kTextures2D[NonUniformResourceIndex(pc.src.x)].GetDimensions(depthWidth, depthHeight);
    int2 depthPixel = airDepthPixel(int2(position.xy), int2(depthWidth, depthHeight));
    float deviceDepth = kTextures2D[NonUniformResourceIndex(pc.src.x)].Load(int3(depthPixel, 0)).r;
    if (deviceDepth == 1.0) return float4(0.0, 0.0, 0.0, 0.0);

    float2 depthUv = (float2(depthPixel) + 0.5) / float2(depthWidth, depthHeight);
    float3 surfacePosition = airWorldFromDepth(frame, depthUv, deviceDepth);
    float surfaceDistance = length(surfacePosition - frame.cameraPosition.xyz);
    float2 integrated = evaluateSingleScatter(frame, surfacePosition, surfaceDistance);
    return float4(integrated, 0.0, surfaceDistance);
}

[shader("fragment")]
float4 scatterComposite_fragment(float4 position : SV_Position) : SV_Target0 {
    FrameData frame = *pc.frame;
    uint hdrWidth;
    uint hdrHeight;
    uint depthWidth;
    uint depthHeight;
    uint scatterWidth;
    uint scatterHeight;
    kTextures2D[NonUniformResourceIndex(pc.src.x)].GetDimensions(hdrWidth, hdrHeight);
    kTextures2D[NonUniformResourceIndex(pc.src.z)].GetDimensions(depthWidth, depthHeight);
    kTextures2D[NonUniformResourceIndex(pc.src.y)].GetDimensions(scatterWidth, scatterHeight);
    int2 hdrExtent = int2(hdrWidth, hdrHeight);
    int2 depthExtent = int2(depthWidth, depthHeight);
    int2 pixel = clamp(int2(position.xy), int2(0, 0), hdrExtent - 1);
    float4 hdr = kTextures2D[NonUniformResourceIndex(pc.src.x)].Load(int3(pixel, 0));
    if (frame.effectFlags.z == 0u) return hdr;

    float2 uv = position.xy * pc.texelSize.zw;
    int2 depthPixel = clamp(int2(uv * float2(depthWidth, depthHeight)), int2(0, 0), depthExtent - 1);
    float deviceDepth = kTextures2D[NonUniformResourceIndex(pc.src.z)].Load(int3(depthPixel, 0)).r;
    if (deviceDepth == 1.0) return hdr;

    float2 depthUv = (float2(depthPixel) + 0.5) / float2(depthWidth, depthHeight);
    float targetLinearDepth = airLinearDistance(frame, depthUv, deviceDepth);
    // Unlit surfaces are not fogged or lit by the atmospheric volume.
    if (pc.src.w != 0xffffffffu) {
        float materialFlag = kTextures2D[NonUniformResourceIndex(pc.src.w)].Load(int3(depthPixel, 0)).a;
        if (materialFlag < 0.0) return hdr;
    }
    if (targetLinearDepth <= frame.volumeParameters.y) return hdr;
    float2 integrated = bilateralScatterUpsample(uv, targetLinearDepth,
                                                pc.src.y, scatterWidth, scatterHeight);
    // Short wavelengths scatter more strongly. Apply the matching extinction
    // even in shadow, where there is no incoming directional radiance.
    const float3 scatteringAlbedo = float3(0.23, 0.48, 1.0);
    float3 incident = max(frame.directionalColor.rgb, 0.0) * max(frame.directionalDirectionIntensity.w, 0.0);
    float3 scatter = incident * scatteringAlbedo * integrated.x;
    return float4(max(hdr.rgb, 0.0) * (1.0 - integrated.y) + scatter, hdr.a);
}
