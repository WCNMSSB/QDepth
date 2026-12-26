// Exercise both compute passes and the final stereo XR image copy. Share
// Vulkan allocation helpers and the D16 upload pattern with the reader test.
#define main q3_reader_test_main
#include "vulkan_test.c"
#undef main
#include "soft_vk.h"
#include "depth_mask.h"
#include <math.h>
#include <string.h>
#include "soft_reference.inc"

enum { OW=2*WIDTH+1, OH=2*HEIGHT+1, COUNT=2*OW*OH, SAMPLE=49151 };
static VkImage output;
static VkBuffer staging;
static uint32_t *rgba;
static Q3SoftEye eyes[2];

static void reset_eyes(void) {
    for (int i=0;i<2;i++)
        eyes[i]=(Q3SoftEye){.push={
            .width=WIDTH,.height=HEIGHT,.out_width=OW,.out_height=OH,
            .z_params={-.25f,-1},.background=5,.eye=i, // near=0.125, infinite far
            .dx={1,0,0},.dy={0,1,0},.d0={0,0,1}
        }};
}

static void render(void) {
    REQUIRE(q3_soft_render(eyes,0,(uintptr_t)output));
    REQUIRE(!q3_soft_render(eyes,0,(uintptr_t)output)); // must call begin before re-use
    VkCommandBufferAllocateInfo alloc={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool=commands,.commandBufferCount=1,.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY};
    VkCommandBuffer cmd;
    OK(vkAllocateCommandBuffers(device,&alloc,&cmd));
    VkCommandBufferBeginInfo begin={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    OK(vkBeginCommandBuffer(cmd,&begin));
    VkImageMemoryBarrier image={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .image=output,.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,2},
        .oldLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT,.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT};
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
        0,0,NULL,0,NULL,1,&image);
    VkBufferImageCopy copy={.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,2},.imageExtent={OW,OH,1}};
    vkCmdCopyImageToBuffer(cmd,output,image.newLayout,staging,1,&copy);
    VkMemoryBarrier host={.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.dstAccessMask=VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
        0,1,&host,0,NULL,0,NULL);
    OK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&cmd};
    OK(vkQueueSubmit(queue,1,&submit,VK_NULL_HANDLE));
    OK(vkQueueWaitIdle(queue));
    vkFreeCommandBuffers(device,commands,1,&cmd);
}

static void check(int eye,int x,int y,float visibility) {
    uint32_t pixel=rgba[(eye*OH+y)*OW+x];
    int target=visibility<=0?0:visibility>=1?255:(int)(visibility*255+.5f);
    int tolerance=(target==0 || target==255)?0:1;
    if ((pixel & 0xffffff) || abs((int)(pixel>>24)-target)>tolerance) {
        fprintf(stderr,"Eye %d pixel (%d,%d) expected visibility %d, got 0x%08x\n",
                eye,x,y,target,pixel);
        exit(1);
    }
}

