#ifndef Q3_SOFT_VK_H
#define Q3_SOFT_VK_H
#include "depth_vk.h"

enum { Q3_MAX_QUADS=8, Q3_RGBA8=37, Q3_SRGBA8=43 };
typedef struct {
    uint32_t width, height, out_width, out_height;
    float z_params[2], background, quads;
    int32_t rect[4];
    float inv_intercept, inv_slope, eye, slice;
    float dx[4],dy[4],d0[4],origin[4];
} Q3SoftPush;
typedef struct {
    Q3SoftPush push;
    uint64_t scene_view;
    float planes[Q3_MAX_QUADS][3][4];
} Q3SoftEye;

// Valid inside the lifetime of q3_vk_open. The input is two consecutive
// top-down planes, one uint32_t per D16 texel. Finish enqueues work on the
// XR queue before the module releases its own color swapchain image.
uint32_t *q3_soft_begin(uint32_t width,uint32_t height,uint32_t out_width,uint32_t out_height);
int q3_soft_render(const Q3SoftEye eyes[2],uint32_t depth_index,uint64_t output_image);
void q3_soft_close(void);
#endif
