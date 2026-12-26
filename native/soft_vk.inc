// Two compute passes on our own resources. A transfer destination XR image
// avoids requiring storage-image support on compositor sRGB swapchains.
#include "shaders/soft_preprocess.h"
#include "shaders/soft_visibility.h"
_Static_assert(sizeof(Q3SoftPush)==128 && Q3_RGBA8==VK_FORMAT_R8G8B8A8_UNORM &&
               Q3_SRGBA8==VK_FORMAT_R8G8B8A8_SRGB, "soft shader ABI");

typedef struct {
    VkBuffer buffer;
    VkDeviceMemory memory;
    void *map;
} SoftBuffer;
typedef struct {
    uint32_t w,h,ow,oh;
    SoftBuffer input,processed,output,planes[2];
    VkDescriptorSetLayout layout;
    VkPipelineLayout pipelineLayout;
    VkPipeline preprocess,visibility;
    VkDescriptorPool pool;
    VkDescriptorSet set[2];
    VkCommandPool commands;
    VkCommandBuffer cmd;
    VkFence fence;
    int pending;
} SoftRenderer;
static SoftRenderer soft;

static void free_soft_buffer(SoftBuffer *b) {
    if (b->map) vkUnmapMemory(v.device,b->memory);
    if (b->buffer) vkDestroyBuffer(v.device,b->buffer,NULL);
    if (b->memory) vkFreeMemory(v.device,b->memory,NULL);
}

void q3_soft_close(void) {
    VkDevice d=v.device;
    if (!d) return;
    if (soft.pending) {
        VkResult r=vkWaitForFences(d,1,&soft.fence,VK_TRUE,UINT64_MAX);
        if (r!=VK_SUCCESS && r!=VK_ERROR_DEVICE_LOST) (void)vkQueueWaitIdle(v.queue);
    }
    if (soft.commands) vkDestroyCommandPool(d,soft.commands,NULL);
    if (soft.fence) vkDestroyFence(d,soft.fence,NULL);
    if (soft.pool) vkDestroyDescriptorPool(d,soft.pool,NULL);
    if (soft.preprocess) vkDestroyPipeline(d,soft.preprocess,NULL);
    if (soft.visibility) vkDestroyPipeline(d,soft.visibility,NULL);
    if (soft.pipelineLayout) vkDestroyPipelineLayout(d,soft.pipelineLayout,NULL);
    if (soft.layout) vkDestroyDescriptorSetLayout(d,soft.layout,NULL);
    free_soft_buffer(&soft.input);
    free_soft_buffer(&soft.processed);
    free_soft_buffer(&soft.output);
    free_soft_buffer(&soft.planes[0]);
    free_soft_buffer(&soft.planes[1]);
    soft=(SoftRenderer){0};
}

static int soft_buffer(SoftBuffer *b,VkDeviceSize bytes,int host,int transfer) {
    VkBufferCreateInfo ci={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=bytes,
        .usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|(transfer?VK_BUFFER_USAGE_TRANSFER_SRC_BIT:0)};
    CREATE(Buffer,ci,b->buffer);
    VkMemoryRequirements req;
    VkPhysicalDeviceMemoryProperties props;
    vkGetBufferMemoryRequirements(v.device,b->buffer,&req);
    vkGetPhysicalDeviceMemoryProperties(v.physical,&props);
    VkMemoryPropertyFlags need=host ?
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT :
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    uint32_t i=0;
    for (;i<props.memoryTypeCount;i++)
        if ((req.memoryTypeBits&(1u<<i)) && (props.memoryTypes[i].propertyFlags&need)==need) break;
    if (i==props.memoryTypeCount) return 0;
    VkMemoryAllocateInfo info={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize=req.size,.memoryTypeIndex=i};
    VkDeviceMemory m;
    CHECK(vkAllocateMemory(v.device,&info,NULL,&m));
    b->memory=m;
    CHECK(vkBindBufferMemory(v.device,b->buffer,m,0));
    if (host) {
        void *address;
        CHECK(vkMapMemory(v.device,m,0,bytes,0,&address));
        b->map=address;
    }
    return 1;
}
static int soft_pipeline(VkPipeline *out,const uint32_t *code,size_t size) {
    VkShaderModuleCreateInfo ci={.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize=size,.pCode=code};
    VkShaderModule mod;
    CREATE(ShaderModule,ci,mod);
    VkComputePipelineCreateInfo pc={.sType=VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .layout=soft.pipelineLayout,.stage={.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
        .stage=VK_SHADER_STAGE_COMPUTE_BIT,.module=mod,.pName="main"}};
    VkResult r=vkCreateComputePipelines(v.device,VK_NULL_HANDLE,1,&pc,NULL,out);
    vkDestroyShaderModule(v.device,mod,NULL);
    CHECK(r);
    return 1;
}

