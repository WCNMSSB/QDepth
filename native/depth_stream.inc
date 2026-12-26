// Private implementation, included once by layer.c. All calls use the session
// lock. The XR runtime alone owns the image storage and chooses its index.
// Delay only our own requests. Let Shell run normally and never block a frame.
#include "depth_time.h"
enum { DEPTH_WARMUP=24, ORDER_INTERVAL=12, ORDER_LIMIT=8, ORDER_BACKOFF=600 };
static void depth_skip(int why,const char *message,int result) {
    if (why>0 && (unsigned)why<COUNT(s.next_log) && s.frames>=s.next_log[why]) {
        LOG("Depth skipped: %s (%d)",message,result);
        // A later initialization retry (240 frames) should report its own XR code.
        s.next_log[why]=s.frames+((why<=9 || why==13)?180:300);
    }
    s.reason=why;
}
static void close_reader(void) {
    Depth *d=&s.depth;
    if (d->gpu) {
        if (s.gl.context) q3_gl_close();
        else q3_vk_close();
    }
    d->gpu=d->sampled=d->prefetched=0;
    d->unavailable=d->capture_time=0;
    s.last.time=0;
    d->count=d->width=d->height=0;
    d->acquired=0;
    d->space=0;
}
// Reset on a Shell lifecycle change, not on every frame or every acquire.
// Only BeginFrame may clear s.attempted, even when Shell replaces the chain.
static void depth_changed(void) {
    s.last.time=0;
    s.depth.wait_frames=0;
    s.depth.ready_frame=s.frames;
    s.depth.acquire_after=s.depth.order_errors=0;
    s.next_depth_try=0;
}
static void release_temp_chain(void) {
    Depth *d=&s.depth;
    if (!d->swapchain_owned) return;
    close_reader(); // Drain any outstanding GPU read before releasing its images.
    XrResult r=api.DestroyEnvironmentDepthSwapchainMETA(d->swapchain);
    if (XR_SUCCEEDED(r)) {
        d->swapchain=0;
        d->swapchain_owned=0;
    } else LOG("Depth cleanup: xrDestroyEnvironmentDepthSwapchainMETA (%d)",r);
}
// Undo only our changes. In particular a borrowed provider may have an
// application-owned chain or an application-owned start, independently.
static void retire_depth(void) {
    Depth *d=&s.depth;
    int borrowed=!d->provider_owned && (d->started_by_layer || d->swapchain_owned);
    close_reader();
    if (d->started_by_layer) {
        XrResult r=api.StopEnvironmentDepthProviderMETA(d->provider);
        if (XR_SUCCEEDED(r) || r==XR_ERROR_UNEXPECTED_STATE_PASSTHROUGH_FB) {
            d->started_by_layer=d->running=0;
        } else LOG("Depth cleanup: xrStopEnvironmentDepthProviderMETA (%d)",r);
    }
    release_temp_chain();
    if (d->provider_owned) {
        XrResult r=api.DestroyEnvironmentDepthProviderMETA(d->provider);
        if (XR_SUCCEEDED(r)) *d=(Depth){0};
        else LOG("Depth cleanup: xrDestroyEnvironmentDepthProviderMETA (%d)",r);
    }
    if (borrowed && !d->started_by_layer && !d->swapchain_owned)
        LOG("Shell depth restored: running=%d swapchain=%d",d->running,!!d->swapchain);
    depth_changed();
}
// WaitFrame may block until the render thread ends a previous frame.
static XrResult onWaitFrame(XrSession session,const XrFrameWaitInfo *info,XrFrameState *frame) {
    XrResult r=api.WaitFrame(session,info,frame);
    if (r==XR_SUCCESS && frame) {
        take();
        if (session==s.session) s.predicted=s.focused && frame->shouldRender?frame->predictedDisplayTime:0;
        give();
    }
    return r;
}

