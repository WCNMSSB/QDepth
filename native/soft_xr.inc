// Private to layer.c. No Shell color textures are read or modified.
// Use the downstream entry points directly for our own mask swapchain.
enum { SWAP_IMAGES=16 };
typedef struct {
    XrSwapchain handle;
    XrSwapchainCreateInfo info;
    Q3VkImage images[SWAP_IMAGES];
    uint32_t count, fifo[SWAP_IMAGES], head, queued;
    int waited, wanted, current;
    unsigned retry;
    Q3Scene *copy;
} SceneChain;

typedef struct {
    XrSwapchain handle;
    Q3VkImage images[SWAP_IMAGES];
    uint32_t count,width,height,index;
    int acquired;
} MaskChain;

static SceneChain scenes[8];
static MaskChain output;
static int soft_enabled, scene_enabled;
static int depth_requested(int negotiating);

static uint32_t enumerate_images(XrSwapchain handle,Q3VkImage *images) {
    uint32_t n=0,written=0;
    if (api.EnumerateSwapchainImages(handle,0,&n,NULL)!=XR_SUCCESS || !n || n>SWAP_IMAGES) return 0;
    for (uint32_t i=0;i<n;i++) images[i]=(Q3VkImage){.type=image_type()};
    if (api.EnumerateSwapchainImages(handle,n,&written,(void *)images)!=XR_SUCCESS || written!=n) return 0;
    return check_images(images,n)?n:0;
}
static void forget_scene_copies(void) {
    for (unsigned i=0;i<COUNT(scenes);i++) {
        SceneChain *c=scenes+i;
        if (c->copy) q3_scene_close(c->copy);
        c->copy=NULL;
        c->current=c->wanted=0;
        c->retry=0;
    }
}
static void close_soft(void) {
    s.last.time=0;
    if (s.gl.context) q3_gl_soft_close();
    else q3_soft_close(); // Drain use of the output and any scene copies first.
    if (output.handle) api.DestroySwapchain(output.handle);
    output=(MaskChain){0};
    forget_scene_copies();
}
static SceneChain *find_scene(XrSwapchain handle) {
    if (handle) for (unsigned i=0;i<COUNT(scenes);i++)
        if (scenes[i].handle==handle) return scenes+i;
    return NULL;
}
static XrResult onCreateSwapchain(XrSession session,const XrSwapchainCreateInfo *ci,XrSwapchain *out) {
    if (!scene_enabled || !ci || !(ci->usageFlags&XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) ||
        ci->createFlags || ci->sampleCount!=1 || ci->faceCount!=1 || ci->mipCount!=1 ||
        !ci->arraySize || ci->arraySize>2 || !ci->width || !ci->height ||
        (uint64_t)ci->width*ci->height>12582912u/ci->arraySize || !q3_scene_format(ci->format))
        return api.CreateSwapchain(session,ci,out);
    take();
    SceneChain *c=NULL;
    if (session==s.session && s.supported && !s.gl.context)
        for (unsigned i=0;i<COUNT(scenes);i++) if (!scenes[i].handle) { c=scenes+i; break; }
    XrSwapchainCreateInfo info=*ci;
    if (c) info.usageFlags|=XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT;
    XrResult r=api.CreateSwapchain(session,&info,out);
    if (XR_FAILED(r) && info.usageFlags!=ci->usageFlags) {
        LOG("Shell depth transfer unsupported (%d), keeping Shell usage",r);
        c=NULL;
        r=api.CreateSwapchain(session,ci,out);
    }
    if (c && r==XR_SUCCESS && out && *out) {
        info.next=NULL;
        uint32_t count=enumerate_images(*out,c->images);
        if (count) {
            c->handle=*out;
            c->info=info;
            c->count=count;
        }
    }
    give();
    return r;
}
static XrResult onDestroySwapchain(XrSwapchain handle) {
    take();
    SceneChain *c=find_scene(handle);
    if (c) {
        if (c->copy) { q3_soft_close(); q3_scene_close(c->copy); }
        *c=(SceneChain){0};
    }
    give();
    return api.DestroySwapchain(handle);
}
// OpenXR releases the oldest acquired image, which is not necessarily the
// latest index returned by xrAcquireSwapchainImage. A timeout is not a wait.
static XrResult onAcquireSwapchainImage(XrSwapchain handle,const XrSwapchainImageAcquireInfo *info,
                                        uint32_t *index) {
    XrResult r=api.AcquireSwapchainImage(handle,info,index);
    if (r==XR_SUCCESS) {
        take();
        SceneChain *c=find_scene(handle);
        if (c && c->count) {
            if (!index || *index>=c->count || c->queued>=c->count) c->count=0;
            else c->fifo[(c->head+c->queued++)%SWAP_IMAGES]=*index;
        }
        give();
    }
    return r;
}
static XrResult onWaitSwapchainImage(XrSwapchain handle,const XrSwapchainImageWaitInfo *info) {
    XrResult r=api.WaitSwapchainImage(handle,info);
    if (r==XR_SUCCESS) {
        take();
        SceneChain *c=find_scene(handle);
        if (c && c->queued) c->waited=1;
        give();
    }
    return r;
}
static XrResult onReleaseSwapchainImage(XrSwapchain handle,const XrSwapchainImageReleaseInfo *info) {
    take();
    SceneChain *c=find_scene(handle);
    if (!c) { give(); return api.ReleaseSwapchainImage(handle,info); }
    c->current=0;
    int copied=0;
    // Only copy chains identified in a recent stereo projection. Never use
    // an older frame's copy, including the first frame after a mode change.
    if (c->count && c->queued && c->waited && c->wanted && s.in_frame && s.focused &&
        s.depth.gpu && !s.failed && s.frames>=c->retry && depth_requested(0) && !s.camera_fault) {
        if (!c->copy) {
            c->copy=q3_scene_open(&s.vk,&c->info);
            if (!c->copy) c->retry=s.frames+480;
        }
        if (c->copy) copied=q3_scene_copy(c->copy,c->images[c->fifo[c->head]].image);
    }
    XrResult r=api.ReleaseSwapchainImage(handle,info);
    if (r==XR_SUCCESS && c->queued) {
        c->current=copied;
        c->waited=0;
        c->head=(c->head+1)%SWAP_IMAGES;
        --c->queued;
    }
    give();
    return r;
}