static int init_soft(uint32_t w,uint32_t h,uint32_t ow,uint32_t oh) {
    soft.w=w; soft.h=h; soft.ow=ow; soft.oh=oh;
    if (!soft_buffer(&soft.input,8*w*h,1,0) || !soft_buffer(&soft.processed,16*w*h,0,0) ||
        !soft_buffer(&soft.output,8*ow*oh,0,1)) return 0;
    VkDescriptorSetLayoutBinding bindings[5];
    for (unsigned i=0;i<5;i++) bindings[i]=(VkDescriptorSetLayoutBinding){
        i,i==2?VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        1,VK_SHADER_STAGE_COMPUTE_BIT,NULL};
    VkDescriptorSetLayoutCreateInfo li={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount=5,.pBindings=bindings};
    CREATE(DescriptorSetLayout,li,soft.layout);
    VkPushConstantRange range={VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(Q3SoftPush)};
    VkPipelineLayoutCreateInfo pl={.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount=1,.pSetLayouts=&soft.layout,.pushConstantRangeCount=1,.pPushConstantRanges=&range};
    CREATE(PipelineLayout,pl,soft.pipelineLayout);
    if (!soft_pipeline(&soft.preprocess,q3_preprocess_spv,sizeof(q3_preprocess_spv)) ||
        !soft_pipeline(&soft.visibility,q3_visibility_spv,sizeof(q3_visibility_spv))) return 0;
    VkDescriptorPoolSize sizes[]={{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,8},{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,2}};
    VkDescriptorPoolCreateInfo pi={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets=2,.poolSizeCount=2,.pPoolSizes=sizes};
    CREATE(DescriptorPool,pi,soft.pool);
    for (unsigned eye=0;eye<2;eye++) {
        if (!soft_buffer(&soft.planes[eye],sizeof(((Q3SoftEye *)0)->planes),1,0)) return 0;
        VkDescriptorSetAllocateInfo di={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool=soft.pool,.descriptorSetCount=1,.pSetLayouts=&soft.layout};
        CHECK(vkAllocateDescriptorSets(v.device,&di,&soft.set[eye]));
        VkBuffer buffers[]={soft.input.buffer,soft.processed.buffer,soft.output.buffer,soft.planes[eye].buffer};
        for (unsigned i=0;i<4;i++) {
            VkDescriptorBufferInfo bi={buffers[i],0,VK_WHOLE_SIZE};
            VkWriteDescriptorSet write={.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet=soft.set[eye],.dstBinding=i+(i>=2),.descriptorCount=1,
                .descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,.pBufferInfo=&bi};
            vkUpdateDescriptorSets(v.device,1,&write,0,NULL);
        }
    }
    VkCommandPoolCreateInfo pool={.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex=v.family,.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    CREATE(CommandPool,pool,soft.commands);
    VkCommandBufferAllocateInfo alloc={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool=soft.commands,.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY,.commandBufferCount=1};
    CHECK(vkAllocateCommandBuffers(v.device,&alloc,&soft.cmd));
    VkFenceCreateInfo fence={.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    CREATE(Fence,fence,soft.fence);
    return 1;
}

uint32_t *q3_soft_begin(uint32_t w,uint32_t h,uint32_t ow,uint32_t oh) {
    if (!v.device || !v.graphics || v.failed || !w || !h || w>1024 || h>1024 ||
        !ow || !oh || ow>2048 || oh>2048) return NULL;
    if (soft.w!=w || soft.h!=h || soft.ow!=ow || soft.oh!=oh) {
        q3_soft_close();
        if (!init_soft(w,h,ow,oh)) { q3_soft_close(); return NULL; }
    }
    if (soft.pending) {
        VkResult state=vkGetFenceStatus(v.device,soft.fence);
        if (state==VK_NOT_READY) state=vkWaitForFences(v.device,1,&soft.fence,VK_TRUE,1000000);
        if (state!=VK_SUCCESS) return NULL;
        soft.pending=0;
    }
    return soft.input.map;
}

int q3_soft_render(const Q3SoftEye eyes[2],uint32_t depth_index,uint64_t output_image) {
    if (!soft.cmd || soft.pending || depth_index>=v.count || !output_image) return 0;
    for (unsigned i=0;i<2;i++) {
        const Q3SoftPush *p=&eyes[i].push;
        if (p->width!=soft.w || p->height!=soft.h || p->out_width!=soft.ow ||
            p->out_height!=soft.oh || p->eye!=i || !(p->quads>=0 && p->quads<=Q3_MAX_QUADS) ||
            (p->rect[2] && !eyes[i].scene_view)) return 0;
        __builtin_memcpy(soft.planes[i].map,eyes[i].planes,sizeof(eyes[i].planes));
        VkImageView scene=eyes[i].scene_view?(VkImageView)(uintptr_t)eyes[i].scene_view:v.view[depth_index];
        VkDescriptorImageInfo info={VK_NULL_HANDLE,scene,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write={.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet=soft.set[i],.dstBinding=2,.descriptorCount=1,
            .descriptorType=VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,.pImageInfo=&info};
        vkUpdateDescriptorSets(v.device,1,&write,0,NULL);
    }
    VkCommandBuffer cmd=soft.cmd;
    VkCommandBufferBeginInfo begin={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd,&begin));
    VkMemoryBarrier barrier={.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT,.dstAccessMask=VK_ACCESS_SHADER_READ_BIT};
    for (int pass=0;pass<2;pass++) {
        if (pass) vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,1,&barrier,0,NULL,0,NULL);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pass?soft.visibility:soft.preprocess);
        uint32_t w=pass?soft.ow:soft.w,h=pass?soft.oh:soft.h;
        for (int i=0;i<2;i++) {
            vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,soft.pipelineLayout,
                0,1,&soft.set[i],0,NULL);
            vkCmdPushConstants(cmd,soft.pipelineLayout,VK_SHADER_STAGE_COMPUTE_BIT,
                0,sizeof(Q3SoftPush),&eyes[i].push);
            vkCmdDispatch(cmd,(w+7)/8,(h+7)/8,1);
            // Both descriptors span the full stereo buffers.
            if (!i) vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,0,NULL,0,NULL,0,NULL);
        }
    }
    VkImage image=(VkImage)(uintptr_t)output_image;
    VkImageMemoryBarrier dest={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .image=image,.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED,.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,2}};
    barrier.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
        0,1,&barrier,0,NULL,1,&dest);
    VkBufferImageCopy copy={.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,2},
        .imageExtent={soft.ow,soft.oh,1}};
    vkCmdCopyBufferToImage(cmd,soft.output.buffer,image,dest.newLayout,1,&copy);
    dest.oldLayout=dest.newLayout;
    dest.newLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    dest.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    dest.dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        0,0,NULL,0,NULL,1,&dest);
    CHECK(vkEndCommandBuffer(cmd));
    CHECK(vkResetFences(v.device,1,&soft.fence));
    VkSubmitInfo submit={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&cmd};
    CHECK(vkQueueSubmit(v.queue,1,&submit,soft.fence));
    soft.pending=1;
    return 1;
}
