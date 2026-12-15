// Half-resolution, scene-space SSAO and an edge-protected bilateral filter.
// common.slang must be included first.

float3 airWorldFromDepth(FrameData frame, float2 uv, float depth) {
    // Viewports and the RH_ZO camera projection share the renderer's screen UV
    // convention. Do not add another Y flip here.
    float4 worldH = mul(frame.inverseViewProjection, float4(uv * 2.0 - 1.0, depth, 1.0));
    return worldH.xyz / max(abs(worldH.w), 1.0e-7);
}

float airLinearDistance(FrameData frame, float2 uv, float depth) {
    float3 world = airWorldFromDepth(frame, uv, depth);
    return length(world - frame.cameraPosition.xyz);
}

float3 airReadWorldNormal(uint textureId, int2 pixel) {
    float3 normal = kTextures2D[NonUniformResourceIndex(textureId)].Load(int3(pixel, 0)).xyz;
    float lengthSquared = dot(normal, normal);
    return lengthSquared > 1.0e-8 ? normal * rsqrt(lengthSquared) : float3(0.0, 1.0, 0.0);
}

// Both air buffers have ceil(fullExtent/2) texels. Choose the same full-res
// sample at generation and reconstruction, including odd sizes and exact
// half-pixel ties where separately rounded UV products can disagree.
int2 airDepthPixel(int2 halfPixel, int2 fullExtent) {
    return halfPixel * 2 + (1 - (fullExtent & 1));
}

float evaluateSceneAo(FrameData frame, int2 aoPixel, uint depthId, uint normalId) {
    uint width;
    uint height;
    kTextures2D[NonUniformResourceIndex(depthId)].GetDimensions(width, height);
    int2 extent = int2(width, height);
    int2 centerPixel = airDepthPixel(aoPixel, extent);
    float centerDepth = kTextures2D[NonUniformResourceIndex(depthId)].Load(int3(centerPixel, 0)).r;
    if (centerDepth == 1.0) return 1.0;

    float2 centerDepthUv = (float2(centerPixel) + 0.5) / float2(width, height);
    float3 centerPosition = airWorldFromDepth(frame, centerDepthUv, centerDepth);
    float3 normal = airReadWorldNormal(normalId, centerPixel);
    float radius = max(frame.aoParameters.x, 0.01);
    float bias = max(frame.aoParameters.z, 0.001);

    // Project the world radius onto the camera plane, then search for the
    // highest nearby blocker in each azimuth. Quadratic spacing concentrates
    // samples at contact without shrinking the world-space support.
    float viewDepth = dot(centerPosition - frame.cameraPosition.xyz, frame.skyForwardFogDensity.xyz);
    float radiusPixels = radius * float(height) / max(2.0 * viewDepth * frame.skyRightTanHalfFov.w, 1.0e-5);
    if (radiusPixels < 1.0) return 1.0;

    // Interleave four angular and radial strata, repeated every 2x2 AO texels.
    // No frame jitter. The bilateral reconstruction integrates all four strata.
    int2 cell = aoPixel & 1;
    float stratum = float(cell.x + 2 * cell.y);
    float angle = (stratum + 0.5) * (6.2831853 / 32.0);
    float2 direction = float2(cos(angle), sin(angle));
    float occlusionSum = 0.0;

    [unroll]
    for (uint i = 0; i < 8; ++i) {
        float horizon = 0.0;
        [unroll]
        for (uint j = 0; j < 3; ++j) {
            float t = (float(j) + 0.375 + 0.125 * stratum) / 3.0;
            float pixelDistance = max(1.0, t * t * radiusPixels);
            int2 samplePixel = centerPixel + int2(round(direction * pixelDistance));
            if (any(samplePixel < 0) || any(samplePixel >= extent)) continue;
            float sampleDepth = kTextures2D[NonUniformResourceIndex(depthId)].Load(int3(samplePixel, 0)).r;
            if (sampleDepth == 1.0) continue;
            float2 sampleUv = (float2(samplePixel) + 0.5) / float2(width, height);
            float3 delta = airWorldFromDepth(frame, sampleUv, sampleDepth) - centerPosition;
            float distanceSquared = dot(delta, delta);
            float facing = saturate((dot(normal, delta) - bias) * rsqrt(max(distanceSquared, 1.0e-8)));
            float rangeWeight = saturate(1.0 - distanceSquared / (radius * radius));
            horizon = max(horizon, facing * rangeWeight * rangeWeight);
        }
        occlusionSum += horizon;
        direction = float2(direction.x - direction.y, direction.x + direction.y) * 0.70710678;
    }

    // Shape the mean visibility instead of multiplying obscurance into a
    // hard clamp. Small contacts gain contrast; corners keep a soft floor.
    float visibility = 1.0 - occlusionSum * (1.0 / 8.0);
    return lerp(1.0, visibility * visibility, saturate(frame.aoParameters.y));
}