// Feed actual CPU-selected, top-down D16 into both compute passes. The
// housing is detached from the fist. A small invalid sample is inside
// the button face and a real opening separates it from the lower shell.
static void controller_visibility(void) {
    static uint32_t samples[WIDTH*HEIGHT];
    static DepthMesh mesh;
    uint32_t *input=q3_soft_begin(WIDTH,HEIGHT,OW,OH);
    REQUIRE(input);
    reset_eyes();
    memset(input,0xff,WORDS*sizeof(*input));
    for (int i=0;i<2;i++) {
        int cx=WIDTH/2+(i?-7:7);
        float fy=atanf((float)HEIGHT/WIDTH);
        DepthView view={.pixels=samples,.width=WIDTH,.height=HEIGHT,.stride=WIDTH,
            .bottom_up=i,.nearZ=.125f,.farZ=0,
            .view={.pose.orientation.w=1,.fov={-.78539816f,.78539816f,fy,-fy}}};
        XrPosef grip={{.70710678f,0,0,.70710678f},{(cx-WIDTH/2)/(float)WIDTH,0,-.52f}};
        DepthController pad={.grip=&grip};
        for (int y=0;y<HEIGHT;y++) for (int x=0;x<WIDTH;x++) {
            int face=y>=40 && y<46 && abs(x-cx)<10;
            int fist=y>=53 && y<78 && abs(x-cx)<12;
            int hole=x==cx && y==43;
            samples[(i?HEIGHT-1-y:y)*WIDTH+x]=hole?0:(face || fist)?SAMPLE:61439; // 2 m wall
        }
        REQUIRE(build_tracked_mask(&mesh,input+i*WIDTH*HEIGHT,&view,NULL,NULL,&pad)==1);
        REQUIRE(mesh.controller_bounds && mesh.pixel_count==6*19+25*23);
        REQUIRE(input[(i*HEIGHT+43)*WIDTH+cx]!=UINT32_MAX);
        REQUIRE(input[(i*HEIGHT+49)*WIDTH+cx]==UINT32_MAX);
    }
    render();
    for (int i=0;i<2;i++) {
        int cx=WIDTH/2+(i?-7:7),partial=0;
        for (int y=0;y<OH;y++) for (int x=0;x<OW;x++) {
            float u=(x+.5f)*WIDTH/OW-cx-.5f, v=(y+.5f)*HEIGHT/OH;
            if (fabsf(u)>6.f) continue;
            if ((v>=42 && v<44) || (v>=55 && v<76)) check(i,x,y,0);
            if (v<37 || (v>=48 && v<51) || v>=81) check(i,x,y,1);
            unsigned alpha=rgba[(i*OH+y)*OW+x]>>24;
            if (v>38 && v<42 && alpha>0 && alpha<255) partial++;
        }
        REQUIRE(partial>12);
    }
    puts("Vulkan stereo controller housing, repaired sample, soft alpha and real opening passed");
}

