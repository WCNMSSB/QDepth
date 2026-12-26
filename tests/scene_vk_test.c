// Live GPU test for the private depth snapshot supplied to the occlusion shader.
// cc -std=c11 -O2 -Ithird_party -Inative native/scene_vk.c tests/scene_vk_test.c -lvulkan
#include "scene_vk.h"
#include "shaders/depth_spv.h"
#include <vulkan/vulkan_core.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>

#define REQUIRE(x) do { if (!(x)) { fprintf(stderr,"line %d: %s\n",__LINE__,#x); exit(1); } } while (0)
#define OK(x) REQUIRE((x) == VK_SUCCESS)
enum { W=41, H=25 };

int __android_log_print(int priority, const char *tag, const char *format, ...) {
    (void)priority;
    fprintf(stderr,"%s ",tag);
    va_list args;
    va_start(args,format);
    int r=vfprintf(stderr,format,args);
    va_end(args);
    fputc('\n',stderr);
    return r;
}

static VkPhysicalDevice gpu;
static VkDevice device;
static VkQueue queue;
static VkCommandPool pool;
static VkPipeline pipeline;
static VkPipelineLayout layout;
static VkDescriptorSetLayout setLayout;
static VkDescriptorPool descriptors;
static VkDescriptorSet set;
static VkSampler sampler;
static VkBuffer output;
static VkDeviceMemory storage;
static const uint32_t *samples;

static VkDeviceMemory allocate(VkMemoryRequirements need, VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties props;
    vkGetPhysicalDeviceMemoryProperties(gpu,&props);
    for (uint32_t i=0; i<props.memoryTypeCount; ++i) {
        if (!(need.memoryTypeBits & (1u<<i)) ||
            (props.memoryTypes[i].propertyFlags & flags) != flags) continue;
        VkMemoryAllocateInfo info = {.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize=need.size,.memoryTypeIndex=i};
        VkDeviceMemory memory;
        OK(vkAllocateMemory(device,&info,NULL,&memory));
        return memory;
    }
    REQUIRE(0);
    return VK_NULL_HANDLE;
}

