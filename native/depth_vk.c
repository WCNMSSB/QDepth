// Read XR_META_environment_depth on the OpenXR graphics queue. The images are
// runtime owned, sampled only, and stay in SHADER_READ_ONLY_OPTIMAL throughout.
#include "depth_vk.h"
#include "soft_vk.h"
#include <vulkan/vulkan_core.h>
#include "shaders/depth_spv.h"

extern int __android_log_print(int, const char *, const char *, ...);
#define LOG(...) ((void)__android_log_print(5, "Q3Depth", __VA_ARGS__))
#define MAX_IMAGES 16
#define CHECK(call) do { VkResult r_ = (call); if (r_ != VK_SUCCESS) { \
    LOG("Depth Vulkan %s returned %d", #call, (int)r_); return 0; } } while (0)
// Only take ownership of handles returned by successful calls.
#define CREATE(kind, info, field) do { Vk##kind handle_; \
    CHECK(vkCreate##kind(v.device, &(info), NULL, &handle_)); (field) = handle_; \
} while (0)
_Static_assert(sizeof(Q3VkBinding) == 48 && sizeof(Q3VkImage) == 24 &&
               sizeof(VkImage) == 8, "requires 64-bit Vulkan OpenXR ABI");

typedef struct {
    VkDevice device;
    VkPhysicalDevice physical;
    uint32_t family;
    int graphics;
    VkQueue queue;
    VkCommandPool commands;
    VkCommandBuffer command[MAX_IMAGES];
    VkFence fence;
    VkImageView view[MAX_IMAGES];
    VkDescriptorSetLayout layout;
    VkDescriptorPool pool;
    VkPipelineLayout pipelineLayout;
    VkPipeline pipeline;
    VkSampler sampler;
    VkBuffer output;
    VkDeviceMemory memory;
    const uint32_t *mapped;
    uint32_t count;
    int pending, failed, timeoutReported;
    uint32_t readable; // one-based index of an outstanding prefetch
} Reader;

static Reader v;

int q3_vk_failed(void) { return v.failed; }

void q3_vk_close(void) {
    q3_soft_close();
    if (!v.device) return;
    VkDevice d = v.device;
    // OpenXR requires all GPU work referring to this swapchain to finish before
    // its destruction. Wait only for our own submission, never idle the device.
    if (v.pending) {
        VkResult result = vkWaitForFences(d, 1, &v.fence, VK_TRUE, UINT64_MAX);
        if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST) {
            LOG("Depth Vulkan fence teardown returned %d", (int)result);
            (void)vkQueueWaitIdle(v.queue);
        }
    }
    if (v.fence) vkDestroyFence(d, v.fence, NULL);
    if (v.commands) vkDestroyCommandPool(d, v.commands, NULL);
    if (v.pipeline) vkDestroyPipeline(d, v.pipeline, NULL);
    if (v.pipelineLayout) vkDestroyPipelineLayout(d, v.pipelineLayout, NULL);
    if (v.pool) vkDestroyDescriptorPool(d, v.pool, NULL);
    if (v.layout) vkDestroyDescriptorSetLayout(d, v.layout, NULL);
    for (uint32_t i=0; i<v.count; ++i)
        if (v.view[i]) vkDestroyImageView(d, v.view[i], NULL);
    if (v.sampler) vkDestroySampler(d, v.sampler, NULL);
    if (v.mapped) vkUnmapMemory(d, v.memory);
    if (v.output) vkDestroyBuffer(d, v.output, NULL);
    if (v.memory) vkFreeMemory(d, v.memory, NULL);
    v = (Reader){0};
}

static int allocate_output(VkPhysicalDevice physical, VkDeviceSize bytes) {
    VkBufferCreateInfo buffer = {
        .sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size=bytes,
        .usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .sharingMode=VK_SHARING_MODE_EXCLUSIVE
    };
    CREATE(Buffer, buffer, v.output);
    VkMemoryRequirements need;
    VkPhysicalDeviceMemoryProperties props;
    vkGetBufferMemoryRequirements(v.device, v.output, &need);
    vkGetPhysicalDeviceMemoryProperties(physical, &props);
    VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                 VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t choice = UINT32_MAX;
    for (uint32_t i=0; i<props.memoryTypeCount; ++i) {
        VkMemoryPropertyFlags flags = props.memoryTypes[i].propertyFlags;
        if (!(need.memoryTypeBits & (1u << i)) || (flags & host) != host) continue;
        choice = i;
        if (flags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) break;
    }
    if (choice == UINT32_MAX) {
        LOG("Depth Vulkan found no host-coherent storage buffer memory");
        return 0;
    }
    VkMemoryAllocateInfo allocation = {
        .sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize=need.size, .memoryTypeIndex=choice
    };
    VkDeviceMemory mem;
    CHECK(vkAllocateMemory(v.device, &allocation, NULL, &mem));
    v.memory = mem;
    CHECK(vkBindBufferMemory(v.device, v.output, v.memory, 0));
    void *mapped;
    CHECK(vkMapMemory(v.device, v.memory, 0, bytes, 0, &mapped));
    v.mapped = mapped;
    return 1;
}

