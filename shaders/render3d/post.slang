// Fullscreen linear-HDR post processing. The scene and bloom pyramid are RGBA16F;
// display output is RGBA8_UNORM and therefore receives the sRGB OETF exactly once.
// ACES is the compact Narkowicz fit to the ACES RRT+ODT (not the full ACES pipeline).
#include "common.slang"

[[vk::push_constant]] ConstantBuffer<FullscreenPushConstants> pc;

[shader("vertex")]
float4 post_vertex(uint vertexId : SV_VertexID) : SV_Position {
    if (vertexId == 0) return float4(-1.0, -1.0, 0.0, 1.0);
    if (vertexId == 1) return float4( 3.0, -1.0, 0.0, 1.0);
    return float4(-1.0, 3.0, 0.0, 1.0);
}

float2 clampScreenUV(float2 uv, float2 texelSize) {
    return clamp(uv, texelSize * 0.5, 1.0 - texelSize * 0.5);
}

float3 sanitizeHdr(float3 color) {
    float3 nonnegative = max(color, 0.0);
    nonnegative = min(nonnegative, 65504.0);
    return select(isnan(color), float3(0.0), nonnegative);
}

float3 softThreshold(float3 color, float threshold, float knee) {
    color = sanitizeHdr(color);
    float brightness = max(color.r, max(color.g, color.b));
    knee = clamp(knee, 0.0, 65504.0);
    float soft = clamp(brightness - threshold + knee, 0.0, 2.0 * knee);
    soft = soft * soft / max(4.0 * knee, 1.0e-5);
    float contribution = max(brightness - threshold, soft);
    return color * (contribution / max(brightness, 1.0e-5));
}

float3 bloomPrefilterSample(int2 pixel, int2 sourceExtent, FrameData frame) {
    pixel = clamp(pixel, int2(0, 0), sourceExtent - 1);
    float3 sampleColor = kTextures2D[NonUniformResourceIndex(pc.src.x)].Load(int3(pixel, 0)).rgb;
    // Extract highlights from each source texel before any downsample filtering.
    if (pc.level == 0u) {
        return softThreshold(sampleColor, frame.bloomParameters.x, frame.bloomParameters.y);
    }
    return sanitizeHdr(sampleColor);
}

[shader("fragment")]
float4 bloomDownMain(float4 position : SV_Position) : SV_Target0 {
    FrameData frame = *pc.frame;
    float2 uv = position.xy * pc.texelSize.zw;
    int2 sourceExtent = max(int2(0.5 + 1.0 / pc.texelSize.xy), int2(1, 1));
    if (pc.level == 0u) {
        // Each half-resolution pixel covers one centered 2x2 source block.
        // Threshold every texel first, then give all four phases equal weight.
        int2 basePixel = int2(floor(position.xy * 2.0 - 0.5));
        float3 color = bloomPrefilterSample(basePixel, sourceExtent, frame) * 0.25;
        color += bloomPrefilterSample(basePixel + int2(1, 0), sourceExtent, frame) * 0.25;
        color += bloomPrefilterSample(basePixel + int2(0, 1), sourceExtent, frame) * 0.25;
        color += bloomPrefilterSample(basePixel + int2(1, 1), sourceExtent, frame) * 0.25;
        return float4(color, 1.0);
    }

    int2 centerPixel = int2(floor(uv / pc.texelSize.xy));
    // The normalized tent filter preserves finite HDR energy at coarser levels.
    float3 color = bloomPrefilterSample(centerPixel, sourceExtent, frame) * 0.20;
    color += bloomPrefilterSample(centerPixel + int2( 1, 0), sourceExtent, frame) * 0.12;
    color += bloomPrefilterSample(centerPixel + int2(-1, 0), sourceExtent, frame) * 0.12;
    color += bloomPrefilterSample(centerPixel + int2(0,  1), sourceExtent, frame) * 0.12;
    color += bloomPrefilterSample(centerPixel + int2(0, -1), sourceExtent, frame) * 0.12;
    color += bloomPrefilterSample(centerPixel + int2( 1,  1), sourceExtent, frame) * 0.04;
    color += bloomPrefilterSample(centerPixel + int2(-1,  1), sourceExtent, frame) * 0.04;
    color += bloomPrefilterSample(centerPixel + int2( 1, -1), sourceExtent, frame) * 0.04;
    color += bloomPrefilterSample(centerPixel + int2(-1, -1), sourceExtent, frame) * 0.04;
    color += bloomPrefilterSample(centerPixel + int2( 2, 0), sourceExtent, frame) * 0.04;
    color += bloomPrefilterSample(centerPixel + int2(-2, 0), sourceExtent, frame) * 0.04;
    color += bloomPrefilterSample(centerPixel + int2(0,  2), sourceExtent, frame) * 0.04;
    color += bloomPrefilterSample(centerPixel + int2(0, -2), sourceExtent, frame) * 0.04;
    return float4(color, 1.0);
}


