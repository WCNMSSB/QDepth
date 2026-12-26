// Save the virtual scene depth on the graphics queue before OpenXR takes back
// its image. Only the private copy can be sampled by the xrEndFrame pass.
#include "scene_vk.h"
#include <vulkan/vulkan_core.h>

extern void *calloc(size_t, size_t);
extern void free(void *);
extern int __android_log_print(int, const char *, const char *, ...);

struct Q3Scene {
    VkDevice device;
    VkQueue queue;
    VkCommandPool pool;
    VkCommandBuffer cmd;
    VkFence fence;
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    VkImageSubresourceRange range;
    VkExtent3D extent;
    int pending, valid, initialized;
};

static VkImageAspectFlags aspects(int64_t format) {
    switch (format) {
    case VK_FORMAT_D16_UNORM:
    case VK_FORMAT_X8_D24_UNORM_PACK32:
    case VK_FORMAT_D32_SFLOAT:
        return VK_IMAGE_ASPECT_DEPTH_BIT;
    case VK_FORMAT_D16_UNORM_S8_UINT:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT:
        return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    default:
        return 0;
    }
}

int q3_scene_format(int64_t format) { return aspects(format) != 0; }

void q3_scene_close(Q3Scene *s) {
    if (!s) return;
    VkDevice d = s->device;
    if (s->pending) {
        VkResult r = vkWaitForFences(d, 1, &s->fence, VK_TRUE, UINT64_MAX);
        if (r != VK_SUCCESS && r != VK_ERROR_DEVICE_LOST) {
            __android_log_print(5, "Q3Depth", "Scene depth teardown fence returned %d", (int)r);
            (void)vkQueueWaitIdle(s->queue);
        }
    }
    if (s->fence) vkDestroyFence(d, s->fence, NULL);
    if (s->pool) vkDestroyCommandPool(d, s->pool, NULL);
    if (s->view) vkDestroyImageView(d, s->view, NULL);
    if (s->image) vkDestroyImage(d, s->image, NULL);
    if (s->memory) vkFreeMemory(d, s->memory, NULL);
    free(s);
}

#define TRY(call) do { if ((call) != VK_SUCCESS) return 0; } while (0)
#define CREATE(kind, info, field) do { Vk##kind handle_; \
    TRY(vkCreate##kind(s->device, &(info), NULL, &handle_)); s->field = handle_; \
} while (0)