static int unavailable(const char *reason,int code) {
    if (s.frames>=s.soft_log || s.announced) {
        LOG("Soft unavailable: %s (%d)",reason,code);
        s.soft_log=s.frames+180;
    }
    s.announced=0;
    return 0;
}
static int open_output(uint32_t width,uint32_t height) {
    if (output.handle) {
        if (output.width==width && output.height==height) return 1;
        close_soft();
    }
    int64_t formats[128];
    uint32_t n=0;
    XrResult r=api.EnumerateSwapchainFormats(s.session,COUNT(formats),&n,formats);
    if (r!=XR_SUCCESS || n>COUNT(formats)) return unavailable("enumerating mask formats",r);
    // The shader writes only the alpha byte, which is linear for both formats.
    for (int pass=0;pass<2;pass++) {
        int64_t format=s.gl.context?(pass?0x8c43:0x8058):(pass?Q3_SRGBA8:Q3_RGBA8);
        unsigned i=0;
        while (i<n && formats[i]!=format) i++;
        if (i==n) continue;
        XrSwapchainCreateInfo info={.type=XR_TYPE_SWAPCHAIN_CREATE_INFO,.format=format,
            .width=width,.height=height,.sampleCount=1,.arraySize=2,.faceCount=1,.mipCount=1,
            .usageFlags=XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT|XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT|
                        XR_SWAPCHAIN_USAGE_SAMPLED_BIT};
        XrSwapchain handle=XR_NULL_HANDLE;
        r=api.CreateSwapchain(s.session,&info,&handle);
        if (r!=XR_SUCCESS || !handle) continue;
        uint32_t count=enumerate_images(handle,output.images);
        if (!count) { api.DestroySwapchain(handle); continue; }
        output.handle=handle;
        output.width=width;
        output.height=height;
        output.count=count;
        LOG("Soft stereo mask %ux%u, format=%d, images=%u",width,height,(int)format,count);
        return 1;
    }
    return unavailable("no compatible RGBA8 stereo mask swapchain",r);
}
static int render_output(const Q3SoftEye eyes[2]) {
    XrResult r;
    if (!output.acquired) {
        XrSwapchainImageAcquireInfo info={.type=XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        r=api.AcquireSwapchainImage(output.handle,&info,&output.index);
        if (r!=XR_SUCCESS) return unavailable("acquire mask",r);
        output.acquired=1;
    }
    XrSwapchainImageWaitInfo wait={.type=XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO,.timeout=1000000};
    r=api.WaitSwapchainImage(output.handle,&wait);
    if (r!=XR_SUCCESS) {
        // Retry *this* acquire on the next valid frame, not a second image.
        if (r!=XR_TIMEOUT_EXPIRED) close_soft();
        return unavailable("wait mask",r);
    }
    int rendered=0;
    if (output.index<output.count) {
        uint64_t image=output.images[output.index].image;
        rendered=s.gl.context?q3_gl_soft_render(eyes,s.depth.image.swapchainIndex,image):
                              q3_soft_render(eyes,s.depth.image.swapchainIndex,image);
    }
    XrSwapchainImageReleaseInfo release={.type=XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    r=api.ReleaseSwapchainImage(output.handle,&release);
    output.acquired=0;
    if (r!=XR_SUCCESS || !rendered) {
        close_soft();
        return unavailable(rendered?"release mask":s.gl.context?"GLES visibility dispatch":"Vulkan visibility dispatch",r);
    }
    return 1;
}

static const void *chain_item(const void *next,XrStructureType type) {
    const XrBaseInStructure *item=next;
    for (unsigned i=0;item && i<32;i++,item=item->next)
        if (item->type==type) return item;
    return NULL;
}
static int local_pose(XrSpace space,XrTime time,XrPosef *pose) {
    if (space==s.local) return 1;
    XrSpaceLocation loc={.type=XR_TYPE_SPACE_LOCATION};
    const XrSpaceLocationFlags valid=XR_SPACE_LOCATION_POSITION_VALID_BIT|XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
    if (!space || !api.LocateSpace || api.LocateSpace(space,s.local,time,&loc)!=XR_SUCCESS ||
        (loc.locationFlags&valid)!=valid) return 0;
    *pose=in_local(loc.pose,*pose);
    return 1;
}
static SceneChain *source_for(const XrCompositionLayerDepthInfoKHR *depth) {
    if (!depth) return NULL;
    const XrSwapchainSubImage *sub=&depth->subImage;
    SceneChain *c=find_scene(sub->swapchain);
    XrRect2Di rect=sub->imageRect;
    if (!c || !c->count || sub->imageArrayIndex>=c->info.arraySize ||
        rect.offset.x<0 || rect.offset.y<0 || rect.extent.width<=0 || rect.extent.height<=0 ||
        (uint32_t)rect.offset.x+(uint32_t)rect.extent.width>c->info.width ||
        (uint32_t)rect.offset.y+(uint32_t)rect.extent.height>c->info.height) return NULL;
    return c;
}
static const XrCompositionLayerProjection *stereo_projection(const XrFrameEndInfo *frame) {
    if (!scene_enabled || s.gl.context) return NULL;
    for (uint32_t i=frame->layerCount;i>0;i--) {
        const XrCompositionLayerBaseHeader *base=frame->layers[i-1];
        if (base->type!=XR_TYPE_COMPOSITION_LAYER_PROJECTION) continue;
        const XrCompositionLayerProjection *p=(const void *)base;
        if (p->viewCount!=2 || !p->views) continue;
        SceneChain *sources[2];
        for (int eye=0;eye<2;eye++)
            sources[eye]=source_for(chain_item(p->views[eye].next,XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR));
        if (sources[0] && sources[1]) {
            sources[0]->wanted=sources[1]->wanted=1;
            if (sources[0]->current && sources[1]->current) return p;
            break;
        }
    }
    return NULL;
}
static int set_views(const XrFrameEndInfo *frame,Q3SoftEye eyes[2],
                     XrCompositionLayerProjectionView views[2],const XrCompositionLayerProjection *p) {
    int test_quads=0;
    if (!shell_process) for (unsigned j=0;j<frame->layerCount;j++)
        if (frame->layers[j]->type==XR_TYPE_COMPOSITION_LAYER_PROJECTION) test_quads=1;
    for (int i=0;i<2;i++) {
        Q3SoftEye *eye=&eyes[i];
        *eye=(Q3SoftEye){.push={.width=s.depth.width,.height=s.depth.height,
            .out_width=output.width,.out_height=output.height}};
        XrCompositionLayerProjectionView *view=&views[i];
        *view=(XrCompositionLayerProjectionView){.type=XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW,
            .pose=s.depth.image.views[i].pose,.fov=s.depth.image.views[i].fov,
            .subImage={.swapchain=output.handle,.imageArrayIndex=i,
                .imageRect.extent={(int32_t)output.width,(int32_t)output.height}}};
        if (p) {
            const XrCompositionLayerDepthInfoKHR *depth=chain_item(p->views[i].next,XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR);
            SceneChain *c=source_for(depth);
            if (!c || !q3_window(eye,depth) || !(eye->scene_view=q3_scene_view(c->copy))) return 0;
            const XrCompositionLayerImageLayoutFB *layout=chain_item(p->next,XR_TYPE_COMPOSITION_LAYER_IMAGE_LAYOUT_FB);
            if (layout && (layout->flags&XR_COMPOSITION_LAYER_IMAGE_LAYOUT_VERTICAL_FLIP_BIT_FB)) {
                // Normalize the scene image origin independently of D16 input rows.
                eye->push.dx[3]=1.f;
                eye->push.rect[1]=(int32_t)c->info.height-eye->push.rect[1]-eye->push.rect[3];
            }
            view->pose=p->views[i].pose;
            view->fov=p->views[i].fov;
            if (!local_pose(p->space,frame->displayTime,&view->pose)) return 0;
        }
        if (!q3_reproject(eye,&s.depth.image,i,view)) return 0;
        // Home's hand menu contains transparent pixels. Treating its
        // bounding rectangle as opaque cuts straight across both palms.
        if (!test_quads) continue;
        for (uint32_t j=frame->layerCount;j>0 && eye->push.quads<Q3_MAX_QUADS;j--) {
            if (frame->layers[j-1]->type!=XR_TYPE_COMPOSITION_LAYER_QUAD) continue;
            XrCompositionLayerQuad quad=*(const XrCompositionLayerQuad *)frame->layers[j-1];
            if (quad.layerFlags&XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT) continue;
            if (quad.eyeVisibility!=XR_EYE_VISIBILITY_BOTH &&
                quad.eyeVisibility!=(i?XR_EYE_VISIBILITY_RIGHT:XR_EYE_VISIBILITY_LEFT)) continue;
            if (local_pose(quad.space,frame->displayTime,&quad.pose)) q3_quad(eye,view,&quad);
        }
    }
    return 1;
}
static int submit_mask(const XrFrameEndInfo *frame,XrCompositionLayerProjectionView views[2],int *kind) {
    Q3SoftEye eyes[2];
    const XrCompositionLayerProjection *p=stereo_projection(frame);
    for (unsigned i=0;i<COUNT(scenes);i++) {
        SceneChain *c=scenes+i;
        // The previous pass is complete after q3_soft_begin. This image
        // is absent from the newly selected projection.
        if (!c->wanted && c->copy) {
            q3_scene_close(c->copy);
            c->copy=NULL;
            c->current=0;
        }
    }
    if (!set_views(frame,eyes,views,p)) {
        if (!p || !set_views(frame,eyes,views,NULL)) return unavailable("invalid depth camera",0);
        p=NULL;
    }
    *kind=!!p+(eyes[0].push.quads || eyes[1].push.quads ? 2:0);
    return render_output(eyes);
}
