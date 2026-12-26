// Foreground filtering for both Vulkan and OpenGL ES.
#include "soft_common.hlsl"
[[vk::binding(0, 0)]] StructuredBuffer<uint> maskedDepth;
[[vk::binding(1, 0)]] RWStructuredBuffer<uint2> preprocessed;

#ifdef Q3_OPEN_FILTER
// Binomial weights [1,2,1] on each axis. A missing sample contributes
// neither coverage nor depth. Keep depth premultiplied until reprojection.
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= size.xy)) return;
    uint eye = uint(window.z);
    float weight = 0.0, depthSum = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            uint raw = maskedDepth[depthIndex(int2(id.xy) + int2(x, y), eye)];
            if (raw == 0u || raw >= 65535u) continue;
            float w = float((2 - abs(x)) * (2 - abs(y)));
            weight += w;
            depthSum += w * float(raw);
        }
    }
    // D16 is affine in inverse optical depth, so convert the sum once.
    float inverseSum = (depthSum * (2.0 / 65535.0) + weight * (env.y - 1.0)) / env.x;
    preprocessed[depthIndex(int2(id.xy), eye)] = asuint(float2(weight, inverseSum) / 16.0);
}
#else
#define _EnvironmentDepthTexture_TexelSize float4(1.0 / float2(size.xy), float2(size.xy))

// Match Texture2DArray.Gather on a clamp-to-edge D16_UNORM texture.
struct DepthBufferTexture {
    float4 Gather(uint samplerIndex, float3 uv) {
        int2 p = int2(floor(uv.xy * float2(size.xy) - 0.5));
        uint eye = uint(uv.z);
        uint4 samples = uint4(maskedDepth[depthIndex(p + int2(0, 1), eye)],
                              maskedDepth[depthIndex(p + int2(1, 1), eye)],
                              maskedDepth[depthIndex(p + int2(1, 0), eye)],
                              maskedDepth[depthIndex(p, eye)]);
        return float4(samples & 0xffffu) / 65535.0;
    }
};

static DepthBufferTexture _EnvironmentDepthTexture;
static const uint sampler_EnvironmentDepthTexture = 0;

#include "meta_preprocess.hlsl"

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= size.xy)) return;
    float2 uv = (float2(id.xy) + 0.5) / float2(size.xy);
    float4 moments = CalculateMinMaxDepth(uv, window.z);
    // Same four binary16 components as the SDK's RGBA16F render target.
    preprocessed[depthIndex(int2(id.xy), uint(window.z))] =
        f32tof16(moments.xz) | (f32tof16(moments.yw) << 16);
}
#endif
