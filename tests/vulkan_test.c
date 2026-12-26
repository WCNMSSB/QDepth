// Optional standalone test with a real Vulkan implementation (e.g. Mesa lavapipe).
// cc -std=c11 -O2 -Ithird_party -Inative native/depth_vk.c tests/vulkan_test.c -lvulkan -o /tmp/q3_vulkan
// VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation /tmp/q3_vulkan
#define _POSIX_C_SOURCE 200809L
#include "depth_vk.h"
#include <vulkan/vulkan_core.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define REQUIRE(cond) do { if (!(cond)) { fprintf(stderr,"Failure at line %d: %s\n", \
    __LINE__, #cond); exit(1); } } while(0)
#define OK(call) REQUIRE((call) == VK_SUCCESS)

int __android_log_print(int priority, const char *tag, const char *format, ...) {
    (void)priority;
    va_list args;
    va_start(args, format);
    fprintf(stderr,"%s ",tag);
    int n = vfprintf(stderr,format,args);
    va_end(args);
    fputc('\n',stderr);
    return n;
}

static VkDevice device;
static VkPhysicalDevice physical;
static VkQueue queue;
static VkCommandPool commands;

static VkDeviceMemory allocate(VkMemoryRequirements need, VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties props;
    vkGetPhysicalDeviceMemoryProperties(physical, &props);
    for (uint32_t i=0; i<props.memoryTypeCount; ++i) {
        if (!(need.memoryTypeBits & (1u << i)) ||
            (props.memoryTypes[i].propertyFlags & flags) != flags) continue;
        VkMemoryAllocateInfo info = {
            .sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize=need.size, .memoryTypeIndex=i
        };
        VkDeviceMemory memory;
        OK(vkAllocateMemory(device,&info,NULL,&memory));
        return memory;
    }
    fprintf(stderr, "No matching Vulkan memory type\n");
    exit(1);
}

// Odd sizes exercise dispatch bounds. A full two-eye image covers all 65536
// D16 values. Different layers, rows and indices must never be interchanged.
enum { WIDTH=257, HEIGHT=129, WORDS=WIDTH*HEIGHT*2 };
static uint16_t expected(unsigned index, unsigned pixel) {
    return (uint16_t)(pixel*241u + index*37003u);
}

static void upload(VkImage image, unsigned index) {
    VkBufferCreateInfo info = {
        .sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size=WORDS*sizeof(uint16_t),
        .usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT, .sharingMode=VK_SHARING_MODE_EXCLUSIVE
    };
    VkBuffer source;
    OK(vkCreateBuffer(device,&info,NULL,&source));
    VkMemoryRequirements need;
    vkGetBufferMemoryRequirements(device,source,&need);
    VkDeviceMemory memory = allocate(need,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                         VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    OK(vkBindBufferMemory(device,source,memory,0));
    void *data;
    OK(vkMapMemory(device,memory,0,info.size,0,&data));
    for (unsigned i=0; i<WORDS; ++i) ((uint16_t *)data)[i] = expected(index,i);
    vkUnmapMemory(device,memory);
    VkCommandBufferAllocateInfo alloc = {
        .sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool=commands, .commandBufferCount=1, .level=VK_COMMAND_BUFFER_LEVEL_PRIMARY
    };
    VkCommandBuffer cmd;
    OK(vkAllocateCommandBuffers(device,&alloc,&cmd));
    VkCommandBufferBeginInfo begin = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    OK(vkBeginCommandBuffer(cmd,&begin));
    VkImageMemoryBarrier barrier = {
        .sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .image=image, .subresourceRange={VK_IMAGE_ASPECT_DEPTH_BIT,0,1,0,2},
        .oldLayout=VK_IMAGE_LAYOUT_UNDEFINED, .newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0,0,NULL,0,NULL,1,&barrier);
    VkBufferImageCopy copy = {
        .imageSubresource={VK_IMAGE_ASPECT_DEPTH_BIT,0,0,2}, .imageExtent={WIDTH,HEIGHT,1}
    };
    vkCmdCopyBufferToImage(cmd,source,image,barrier.newLayout,1,&copy);
    barrier.oldLayout = barrier.newLayout;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0,0,NULL,0,NULL,1,&barrier);
    OK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit = {
        .sType=VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount=1, .pCommandBuffers=&cmd
    };
    OK(vkQueueSubmit(queue,1,&submit,VK_NULL_HANDLE));
    OK(vkQueueWaitIdle(queue));
    vkFreeCommandBuffers(device,commands,1,&cmd);
    vkDestroyBuffer(device,source,NULL);
    vkFreeMemory(device,memory,NULL);
}

