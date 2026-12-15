// Low-resolution, depth-truncated single scattering and depth-aware upsampling.
// common.slang and shadow.slang must be included first.

float henyeyGreenstein(float cosineAngle) {
    const float anisotropy = 0.60;
    float g2 = anisotropy * anisotropy;
    float denominator = max(1.0 + g2 - 2.0 * anisotropy * clamp(cosineAngle, -1.0, 1.0), 0.02);
    return (1.0 - g2) / (12.5663706 * denominator * sqrt(denominator));
}

// Return the lit part of the extinction integral (including phase) and 1-T.
// These scalars share the same optical depth and can be filtered together.
float2 evaluateSingleScatter(FrameData frame, float3 surfacePosition, float surfaceDistance) {
    // A shallow aerosol layer, independent of the scene's uniform distance fog.
    // World Y is height above the ground plane, in the same units as density^-1.
    const float scaleHeight = 3.0;
    float density = 0.55 * max(frame.volumeParameters.x, 0.0);
    float startDistance = max(frame.volumeParameters.y, 0.0);
    float configuredMaxDistance = frame.volumeParameters.w;
    float maxDistance = configuredMaxDistance > 0.0 ? configuredMaxDistance : frame.cameraPlanes.y;
    float endDistance = min(surfaceDistance, maxDistance);
    if (density <= 0.0 || endDistance <= startDistance) return 0.0;

    uint stepCount = clamp(uint(max(frame.volumeParameters.z, 1.0) + 0.5), 4u, 12u);
    float stepLength = (endDistance - startDistance) / float(stepCount);
    float3 rayDirection = normalize(surfacePosition - frame.cameraPosition.xyz);
    float3 lightRayDirection = normalize(frame.directionalDirectionIntensity.xyz);
    float phase = henyeyGreenstein(dot(lightRayDirection, -rayDirection));
    float transmittance = 1.0;
    float scattered = 0.0;
    [loop]
    for (uint i = 0; i < stepCount; ++i) {
        float segmentStartDistance = startDistance + float(i) * stepLength;
        float distanceAlongRay = segmentStartDistance + 0.5 * stepLength;
        float3 samplePosition = frame.cameraPosition.xyz + rayDirection * distanceAlongRay;
        float visibility = airShadowVisibility(frame, samplePosition);
        float extinction = density * exp(-max(samplePosition.y, 0.0) / scaleHeight);
        float segmentT = exp(-extinction * stepLength);
        scattered += visibility * transmittance * (1.0 - segmentT);
        transmittance *= segmentT;
    }
    return float2(scattered * phase, 1.0 - transmittance);
}

float2 bilateralScatterUpsample(float2 uv, float targetLinearDepth,
                               uint scatterId, uint scatterWidth, uint scatterHeight) {
    float2 scatterCoord = uv * float2(scatterWidth, scatterHeight) - 0.5;
    int2 basePixel = int2(floor(scatterCoord));
    float2 blend = frac(scatterCoord);
    int2 scatterExtent = int2(scatterWidth, scatterHeight);
    float depthSigma = max(0.08, targetLinearDepth * 0.015);
    float cutoff = depthSigma * 4.0;
    float2 sum = 0.0;
    float weightSum = 0.0;

    [unroll]
    for (int y = 0; y <= 1; ++y) {
        [unroll]
        for (int x = 0; x <= 1; ++x) {
            int2 pixel = clamp(basePixel + int2(x, y), int2(0, 0), scatterExtent - 1);
            float4 sampleValue = kTextures2D[NonUniformResourceIndex(scatterId)].Load(int3(pixel, 0));
            float sampleDepth = sampleValue.a;
            if (sampleDepth <= 0.0) continue;
            float depthDifference = abs(sampleDepth - targetLinearDepth);
            if (depthDifference > cutoff) continue;

            float wx = x == 0 ? 1.0 - blend.x : blend.x;
            float wy = y == 0 ? 1.0 - blend.y : blend.y;
            float spatialWeight = wx * wy;
            float depthWeight = exp2(-1.442695 * depthDifference / depthSigma);
            float weight = spatialWeight * depthWeight;
            sum += sampleValue.rg * weight;
            weightSum += weight;
        }
    }

    return weightSum > 1.0e-5 ? sum / weightSum : 0.0;
}