float3 bloomTent(float2 uv, uint textureId, uint samplerId, float2 texelSize) {
    float2 center = clampScreenUV(uv, texelSize);
    float2 dx = float2(texelSize.x, 0.0);
    float2 dy = float2(0.0, texelSize.y);
    float3 color = kTextures2D[NonUniformResourceIndex(textureId)].Sample(
        kSamplers[NonUniformResourceIndex(samplerId)], center).rgb * 0.25;
    color += kTextures2D[NonUniformResourceIndex(textureId)].Sample(
        kSamplers[NonUniformResourceIndex(samplerId)], clampScreenUV(center + dx, texelSize)).rgb * 0.125;
    color += kTextures2D[NonUniformResourceIndex(textureId)].Sample(
        kSamplers[NonUniformResourceIndex(samplerId)], clampScreenUV(center - dx, texelSize)).rgb * 0.125;
    color += kTextures2D[NonUniformResourceIndex(textureId)].Sample(
        kSamplers[NonUniformResourceIndex(samplerId)], clampScreenUV(center + dy, texelSize)).rgb * 0.125;
    color += kTextures2D[NonUniformResourceIndex(textureId)].Sample(
        kSamplers[NonUniformResourceIndex(samplerId)], clampScreenUV(center - dy, texelSize)).rgb * 0.125;
    color += kTextures2D[NonUniformResourceIndex(textureId)].Sample(
        kSamplers[NonUniformResourceIndex(samplerId)], clampScreenUV(center + dx + dy, texelSize)).rgb * 0.0625;
    color += kTextures2D[NonUniformResourceIndex(textureId)].Sample(
        kSamplers[NonUniformResourceIndex(samplerId)], clampScreenUV(center + dx - dy, texelSize)).rgb * 0.0625;
    color += kTextures2D[NonUniformResourceIndex(textureId)].Sample(
        kSamplers[NonUniformResourceIndex(samplerId)], clampScreenUV(center - dx + dy, texelSize)).rgb * 0.0625;
    color += kTextures2D[NonUniformResourceIndex(textureId)].Sample(
        kSamplers[NonUniformResourceIndex(samplerId)], clampScreenUV(center - dx - dy, texelSize)).rgb * 0.0625;
    return color;
}

[shader("fragment")]
float4 bloomUpMain(float4 position : SV_Position) : SV_Target0 {
    FrameData frame = *pc.frame;
    float2 uv = position.xy * pc.texelSize.zw;
    float3 smaller = bloomTent(uv, pc.src.x, frame.linearSampler, pc.texelSize.xy);
    float3 matchingLevel = kTextures2D[NonUniformResourceIndex(pc.src.y)].Sample(
        kSamplers[NonUniformResourceIndex(frame.linearSampler)],
        clampScreenUV(uv, pc.texelSize.zw)).rgb;
    // Convex blending protects RGBA16F. The host supplies the final gain
    // via bloomParameters.z, independently of the pyramid depth.
    return float4(smaller * 0.5 + matchingLevel * 0.5, 1.0);
}