static void run_cases(VkImageView scene) {
    reset_eyes();
    REQUIRE(!q3_soft_begin(WIDTH,HEIGHT,0,OH));
    uint32_t *input=q3_soft_begin(WIDTH,HEIGHT,OW,OH);
    REQUIRE(input);
    REQUIRE(!q3_soft_render(eyes,1,(uintptr_t)output));
    REQUIRE(!q3_soft_render(eyes,0,0));

    // Vertical left-eye step and reversed horizontal right-eye step.
    for (int y=0;y<HEIGHT;y++) for (int x=0;x<WIDTH;x++) {
        input[y*WIDTH+x]=x<WIDTH/2?SAMPLE:UINT32_MAX;
        input[(HEIGHT+y)*WIDTH+x]=y>=HEIGHT/2?SAMPLE:UINT32_MAX;
    }
    render();
    for (int i=0;i<2;i++) for (int y=0;y<OH;y++) for (int x=0;x<OW;x++) {
        float d=i?HEIGHT/2-(y+.5f)*HEIGHT/OH:(x+.5f)*WIDTH/OW-WIDTH/2;
        check(i,x,y,step_visibility(d));
    }

#ifdef Q3_OPEN_FILTER
    // Near 0.25 m, far 1.25 m. The reference plane coincides with the
    // foreground. Empty samples should fade coverage without moving it.
    input=q3_soft_begin(WIDTH,HEIGHT,OW,OH);
    REQUIRE(input);
    for (int i=0;i<2;i++) {
        eyes[i].push.z_params[0]=-.625f;
        eyes[i].push.z_params[1]=-1.5f;
        eyes[i].push.background=1.f/(4.f-3.2f*SAMPLE/65535.f);
        for (int y=0;y<HEIGHT;y++) for (int x=0;x<WIDTH;x++)
            input[(i*HEIGHT+y)*WIDTH+x]=x<WIDTH/2?SAMPLE:(i?65535:0);
    }
    render();
    for (int i=0;i<2;i++) for (int y=0;y<OH;y++) for (int x=0;x<OW;x++) {
        float d=(x+.5f)*WIDTH/OW-WIDTH/2;
        check(i,x,y,.5f+.5f*step_visibility(d));
    }
    reset_eyes();
#endif

    // The selected plane is approximately 0.5 m away.
    // Compare a subrect with nonzero offsets, opposite source slices and
    // both forward and reversed depth against its 4% transition interval.
    input=q3_soft_begin(WIDTH,HEIGHT,OW,OH);
    REQUIRE(input);
    for (int j=0;j<WORDS;j++) input[j]=SAMPLE;
    for (int i=0;i<2;i++) {
        Q3SoftPush *p=&eyes[i].push;
        p->rect[0]=7; p->rect[1]=9; p->rect[2]=220; p->rect[3]=101;
        p->slice=1-i;
        p->dx[3]=(float)i; // Explicitly flip only the right-eye scene depth.
        p->inv_intercept=i?.25f:3.75f;
        p->inv_slope=i?3.5f:-3.5f;
    }
    REQUIRE(!q3_soft_render(eyes,0,(uintptr_t)output));
    eyes[0].scene_view=eyes[1].scene_view=(uintptr_t)scene;
    render();
    for (int i=0;i<2;i++) for (int y=0;y<OH;y++) for (int x=0;x<OW;x++) {
        int sx=7+(2*x+1)*220/(2*OW),sy=9+(2*y+1)*101/(2*OH);
        if (i) sy=9+100-(sy-9);
        float raw=expected(0,((1-i)*HEIGHT+sy)*WIDTH+sx)/65535.f;
        float inv=i?.25f+raw*3.5f:3.75f-raw*3.5f;
#ifdef Q3_OPEN_FILTER
        float invReal=8.f*(1.f-SAMPLE/65535.f);
        check(i,x,y,1.f-smooth_unit((invReal/inv-.98f)/.04f));
#else
        check(i,x,y,26*(1-2/inv));
#endif
    }

    // Paired mirrored foreground quads, plus a distant full-frame quad
    // which must never erase a nearer surface.
    REQUIRE(q3_soft_begin(WIDTH,HEIGHT,OW,OH));
    reset_eyes();
    for (int i=0;i<2;i++) {
        eyes[i].push.quads=2;
        eyes[i].planes[0][0][0]=16;
        eyes[i].planes[0][0][3]=i?-3:-1;
        eyes[i].planes[0][1][1]=8;
        eyes[i].planes[0][1][3]=-1;
        eyes[i].planes[0][2][2]=4;
        eyes[i].planes[1][2][2]=.5f;
    }
    render();
    for (int i=0;i<2;i++) for (int y=0;y<OH;y++) for (int x=0;x<OW;x++)
        check(i,x,y,i?x>=OW/2:x<=OW/2);

    // Outside the depth field of view or behind its camera, leave the
    // virtual scene visible. Exercise a real reprojection translation.
    REQUIRE(q3_soft_begin(WIDTH,HEIGHT,OW,OH));
    reset_eyes();
    eyes[0].push.origin[0]=2.5f;
    eyes[1].push.d0[2]=-1;
    render();
    for (int i=0;i<2;i++) for (int y=0;y<OH;y++) for (int x=0;x<OW;x++)
        check(i,x,y,i || x>OW/2);

    controller_visibility();
    q3_soft_close();
    input=q3_soft_begin(WIDTH,HEIGHT,OW,OH);
    REQUIRE(input);
    reset_eyes();
    memset(input,0xff,WORDS*sizeof(*input));
    render();
    for (int j=0;j<COUNT;j++) REQUIRE(rgba[j]==0xff000000u);
}