static int prepare(Q3Scene *s, const Q3VkBinding *b, const XrSwapchainCreateInfo *info) {
    VkQueueFamilyProperties queues[32];
    uint32_t count = sizeof(queues)/sizeof(queues[0]), family = b->queueFamilyIndex;
    vkGetPhysicalDeviceQueueFamilyProperties(b->physicalDevice, &count, queues);
    if (family >= count || b->queueIndex >= queues[family].queueCount ||
        !(queues[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) return 0;
    vkGetDeviceQueue(s->device, family, b->queueIndex, &s->queue);
    if (!s->queue) return 0;

    s->range = (VkImageSubresourceRange){aspects(info->format), 0, 1, 0, info->arraySize};
    s->extent = (VkExtent3D){info->width, info->height, 1};
    VkImageCreateInfo image = {
        .sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType=VK_IMAGE_TYPE_2D,
        .format=(VkFormat)info->format, .extent=s->extent, .mipLevels=1,
        .arrayLayers=info->arraySize, .samples=VK_SAMPLE_COUNT_1_BIT,
        .tiling=VK_IMAGE_TILING_OPTIMAL, .sharingMode=VK_SHARING_MODE_EXCLUSIVE,
        .usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT
    };
    VkImageFormatProperties limits;
    TRY(vkGetPhysicalDeviceImageFormatProperties(b->physicalDevice, image.format, image.imageType,
                                                 image.tiling, image.usage, 0, &limits));
    if (info->width > limits.maxExtent.width || info->height > limits.maxExtent.height ||
        info->arraySize > limits.maxArrayLayers || !(limits.sampleCounts & image.samples)) return 0;
    CREATE(Image, image, image);
    VkMemoryRequirements need;
    VkPhysicalDeviceMemoryProperties props;
    vkGetImageMemoryRequirements(s->device, s->image, &need);
    vkGetPhysicalDeviceMemoryProperties(b->physicalDevice, &props);
    uint32_t index = UINT32_MAX;
    for (uint32_t i=0; i<props.memoryTypeCount; ++i) {
        VkMemoryPropertyFlags flags = props.memoryTypes[i].propertyFlags;
        if (!(need.memoryTypeBits & (1u<<i)) ||
            (flags & (VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT | VK_MEMORY_PROPERTY_PROTECTED_BIT))) continue;
        index = i;
        if (flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) break;
    }
    if (index == UINT32_MAX) return 0;
    VkMemoryAllocateInfo allocation = {
        .sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize=need.size, .memoryTypeIndex=index
    };
    VkDeviceMemory memory;
    TRY(vkAllocateMemory(s->device, &allocation, NULL, &memory));
    s->memory = memory;
    TRY(vkBindImageMemory(s->device, s->image, s->memory, 0));
    VkImageViewCreateInfo view = {
        .sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image=s->image,
        .viewType=VK_IMAGE_VIEW_TYPE_2D_ARRAY, .format=image.format,
        .subresourceRange={VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, info->arraySize}
    };
    CREATE(ImageView, view, view);
    VkCommandPoolCreateInfo pool = {
        .sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex=family
    };
    CREATE(CommandPool, pool, pool);
    VkCommandBufferAllocateInfo buffers = {
        .sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool=s->pool,
        .level=VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount=1
    };
    TRY(vkAllocateCommandBuffers(s->device, &buffers, &s->cmd));
    VkFenceCreateInfo fence = {.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    CREATE(Fence, fence, fence);
    return 1;
}

Q3Scene *q3_scene_open(const Q3VkBinding *b, const XrSwapchainCreateInfo *info) {
    XrSwapchainUsageFlags required = XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                     XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT;
    if (!b || b->type != XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR || !b->instance ||
        !b->physicalDevice || !b->device || !info || info->type != XR_TYPE_SWAPCHAIN_CREATE_INFO ||
        (info->createFlags & XR_SWAPCHAIN_CREATE_PROTECTED_CONTENT_BIT) ||
        (info->usageFlags & required) != required || !q3_scene_format(info->format) ||
        !info->width || !info->height || !info->arraySize || info->arraySize > 2 ||
        info->sampleCount != 1 || info->faceCount != 1 || info->mipCount != 1) return NULL;
    Q3Scene *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->device = b->device;
    if (prepare(s, b, info)) return s;
    q3_scene_close(s);
    return NULL;
}

uint64_t q3_scene_view(Q3Scene *s) { return s && s->valid ? (uintptr_t)s->view : 0; }

int q3_scene_copy(Q3Scene *s, uint64_t source_image) {
    if (!s) return 0;
    s->valid = 0;
    if (!source_image) return 0;
    if (s->pending) {
        // A busy copy is a missed frame. Never stall the application's release.
        TRY(vkGetFenceStatus(s->device, s->fence));
        s->pending = 0;
    }
    TRY(vkResetCommandPool(s->device, s->pool, 0));
    TRY(vkResetFences(s->device, 1, &s->fence));
    VkCommandBufferBeginInfo begin = {
        .sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT
    };
    TRY(vkBeginCommandBuffer(s->cmd, &begin));
    // Packed depth/stencil layouts transition both aspects together. Only
    // depth is copied. Order the overwrite after any previous shader reads.
    VkImageMemoryBarrier barriers[2] = {
        {.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
         .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
         .image=(VkImage)(uintptr_t)source_image, .subresourceRange=s->range,
         .srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT,
         .oldLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
         .newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL},
        {.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
         .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
         .image=s->image, .subresourceRange=s->range,
         .srcAccessMask=s->initialized ? VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT : 0,
         .dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,
         .oldLayout=s->initialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
         .newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL}
    };
    vkCmdPipelineBarrier(s->cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0,NULL, 0,NULL, 2,barriers);
    VkImageSubresourceLayers depth = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, s->range.layerCount};
    VkImageCopy copy = {.srcSubresource=depth, .dstSubresource=depth, .extent=s->extent};
    vkCmdCopyImage(s->cmd, barriers[0].image, barriers[0].newLayout,
                   s->image, barriers[1].newLayout, 1, &copy);
    for (int i=0; i<2; ++i) {
        barriers[i].oldLayout = barriers[i].newLayout;
        barriers[i].srcAccessMask = barriers[i].dstAccessMask;
    }
    barriers[0].newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barriers[0].dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    barriers[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barriers[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(s->cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         0, 0,NULL, 0,NULL, 2,barriers);
    TRY(vkEndCommandBuffer(s->cmd));
    VkSubmitInfo submit = {
        .sType=VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount=1, .pCommandBuffers=&s->cmd
    };
    TRY(vkQueueSubmit(s->queue, 1, &submit, s->fence));
    s->initialized = s->pending = s->valid = 1;
    return 1;
}