float3 acesFit(float3 color) {
    // The fit is already display-white above roughly 8; the cap prevents
    // polynomial intermediates from overflowing on extreme finite HDR values.
    color = clamp(color, 0.0, 16.0);
    return (color * (2.51 * color + 0.03)) /
           (color * (2.43 * color + 0.59) + 0.14);
}

float3 srgbOetf(float3 linearColor) {
    float3 color = saturate(linearColor);
    float3 low = color * 12.92;
    float3 high = 1.055 * pow(color, 1.0 / 2.4) - 0.055;
    return select(color <= 0.0031308, low, high);
}

float safeExposureEV(float exposureEV) {
    return isfinite(exposureEV) ? clamp(exposureEV, -16.0, 16.0) : 0.0;
}

float3 displayCurve(float3 color, float exposureEV, uint toneMap, bool applyToneMap) {
    color = sanitizeHdr(color) * exp2(safeExposureEV(exposureEV));
    if (applyToneMap && toneMap == 0u) {
        color = acesFit(color);
    }
    // Linear mode bypasses the curve; clipping happens only at the final
    // UNORM-range mapping, not in the scene or bloom intermediates.
    return srgbOetf(color);
}

float3 debugDisplay(float3 color) {
    return srgbOetf(sanitizeHdr(color));
}