// Sample the view through the same depth-to-D16 compute shader used by the
// environment reader. This also tests the aspect and array view type.
static void reader(void) {
    VkBufferCreateInfo buffer={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size=2*W*H*sizeof(uint32_t),.usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
    OK(vkCreateBuffer(device,&buffer,NULL,&output));
    VkMemoryRequirements need;
    vkGetBufferMemoryRequirements(device,output,&need);
    storage=allocate(need,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    OK(vkBindBufferMemory(device,output,storage,0));
    void *data;
    OK(vkMapMemory(device,storage,0,buffer.size,0,&data));
    samples=data;
    VkSamplerCreateInfo sample={.sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    OK(vkCreateSampler(device,&sample,NULL,&sampler));
    VkDescriptorSetLayoutBinding bindings[]={
        {0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,NULL},
        {1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,NULL}};
    VkDescriptorSetLayoutCreateInfo setInfo={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount=2,.pBindings=bindings};
    OK(vkCreateDescriptorSetLayout(device,&setInfo,NULL,&setLayout));
    VkDescriptorPoolSize sizes[]={{bindings[0].descriptorType,1},{bindings[1].descriptorType,1}};
    VkDescriptorPoolCreateInfo desc={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets=1,.poolSizeCount=2,.pPoolSizes=sizes};
    OK(vkCreateDescriptorPool(device,&desc,NULL,&descriptors));
    VkDescriptorSetAllocateInfo alloc={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool=descriptors,.descriptorSetCount=1,.pSetLayouts=&setLayout};
    OK(vkAllocateDescriptorSets(device,&alloc,&set));
    VkPushConstantRange size={VK_SHADER_STAGE_COMPUTE_BIT,0,8};
    VkPipelineLayoutCreateInfo pipelineInfo={.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount=1,.pSetLayouts=&setLayout,.pushConstantRangeCount=1,.pPushConstantRanges=&size};
    OK(vkCreatePipelineLayout(device,&pipelineInfo,NULL,&layout));
    VkShaderModuleCreateInfo shader={.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize=sizeof(q3_depth_spv),.pCode=q3_depth_spv};
    VkShaderModule module;
    OK(vkCreateShaderModule(device,&shader,NULL,&module));
    VkComputePipelineCreateInfo compute={.sType=VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage={.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage=VK_SHADER_STAGE_COMPUTE_BIT,.module=module,.pName="main"},.layout=layout};
    OK(vkCreateComputePipelines(device,VK_NULL_HANDLE,1,&compute,NULL,&pipeline));
    vkDestroyShaderModule(device,module,NULL);
}

static VkCommandBuffer begin(void) {
    VkCommandBufferAllocateInfo alloc={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool=pool,.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY,.commandBufferCount=1};
    VkCommandBuffer cmd;
    OK(vkAllocateCommandBuffers(device,&alloc,&cmd));
    VkCommandBufferBeginInfo info={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    OK(vkBeginCommandBuffer(cmd,&info));
    return cmd;
}

static void submit(VkCommandBuffer cmd) {
    OK(vkEndCommandBuffer(cmd));
    VkSubmitInfo info={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&cmd};
    OK(vkQueueSubmit(queue,1,&info,VK_NULL_HANDLE));
}

static float value(unsigned frame,unsigned eye) {
    return (float)(frame+1+eye*4)/8.f;
}

static void fill(VkImage image,VkImageSubresourceRange range,unsigned frame) {
    VkCommandBuffer cmd=begin();
    VkImageMemoryBarrier barrier={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .image=image,.subresourceRange=range,.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .oldLayout=frame?VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT,
        .dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT};
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0,0,NULL,0,NULL,1,&barrier);
    for (uint32_t eye=0; eye<range.layerCount; ++eye) {
        VkImageSubresourceRange part=range;
        part.baseArrayLayer=eye;
        part.layerCount=1;
        VkClearDepthStencilValue clear={value(frame,eye),7};
        vkCmdClearDepthStencilImage(cmd,image,barrier.newLayout,&clear,1,&part);
    }
    barrier.oldLayout=barrier.newLayout;
    barrier.newLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         0,0,NULL,0,NULL,1,&barrier);
    submit(cmd);
}

static void sample_view(uint64_t view,uint32_t layers,unsigned frame) {
    VkDescriptorImageInfo src={sampler,(VkImageView)(uintptr_t)view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorBufferInfo dst={output,0,VK_WHOLE_SIZE};
    VkWriteDescriptorSet writes[]={
        {.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=set,.dstBinding=0,.descriptorCount=1,
         .descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,.pImageInfo=&src},
        {.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=set,.dstBinding=1,.descriptorCount=1,
         .descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,.pBufferInfo=&dst}};
    vkUpdateDescriptorSets(device,2,writes,0,NULL);
    VkCommandBuffer cmd=begin();
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline);
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,1,&set,0,NULL);
    uint32_t size[]={W,H};
    vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(size),size);
    vkCmdDispatch(cmd,(W+7)/8,(H+7)/8,layers);
    VkMemoryBarrier host={.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT,.dstAccessMask=VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
                         0,1,&host,0,NULL,0,NULL);
    submit(cmd);
    OK(vkQueueWaitIdle(queue));
    for (unsigned i=0; i<layers*W*H; ++i) {
        int expected=(int)(value(frame,i/(W*H))*65535.f+.5f);
        REQUIRE(abs((int)samples[i]-expected)<=1);
    }
    OK(vkResetCommandPool(device,pool,0));
}

