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
};

struct ObjectData {
    float4x4 model;
    float4x4 normalMatrix;
    float4 baseColor;
    float4 materialFactors;
    float4 emissive;
    uint4 textureIds;
};

struct PushConstants {
    FrameData* frame;
    ObjectData* object;
};
[[vk::push_constant]] ConstantBuffer<PushConstants> pc;

[[vk::binding(0, 0)]] Texture2D<float4> kTextures2D[];
[[vk::binding(1, 0)]] SamplerState kSamplers[];

struct VertexInput {
    [[vk::location(0)]] float3 position;
    [[vk::location(1)]] float3 normal;
    [[vk::location(2)]] float2 texCoord;
};

struct VertexOutput {
    float4 position : SV_Position;
    float3 worldPosition : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 texCoord : TEXCOORD2;
    float4 shadowPosition : TEXCOORD3;
};

[shader("vertex")]
VertexOutput vertexMain(VertexInput input) {
    FrameData frame = *pc.frame;
    ObjectData object = *pc.object;
    float4 world = mul(object.model, float4(input.position, 1.0));
    VertexOutput output;
    output.position = mul(frame.viewProjection, world);
    output.worldPosition = world.xyz;
    output.worldNormal = normalize(mul((float3x3)object.normalMatrix, input.normal));
    output.texCoord = input.texCoord;
    output.shadowPosition = mul(frame.lightViewProjection, world);
    return output;
}

float3 fresnelSchlick(float cosTheta, float3 f0) {
    return f0 + (1.0 - f0) * pow(saturate(1.0 - cosTheta), 5.0);
}

float distributionGGX(float3 normal, float3 halfVector, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float nDotH = max(dot(normal, halfVector), 0.0);
    float nDotH2 = nDotH * nDotH;
    float denominator = nDotH2 * (a2 - 1.0) + 1.0;
    return a2 / max(3.14159265 * denominator * denominator, 0.0001);
}

float geometrySchlickGGX(float nDotV, float roughness) {
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return nDotV / max(nDotV * (1.0 - k) + k, 0.0001);
}

float3 evaluateBrdf(float3 normal, float3 viewDirection, float3 lightDirection,
                    float3 albedo, float metallic, float roughness) {
    float3 halfVector = normalize(viewDirection + lightDirection);
    float nDotL = max(dot(normal, lightDirection), 0.0);
    float nDotV = max(dot(normal, viewDirection), 0.0);
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
    float3 fresnel = fresnelSchlick(max(dot(halfVector, viewDirection), 0.0), f0);
    float distribution = distributionGGX(normal, halfVector, roughness);
    float geometry = geometrySchlickGGX(nDotV, roughness) * geometrySchlickGGX(nDotL, roughness);
    float3 specular = distribution * geometry * fresnel / max(4.0 * nDotV * nDotL, 0.001);
    float3 diffuse = (1.0 - fresnel) * (1.0 - metallic) * albedo / 3.14159265;
    return (diffuse + specular) * nDotL;
}

float3 pointGlow(FrameData frame, float3 worldPosition) {
    float3 cameraToSurface = worldPosition - frame.cameraPosition.xyz;
    float surfaceDepth = length(cameraToSurface);
    float3 rayDirection = cameraToSurface / max(surfaceDepth, 0.0001);
    float3 glow = float3(0.0, 0.0, 0.0);
    for (uint i = 0; i < min(frame.pointLightCount, 4u); ++i) {
        float radius = frame.pointGlowRadius[i];
        if (radius <= 0.0) continue;
        float3 cameraToLight = frame.pointPositionRange[i].xyz - frame.cameraPosition.xyz;
        float lightDepth = dot(cameraToLight, rayDirection);
        // A visible opaque surface in front of the light blocks its halo.
        if (lightDepth <= 0.0 || surfaceDepth + max(radius * 0.08, 0.015) < lightDepth) continue;
        float closestDistance = length(cameraToLight - rayDirection * lightDepth);
        float radialDistance = closestDistance / radius;
        float falloff = exp(-2.4 * radialDistance * radialDistance) / (1.0 + lightDepth * 0.025);
        float strength = min(max(frame.pointColorIntensity[i].w, 0.0) * 0.02, 0.85);
        glow += frame.pointColorIntensity[i].rgb * strength * falloff;
    }
    return glow;
}