[shader("fragment")]
float4 toneMapMain(float4 position : SV_Position) : SV_Target0 {
    FrameData frame = *pc.frame;
    float2 uv = position.xy * pc.texelSize.zw;
    uint debugView = frame.debugFlags.w;
    float exposureEV = safeExposureEV(frame.outputParams.x);
    uint toneMap = uint(frame.outputParams.y);
    float3 hdr = sanitizeHdr(kTextures2D[NonUniformResourceIndex(pc.src.x)].Sample(
        kSamplers[NonUniformResourceIndex(frame.linearSampler)], uv).rgb);

    float3 outputColor;
    if (debugView == 1u) { // Rec. 709 luminance in scene-linear RGB, before the display curve.
        float3 bloom = 0.0;
        if (frame.effectFlags.w != 0u) {
            bloom = sanitizeHdr(kTextures2D[NonUniformResourceIndex(pc.src.y)].Sample(
                kSamplers[NonUniformResourceIndex(frame.linearSampler)], uv).rgb);
        }
        float3 scene = hdr + bloom * frame.bloomParameters.z;
        float luminance = dot(scene, float3(0.2126, 0.7152, 0.0722));
        outputColor = displayCurve(luminance.xxx, exposureEV, toneMap, false);
    } else if (debugView == 7u) { // Bloom-only diagnostic; absent/disabled means neutral black.
        float3 bloom = 0.0;
        if (frame.effectFlags.w != 0u) {
            bloom = sanitizeHdr(kTextures2D[NonUniformResourceIndex(pc.src.y)].Sample(
                kSamplers[NonUniformResourceIndex(frame.linearSampler)], uv).rgb);
        }
        outputColor = displayCurve(bloom, exposureEV, toneMap, true);
    } else if (debugView >= 2u && debugView <= 9u) {
        uint debugTexture = pc.src.w;
        if (debugView == 4u) debugTexture = frame.screenTextureIds.y;
        if (debugView == 5u) debugTexture = frame.shadowTexture;
        if (debugView == 6u) debugTexture = frame.screenTextureIds.x;

        float3 diagnostic = 0.0;
        if (debugView == 6u &&
            (frame.effectFlags.y == 0u || debugTexture == 0xffffffffu)) {
            // AO is explicitly neutral when disabled; never sample an absent image.
            diagnostic = 1.0;
        } else if (debugView == 2u || debugView == 3u ||
                   debugView == 8u || debugView == 9u) {
            // Lumen writes encoded Normal and the material diagnostics directly to HDR.
            // In particular Normal is already N*0.5+0.5; do not remap it again.
            if (debugTexture != 0xffffffffu) {
                diagnostic = sanitizeHdr(kTextures2D[NonUniformResourceIndex(debugTexture)].Sample(
                    kSamplers[NonUniformResourceIndex(frame.linearSampler)], uv).rgb);
            }
        } else if (debugView == 6u) {
            float aoValue = kTextures2D[NonUniformResourceIndex(debugTexture)].Sample(
                kSamplers[NonUniformResourceIndex(frame.linearSampler)], uv).r;
            diagnostic = float3(aoValue, aoValue, aoValue);
        } else if (debugTexture != 0xffffffffu) {
            if (debugView == 4u || debugView == 5u) {
                // Depth formats are not assumed to support linear filtering.
                uint2 sourceExtent = debugView == 5u
                    ? uint2(frame.shadowMapSize, frame.shadowMapSize)
                    : uint2(max(uint(frame.cameraPlanes.z), 1u), max(uint(frame.cameraPlanes.w), 1u));
                int2 sourcePixel = int2(uv * float2(sourceExtent));
                sourcePixel = clamp(sourcePixel, int2(0, 0), int2(sourceExtent) - 1);
                float depthValue = kTextures2D[NonUniformResourceIndex(debugTexture)].Load(int3(sourcePixel, 0)).r;
                diagnostic = float3(depthValue, depthValue, depthValue);
            } else {
                diagnostic = sanitizeHdr(kTextures2D[NonUniformResourceIndex(debugTexture)].Sample(
                    kSamplers[NonUniformResourceIndex(frame.linearSampler)], uv).rgb);
            }
        }
        if (debugView == 5u) { // Shadow visualization is an inverted depth field.
            diagnostic = 1.0 - diagnostic;
        }
        if (debugView == 4u) {
            // Linearize perspective depth to a logarithmic near-to-far view.
            float nearPlane = max(frame.cameraPlanes.x, 1.0e-4);
            float farPlane = max(frame.cameraPlanes.y, nearPlane + 1.0e-4);
            float depthValue = diagnostic.r;
            float viewDistance = nearPlane * farPlane /
                max(farPlane - depthValue * (farPlane - nearPlane), 1.0e-4);
            float normalizedDepth = log2(1.0 + viewDistance / nearPlane) /
                                    log2(1.0 + farPlane / nearPlane);
            diagnostic = float3(normalizedDepth, normalizedDepth, normalizedDepth);
        }
        // Diagnostic modes bypass exposure, tone mapping, bloom, scatter and AA.
        outputColor = debugDisplay(diagnostic);
    } else {
        float3 bloom = 0.0;
        if (frame.effectFlags.w != 0u) {
            bloom = sanitizeHdr(kTextures2D[NonUniformResourceIndex(pc.src.y)].Sample(
                kSamplers[NonUniformResourceIndex(frame.linearSampler)], uv).rgb);
        }
        outputColor = displayCurve(hdr + bloom * frame.bloomParameters.z,
                                   exposureEV, toneMap, true);
    }
    return float4(outputColor, 1.0);
}

float luma(float3 color) {
    return dot(color, float3(0.299, 0.587, 0.114));
}

float3 fxaaSample(float2 uv, float2 pixelOffset, FrameData frame) {
    float2 sampleUV = clampScreenUV(uv + pixelOffset * pc.texelSize.xy, pc.texelSize.xy);
    // Contrast rejection and span termination diverge within a quad. Implicit
    // derivatives here can yield invalid anisotropic footprints, even at one mip.
    return kTextures2D[NonUniformResourceIndex(pc.src.x)].SampleLevel(
        kSamplers[NonUniformResourceIndex(frame.linearSampler)], sampleUV, 0.0).rgb;
}

