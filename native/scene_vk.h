#ifndef Q3_SCENE_VK_H
#define Q3_SCENE_VK_H

#include "depth_vk.h"

typedef struct Q3Scene Q3Scene;

int q3_scene_format(int64_t format);
Q3Scene *q3_scene_open(const Q3VkBinding *binding, const XrSwapchainCreateInfo *info);

// Called while the application still owns the image, just before forwarding
// xrReleaseSwapchainImage. All submissions and readers use the bound XR queue.
// Returns 0 on a miss, including when the last command buffer is still busy.
int q3_scene_copy(Q3Scene *scene, uint64_t source_image);

// Private depth-only VkImageView for sampler2DArray in SHADER_READ_ONLY_OPTIMAL.
// Only valid after a successful copy and a successful downstream release.
uint64_t q3_scene_view(Q3Scene *scene);

// First finish any external submissions sampling the view. Close waits only
// for this object's own copy, before the source swapchain is destroyed.
void q3_scene_close(Q3Scene *scene);

#endif
