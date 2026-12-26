#ifndef Q3_DEPTH_VK_H
#define Q3_DEPTH_VK_H

#include <openxr/openxr.h>

// ARM64 ABI mirrors of XrGraphicsBindingVulkanKHR and XrSwapchainImageVulkanKHR.
// Keep the OpenXR layer independent of Vulkan headers and platform macros.
typedef struct {
    XrStructureType type;
    const void *next;
    void *instance, *physicalDevice, *device;
    uint32_t queueFamilyIndex, queueIndex;
} Q3VkBinding;

typedef struct {
    XrStructureType type;
    void *next;
    uint64_t image;
} Q3VkImage;

// The caller serializes all calls. Submit only between a successful environment
// depth acquire and xrEndFrame, with exclusive access to the bound XR queue.
int q3_vk_open(const Q3VkBinding *binding, const Q3VkImage *images,
               uint32_t count, uint32_t width, uint32_t height);
// Prefetch starts one read. Finish consumes it once for the matching
// index. A new prefetch discards any previous unconsumed result.
int q3_vk_prefetch(uint32_t index);
const uint32_t *q3_vk_finish(uint32_t index);
// Two contiguous arrays, left then right, in raw texture row order. Each word holds
// a D16 sample in its low bits. Valid until the next read or close. NULL on miss.
const uint32_t *q3_vk_read(uint32_t index);
// A timed-out submission can still finish. Only fatal submit/fence errors
// require a new reader.
int q3_vk_failed(void);
void q3_vk_close(void);

#endif