static void early_depth(XrTime predicted);
static XrResult onBeginFrame(XrSession session,const XrFrameBeginInfo *info) {
    // Forwarding BeginFrame can unblock WaitFrame for the next frame on
    // a different thread. Take this frame's prediction before that happens.
    XrTime predicted=0;
    take();
    if (session==s.session) {
        predicted=s.predicted;
        s.predicted=0;
    }
    give();
    XrResult r=api.BeginFrame(session,info);
    if (XR_SUCCEEDED(r)) {
        take();
        if (session==s.session) {
            s.in_frame=1;
            new_scene_frame();
            s.attempted=0;
            s.depth.acquired=s.depth.unavailable=s.depth.capture_time=0;
            s.depth.prefetched=0;
            s.depth.space=0;
            if (r==XR_SUCCESS && predicted>0) early_depth(predicted);
        }
        give();
    }
    return r;
}
static XrResult onCreateEnvironmentDepthProviderMETA(XrSession session,
        const XrEnvironmentDepthProviderCreateInfoMETA *info,XrEnvironmentDepthProviderMETA *out) {
    take();
    // The runtime may only have one slot. Return it before Shell requests it.
    if (session==s.session && s.depth.provider_owned) retire_depth();
    XrResult r=api.CreateEnvironmentDepthProviderMETA(session,info,out);
    if (session==s.session && XR_SUCCEEDED(r) && !s.depth.provider) {
        s.depth=(Depth){.provider=*out};
        depth_changed();
        LOG("Shell environment depth provider created");
    }
    give();
    return r;
}
static XrResult onDestroyEnvironmentDepthProviderMETA(XrEnvironmentDepthProviderMETA p) {
    take();
    if (p && p==s.depth.provider && !s.depth.provider_owned) retire_depth();
    XrResult r=api.DestroyEnvironmentDepthProviderMETA(p);
    if (p && p==s.depth.provider && XR_SUCCEEDED(r)) {
        s.depth=(Depth){0};
        depth_changed();
    }
    give();
    return r;
}
static XrResult onStartEnvironmentDepthProviderMETA(XrEnvironmentDepthProviderMETA p) {
    take();
    Depth *d=&s.depth;
    XrResult r;
    if (p && p==d->provider && d->started_by_layer && !d->provider_owned) {
        // The runtime must reject a second start. Transfer our start exactly once.
        r=XR_SUCCESS;
        LOG("Shell depth start handed over");
    } else r=api.StartEnvironmentDepthProviderMETA(p);
    if (p && p==d->provider && XR_SUCCEEDED(r)) {
        d->running=1;
        d->started_by_layer=0;
        depth_changed();
        LOG("Shell depth started: swapchain=%d",!!d->swapchain);
    }
    give();
    return r;
}
static XrResult onStopEnvironmentDepthProviderMETA(XrEnvironmentDepthProviderMETA p) {
    take();
    if (p && p==s.depth.provider) close_reader();
    XrResult r=api.StopEnvironmentDepthProviderMETA(p);
    if (p && p==s.depth.provider &&
        (XR_SUCCEEDED(r) || r==XR_ERROR_UNEXPECTED_STATE_PASSTHROUGH_FB)) {
        s.depth.running=s.depth.started_by_layer=0;
        release_temp_chain();
        depth_changed();
        LOG("Shell depth stopped: swapchain=%d (%d)",!!s.depth.swapchain,r);
    }
    give();
    return r;
}
static XrResult onCreateEnvironmentDepthSwapchainMETA(XrEnvironmentDepthProviderMETA p,
        const XrEnvironmentDepthSwapchainCreateInfoMETA *info,XrEnvironmentDepthSwapchainMETA *out) {
    take();
    // The provider has just one chain slot. Keep the start independent so
    // Shell can request its chain either before or after it requests start.
    int handing_over=p && p==s.depth.provider && s.depth.swapchain_owned;
    if (handing_over) release_temp_chain();
    XrResult r=api.CreateEnvironmentDepthSwapchainMETA(p,info,out);
    if (p && p==s.depth.provider && XR_SUCCEEDED(r)) {
        close_reader();
        s.depth.swapchain=*out;
        s.depth.swapchain_owned=0;
        depth_changed();
        LOG("Shell depth swapchain created: running=%d handover=%d",s.depth.running,handing_over);
    } else if (handing_over) {
        LOG("Shell depth swapchain handover failed (%d)",r);
        retire_depth();
    }
    give();
    return r;
}
static XrResult onDestroyEnvironmentDepthSwapchainMETA(XrEnvironmentDepthSwapchainMETA chain) {
    take();
    if (chain && chain==s.depth.swapchain) close_reader();
    XrResult r=api.DestroyEnvironmentDepthSwapchainMETA(chain);
    if (chain && chain==s.depth.swapchain && XR_SUCCEEDED(r)) {
        s.depth.swapchain=0;
        s.depth.swapchain_owned=0;
        retire_depth();
    }
    give();
    return r;
}
static XrResult onSetEnvironmentDepthHandRemovalMETA(XrEnvironmentDepthProviderMETA p,
        const XrEnvironmentDepthHandRemovalSetInfoMETA *info) {
    take();
    XrResult r=api.SetEnvironmentDepthHandRemovalMETA(p,info);
    if (p && s.depth.provider==p && XR_SUCCEEDED(r) && s.depth.removal!=!!info->enabled) {
        s.depth.removal=!!info->enabled;
        s.depth.acquired=0;
        if (s.depth.removal) retire_depth();
        else depth_changed();
        LOG("Shell depth hand removal=%d",s.depth.removal);
    }
    give();
    return r;
}
static XrResult onDestroySpace(XrSpace space) {
    take();
    XrResult r=api.DestroySpace(space);
    if (XR_SUCCEEDED(r)) controller_forget_space(space);
    if (r==XR_SUCCESS && space==s.depth.space) s.depth.acquired=0;
    give();
    return r;
}
static void remember_depth(XrEnvironmentDepthProviderMETA p,XrResult r,
        const XrEnvironmentDepthImageAcquireInfoMETA *info,const XrEnvironmentDepthImageMETA *image,
        int from_shell) {
    Depth *d=&s.depth;
    // Even NOT_AVAILABLE (a positive result) uses up this frame's call.
    s.attempted=1;
    d->prefetched=0;
    d->acquired=d->unavailable=d->capture_time=0;
    if (s.focused && info && info->space && p && p==d->provider && d->running &&
        !d->removal && r==XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META)
        d->unavailable=info->displayTime;
    if (p && p==d->provider && r!=XR_ERROR_CALL_ORDER_INVALID) {
        d->order_errors=0;
        if (r==XR_SUCCESS) d->acquire_after=0;
    }
    if (p && p==d->provider && r==XR_ERROR_CALL_ORDER_INVALID) {
        // Announce the first fresh sample and submit after recovery.
        d->sampled=0;
        s.announced=0;
    }
    if (r!=XR_SUCCESS || !p || p!=d->provider || !s.focused || !info || !image ||
        d->removal || !d->swapchain) {
        if (s.focused && r==XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META)
            depth_skip(16,"depth frame not available yet",r);
        else if (s.focused && r==XR_ERROR_CALL_ORDER_INVALID) {
            // Layer-owned requests are counted and logged by read_depth.
            if (from_shell) depth_skip(1,"Shell xrAcquireEnvironmentDepthImageMETA",r);
        } else if (s.focused && r!=XR_SUCCESS) depth_skip(1,"xrAcquireEnvironmentDepthImageMETA",r);
        return;
    }
    d->acquired=info->displayTime;
    d->space=info->space;
    d->image=*image;
    d->image.next=0;
    d->image.views[0].next=d->image.views[1].next=0;
}
// Do not rewrite a host output chain. Add the timestamp on a private
// copy only for applications which have not supplied the structure.
static XrResult acquire_timed(XrEnvironmentDepthProviderMETA p,
        const XrEnvironmentDepthImageAcquireInfoMETA *info,XrEnvironmentDepthImageMETA *image,
        XrTime *capture,int from_app) {
    *capture=0;
    if (!image || image->type!=XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_META || !p || p!=s.depth.provider ||
        !s.focused || (!s.in_frame && from_app) || !depth_requested(0))
        return api.AcquireEnvironmentDepthImageMETA(p,info,image);
    const XrBaseInStructure *node=image->next;
    for (unsigned i=0;node && i<32;i++,node=node->next) {
        if (node->type!=Q3_CAPTURE_TYPE) continue;
        XrResult r=api.AcquireEnvironmentDepthImageMETA(p,info,image);
        if (r==XR_SUCCESS) *capture=((const Q3DepthTimestamp *)(const void *)node)->captureTime;
        return r;
    }
    if (node) return api.AcquireEnvironmentDepthImageMETA(p,info,image);
    Q3DepthTimestamp stamp={.type=Q3_CAPTURE_TYPE,.next=image->next};
    XrEnvironmentDepthImageMETA copy=*image;
    copy.next=&stamp;
    XrResult r=api.AcquireEnvironmentDepthImageMETA(p,info,&copy);
    if (r==XR_SUCCESS) {
        copy.next=image->next;
        *image=copy;
        *capture=stamp.captureTime;
    }
    return r;
}
static XrResult onAcquireEnvironmentDepthImageMETA(XrEnvironmentDepthProviderMETA p,
        const XrEnvironmentDepthImageAcquireInfoMETA *info,XrEnvironmentDepthImageMETA *image) {
    take();
    XrTime capture;
    XrResult r=acquire_timed(p,info,image,&capture,1);
    // A successful Shell acquire is conclusive even if the runtime was
    // already running before we observed an explicit start.
    if (r==XR_SUCCESS && p && p==s.depth.provider && !s.depth.running) {
        s.depth.running=1;
        depth_changed();
    }
    if (s.in_frame) {
        remember_depth(p,r,info,image,1);
        if (s.depth.acquired) s.depth.capture_time=capture;
        Depth *d=&s.depth;
        // While the application still has exclusive access to the XR
        // graphics queue, get the D16 copy in ahead of its rendering. This
        // overlaps readback with other work instead of blocking EndFrame.
        if (!s.gl.context && d->acquired>0 && d->space && d->gpu && d->image.swapchainIndex<d->count &&
            s.announced && !s.misses && s.supported && !s.failed && !s.camera_fault && depth_requested(0))
            d->prefetched=q3_vk_prefetch(d->image.swapchainIndex);
    }
    give();
    return r;
}
// Called only from a focused frame with hand or arm input. Never allocate a second
// provider just because Shell created one without consuming its depth.
static int complete_depth(void) {
    Depth *d=&s.depth;
    XrResult r;
    if (!d->provider) {
        XrEnvironmentDepthProviderCreateInfoMETA pci={.type=XR_TYPE_ENVIRONMENT_DEPTH_PROVIDER_CREATE_INFO_META};
        XrEnvironmentDepthProviderMETA p=0;
        r=api.CreateEnvironmentDepthProviderMETA(s.session,&pci,&p);
        if (XR_FAILED(r) || !p) {
            depth_skip(2,"xrCreateEnvironmentDepthProviderMETA",r);
            return 0;
        }
        *d=(Depth){.provider_owned=1,.provider=p};
        if (r!=XR_SUCCESS) return 0;
    }
    if (!d->swapchain) {
        XrEnvironmentDepthSwapchainCreateInfoMETA ci={.type=XR_TYPE_ENVIRONMENT_DEPTH_SWAPCHAIN_CREATE_INFO_META};
        XrEnvironmentDepthSwapchainMETA chain=0;
        r=api.CreateEnvironmentDepthSwapchainMETA(d->provider,&ci,&chain);
        if (XR_FAILED(r) || !chain) {
            depth_skip(3,"xrCreateEnvironmentDepthSwapchainMETA",r);
            return 0;
        }
        d->swapchain=chain;
        d->swapchain_owned=1;
        if (r!=XR_SUCCESS) return 0;
    }
    if (d->provider_owned && s.hand_removal && api.SetEnvironmentDepthHandRemovalMETA) {
        XrEnvironmentDepthHandRemovalSetInfoMETA info={
            .type=XR_TYPE_ENVIRONMENT_DEPTH_HAND_REMOVAL_SET_INFO_META,.enabled=XR_FALSE};
        r=api.SetEnvironmentDepthHandRemovalMETA(d->provider,&info);
        if (r!=XR_SUCCESS) LOG("Unable to disable hand removal on own provider (%d)",r);
    }
    if (!d->running) {
        r=api.StartEnvironmentDepthProviderMETA(d->provider);
        if (r==XR_ERROR_UNEXPECTED_STATE_PASSTHROUGH_FB && !d->provider_owned) {
            // The runtime reports an existing start that we did not issue.
            LOG("Shell depth already running (%d)",r);
            d->running=1;
        } else if (XR_FAILED(r)) {
            depth_skip(4,"xrStartEnvironmentDepthProviderMETA",r);
            return 0;
        } else {
            d->running=d->started_by_layer=1;
            if (r!=XR_SUCCESS) return 0;
        }
    }
    depth_changed();
    d->acquire_after=s.frames+DEPTH_WARMUP;
    LOG("Depth stream ready: provider=%s start=%s swapchain=%s warmup=%u",
        d->provider_owned?"module":"Shell",d->started_by_layer?"module":"Shell",
        d->swapchain_owned?"module":"Shell",(unsigned)DEPTH_WARMUP);
    return 1;
}
static int open_reader(void) {
    Depth *d=&s.depth;
    XrEnvironmentDepthSwapchainStateMETA state={.type=XR_TYPE_ENVIRONMENT_DEPTH_SWAPCHAIN_STATE_META};
    XrResult r=api.GetEnvironmentDepthSwapchainStateMETA(d->swapchain,&state);
    if (r!=XR_SUCCESS || !state.width || !state.height || state.width>1024 || state.height>1024) {
        depth_skip(5,"invalid depth swapchain dimensions or state",r);
        return 0;
    }
    Q3VkImage images[16]={0};
    uint32_t count=0,written=0;
    r=api.EnumerateEnvironmentDepthSwapchainImagesMETA(d->swapchain,0,&count,0);
    if (r!=XR_SUCCESS || !count || count>COUNT(images)) {
        depth_skip(6,"depth swapchain image count",r);
        return 0;
    }
    for(uint32_t i=0;i<count;i++) images[i].type=image_type();
    r=api.EnumerateEnvironmentDepthSwapchainImagesMETA(d->swapchain,count,&written,(void *)images);
    if (r!=XR_SUCCESS || written!=count) {
        depth_skip(7,"xrEnumerateEnvironmentDepthSwapchainImagesMETA",r);
        return 0;
    }
    if (!check_images(images,count)) {
        depth_skip(8,"null depth image",0);
        return 0;
    }
    int opened=s.gl.context?q3_gl_open(&s.gl,images,count,state.width,state.height):
                            q3_vk_open(&s.vk,images,count,state.width,state.height);
    if (!opened) {
        depth_skip(9,s.gl.context?"GLES 3.1 reader or current EGL context":"Vulkan reader initialization",0);
        return 0;
    }
    d->count=count;
    d->width=state.width;
    d->height=state.height;
    d->gpu=1;
    s.announced=0;
    LOG("Depth swapchain %ux%u x2 D16, images=%u, provider=%s",
        d->width,d->height,count,d->provider_owned?"module":"Shell");
    return 1;
}
static XrQuaternionf multiply(XrQuaternionf a,XrQuaternionf b) {
    return (XrQuaternionf){
        a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y, a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x,
        a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w, a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z};
}
static XrPosef in_local(XrPosef base,XrPosef pose) {
    XrVector3f v=pose.position;
    XrQuaternionf q=base.orientation;
    XrQuaternionf t=multiply(multiply(q,(XrQuaternionf){v.x,v.y,v.z,0}),
        (XrQuaternionf){-q.x,-q.y,-q.z,q.w});
    return (XrPosef){multiply(q,pose.orientation),
        {base.position.x+t.x,base.position.y+t.y,base.position.z+t.z}};
}
static XrResult acquire_own(XrTime time) {
    Depth *d=&s.depth;
    XrEnvironmentDepthImageAcquireInfoMETA info={
        .type=XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_ACQUIRE_INFO_META,.displayTime=time,.space=s.local};
    XrEnvironmentDepthImageMETA image={.type=XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_META,
        .views={{.type=XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_VIEW_META},{.type=XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_VIEW_META}}};
    XrTime capture;
    XrResult r=acquire_timed(d->provider,&info,&image,&capture,0);
    remember_depth(d->provider,r,&info,&image,0);
    if (d->acquired) d->capture_time=capture;
    return r;
}
// For our own running stream, overlap D16 readback with the host draw.
// A borrowed stream always waits for the app's acquire or EndFrame.
static void early_depth(XrTime predicted) {
    Depth *d=&s.depth;
    if (s.gl.context || !s.local || !s.announced || s.misses || s.failed || s.camera_fault || !s.focused ||
        !d->provider_owned || !d->running || !d->gpu || !d->swapchain || d->removal ||
        s.frames<d->acquire_after || s.frames<s.next_depth_try ||
        s.no_early || s.frames<s.early_retry || s.recenter_at || !depth_requested(0)) return;
    XrResult result=acquire_own(predicted);
    if (result==XR_SUCCESS && d->image.swapchainIndex<d->count)
        d->prefetched=q3_vk_prefetch(d->image.swapchainIndex);
    if (result==XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META)
        s.early_retry=s.frames+30; // Give the sensor more time on subsequent frames.
    if (XR_FAILED(result)) {
        // Do not repeat the call until a later BeginFrame. A runtime with
        // stricter acquire ordering gets the original late-acquire path.
        s.no_early=1;
        LOG("Depth early acquire disabled (%d)",result);
    }
}
typedef enum { KEEP_DEPTH, RELEASE_DEPTH, RETRY_DEPTH, RETRY_ORDER } DepthAction;
static const uint32_t *read_depth(XrTime time,DepthAction *action) {
    Depth *d=&s.depth;
    // A valid Shell acquire clears acquire_after in remember_depth. A failed
    // Vulkan initialization still needs its own cooldown, even with fresh XR images.
    if (s.frames<s.next_depth_try || s.frames<d->acquire_after) return 0;
    if (d->removal) {
        depth_skip(10,"Shell removes hand depth",0);
        // Cleanup can fail transiently. Never try to start a stream while
        // removal is active, but release any resources still on our account.
        if (d->started_by_layer || d->swapchain_owned) *action=RETRY_DEPTH;
        return 0;
    }
    if (!d->running || !d->swapchain) {
        if (!d->provider && s.attempted) return 0;
        if (d->provider && !d->provider_owned && d->wait_frames<30) {
            if (!d->wait_frames)
                LOG("Shell depth pending: running=%d swapchain=%d",d->running,!!d->swapchain);
            ++d->wait_frames;
            return 0;
        }
        if (!complete_depth()) goto retry;
    }
    if (!d->gpu && !open_reader()) goto retry;
    if (!s.attempted) {
        if (s.frames<d->acquire_after) return 0;
        XrResult r=acquire_own(time);
        if (r==XR_ERROR_CALL_ORDER_INVALID) {
            // Keep the SAME stream across further BeginFrame/EndFrame pairs.
            // A failure also consumed this frame's only acquire.
            ++d->order_errors;
            s.reason=1;
            if (d->order_errors>=ORDER_LIMIT) {
                LOG("Depth order error (-37): source=module provider=%s age=%u attempts=%u backoff=%u",
                    d->provider_owned?"module":"Shell",s.frames-d->ready_frame,
                    d->order_errors,(unsigned)ORDER_BACKOFF);
                *action=RETRY_ORDER;
            } else {
                d->acquire_after=s.frames+ORDER_INTERVAL;
                if (d->order_errors==1 || d->order_errors==4)
                    LOG("Depth order error (-37): source=module provider=%s age=%u attempts=%u retry=%u",
                        d->provider_owned?"module":"Shell",s.frames-d->ready_frame,
                        d->order_errors,(unsigned)ORDER_INTERVAL);
            }
            return 0;
        }
        d->acquire_after=0;
        // NOT_AVAILABLE is a normal warm-up result and leaves the stream live.
        if (XR_FAILED(r)) goto retry;
    }
    if (!d->acquired) return 0;
    if (d->acquired!=time || !d->space || d->image.swapchainIndex>=d->count) {
        if (d->provider_owned && d->acquired!=time) s.no_early=1;
        depth_skip(11,"stale time, invalid space or image index",(int)d->image.swapchainIndex);
        return 0;
    }
    // Shell can request the poses in STAGE, VIEW or its own reference space.
    if (d->space!=s.local) {
        XrSpaceLocation loc={.type=XR_TYPE_SPACE_LOCATION};
        const XrSpaceLocationFlags valid=XR_SPACE_LOCATION_ORIENTATION_VALID_BIT|XR_SPACE_LOCATION_POSITION_VALID_BIT;
        if (!api.LocateSpace || api.LocateSpace(d->space,s.local,time,&loc)!=XR_SUCCESS ||
            (loc.locationFlags&valid)!=valid) {
            depth_skip(12,"cannot locate depth space in LOCAL",0);
            return 0;
        }
        for (int i=0;i<2;i++) d->image.views[i].pose=in_local(loc.pose,d->image.views[i].pose);
    }
    const uint32_t *pixels=s.gl.context?q3_gl_read(d->image.swapchainIndex):
        d->prefetched?q3_vk_finish(d->image.swapchainIndex):
        q3_vk_read(d->image.swapchainIndex);
    d->prefetched=0;
    if (!pixels) {
        depth_skip(13,s.gl.context?"GLES D16 read failed":"Vulkan D16 read failed",0);
        if (s.gl.context?q3_gl_failed():q3_vk_failed()) goto retry;
        d->unavailable=time;
        return 0;
    }
    if (!d->sampled) {
        LOG("Depth API sampled %ux%u x2, index=%u, provider=%s",
            d->width,d->height,d->image.swapchainIndex,d->provider_owned?"module":"Shell");
        d->sampled=1;
    }
    return pixels;
retry:
    *action=RETRY_DEPTH;
    return 0;
}