static int test_format(Q3VkBinding *binding,VkFormat format,uint32_t layers) {
    VkImageCreateInfo texture={.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,.imageType=VK_IMAGE_TYPE_2D,
        .format=format,.extent={W,H,1},.mipLevels=1,.arrayLayers=layers,.samples=VK_SAMPLE_COUNT_1_BIT,
        .tiling=VK_IMAGE_TILING_OPTIMAL,.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT|
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT};
    VkImageFormatProperties limits;
    if (vkGetPhysicalDeviceImageFormatProperties(gpu,format,texture.imageType,texture.tiling,
        texture.usage|VK_IMAGE_USAGE_SAMPLED_BIT,0,&limits)!=VK_SUCCESS) return 0;
    VkImage source;
    OK(vkCreateImage(device,&texture,NULL,&source));
    VkMemoryRequirements need;
    vkGetImageMemoryRequirements(device,source,&need);
    VkDeviceMemory mem=allocate(need,0);
    OK(vkBindImageMemory(device,source,mem,0));
    XrSwapchainCreateInfo info={.type=XR_TYPE_SWAPCHAIN_CREATE_INFO,.format=format,
        .width=W,.height=H,.arraySize=layers,.sampleCount=1,.faceCount=1,.mipCount=1,
        .usageFlags=XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT|XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT};
    XrSwapchainCreateInfo bad=info;
    bad.createFlags=XR_SWAPCHAIN_CREATE_PROTECTED_CONTENT_BIT;
    REQUIRE(!q3_scene_open(binding,&bad));
    bad=info; bad.usageFlags=XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    REQUIRE(!q3_scene_open(binding,&bad));
    bad=info; bad.sampleCount=4;
    REQUIRE(!q3_scene_open(binding,&bad));
    bad=info; bad.arraySize=3;
    REQUIRE(!q3_scene_open(binding,&bad));
    bad=info; bad.width=UINT32_MAX;
    REQUIRE(!q3_scene_open(binding,&bad));
    VkImageSubresourceRange range={VK_IMAGE_ASPECT_DEPTH_BIT,0,1,0,layers};
    if (format>=VK_FORMAT_D16_UNORM_S8_UINT) range.aspectMask|=VK_IMAGE_ASPECT_STENCIL_BIT;
    Q3Scene *scene=q3_scene_open(binding,&info);
    REQUIRE(scene && !q3_scene_view(scene));
    fill(source,range,0);
    for (unsigned frame=0; frame<3; ++frame) {
        REQUIRE(q3_scene_copy(scene,(uintptr_t)source));
        REQUIRE(q3_scene_view(scene));
        // Reuse the application image immediately after release. The scene view
        // must still contain the previous image, in both eyes independently.
        fill(source,range,frame+1);
        sample_view(q3_scene_view(scene),layers,frame);
    }
    REQUIRE(!q3_scene_copy(scene,0) && !q3_scene_view(scene));
    REQUIRE(q3_scene_copy(scene,(uintptr_t)source));
    q3_scene_close(scene); // Last copy may still be pending.
    vkDestroyImage(device,source,NULL);
    vkFreeMemory(device,mem,NULL);
    return 1;
}

int main(void) {
    REQUIRE(!q3_scene_copy(NULL,0) && !q3_scene_view(NULL) && !q3_scene_open(NULL,NULL));
    q3_scene_close(NULL);
    REQUIRE(!q3_scene_format(VK_FORMAT_R8G8B8A8_UNORM) && !q3_scene_format(VK_FORMAT_S8_UINT));
    REQUIRE(!q3_scene_format((1ll<<32)+VK_FORMAT_D16_UNORM));
    VkInstance instance;
    VkInstanceCreateInfo instanceInfo={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    OK(vkCreateInstance(&instanceInfo,NULL,&instance));
    uint32_t count=1;
    VkResult devices=vkEnumeratePhysicalDevices(instance,&count,&gpu);
    REQUIRE((devices==VK_SUCCESS||devices==VK_INCOMPLETE) && count==1);
    VkQueueFamilyProperties families[32];
    count=32;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu,&count,families);
    uint32_t family=0;
    VkQueueFlags required=VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT;
    while (family<count && (families[family].queueFlags&required)!=required) ++family;
    REQUIRE(family<count);
    float priority=1;
    VkDeviceQueueCreateInfo qinfo={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex=family,.queueCount=1,.pQueuePriorities=&priority};
    VkDeviceCreateInfo deviceInfo={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount=1,.pQueueCreateInfos=&qinfo};
    OK(vkCreateDevice(gpu,&deviceInfo,NULL,&device));
    vkGetDeviceQueue(device,family,0,&queue);
    VkCommandPoolCreateInfo ci={.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,.queueFamilyIndex=family};
    OK(vkCreateCommandPool(device,&ci,NULL,&pool));
    reader();
    Q3VkBinding binding={XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR,NULL,instance,gpu,device,family,0};
    REQUIRE(test_format(&binding,VK_FORMAT_D16_UNORM,1));
    unsigned tested=0;
    for (int f=VK_FORMAT_D16_UNORM; f<=VK_FORMAT_D32_SFLOAT_S8_UINT; ++f) {
        if (f==VK_FORMAT_S8_UINT) continue;
        REQUIRE(q3_scene_format(f));
        tested+=test_format(&binding,(VkFormat)f,2);
    }
    REQUIRE(tested>=1);
    vkDestroyCommandPool(device,pool,NULL);
    vkDestroyPipeline(device,pipeline,NULL);
    vkDestroyPipelineLayout(device,layout,NULL);
    vkDestroyDescriptorPool(device,descriptors,NULL);
    vkDestroyDescriptorSetLayout(device,setLayout,NULL);
    vkDestroySampler(device,sampler,NULL);
    vkUnmapMemory(device,storage);
    vkDestroyBuffer(device,output,NULL);
    vkFreeMemory(device,storage,NULL);
    vkDestroyDevice(device,NULL);
    vkDestroyInstance(instance,NULL);
    printf("Vulkan private scene depth, mono and %u stereo formats, reuse and teardown passed\n",tested);
    return 0;
}
