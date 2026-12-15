// Sky and output helpers; matching irradiance environment is baked by src/render3d/ibl.cpp.
// Inputs are linear scene colors; directions are world-space with +Y up.
// Right-handed like glm::rotate: positive yaw turns +Z toward +X.
// Sky and IBL pass the inverse yaw to transform world rays into probe space.
float3 rotateEnvironmentY(float3 direction, float angle) {
    float s = sin(angle);
    float c = cos(angle);
    return float3(c * direction.x + s * direction.z, direction.y,
                  c * direction.z - s * direction.x);
}
float3 legacyDisplayEncode(float3 hdrColor, float exposureEV) {
    float3 exposed = max(hdrColor, 0.0) * exp2(exposureEV);
    float3 numerator = exposed * (2.51 * exposed + 0.03);
    float3 denominator = exposed * (2.43 * exposed + 0.59) + 0.14;
    float3 mapped = saturate(numerator / max(denominator, 1e-6));
    float3 low = 12.92 * mapped;
    float3 high = 1.055 * pow(mapped, 1.0 / 2.4) - 0.055;
    return lerp(low, high, step(0.0031308, mapped));
}

// Smooth at the horizon, exactly the authored sky colors at y = 0 and +/-1.
// Keep the radiance profile in sync with evaluateEnvironment in ibl.cpp.
float horizonProfile(float y) {
    return (1.0 - y * y) / (1.0 + 38.0 * y * y);
}

float3 proceduralSky(FrameData frame, float3 worldDirection) {
    return max(lerp(frame.skyZenithStarDensity.rgb, frame.skyHorizonStarScale.rgb,
                    horizonProfile(worldDirection.y)), 0.0);
}

// A first-order, forward-biased haze lobe. The lower atmosphere contributes
// more than clear high-altitude air. Fade it in with optical depth so nearby
// objects retain the authored thin distance fog. This is separate from IBL.
float3 hazeRadiance(FrameData frame, float3 ray, float opacity) {
    float3 source = max(frame.directionalColor.rgb * frame.directionalDirectionIntensity.w, 0.0);
    float forward = dot(ray, -frame.directionalDirectionIntensity.xyz);
    float phase = 1.0 + 0.20 * forward;
    float lower = 1.0 - smoothstep(-0.156, 0.076, ray.y);
    return frame.environmentFogDensity.rgb * (1.0 + lower * phase * opacity * opacity * source * float3(0.89, 0.83, 0.59));
}
