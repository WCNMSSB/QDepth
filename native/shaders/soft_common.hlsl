// Shared 128-byte push constant ABI. Dispatch one eye at a time.
[[vk::push_constant]] cbuffer SoftParams {
    uint4 size;     // depth width, height, output width, height
    float4 env;     // Meta depth linearization parameters, reference Z, quad count
    int4 rect;      // scene depth subimage (zero width when unavailable)
    float4 window;  // reciprocal depth offset and scale, eye, scene array layer
    float4 dx;      // .w = scene subimage rows flipped (XR_FB_composition_layer_image_layout)
    float4 dy;
    float4 d0;
    float4 origin;
};

// All environment buffers are in top-down image coordinates.
uint depthIndex(int2 p, uint eye) {
    p = clamp(p, int2(0, 0), int2(size.xy) - 1);
    return (eye * size.y + uint(p.y)) * size.x + uint(p.x);
}