float shadowFactor(FrameData frame, float4 shadowPosition) {
    float3 projected = shadowPosition.xyz / max(shadowPosition.w, 0.0001);
    float2 uv = projected.xy * 0.5 + 0.5;
    if (uv.x <= 0.0 || uv.x >= 1.0 || uv.y <= 0.0 || uv.y >= 1.0 || projected.z <= 0.0 || projected.z >= 1.0) {
        return 1.0;
    }
    float receiver = projected.z - 0.0015;
    int size = int(frame.shadowMapSize);
    int2 center = int2(uv * size);
    float lit = 0.0;
    [unroll]
    for (int y = -1; y <= 1; ++y) {
        [unroll]
        for (int x = -1; x <= 1; ++x) {
            // D32 filtering is optional. Fetch exact texels before the PCF comparison.
            int2 pixel = clamp(center + int2(x, y), int2(0), int2(size - 1));
            float depth = kTextures2D[NonUniformResourceIndex(frame.shadowTexture)].Load(int3(pixel, 0)).r;
            lit += receiver <= depth ? 1.0 : 0.18;
        }
    }
    return lit / 9.0;
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target0 {
    FrameData frame = *pc.frame;
    ObjectData object = *pc.object;
    float4 base = object.baseColor;
    if (object.textureIds.x != 0xffffffffu) {
        base *= kTextures2D[NonUniformResourceIndex(object.textureIds.x)].Sample(
            kSamplers[NonUniformResourceIndex(frame.linearSampler)], input.texCoord);
    }
    float metallic = saturate(object.materialFactors.x);
    float roughness = clamp(object.materialFactors.y, 0.045, 1.0);
    if (object.textureIds.y != 0xffffffffu) {
        float4 mr = kTextures2D[NonUniformResourceIndex(object.textureIds.y)].Sample(
            kSamplers[NonUniformResourceIndex(frame.linearSampler)], input.texCoord);
        roughness *= mr.g;
        metallic *= mr.b;
    }
    float3 normal = normalize(input.worldNormal);
    if (object.textureIds.z != 0xffffffffu) {
        float3 tangentNormal = kTextures2D[NonUniformResourceIndex(object.textureIds.z)].Sample(
            kSamplers[NonUniformResourceIndex(frame.linearSampler)], input.texCoord).xyz * 2.0 - 1.0;
        float3 dpdx = ddx(input.worldPosition);
        float3 dpdy = ddy(input.worldPosition);
        float2 duvdx = ddx(input.texCoord);
        float2 duvdy = ddy(input.texCoord);
        float uvDeterminant = duvdx.x * duvdy.y - duvdx.y * duvdy.x;
        if (abs(uvDeterminant) > 1e-8) {
            float inverseDeterminant = 1.0 / uvDeterminant;
            float3 tangentCandidate = (dpdx * duvdy.y - dpdy * duvdx.y) * inverseDeterminant;
            float3 bitangentCandidate = (-dpdx * duvdy.x + dpdy * duvdx.x) * inverseDeterminant;
            float3 tangent = tangentCandidate - normal * dot(normal, tangentCandidate);
            if (dot(tangent, tangent) > 1e-8) {
                tangent = normalize(tangent);
                float3 bitangent = normalize(cross(normal, tangent));
                bitangent *= dot(bitangent, bitangentCandidate) < 0.0 ? -1.0 : 1.0;
                normal = normalize(tangent * tangentNormal.x + bitangent * tangentNormal.y + normal * tangentNormal.z);
            }
        }
    }
    float3 viewDirection = normalize(frame.cameraPosition.xyz - input.worldPosition);
    float3 albedo = max(base.rgb, 0.0);
    float shadow = shadowFactor(frame, input.shadowPosition);
    float3 directDirection = normalize(-frame.directionalDirectionIntensity.xyz);
    float3 radiance = frame.directionalColor.rgb * frame.directionalDirectionIntensity.w;
    float3 lighting = evaluateBrdf(normal, viewDirection, directDirection, albedo, metallic, roughness) * radiance * shadow;
    for (uint i = 0; i < min(frame.pointLightCount, 4u); ++i) {
        float3 toLight = frame.pointPositionRange[i].xyz - input.worldPosition;
        float distanceToLight = length(toLight);
        float range = max(frame.pointPositionRange[i].w, 0.001);
        float attenuation = pow(saturate(1.0 - distanceToLight / range), 2.0) / max(distanceToLight * distanceToLight, 0.25);
        float3 pointRadiance = frame.pointColorIntensity[i].rgb * frame.pointColorIntensity[i].w * attenuation;
        lighting += evaluateBrdf(normal, viewDirection, toLight / max(distanceToLight, 0.001), albedo, metallic, roughness) * pointRadiance;
    }
    float3 reflected = reflect(-viewDirection, normal);
    float3 environment = lerp(frame.environmentHorizon.rgb, frame.environmentZenith.rgb, saturate(reflected.y * 0.5 + 0.5));
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
    float3 fresnel = fresnelSchlick(max(dot(normal, viewDirection), 0.0), f0);
    lighting += frame.ambientColor.rgb * albedo * (1.0 - metallic) * 0.7;
    lighting += environment * fresnel * (1.0 - roughness * 0.78) * 0.65;
    lighting += pointGlow(frame, input.worldPosition);
    float3 emission = object.emissive.rgb;
    if (object.textureIds.w != 0xffffffffu) {
        emission *= kTextures2D[NonUniformResourceIndex(object.textureIds.w)].Sample(
            kSamplers[NonUniformResourceIndex(frame.linearSampler)], input.texCoord).rgb;
    }
    float3 color = lighting + emission;
    float distanceToCamera = length(frame.cameraPosition.xyz - input.worldPosition);
    float fogAmount = 1.0 - exp(-max(frame.environmentFogDensity.w, 0.0) * max(distanceToCamera - 4.0, 0.0));
    color = lerp(color, frame.environmentFogDensity.rgb, saturate(fogAmount));
    color = color / (color + 1.0);
    color = pow(max(color, 0.0), 1.0 / 2.2);
    return float4(color, 1.0);
}

[shader("vertex")]
float4 shadowVertexMain([[vk::location(0)]] float3 position) : SV_Position {
    FrameData frame = *pc.frame;
    ObjectData object = *pc.object;
    return mul(frame.lightViewProjection, mul(object.model, float4(position, 1.0)));
}
