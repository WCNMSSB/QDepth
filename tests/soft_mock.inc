// Ordinary OpenXR swapchains are distinct from the environment provider.
// The app has a single stereo depth chain and the layer has a color mask.
#define MASK_HANDLE HANDLE(XrSwapchain,71)
#define SCENE_HANDLE HANDLE(XrSwapchain,72)
static uint32_t handInput[2*WIDTH*HEIGHT];
static int maskLive, maskHeld, maskTimeout, maskReady, maskRenders;
static int maskBusy, maskRenderFailure, failedRenders, maskReleases;
static int virtualLive, virtualHeld, copies, useDepth, submitDepth, copyLive;
static PFN_xrAcquireSwapchainImage appAcquire;
static PFN_xrWaitSwapchainImage appWait;
static PFN_xrReleaseSwapchainImage appRelease;
static const int sceneSource=0;
static XrResult fakeEnumerateSwapchainFormats(XrSession session,uint32_t cap,uint32_t *n,int64_t *formats) {
    CHECK(session==SESSION && cap>=1);
    *n=1;
    formats[0]=gl.format?gl.format:Q3_SRGBA8;
    return XR_SUCCESS;
}
static XrResult fakeCreateSwapchain(XrSession session,const XrSwapchainCreateInfo *ci,XrSwapchain *out) {
    CHECK(session==SESSION && ci->faceCount==1 && ci->mipCount==1 && ci->sampleCount==1 && ci->arraySize==2);
    if (ci->format==(gl.format?0x81a5:124)) { // GL_DEPTH_COMPONENT16 or VK_FORMAT_D16_UNORM
        CHECK(!virtualLive && (ci->usageFlags&XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT));
        CHECK(!!(ci->usageFlags&XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT)==(!isShell && !gl.format));
        *out=SCENE_HANDLE;
        virtualLive=1;
    } else {
        CHECK(!maskLive && ci->format==(gl.format?gl.format:Q3_SRGBA8));
        CHECK(ci->width==WIDTH*2 && ci->height==HEIGHT*2);
        CHECK(ci->usageFlags&(gl.format?XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT:XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT));
        *out=MASK_HANDLE;
        maskLive=1;
    }
    return XR_SUCCESS;
}
static XrResult fakeDestroySwapchain(XrSwapchain handle) {
    if (handle==SCENE_HANDLE) {
        CHECK(virtualLive && !virtualHeld && !copyLive);
        virtualLive=0;
    } else {
        CHECK(handle==MASK_HANDLE && maskLive);
        maskLive=maskHeld=maskReady=0;
    }
    return XR_SUCCESS;
}
static XrResult fakeEnumerateSwapchainImages(XrSwapchain handle,uint32_t cap,uint32_t *n,
                                             XrSwapchainImageBaseHeader *images) {
    CHECK((handle==MASK_HANDLE && maskLive) || (handle==SCENE_HANDLE && virtualLive));
    *n=2;
    if (cap) {
        CHECK(cap>=2);
        Q3VkImage *v=(void *)images;
        for (unsigned i=0;i<2;i++) setMockImage(v+i,(handle==MASK_HANDLE?20000:30000)+i);
    }
    return XR_SUCCESS;
}
static XrResult fakeAcquireSwapchainImage(XrSwapchain handle,const XrSwapchainImageAcquireInfo *ai,uint32_t *idx) {
    CHECK(ai->type==XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO);
    if (handle==MASK_HANDLE) {
        CHECK(maskLive && !maskHeld && !maskReady);
        maskHeld=1;
    } else {
        CHECK(handle==SCENE_HANDLE && virtualLive && !virtualHeld);
        virtualHeld=1;
    }
    *idx=1;
    return XR_SUCCESS;
}
static XrResult fakeWaitSwapchainImage(XrSwapchain handle,const XrSwapchainImageWaitInfo *wi) {
    CHECK(wi->type==XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO);
    if (handle==MASK_HANDLE) {
        CHECK(maskHeld && wi->timeout<=1000000);
        if (maskTimeout) return XR_TIMEOUT_EXPIRED;
    } else CHECK(virtualHeld && handle==SCENE_HANDLE);
    return XR_SUCCESS;
}
static XrResult fakeReleaseSwapchainImage(XrSwapchain handle,const XrSwapchainImageReleaseInfo *ri) {
    CHECK(ri->type==XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO);
    if (handle==MASK_HANDLE) {
        CHECK(maskHeld && (maskReady || maskRenderFailure));
        ++maskReleases;
        maskHeld=0;
    } else {
        CHECK(handle==SCENE_HANDLE && virtualHeld);
        virtualHeld=0;
    }
    return XR_SUCCESS;
}
static void renderScene(void) {
    uint32_t index=0;
    XrSwapchainImageAcquireInfo ai={.type=XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    XrSwapchainImageWaitInfo wi={.type=XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    XrSwapchainImageReleaseInfo ri={.type=XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    OK(appAcquire(SCENE_HANDLE,&ai,&index));
    CHECK(index==1);
    OK(appWait(SCENE_HANDLE,&wi));
    OK(appRelease(SCENE_HANDLE,&ri));
}

int q3_scene_format(int64_t format) { return format==124; }
Q3Scene *q3_scene_open(const Q3VkBinding *b,const XrSwapchainCreateInfo *ci) {
    CHECK(!copyLive && b->device==binding.device && ci->format==124);
    copyLive=1;
    return (Q3Scene *)&sceneSource;
}
int q3_scene_copy(Q3Scene *c,uint64_t image) {
    CHECK(copyLive && c && virtualHeld && inFrame && image==30001);
    ++copies;
    return 1;
}
uint64_t q3_scene_view(Q3Scene *c) {
    CHECK(copyLive && c && !virtualHeld);
    return 999;
}
void q3_scene_close(Q3Scene *c) {
    CHECK(copyLive && c);
    copyLive=0;
}
uint32_t *q3_soft_begin(uint32_t w,uint32_t h,uint32_t ow,uint32_t oh) {
    CHECK(vkLive && maskLive && w==WIDTH && h==HEIGHT && ow==w*2 && oh==h*2);
    return maskBusy?NULL:handInput;
}
static int mockSoftRender(const Q3SoftEye eyes[2],uint32_t index,uint64_t image) {
    CHECK(maskLive && maskHeld && !maskReady && index==acquiredIndex && image==20001);
    if (maskRenderFailure) {
        ++failedRenders;
        return 0;
    }
    for (int i=0;i<2;i++) {
        const Q3SoftPush *p=&eyes[i].push;
        CHECK(p->width==WIDTH && p->height==HEIGHT && p->eye==i);
        CHECK(fabsf(p->dx[0]-1)<.001f && fabsf(p->dy[1]-1)<.001f && fabsf(p->d0[2]-1)<.001f);
        CHECK(eyes[i].scene_view==(useDepth?999u:0u));
        int opaqueGameQuad=!isShell && !quadOnly && showMenu &&
            !(menu.layerFlags&XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT);
        CHECK(p->quads==opaqueGameQuad);
        if (isShell || gl.format) CHECK(!p->rect[2] && !p->rect[3]);
        if (useDepth) CHECK(p->rect[2]==WIDTH && p->slice==i && p->inv_slope>0);
        int selected=0, selectedSides=0;
        for (int y=0;y<HEIGHT;y++) for (int x=0;x<WIDTH;x++) {
            uint32_t sample=handInput[(i*HEIGHT+y)*WIDTH+x];
            int row=!strcmp(rows,"top")?y:HEIGHT-1-y;
            uint32_t raw=pixels[(i*HEIGHT+row)*WIDTH+x];
            // Includes empty cells around the hand. The extra passthrough
            // triangles must never expand the input to the SDK shader.
            int side=eyeX(i)+((x+.5f)*2.f/WIDTH-1.f)*sceneZ <0 ? 1 : 2;
            int enabled=(failIndices?3:expectSides)&side;
            int reprojected=(missingEye&(1<<i)) ||
                ((expectLeftDirection || expectDiagonal) && side!=(1<<i));
            if (!enabled || !reprojected) {
                CHECK(sample==(enabled && raw==d16(sceneZ)?raw:UINT32_MAX));
            } else {
                // Synthetic cameras are parallel, 62 mm apart. Displace
                // the sample by the known disparity. Permit at most one
                // texel of reprojection rounding on incomplete edges.
                int otherX=x+(i?1:-1)*(int)lroundf(.062f*WIDTH/(2.f*sceneZ));
                int neighbors=0;
                for (int dx=-1;dx<=1;dx++) {
                    int sx=otherX+dx;
                    if (sx>=0 && sx<WIDTH &&
                        pixels[((1-i)*HEIGHT+row)*WIDTH+sx]==d16(sceneZ)) ++neighbors;
                }
                if (neighbors==3) CHECK(sample!=UINT32_MAX);
                if (sample!=UINT32_MAX) {
                    CHECK(neighbors && abs((int)sample-(int)d16(sceneZ))<=1);
                }
            }
            if (sample!=UINT32_MAX) selectedSides|=side;
            selected+=sample!=UINT32_MAX;
        }
        CHECK(selected && selectedSides==(failIndices?3:expectSides));
    }
    maskReady=1;
    ++maskRenders;
    return 1;
}
int q3_soft_render(const Q3SoftEye eyes[2],uint32_t index,uint64_t image) {
    CHECK(vkLive && !gl.format);
    return mockSoftRender(eyes,index,image);
}
void q3_soft_close(void) { CHECK(!maskReady); }
uint32_t *q3_gl_soft_begin(uint32_t w,uint32_t h,uint32_t ow,uint32_t oh) {
    CHECK(gl.live && !vkLive && maskLive && w==WIDTH && h==HEIGHT && ow==w*2 && oh==h*2);
    gl.softLive=1;
    return maskBusy?NULL:handInput;
}
int q3_gl_soft_render(const Q3SoftEye eyes[2],uint32_t index,uint64_t image) {
    CHECK(gl.live && gl.softLive && !vkLive && !copyLive);
    ++gl.renders;
    return mockSoftRender(eyes,index,image);
}
void q3_gl_soft_close(void) {
    CHECK(!maskReady);
    gl.softLive=0;
}
static void checkSoftFrame(const XrFrameEndInfo *f) {
    CHECK(maskReady && !maskHeld);
    maskReady=0;
    const XrCompositionLayerProjection *mask=(void *)f->layers[f->layerCount-2];
    CHECK(mask->type==XR_TYPE_COMPOSITION_LAYER_PROJECTION && mask->space==SPACE && mask->viewCount==2);
    for (unsigned i=0;i<2;i++) {
        const XrCompositionLayerProjectionView *v=&mask->views[i];
        CHECK(v->subImage.swapchain==MASK_HANDLE && v->subImage.imageArrayIndex==i);
        CHECK(v->subImage.imageRect.extent.width==2*WIDTH && !v->next);
    }
    const XrCompositionLayerAlphaBlendFB *write=mask->next;
    CHECK(write && write->type==XR_TYPE_COMPOSITION_LAYER_ALPHA_BLEND_FB && !write->next);
    CHECK(write->srcFactorColor==XR_BLEND_FACTOR_ZERO_FB && write->dstFactorColor==XR_BLEND_FACTOR_ONE_FB);
    CHECK(write->srcFactorAlpha==XR_BLEND_FACTOR_ONE_FB && write->dstFactorAlpha==XR_BLEND_FACTOR_ZERO_FB);
}