static int create_pipeline(void) {
    const VkDescriptorSetLayoutBinding bindings[] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}
    };
    VkDescriptorSetLayoutCreateInfo layout = {
        .sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount=2, .pBindings=bindings
    };
    CREATE(DescriptorSetLayout, layout, v.layout);
    VkDescriptorPoolSize sizes[] = {
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, v.count},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, v.count}
    };
    VkDescriptorPoolCreateInfo pool = {
        .sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets=v.count,
        .poolSizeCount=2, .pPoolSizes=sizes
    };
    CREATE(DescriptorPool, pool, v.pool);
    VkPushConstantRange size = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 2*sizeof(uint32_t)};
    VkPipelineLayoutCreateInfo pipelineLayout = {
        .sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount=1, .pSetLayouts=&v.layout,
        .pushConstantRangeCount=1, .pPushConstantRanges=&size
    };
    CREATE(PipelineLayout, pipelineLayout, v.pipelineLayout);
    VkShaderModule shader;
    VkShaderModuleCreateInfo module = {
        .sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize=sizeof(q3_depth_spv), .pCode=q3_depth_spv
    };
    CREATE(ShaderModule, module, shader);
    VkComputePipelineCreateInfo compute = {
        .sType=VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout=v.pipelineLayout,
        .stage={.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                .stage=VK_SHADER_STAGE_COMPUTE_BIT, .module=shader, .pName="main"}
    };
    VkResult result = vkCreateComputePipelines(v.device, VK_NULL_HANDLE, 1, &compute,
                                               NULL, &v.pipeline);
    vkDestroyShaderModule(v.device, shader, NULL);
    if (result != VK_SUCCESS) {
        LOG("Depth Vulkan compute pipeline returned %d", (int)result);
        return 0;
    }
    return 1;
}