// Walk along the boundary (halfway between the two edge pixels) until it
// turns or ends. Only luma is searched; distant colors never enter the result.
float2 fxaaSpan(float2 uv, float2 offset, float2 tangent, float midpoint,
                float threshold, FrameData frame) {
    static const float steps[] = {1.0, 2.0, 3.0, 5.0, 8.0};
    for (int i = 0; i < 5; ++i) {
        float delta = luma(fxaaSample(uv, offset + tangent * steps[i], frame)) - midpoint;
        if (abs(delta) >= threshold) return float2(steps[i], delta);
    }
    return float2(12.0, 0.0);
}

[shader("fragment")]
float4 fxaaMain(float4 position : SV_Position) : SV_Target0 {
    FrameData frame = *pc.frame;
    float2 uv = position.xy * pc.texelSize.zw;
    float3 center = fxaaSample(uv, float2(0.0, 0.0), frame);
    if (frame.debugFlags.w != 0u) return float4(center, 1.0);

    float lumaCenter = luma(center);
    float3 north = fxaaSample(uv, float2( 0.0, -1.0), frame);
    float3 south = fxaaSample(uv, float2( 0.0,  1.0), frame);
    float3 west  = fxaaSample(uv, float2(-1.0,  0.0), frame);
    float3 east  = fxaaSample(uv, float2( 1.0,  0.0), frame);
    float n = luma(north), s = luma(south), w = luma(west), e = luma(east);
    float low = min(lumaCenter, min(min(n, s), min(w, e)));
    float high = max(lumaCenter, max(max(n, s), max(w, e)));
    float contrast = high - low;
    if (contrast < max(0.025, high * 0.10)) return float4(center, 1.0);

    // FXAA quality pass: second differences distinguish a horizontal edge
    // from a vertical one, including cases with a single-pixel-wide stroke.
    float nw = luma(fxaaSample(uv, float2(-1.0, -1.0), frame));
    float ne = luma(fxaaSample(uv, float2( 1.0, -1.0), frame));
    float sw = luma(fxaaSample(uv, float2(-1.0,  1.0), frame));
    float se = luma(fxaaSample(uv, float2( 1.0,  1.0), frame));
    float horizontal = abs(nw + sw - 2.0 * w) + 2.0 * abs(n + s - 2.0 * lumaCenter)
                     + abs(ne + se - 2.0 * e);
    float vertical = abs(nw + ne - 2.0 * n) + 2.0 * abs(w + e - 2.0 * lumaCenter)
                   + abs(sw + se - 2.0 * s);
    bool alongX = horizontal >= vertical;
    float2 tangent = alongX ? float2(1.0, 0.0) : float2(0.0, 1.0);
    float3 negative = alongX ? north : west;
    float3 positive = alongX ? south : east;
    bool flip = abs(luma(negative) - lumaCenter) > abs(luma(positive) - lumaCenter);
    float3 neighbor = flip ? negative : positive;
    float gradient = luma(neighbor) - lumaCenter;
    float2 offset = tangent.yx * (flip ? -0.5 : 0.5);
    float midpoint = lumaCenter + 0.5 * gradient;
    float threshold = 0.25 * abs(gradient);
    float2 a = fxaaSpan(uv, offset, -tangent, midpoint, threshold, frame);
    float2 b = fxaaSpan(uv, offset,  tangent, midpoint, threshold, frame);
    float2 nearest = a.x < b.x ? a : b;
    float coverage = 0.5 - nearest.x / (a.x + b.x);
    if (nearest.y * gradient <= 0.0) coverage = 0.0;

    // Suppress subpixel aliasing without softening straight edges. Limit
    // the correction to a convex mix with the immediate cross-edge texel.
    float local = (2.0 * (n + s + w + e) + nw + ne + sw + se) / 12.0;
    float subpixel = smoothstep(0.0, contrast, abs(local - lumaCenter));
    float blend = max(coverage, 0.45 * subpixel * subpixel);
    return float4(lerp(center, neighbor, blend), 1.0);
}
