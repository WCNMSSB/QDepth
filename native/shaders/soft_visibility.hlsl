// Reproject foreground samples and compare them to virtual surfaces.
#include "soft_common.hlsl"
[[vk::binding(1, 0)]] StructuredBuffer<uint2> preprocessed;
[[vk::binding(2, 0)]] Texture2DArray<float> sceneDepth;
[[vk::binding(3, 0)]] RWStructuredBuffer<uint> mask;
[[vk::binding(4, 0)]] StructuredBuffer<float4> quads;

#ifdef Q3_OPEN_FILTER
typedef float2 DepthSample;
DepthSample loadPreprocessed(int2 p, uint eye) {
    return asfloat(preprocessed[depthIndex(p, eye)]);
}
#else
typedef float4 DepthSample;
#define _PreprocessedEnvironmentDepthTexture_TexelSize float4(1.0 / float2(size.xy), float2(size.xy))
#define _EnvironmentDepthZBufferParams env
#define unity_StereoEyeIndex uint(window.z)

// Explicit finite conversion also works on ARM lavapipe versions whose
// LLVM backend cannot lower SPIR-V UnpackHalf2x16.
float2 unpackFinite(uint2 bits) {
    uint2 mag = bits & 0x7fffu;
    float2 value = mag >= 1024u ? asfloat((mag << 13) + 0x38000000u)
                               : float2(mag) * (1.0 / 16777216.0);
    return (bits & 0x8000u) ? -value : value;
}

float4 loadPreprocessed(int2 p, uint eye) {
    uint2 packed = preprocessed[depthIndex(p, eye)];
    float2 lo = unpackFinite(packed & 0xffffu);
    float2 hi = unpackFinite(packed >> 16);
    return float4(lo.x, hi.x, lo.y, hi.y);
}
#endif

// Bilinear interpolation at normalized, top-down texture coordinates.
DepthSample SamplePreprocessedDepth(float2 uv, uint eye) {
    float2 p = uv * float2(size.xy) - 0.5;
    int2 i = int2(floor(p));
    float2 t = frac(p);
    return lerp(lerp(loadPreprocessed(i, eye),
                     loadPreprocessed(i + int2(1, 0), eye), t.x),
                lerp(loadPreprocessed(i + int2(0, 1), eye),
                     loadPreprocessed(i + int2(1, 1), eye), t.x), t.y);
}

#ifndef Q3_OPEN_FILTER
#include "meta_visibility.hlsl"
#endif

float virtualInverseDepth(float2 uv) {
    float invZ = 1.0 / env.z;
    if (rect.z > 0 && rect.w > 0) {
        int2 offset = min(int2(uv * float2(rect.zw)), rect.zw - 1);
        if (dx.w != 0.0) offset.y = rect.w - 1 - offset.y;
        int2 texel = rect.xy + offset;
        float raw = sceneDepth.Load(int4(texel, int(window.w), 0));
        invZ = max(invZ, window.x + raw * window.y);
    }
    // A quad is stored as its inverse-depth plane and two local coordinate
    // transforms. Positive reciprocal depths increase toward the viewer.
    float3 ray = float3(uv, 1.0);
    for (uint i = 0; i < min(uint(env.w), 8u); ++i) {
        float z = dot(quads[3*i+2].xyz, ray);
        if (z > invZ) {
            float4 u = quads[3*i];
            float4 v = quads[3*i+1];
            float2 local = float2(dot(u.xyz, ray), dot(v.xyz, ray)) / z + float2(u.w, v.w);
            if (all(abs(local) <= 1.0)) invZ = z;
        }
    }
    return invZ;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= size.zw)) return;
    float2 uv = (float2(id.xy) + 0.5) / float2(size.zw);
    float invZ = virtualInverseDepth(uv);
    float3 p = (dx.xyz * uv.x + dy.xyz * uv.y + d0.xyz) / invZ + origin.xyz;
    float visibility = 1.0;
    if (p.z > 0.0 && all(p.xy >= 0.0) && all(p.xy <= p.z)) {
#ifdef Q3_OPEN_FILTER
        float2 fg = SamplePreprocessedDepth(p.xy / p.z, uint(window.z));
        // The ratio of virtual to measured depth crosses one at contact.
        // Fade over +/-2% to soften intersections with tracked surfaces.
        float ratio = p.z * fg.y / max(fg.x, 1e-6);
        visibility = 1.0 - smoothstep(0.0, 1.0, fg.x) * smoothstep(0.98, 1.02, ratio);
#else
        // At the far plane the SDK's depth interval collapses to zero.
        float ndcZ = env.x / p.z - env.y;
        if (ndcZ >= -1.0 && ndcZ < 1.0)
            visibility = CalculateEnvironmentDepthSoftOcclusion(p.xy / p.z, p.z);
#endif
    }
    uint index = (uint(window.z) * size.w + id.y) * size.z + id.x;
    mask[index] = uint(saturate(visibility) * 255.0 + 0.5) << 24;
}