// A pre-recorded dispatch and descriptor set per index. Neither the image view
// nor the descriptors need to change during the swapchain's lifetime.
static int record(uint32_t i, VkImage image, uint32_t width, uint32_t height) {
    VkImageViewCreateInfo view = {
        .sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image=image,
        .viewType=VK_IMAGE_VIEW_TYPE_2D_ARRAY, .format=VK_FORMAT_D16_UNORM,
        .subresourceRange={VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 2}
    };
    CREATE(ImageView, view, v.view[i]);
    VkDescriptorSetAllocateInfo allocation = {
        .sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool=v.pool, .descriptorSetCount=1, .pSetLayouts=&v.layout
    };
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(v.device, &allocation, &set));
    VkDescriptorImageInfo sample = { v.sampler, v.view[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDescriptorBufferInfo output = { v.output, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet writes[] = {
        {.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet=set, .dstBinding=0,
         .descriptorCount=1, .descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
         .pImageInfo=&sample},
        {.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet=set, .dstBinding=1,
         .descriptorCount=1, .descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .pBufferInfo=&output}
    };
    vkUpdateDescriptorSets(v.device, 2, writes, 0, NULL);
    VkCommandBuffer cmd = v.command[i];
    VkCommandBufferBeginInfo begin = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    // Keep the layout and queue ownership established by the depth provider.
    VkMemoryBarrier acquire = {
        .sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask=VK_ACCESS_SHADER_READ_BIT
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,&acquire, 0,NULL, 0,NULL);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, v.pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, v.pipelineLayout,
                            0, 1, &set, 0, NULL);
    uint32_t size[] = {width, height};
    vkCmdPushConstants(cmd, v.pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(size), size);
    vkCmdDispatch(cmd, (width+7)/8, (height+7)/8, 2);
    VkMemoryBarrier host = {
        .sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask=VK_ACCESS_HOST_READ_BIT
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                         0, 1,&host, 0,NULL, 0,NULL);
    CHECK(vkEndCommandBuffer(cmd));
    return 1;
}

static int prepare(const Q3VkBinding *binding, const Q3VkImage *images,
                   uint32_t width, uint32_t height) {
    uint32_t family = binding->queueFamilyIndex;
    VkQueueFamilyProperties families[32];
    uint32_t n = sizeof(families)/sizeof(families[0]);
    vkGetPhysicalDeviceQueueFamilyProperties(binding->physicalDevice, &n, families);
    if (family >= n || binding->queueIndex >= families[family].queueCount ||
        !(families[family].queueFlags & VK_QUEUE_COMPUTE_BIT)) {
        LOG("Depth Vulkan XR queue %u:%u missing compute support", family, binding->queueIndex);
        return 0;
    }
    v.graphics=!!(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT);
    vkGetDeviceQueue(v.device, family, binding->queueIndex, &v.queue);
    if (!v.queue) {
        LOG("Depth Vulkan XR queue unavailable");
        return 0;
    }
    VkCommandPoolCreateInfo pool = {
        .sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex=family
    };
    CREATE(CommandPool, pool, v.commands);
    VkCommandBufferAllocateInfo buffers = {
        .sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool=v.commands,
        .level=VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount=v.count
    };
    CHECK(vkAllocateCommandBuffers(v.device, &buffers, v.command));
    VkFenceCreateInfo fence = {.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    CREATE(Fence, fence, v.fence);
    VkSamplerCreateInfo sampler = {
        .sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter=VK_FILTER_NEAREST, .minFilter=VK_FILTER_NEAREST,
        .mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE
    };
    CREATE(Sampler, sampler, v.sampler);
    if (!allocate_output(binding->physicalDevice, width*height*2*sizeof(uint32_t)) ||
        !create_pipeline()) return 0;
    for (uint32_t i=0; i<v.count; ++i)
        if (!record(i, (VkImage)(uintptr_t)images[i].image, width, height)) return 0;
    return 1;
}

int q3_vk_open(const Q3VkBinding *binding, const Q3VkImage *images, uint32_t count,
               uint32_t width, uint32_t height) {
    q3_vk_close();
    if (!binding || binding->type != XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR ||
        !binding->instance || !binding->physicalDevice || !binding->device ||
        !images || !count || count > MAX_IMAGES || !width || width > 1024 ||
        !height || height > 1024) {
        LOG("Depth Vulkan invalid binding or swapchain %ux%u x%u", width, height, count);
        return 0;
    }
    for (uint32_t i=0; i<count; ++i) {
        if (images[i].type != XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR || !images[i].image) {
            LOG("Depth Vulkan invalid swapchain image %u", i);
            return 0;
        }
    }
    v.device = binding->device;
    v.physical = binding->physicalDevice;
    v.family = binding->queueFamilyIndex;
    v.count = count;
    if (prepare(binding, images, width, height)) return 1;
    q3_vk_close();
    return 0;
}

int q3_vk_prefetch(uint32_t index) {
    v.readable=0;
    if (!v.device || v.failed || index >= v.count) return 0;
    VkResult result;
    if (v.pending) {
        result = vkGetFenceStatus(v.device, v.fence);
        if (result == VK_NOT_READY) return 0;
        if (result != VK_SUCCESS) goto failed;
        // Discard the result of a timed-out submission, never return stale data.
        v.pending = 0;
    }
    result = vkResetFences(v.device, 1, &v.fence);
    if (result != VK_SUCCESS) goto failed;
    VkSubmitInfo submit = {
        .sType=VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount=1,
        .pCommandBuffers=&v.command[index]
    };
    result = vkQueueSubmit(v.queue, 1, &submit, v.fence);
    if (result != VK_SUCCESS) goto failed;
    v.pending = 1;
    v.readable=index+1;
    return 1;
failed:
    v.failed = 1;
    LOG("Depth Vulkan prefetch returned %d, suspending reads", (int)result);
    return 0;
}

const uint32_t *q3_vk_finish(uint32_t index) {
    uint32_t expected=v.readable;
    v.readable=0;
    if (!v.device || !v.pending || v.failed || index>=v.count || index+1!=expected) return NULL;
    VkResult result;
    // Bound the render-thread wait. XR allows already-queued work to complete
    // after xrEndFrame. Never enqueue more reads of this acquire after return.
    result = vkWaitForFences(v.device, 1, &v.fence, VK_TRUE, 12000000ULL);
    if (result == VK_TIMEOUT) {
        if (!v.timeoutReported) LOG("Depth Vulkan readback exceeded 12 ms, no fresh sample");
        v.timeoutReported = 1;
        return NULL;
    }
    if (result != VK_SUCCESS) goto failed;
    v.pending = 0;
    return v.mapped;
failed:
    v.failed = 1;
    LOG("Depth Vulkan submit or fence returned %d, suspending reads", (int)result);
    return NULL;
}

const uint32_t *q3_vk_read(uint32_t index) {
    return q3_vk_prefetch(index)?q3_vk_finish(index):NULL;
}

#include "soft_vk.inc"