int main(void) {
    VkInstance instance;
    VkInstanceCreateInfo instanceInfo = {.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    OK(vkCreateInstance(&instanceInfo,NULL,&instance));
    uint32_t n=1;
    VkResult devices = vkEnumeratePhysicalDevices(instance,&n,&physical);
    REQUIRE((devices==VK_SUCCESS || devices==VK_INCOMPLETE) && n==1);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(physical,&props);
    printf("Vulkan test device: %s\n",props.deviceName);
    VkQueueFamilyProperties families[32];
    n=32;
    vkGetPhysicalDeviceQueueFamilyProperties(physical,&n,families);
    uint32_t family=0;
    while (family<n && !(families[family].queueFlags & VK_QUEUE_COMPUTE_BIT)) ++family;
    REQUIRE(family<n);
    float priority=1;
    VkDeviceQueueCreateInfo queueInfo = {
        .sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex=family, .queueCount=1, .pQueuePriorities=&priority
    };
    VkDeviceCreateInfo deviceInfo = {
        .sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount=1,
        .pQueueCreateInfos=&queueInfo
    };
    OK(vkCreateDevice(physical,&deviceInfo,NULL,&device));
    vkGetDeviceQueue(device,family,0,&queue);
    VkCommandPoolCreateInfo pool = {
        .sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex=family
    };
    OK(vkCreateCommandPool(device,&pool,NULL,&commands));
    Q3VkBinding binding = {
        XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR,NULL,instance,physical,device,family,0
    };
    Q3VkImage images[2];
    VkImage textures[2];
    VkDeviceMemory backing[2];
    unsigned generation[] = {0, 1};
    for (unsigned i=0; i<2; ++i) {
        VkImageCreateInfo texture = {
            .sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType=VK_IMAGE_TYPE_2D,
            .format=VK_FORMAT_D16_UNORM, .extent={WIDTH,HEIGHT,1}, .mipLevels=1,
            .arrayLayers=2, .samples=VK_SAMPLE_COUNT_1_BIT, .tiling=VK_IMAGE_TILING_OPTIMAL,
            .usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            .sharingMode=VK_SHARING_MODE_EXCLUSIVE, .initialLayout=VK_IMAGE_LAYOUT_UNDEFINED
        };
        OK(vkCreateImage(device,&texture,NULL,&textures[i]));
        VkMemoryRequirements need;
        vkGetImageMemoryRequirements(device,textures[i],&need);
        backing[i] = allocate(need,0);
        OK(vkBindImageMemory(device,textures[i],backing[i],0));
        upload(textures[i],generation[i]);
        images[i]=(Q3VkImage){XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR,NULL,(uintptr_t)textures[i]};
    }
    REQUIRE(!q3_vk_open(&binding,images,17,WIDTH,HEIGHT));
    REQUIRE(!q3_vk_open(&binding,images,2,0,HEIGHT));
    for (unsigned pass=0; pass<2; ++pass) {
        REQUIRE(q3_vk_open(&binding,images,2,WIDTH,HEIGHT));
        REQUIRE(q3_vk_read(2)==NULL);
        REQUIRE(!q3_vk_failed());
        for (unsigned frame=0; frame<4; ++frame) {
            unsigned index=frame%2;
            const uint32_t *data=NULL;
            // Allow CPU Vulkan drivers to finish their first JIT compilation.
            for (unsigned attempt=0; !data && attempt<100; ++attempt) {
                data=q3_vk_read(index);
                if (!data) nanosleep(&(struct timespec){.tv_nsec=5000000},NULL);
            }
            REQUIRE(data);
            for (unsigned i=0; i<WORDS; ++i) REQUIRE(data[i]==expected(generation[index],i));
            // Model the provider reusing the same VkImage for a newer frame.
            generation[index] += 2;
            upload(textures[index],generation[index]);
        }
        REQUIRE(!q3_vk_finish(0));
        REQUIRE(q3_vk_prefetch(0));
        OK(vkQueueWaitIdle(queue));
        REQUIRE(!q3_vk_finish(1));
        REQUIRE(!q3_vk_finish(0));
        REQUIRE(q3_vk_prefetch(1));
        OK(vkQueueWaitIdle(queue));
        // Skip EndFrame processing, reuse the index for a different frame.
        upload(textures[1],++generation[1]);
        REQUIRE(q3_vk_prefetch(1));
        OK(vkQueueWaitIdle(queue));
        const uint32_t *fresh=q3_vk_finish(1);
        REQUIRE(fresh && !q3_vk_finish(1));
        for (unsigned i=0;i<WORDS;i++) REQUIRE(fresh[i]==expected(generation[1],i));
        REQUIRE(q3_vk_prefetch(0));
        q3_vk_close();
        REQUIRE(!q3_vk_finish(0));
        REQUIRE(!q3_vk_failed());
        REQUIRE(!q3_vk_read(0));
    }
    q3_vk_close();
    for (unsigned i=0; i<2; ++i) {
        vkDestroyImage(device,textures[i],NULL);
        vkFreeMemory(device,backing[i],NULL);
    }
    vkDestroyCommandPool(device,commands,NULL);
    vkDestroyDevice(device,NULL);
    vkDestroyInstance(instance,NULL);
    puts("Vulkan stereo D16 readback, swapchain selection and lifecycle passed");
    return 0;
}