int main(void) {
    VkInstance instance;
    VkInstanceCreateInfo ci={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    OK(vkCreateInstance(&ci,NULL,&instance));
    uint32_t n=1;
    VkResult r=vkEnumeratePhysicalDevices(instance,&n,&physical);
    REQUIRE((r==VK_SUCCESS || r==VK_INCOMPLETE) && n==1);
    VkQueueFamilyProperties families[32];
    n=32;
    vkGetPhysicalDeviceQueueFamilyProperties(physical,&n,families);
    uint32_t family=0;
    VkQueueFlags flags=VK_QUEUE_COMPUTE_BIT|VK_QUEUE_GRAPHICS_BIT;
    while (family<n && (families[family].queueFlags&flags)!=flags) family++;
    REQUIRE(family<n);
    float priority=1;
    VkDeviceQueueCreateInfo qi={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex=family,.queueCount=1,.pQueuePriorities=&priority};
    VkDeviceCreateInfo di={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount=1,.pQueueCreateInfos=&qi};
    OK(vkCreateDevice(physical,&di,NULL,&device));
    vkGetDeviceQueue(device,family,0,&queue);
    VkCommandPoolCreateInfo pi={.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,.queueFamilyIndex=family};
    OK(vkCreateCommandPool(device,&pi,NULL,&commands));
    VkImage textures[2];
    VkDeviceMemory memories[2];
    VkMemoryRequirements need;
    for (int i=0;i<2;i++) {
        VkImageCreateInfo image={.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .imageType=VK_IMAGE_TYPE_2D,.format=i?VK_FORMAT_R8G8B8A8_SRGB:VK_FORMAT_D16_UNORM,
            .extent={i?OW:WIDTH,i?OH:HEIGHT,1},.mipLevels=1,.arrayLayers=2,
            .samples=VK_SAMPLE_COUNT_1_BIT,.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT|
                (i?VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT:VK_IMAGE_USAGE_SAMPLED_BIT)};
        OK(vkCreateImage(device,&image,NULL,&textures[i]));
        vkGetImageMemoryRequirements(device,textures[i],&need);
        memories[i]=allocate(need,0);
        OK(vkBindImageMemory(device,textures[i],memories[i],0));
    }
    output=textures[1];
    upload(textures[0],0);
    VkImageViewCreateInfo vi={.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,.image=textures[0],
        .viewType=VK_IMAGE_VIEW_TYPE_2D_ARRAY,.format=VK_FORMAT_D16_UNORM,
        .subresourceRange={VK_IMAGE_ASPECT_DEPTH_BIT,0,1,0,2}};
    VkImageView scene;
    OK(vkCreateImageView(device,&vi,NULL,&scene));
    VkBufferCreateInfo bi={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=COUNT*sizeof(uint32_t),
        .usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    OK(vkCreateBuffer(device,&bi,NULL,&staging));
    vkGetBufferMemoryRequirements(device,staging,&need);
    VkDeviceMemory buffer=allocate(need,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    OK(vkBindBufferMemory(device,staging,buffer,0));
    void *mapped;
    OK(vkMapMemory(device,buffer,0,bi.size,0,&mapped));
    rgba=mapped;
    Q3VkBinding binding={XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR,NULL,instance,physical,device,family,0};
    Q3VkImage source={XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR,NULL,(uintptr_t)textures[0]};
    REQUIRE(q3_vk_open(&binding,&source,1,WIDTH,HEIGHT));
    run_cases(scene);
    q3_vk_close();
    REQUIRE(!q3_soft_begin(WIDTH,HEIGHT,OW,OH));
    vkUnmapMemory(device,buffer);
    vkDestroyBuffer(device,staging,NULL);
    vkFreeMemory(device,buffer,NULL);
    vkDestroyImageView(device,scene,NULL);
    for (int i=0;i<2;i++) {
        vkDestroyImage(device,textures[i],NULL);
        vkFreeMemory(device,memories[i],NULL);
    }
    vkDestroyCommandPool(device,commands,NULL);
    vkDestroyDevice(device,NULL);
    vkDestroyInstance(instance,NULL);
    puts("Vulkan Soft Occlusion stereo visibility, edges, reprojection, scene depth and quads passed");
    return 0;
}