float denoiseSceneAo(FrameData frame, float2 uv, uint aoId, uint depthId, uint normalId) {
    uint aoWidth;
    uint aoHeight;
    uint fullWidth;
    uint fullHeight;
    kTextures2D[NonUniformResourceIndex(aoId)].GetDimensions(aoWidth, aoHeight);
    kTextures2D[NonUniformResourceIndex(depthId)].GetDimensions(fullWidth, fullHeight);
    int2 aoExtent = int2(aoWidth, aoHeight);
    int2 fullExtent = int2(fullWidth, fullHeight);

    float2 aoCoord = uv * float2(aoWidth, aoHeight) - 0.5;
    int2 baseAoPixel = int2(floor(aoCoord));
    int2 centerFullPixel = clamp(int2(uv * float2(fullWidth, fullHeight)), int2(0, 0), fullExtent - 1);
    float centerDepth = kTextures2D[NonUniformResourceIndex(depthId)].Load(int3(centerFullPixel, 0)).r;

    // Four gathers cover the 4x4 kernel. Even the repeat sampler includes
    // every clamped edge texel; extra wrapped taps only veto this shortcut.
    // Both a weighted mean of neutral AO and the no-match fallback are 1.
    float4 minimumAo = 1.0;
    [unroll]
    for (int gy = 0; gy <= 2; gy += 2) {
        [unroll]
        for (int gx = 0; gx <= 2; gx += 2) {
            float2 gatherUv = float2(baseAoPixel + int2(gx, gy)) / float2(aoWidth, aoHeight);
            minimumAo = min(minimumAo, kTextures2D[NonUniformResourceIndex(aoId)].GatherRed(
                kSamplers[NonUniformResourceIndex(frame.linearSampler)], gatherUv));
        }
    }
    if (centerDepth == 1.0 || all(minimumAo == 1.0)) return 1.0;

    float2 centerDepthUv = (float2(centerFullPixel) + 0.5) / float2(fullWidth, fullHeight);
    float3 centerPosition = airWorldFromDepth(frame, centerDepthUv, centerDepth);
    float3 centerNormal = airReadWorldNormal(normalId, centerFullPixel);

    float strength = saturate(frame.aoParameters.w);
    float radius = max(frame.aoParameters.x, 0.01);
    float depthSigma = max(0.01, radius * lerp(0.16, 0.06, strength));
    float normalPower = lerp(4.0, 12.0, strength);
    float sum = 0.0;
    float weightSum = 0.0;

    // A 4x4 low-resolution footprint supplies both the denoising kernel and
    // smooth full-resolution reconstruction; no nearest-neighbour AO blocks.
    [unroll]
    for (int y = -1; y <= 2; ++y) {
        [unroll]
        for (int x = -1; x <= 2; ++x) {
            int2 tapAoPixel = clamp(baseAoPixel + int2(x, y), int2(0, 0), aoExtent - 1);
            int2 tapFullPixel = airDepthPixel(tapAoPixel, fullExtent);
            float tapDepth = kTextures2D[NonUniformResourceIndex(depthId)].Load(int3(tapFullPixel, 0)).r;
            float3 tapNormal = airReadWorldNormal(normalId, tapFullPixel);
            float tapAo = kTextures2D[NonUniformResourceIndex(aoId)].Load(int3(tapAoPixel, 0)).r;
            float2 tapDepthUv = (float2(tapFullPixel) + 0.5) / float2(fullWidth, fullHeight);
            // Plane distance permits filtering along strongly foreshortened
            // treads without importing AO from a parallel tread above them.
            float3 delta = airWorldFromDepth(frame, tapDepthUv, tapDepth) - centerPosition;
            float depthDifference = abs(dot(centerNormal, delta));
            float normalAgreement = saturate(dot(centerNormal, tapNormal));
            // Mask rejected weights instead of branching between independent
            // fetches; each lane still uses the original bilateral support.
            bool accepted = tapDepth != 1.0 && dot(delta, delta) <= radius * radius
                         && depthDifference <= depthSigma * 4.0 && normalAgreement >= 0.35;
            float2 spatialDelta = float2(tapAoPixel) - aoCoord;
            float spatialWeight = exp2(-0.7213475 * dot(spatialDelta, spatialDelta));
            float depthWeight = exp2(-1.442695 * depthDifference / depthSigma);
            float normalWeight = pow(normalAgreement, normalPower);
            float weight = accepted ? spatialWeight * depthWeight * normalWeight : 0.0;
            sum += tapAo * weight;
            weightSum += weight;
        }
    }

    // No depth/normal-compatible low-res tap exists at this silhouette pixel;
    // use neutral AO rather than leaking a neighboring surface's dark value.
    return weightSum > 1.0e-5 ? saturate(sum / weightSum) : 1.0;
}
