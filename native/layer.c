// Quest 3/3S OpenXR layer. One active session per process. VrShell and compatible foreground Vulkan or OpenGL ES games.
// All poses used to build the projected layer share LOCAL space and displayTime.
#include <openxr/openxr_loader_negotiation.h>
#include <openxr/q3_body.h>
#include "depth_mask.h"
#include "depth_vk.h"
#include "depth_gl.h"
#include "soft_math.h"
#include "scene_vk.h"
#include "soft_vk.h"

extern int __android_log_print(int, const char *, const char *, ...);
extern int __system_property_get(const char *, char *);
extern int strcmp(const char *, const char *);
extern void *memcpy(void *,const void *,size_t);
extern void *memset(void *,int,size_t);
extern int sched_yield(void);
#ifndef Q3_TEST
extern unsigned getuid(void);
extern int open(const char *,int,...);
extern long read(int,void *,size_t);
extern int close(int);
#endif
#define LOG(...) ((void)__android_log_print(4,"Q3Depth",__VA_ARGS__))
#ifdef Q3_META_FILTER
#define FILTER_NAME "meta-soft"
#else
#define FILTER_NAME "q3-soft"
#endif
#define COUNT(x) (sizeof(x)/sizeof((x)[0]))
#define LOAD(name) do { PFN_xrVoidFunction func = 0; \
    if (XR_SUCCEEDED(next_gipa(instance,"xr" #name,&func))) api.name=(PFN_xr##name)func; } while(0)
#define CORE(X) X(CreateSession) X(DestroySession) X(BeginFrame) X(EndFrame) X(PollEvent) \
    X(CreateReferenceSpace) X(DestroySpace) X(GetSystemProperties) X(DestroyInstance)
#define DRAW(X) X(CreatePassthroughFB) X(DestroyPassthroughFB) X(PassthroughStartFB) X(PassthroughPauseFB) \
    X(CreatePassthroughLayerFB) X(DestroyPassthroughLayerFB) \
    X(PassthroughLayerResumeFB) X(PassthroughLayerPauseFB) \
    X(CreateTriangleMeshFB) X(DestroyTriangleMeshFB) X(TriangleMeshGetVertexBufferFB) \
    X(TriangleMeshGetIndexBufferFB) X(TriangleMeshBeginUpdateFB) X(TriangleMeshEndUpdateFB) \
    X(CreateGeometryInstanceFB) X(DestroyGeometryInstanceFB)
#define HANDS(X) X(CreateHandTrackerEXT) X(DestroyHandTrackerEXT) \
    X(LocateHandJointsEXT)
#define DEPTH(X) X(CreateEnvironmentDepthProviderMETA) X(DestroyEnvironmentDepthProviderMETA) \
    X(StartEnvironmentDepthProviderMETA) X(StopEnvironmentDepthProviderMETA) \
    X(CreateEnvironmentDepthSwapchainMETA) X(DestroyEnvironmentDepthSwapchainMETA) \
    X(AcquireEnvironmentDepthImageMETA)
#define DEPTH_DATA(X) X(EnumerateEnvironmentDepthSwapchainImagesMETA) X(GetEnvironmentDepthSwapchainStateMETA)
#define CONTROLLER(X) X(SuggestInteractionProfileBindings) X(CreateAction) X(DestroyAction) X(DestroyActionSet) X(SyncActions) \
    X(EnumerateBoundSourcesForAction) X(GetCurrentInteractionProfile) X(GetActionStatePose) \
    X(StringToPath) X(CreateActionSpace)
#define OPTIONAL(X) X(GeometryInstanceSetTransformFB) X(WaitFrame) CONTROLLER(X) DEPTH(X) DEPTH_DATA(X) X(SetEnvironmentDepthHandRemovalMETA) X(LocateSpace) \
    X(CreateBodyTrackerFB) X(DestroyBodyTrackerFB) X(LocateBodyJointsFB) X(RequestBodyTrackingFidelityMETA)
#define SWAP(X) X(CreateSwapchain) X(DestroySwapchain) X(AcquireSwapchainImage) \
    X(WaitSwapchainImage) X(ReleaseSwapchainImage)
#define SLOT(name) PFN_xr##name name;
static struct { CORE(SLOT) DRAW(SLOT) HANDS(SLOT) OPTIONAL(SLOT) SWAP(SLOT) SLOT(EnumerateSwapchainFormats) SLOT(EnumerateSwapchainImages) } api;
static PFN_xrGetInstanceProcAddr next_gipa;
static XrInstance target;
static int depth_test_enabled, shell_process, overlay_enabled, fidelity_enabled, hand_source_enabled;
typedef struct {
    XrBodyTrackerFB handle;
    int owned, supported, can_request, status, running;
    unsigned count, tick, create_at, request_at, locate_at, stop_retry;
    XrBodyTrackingFidelityMETA app_request, restore;
    const char *state;
    unsigned code, report;
    XrResult result;
} BodyState;

typedef struct {
    XrEnvironmentDepthProviderMETA provider;
    XrEnvironmentDepthSwapchainMETA swapchain;
    XrEnvironmentDepthImageMETA image;
    XrSpace space;
    XrTime acquired, capture_time;
    // VrShell can own the provider without having started it or made a chain.
    int provider_owned, started_by_layer, swapchain_owned;
    int running, removal, gpu, sampled, prefetched;
    XrTime unavailable;
    unsigned wait_frames, ready_frame, acquire_after, order_errors;
    uint32_t width, height, count;
} Depth;
typedef struct {
    XrHandTrackerEXT tracker;
    int owned, plain_locate;
    unsigned retry;
    XrTriangleMeshFB mesh;
    XrGeometryInstanceFB geometry;
} Hand;
// A stable LOCAL-space outline may bridge a very short sensor gap. Never
// keep an environment image, the app's input pointers or an app swapchain.
enum { ANCHOR_BODY=7, ANCHOR_GRIP=ANCHOR_BODY+5, ANCHOR_AIM, ANCHOR_COUNT };
typedef struct {
    unsigned valid;
    int hand_source, hand_hint;
    XrVector3f points[ANCHOR_COUNT];
    XrQuaternionf orientation;
} Anchor;
typedef struct {
    XrTime time;
    unsigned gaps, sides, layer_count;
    int mr, rows;
    Anchor anchor[2];
    XrHandJointLocationEXT seed[2][XR_HAND_JOINT_COUNT_EXT];
    XrTime seed_time[2];
    unsigned seed_gaps[2];
    XrCompositionLayerProjectionView views[2];
} Continuity;
typedef struct {
    XrSession session;
    XrTime recenter_at, recentered, predicted;
    unsigned sampled, held, no_input, no_surface, unreadable, early_retry;
    int transform_failed, no_early;
    Continuity last;
    XrSpace local;
    Hand hand[2];
    BodyState body;
    Depth depth;
    unsigned last_report, soft_log, soft_retry, next_gap_log;
    int last_scene;
    unsigned reprojected,mask_misses;
    XrPassthroughFB pt;
    XrPassthroughLayerFB layer;
    int pt_owned, layer_depth, camera_fault;
    Q3VkBinding vk;
    Q3GlBinding gl;
    int supported, hand_removal, in_frame, attempted, reason, row_order;
    unsigned next_log[18], next_depth_try, misses;
    unsigned limit, frames, retry, idle, inactive;
    int focused, running, started, resumed, announced, failed;
} Shell;
static Shell s;
// Finish both eyes and choose the composition path before uploading either mesh.
static DepthMesh shapes[2];
static unsigned char busy;
static void take(void) {
    while (__atomic_test_and_set(&busy,__ATOMIC_ACQUIRE)) sched_yield();
}
static void give(void) { __atomic_clear(&busy,__ATOMIC_RELEASE); }
// The installer grants read access to one manifest per eligible app UID.
enum { SKIP_PROCESS, SHELL_PROCESS, GAME_PROCESS };
static int process_role(void) {
#ifdef Q3_TEST
    extern int q3_test_shell(void);
    return q3_test_shell()?SHELL_PROCESS:GAME_PROCESS;
#else
    char name[96]={0};
    if (__system_property_get("ro.build.version.incremental",name)<=0 ||
        strcmp(name,Q3_TARGET_BUILD)) return 0;
    if (__system_property_get("ro.product.device",name)<=0 || strcmp(name,Q3_TARGET_DEVICE)) return 0;
    memset(name,0,sizeof(name));
    int fd=open("/proc/self/cmdline",0);
    if(fd<0) return 0;
    long n=read(fd,name,sizeof(name)-1);
    close(fd);
    unsigned uid=getuid();
    if (n<=0 || uid<10000 || uid>=20000) return SKIP_PROCESS;
    return !strcmp(name,"com.oculus.vrshell")?SHELL_PROCESS:GAME_PROCESS;
#endif
}
static int enabled(const XrInstanceCreateInfo *ci, const char *extension) {
    for (uint32_t n=0;n<ci->enabledExtensionCount;n++)
        if (!strcmp(ci->enabledExtensionNames[n],extension)) return 1;
    return 0;
}
static int graphics_supported(const XrInstanceCreateInfo *ci) {
    return shell_process || enabled(ci,"XR_KHR_vulkan_enable") ||
        enabled(ci,"XR_KHR_vulkan_enable2") || enabled(ci,"XR_KHR_opengl_es_enable");
}
// Khronos GL and Vulkan XR image structs have equal stride on arm64.
// GL names occupy the low word. Never depend on padding written by the runtime.
static XrStructureType image_type(void) {
    return s.gl.context ? XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR : XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR;
}
static int check_images(Q3VkImage *images,uint32_t n) {
    for (uint32_t i=0;i<n;i++) {
        if (s.gl.context) images[i].image=(uint32_t)images[i].image;
        if (!images[i].image) return 0;
    }
    return 1;
}
static void drop_geometry(Hand *h) {
    if(h->geometry) api.DestroyGeometryInstanceFB(h->geometry);
    h->geometry=0;
}
static void pause_ours(void) {
    if (s.resumed && s.layer) {
        if (XR_SUCCEEDED(api.PassthroughLayerPauseFB(s.layer))) s.resumed=0;
    }
    // Never stop passthrough requested by Shell itself.
    if (s.started && s.pt) {
        if (XR_SUCCEEDED(api.PassthroughPauseFB(s.pt))) s.running=s.started=0;
    }
}
static void drop_layer(void) {
    s.last.time=0;
    pause_ours();
    for(int i=0;i<2;i++) {
        Hand *h=&s.hand[i];
        drop_geometry(h);
        if (h->mesh) api.DestroyTriangleMeshFB(h->mesh);
        h->mesh=0;
    }
    if (s.layer) api.DestroyPassthroughLayerFB(s.layer);
    s.layer=0;
    s.resumed=0;
    if (s.pt_owned) {
        api.DestroyPassthroughFB(s.pt);
        s.pt=0;
        s.pt_owned=s.started=s.running=0;
    }
}
#include "iobt.inc"
#include "controller.inc"
static void release_hands(void) {
    for(int i=0;i<2;i++) {
        Hand *h=&s.hand[i];
        if (h->owned && h->tracker) api.DestroyHandTrackerEXT(h->tracker);
        if (h->owned) { h->tracker=0; h->owned=0; }
        h->retry=0;
    }
}
static void new_scene_frame(void);
#include "depth_stream.inc"
#include "soft_xr.inc"
static void new_scene_frame(void) {
    for (unsigned i=0;i<COUNT(scenes);i++) scenes[i].current=0;
}

static void clear_session(void) {
    controller_end_session();
    controller_clear_spaces();
    if (overlay_enabled) {
        close_soft();
        memset(scenes,0,sizeof(scenes));
        retire_depth();
        drop_layer();
        release_hands();
    }
    s.body.stop_retry=0;
    pause_body();
    if (s.local) api.DestroySpace(s.local);
    memset(&s,0,sizeof(s));
}
static XrResult onCreateSession(XrInstance instance,const XrSessionCreateInfo *info,XrSession *out) {
    XrResult r=api.CreateSession(instance,info,out);
    if (XR_SUCCEEDED(r) && instance==target) {
        take();
        if (!s.session) {
            s.session=*out;
            body_capabilities(instance,info->systemId);
            if (!overlay_enabled) {
                LOG("IOBT tracking-only session ready");
                give();
                return r;
            }
            s.limit=XR_MIN_COMPOSITION_LAYERS_SUPPORTED;
            for (const XrBaseInStructure *node=info->next;node;node=node->next) {
                if (node->type==XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR) {
                    memcpy(&s.gl,node,sizeof(s.gl));
                    s.gl.next=0;
                    break;
                }
                if (node->type==XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR) {
                    memcpy(&s.vk,node,sizeof(s.vk));
                    s.vk.next=0;
                    break;
                }
            }
            XrSystemPassthroughProperties2FB pt={.type=XR_TYPE_SYSTEM_PASSTHROUGH_PROPERTIES2_FB};
            XrSystemEnvironmentDepthPropertiesMETA env={
                .type=XR_TYPE_SYSTEM_ENVIRONMENT_DEPTH_PROPERTIES_META,
                .next=depth_test_enabled ? &pt : 0};
            XrSystemProperties props={.type=XR_TYPE_SYSTEM_PROPERTIES,.next=&env};
            XrResult caps=api.GetSystemProperties(instance,info->systemId,&props);
            if (XR_FAILED(caps) && env.next) {
                // Optional compositor depth testing must not block D16.
                pt.capabilities=0;
                env.next=NULL;
                caps=api.GetSystemProperties(instance,info->systemId,&props);
            }
            if (XR_SUCCEEDED(caps)) {
                if (props.graphicsProperties.maxLayerCount) s.limit=props.graphicsProperties.maxLayerCount;
                s.layer_depth=!!(pt.capabilities & XR_PASSTHROUGH_CAPABILITY_LAYER_DEPTH_BIT_FB);
                s.supported=env.supportsEnvironmentDepth &&
                    ((s.vk.device && s.vk.physicalDevice) || (s.gl.context && s.gl.display));
                s.hand_removal=!!env.supportsHandRemoval;
            }
            LOG("%s session ready, layer limit=%u, passthrough depth test=%d, Vulkan=%d, GLES=%d, supportsEnvironmentDepth=%d",
                shell_process?"VrShell":"Game",s.limit,s.layer_depth,!!s.vk.device,!!s.gl.context,!!env.supportsEnvironmentDepth);
            if (!s.supported) LOG("Depth API unavailable: missing graphics binding or environment depth capability");
        }
        give();
    }
    return r;
}
static XrResult onDestroySession(XrSession session) {
    take();
    if (s.session==session) clear_session();
    give();
    return api.DestroySession(session);
}
static XrResult onDestroyInstance(XrInstance instance) {
    take();
    if (instance==target) { clear_session(); controller_end_instance(); target=0; }
    give();
    return api.DestroyInstance(instance);
}
static XrResult onPollEvent(XrInstance instance,XrEventDataBuffer *ev) {
    XrResult r=api.PollEvent(instance,ev);
    if (r==XR_SUCCESS && overlay_enabled && instance==target &&
        ev->type==XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
        const XrEventDataReferenceSpaceChangePending *change=(const void *)ev;
        take();
        if (s.session && s.session==change->session && change->referenceSpaceType==XR_REFERENCE_SPACE_TYPE_LOCAL) {
            s.last.time=0;
            s.recenter_at=change->changeTime>0?change->changeTime:1;
            // A pose acquired before receiving this event may still refer
            // to the old origin, including on runtimes with no timestamps.
            // Keep attempted set so we never acquire twice in one frame.
            if (s.depth.acquired>=s.recenter_at) s.depth.acquired=0;
            s.depth.unavailable=0;
        }
        give();
    }
    if (r==XR_SUCCESS && overlay_enabled && instance==target &&
        ev->type==XR_TYPE_EVENT_DATA_PASSTHROUGH_STATE_CHANGED_FB) {
        // Pass the original event to the app. Never apply an alpha mask
        // when the camera layer is known to be missing its colour source.
        const XrEventDataPassthroughStateChangedFB *pt=(const void *)ev;
        take();
        if (s.session) {
            int was=s.camera_fault;
            if (pt->flags&XR_PASSTHROUGH_STATE_CHANGED_NON_RECOVERABLE_ERROR_BIT_FB)
                s.camera_fault=3;
            else if (pt->flags&XR_PASSTHROUGH_STATE_CHANGED_REINIT_REQUIRED_BIT_FB) {
                if (s.camera_fault<3) {
                    // The app must recreate its own passthrough object. A
                    // module-owned object will be recreated on fresh depth.
                    s.camera_fault=(s.pt && !s.pt_owned)?2:0;
                    drop_layer();
                }
            } else if (pt->flags&XR_PASSTHROUGH_STATE_CHANGED_RECOVERABLE_ERROR_BIT_FB) {
                if (!s.camera_fault) s.camera_fault=1;
            } else if ((pt->flags&XR_PASSTHROUGH_STATE_CHANGED_RESTORED_ERROR_BIT_FB) &&
                       s.camera_fault==1) s.camera_fault=0;
            s.last.time=0;
            s.announced=0;
            if (s.camera_fault!=was || (pt->flags&XR_PASSTHROUGH_STATE_CHANGED_REINIT_REQUIRED_BIT_FB))
                LOG("Camera state=%d flags=%u",s.camera_fault,(unsigned)pt->flags);
        }
        give();
    }
    if (r==XR_SUCCESS && ev->type==XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
        const XrEventDataSessionStateChanged *x=(const void *)ev;
        take();
        if (x->session==s.session) {
            s.focused=x->state==XR_SESSION_STATE_FOCUSED;
            if (!s.focused) { s.in_frame=0; s.predicted=0; }
            if (s.focused && depth_requested(0)) ensure_body();
            if (!s.focused) { pause_body(); controller_end_session(); }
            if (!s.focused && overlay_enabled) {
                close_soft();
                if (s.pt_owned) drop_layer(); else pause_ours();
                release_hands();
                retire_depth();
                s.announced=0;
            }
        }
        give();
    }
    return r;
}
static XrResult onCreatePassthroughFB(XrSession session,const XrPassthroughCreateInfoFB *ci,XrPassthroughFB *out) {
    // A session can have just one passthrough. Give Shell priority if it
    // enters MR after the virtual home already started projecting hands.
    take();
    if (session==s.session && s.pt_owned) drop_layer();
    XrResult r=api.CreatePassthroughFB(session,ci,out);
    if(XR_SUCCEEDED(r) && session==s.session) {
        s.pt=*out;
        if (s.camera_fault==2) s.camera_fault=0;
        s.last.time=0;
        s.running=!!(ci->flags & XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB);
        s.retry=0;
        LOG("Shell passthrough available");
    }
    give();
    return r;
}
static XrResult onDestroyPassthroughFB(XrPassthroughFB pt) {
    take();
    if (pt==s.pt) {
        drop_layer();
        s.pt=0; s.running=s.started=0;
    }
    give();
    return api.DestroyPassthroughFB(pt);
}
static XrResult onPassthroughStartFB(XrPassthroughFB pt) {
    take();
    XrResult r;
    if (pt==s.pt && s.started) r=XR_SUCCESS; // Transfer our existing start to Shell.
    else r=api.PassthroughStartFB(pt);
    if (pt==s.pt && XR_SUCCEEDED(r)) { s.started=0; s.running=1; }
    give();
    return r;
}
static XrResult onPassthroughPauseFB(XrPassthroughFB pt) {
    take();
    XrResult r=api.PassthroughPauseFB(pt);
    if (pt==s.pt && XR_SUCCEEDED(r)) {
        // Runtime pause invalidates camera readiness even when the borrowed
        // passthrough handle survives a Home environment transition.
        s.started=s.running=0;
        drop_layer();
        s.announced=0;
        LOG("Projection reset: camera paused");
    }
    give();
    return r;
}
static XrResult onCreateHandTrackerEXT(XrSession session,const XrHandTrackerCreateInfoEXT *ci,XrHandTrackerEXT *out) {
    take();
    Hand *h=&s.hand[ci && ci->hand==XR_HAND_RIGHT_EXT];
    if (session==s.session && h->owned && ci && ci->handJointSet==XR_HAND_JOINT_SET_DEFAULT_EXT) {
        api.DestroyHandTrackerEXT(h->tracker);
        h->tracker=0; h->owned=0;
    }
    XrResult r=api.CreateHandTrackerEXT(session,ci,out);
    if(XR_SUCCEEDED(r) && ci->handJointSet==XR_HAND_JOINT_SET_DEFAULT_EXT) {
        if (session==s.session && !h->tracker) {
            h->tracker=*out;
            h->plain_locate=0;
        }
    }
    give();
    return r;
}
static XrResult onDestroyHandTrackerEXT(XrHandTrackerEXT hand) {
    take();
    for(int i=0;i<2;i++) if(s.hand[i].tracker==hand) s.hand[i].tracker=0;
    give();
    return api.DestroyHandTrackerEXT(hand);
}
static int prepare(void) {
    XrResult r=ensure_local();
    if (XR_FAILED(r)) { LOG("LOCAL unavailable %d",r); return 0; }
    if (!api.CreateHandTrackerEXT) return 1;
    // Prefer Shell's existing tracking handles. A fallback tracker is only
    // requested from a session that already enabled the hand extension.
    for(int i=0;i<2;i++) if(!s.hand[i].tracker && s.frames>=s.hand[i].retry) {
        XrHandTrackerCreateInfoEXT ci={.type=XR_TYPE_HAND_TRACKER_CREATE_INFO_EXT,
            .hand=i?XR_HAND_RIGHT_EXT:XR_HAND_LEFT_EXT,.handJointSet=XR_HAND_JOINT_SET_DEFAULT_EXT};
        XrHandTrackingDataSourceEXT sources[]={XR_HAND_TRACKING_DATA_SOURCE_UNOBSTRUCTED_EXT,
            XR_HAND_TRACKING_DATA_SOURCE_CONTROLLER_EXT};
        XrHandTrackingDataSourceInfoEXT source={.type=XR_TYPE_HAND_TRACKING_DATA_SOURCE_INFO_EXT,
            .requestedDataSourceCount=COUNT(sources),.requestedDataSources=sources};
        if (hand_source_enabled) ci.next=&source;
        XrHandTrackerEXT hand=0;
        XrResult r=api.CreateHandTrackerEXT(s.session,&ci,&hand);
        if (XR_FAILED(r) && ci.next) {
            ci.next=NULL;
            hand=XR_NULL_HANDLE;
            r=api.CreateHandTrackerEXT(s.session,&ci,&hand);
        }
        if(XR_SUCCEEDED(r)) {
            s.hand[i].tracker=hand;
            s.hand[i].owned=1;
            s.hand[i].plain_locate=0;
        } else {
            LOG("Hand tracker %d unavailable (%d)",i,r);
            s.hand[i].retry=s.frames+360;
        }
    }
    return 1;
}
enum { HAND_UNKNOWN=1, HAND_UNOBSTRUCTED, HAND_CONTROLLER };
static int locate(Hand *h,XrTime time,XrHandJointLocationEXT *joints) {
    if(!h->tracker || !api.LocateHandJointsEXT) return 0;
    XrHandJointsLocateInfoEXT info={.type=XR_TYPE_HAND_JOINTS_LOCATE_INFO_EXT,
        .baseSpace=s.local,.time=time};
    XrHandTrackingDataSourceStateEXT source={.type=XR_TYPE_HAND_TRACKING_DATA_SOURCE_STATE_EXT};
    XrHandJointLocationsEXT loc={.type=XR_TYPE_HAND_JOINT_LOCATIONS_EXT,
        .next=hand_source_enabled && !h->plain_locate?&source:NULL,
        .jointCount=XR_HAND_JOINT_COUNT_EXT,.jointLocations=joints};
    XrResult r=api.LocateHandJointsEXT(h->tracker,&info,&loc);
    if (XR_FAILED(r) && loc.next) {
        // Preserve ordinary hand tracking on runtimes rejecting the chain.
        loc=(XrHandJointLocationsEXT){.type=XR_TYPE_HAND_JOINT_LOCATIONS_EXT,
            .jointCount=XR_HAND_JOINT_COUNT_EXT,.jointLocations=joints};
        r=api.LocateHandJointsEXT(h->tracker,&info,&loc);
        if (r==XR_SUCCESS) h->plain_locate=1;
    }
    if (r!=XR_SUCCESS || !loc.isActive || loc.jointCount!=XR_HAND_JOINT_COUNT_EXT) return 0;
    if (loc.next && source.isActive) {
        if (source.dataSource==XR_HAND_TRACKING_DATA_SOURCE_UNOBSTRUCTED_EXT) return HAND_UNOBSTRUCTED;
        if (source.dataSource==XR_HAND_TRACKING_DATA_SOURCE_CONTROLLER_EXT) return HAND_CONTROLLER;
    }
    return HAND_UNKNOWN;
}
// Every projected strip is derived from accepted depth pixels. Both topology
// and positions change, even when the hand tracker returns identical poses.
static XrResult update_mask(Hand *h,const DepthMesh *shape,XrVector3f origin) {
    if(!shape->vertex_count || !shape->triangle_count ||
       shape->vertex_count>DEPTH_VERTICES || shape->triangle_count>DEPTH_TRIANGLES)
        return XR_ERROR_VALIDATION_FAILURE;
    if (!h->mesh) {
        XrTriangleMeshCreateInfoFB ci={.type=XR_TYPE_TRIANGLE_MESH_CREATE_INFO_FB,
            .flags=XR_TRIANGLE_MESH_MUTABLE_BIT_FB,.windingOrder=XR_WINDING_ORDER_CCW_FB,
            .vertexCount=DEPTH_VERTICES,.triangleCount=DEPTH_TRIANGLES};
        XrTriangleMeshFB mesh=XR_NULL_HANDLE;
        XrResult r=api.CreateTriangleMeshFB(s.session,&ci,&mesh);
        if (XR_FAILED(r)) return r;
        h->mesh=mesh;
    }
    XrVector3f *vertices=0;
    uint32_t *indices=0;
    XrResult r=api.TriangleMeshBeginUpdateFB(h->mesh);
    if (XR_FAILED(r)) return r;
    r=api.TriangleMeshGetVertexBufferFB(h->mesh,&vertices);
    if (XR_FAILED(r)) return r;
    r=api.TriangleMeshGetIndexBufferFB(h->mesh,&indices);
    if (XR_FAILED(r)) return r;
    if (!vertices || !indices) return XR_ERROR_RUNTIME_FAILURE;
    // Keep mesh coordinates near their own moving origin. If a runtime
    // latches changed topology late, a stale silhouette no longer remains
    // fixed at its old world position. The composed point is unchanged.
    for (uint32_t i=0;i<shape->vertex_count;i++) {
        XrVector3f p=shape->vertices[i];
        vertices[i]=(XrVector3f){p.x-origin.x,p.y-origin.y,p.z-origin.z};
    }
    memcpy(indices,shape->indices,3*shape->triangle_count*sizeof(*indices));
    return api.TriangleMeshEndUpdateFB(h->mesh,shape->vertex_count,shape->triangle_count);
}
static XrResult draw_hand(Hand *h,const DepthMesh *shape,XrTime time) {
    XrResult r;
    if (!s.pt) {
        // In a virtual home Shell may never enter passthrough itself.
        // A tracked hand or arm and measured depth have already matched.
        XrPassthroughCreateInfoFB ci={.type=XR_TYPE_PASSTHROUGH_CREATE_INFO_FB};
        XrPassthroughFB pt=0;
        r=api.CreatePassthroughFB(s.session,&ci,&pt);
        if (XR_FAILED(r)) return r;
        s.pt=pt;
        s.pt_owned=1;
        LOG("Created temporary passthrough for hands, controllers or arms");
    }
    if (!s.running) {
        r=api.PassthroughStartFB(s.pt);
        if(XR_FAILED(r)) return r;
        s.started=s.running=1;
    }
    if (!s.layer) {
        XrPassthroughLayerCreateInfoFB ci={.type=XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB,
            .flags=s.layer_depth ? XR_PASSTHROUGH_LAYER_DEPTH_BIT_FB : 0,
            .passthrough=s.pt,.purpose=XR_PASSTHROUGH_LAYER_PURPOSE_PROJECTED_FB};
        XrPassthroughLayerFB handle=0;
        r=api.CreatePassthroughLayerFB(s.session,&ci,&handle);
        if (s.layer_depth && XR_FAILED(r)) {
            LOG("Compositor depth test unavailable (%d), still using Depth API",r);
            ci.flags=0;
            s.layer_depth=0;
            r=api.CreatePassthroughLayerFB(s.session,&ci,&handle);
        }
        if (XR_FAILED(r)) return r;
        s.layer=handle;
    }
    XrVector3f center={0};
    if (api.GeometryInstanceSetTransformFB && !s.transform_failed && shape->vertex_count) {
        XrVector3f lo=shape->vertices[0],hi=lo;
        for (unsigned k=1;k<shape->vertex_count;k++) {
            XrVector3f v=shape->vertices[k];
            if (v.x<lo.x) lo.x=v.x;
            if (v.x>hi.x) hi.x=v.x;
            if (v.y<lo.y) lo.y=v.y;
            if (v.y>hi.y) hi.y=v.y;
            if (v.z<lo.z) lo.z=v.z;
            if (v.z>hi.z) hi.z=v.z;
        }
        center=(XrVector3f){.5f*(lo.x+hi.x),.5f*(lo.y+hi.y),.5f*(lo.z+hi.z)};
    }
    XrPosef pose={.orientation.w=1,.position=center};
    r=update_mask(h,shape,center);
    if (XR_FAILED(r)) return r;
    if (h->geometry && api.GeometryInstanceSetTransformFB && !s.transform_failed) {
        XrGeometryInstanceTransformFB transform={.type=XR_TYPE_GEOMETRY_INSTANCE_TRANSFORM_FB,
            .baseSpace=s.local,.time=time,.pose=pose,.scale={1,1,1}};
        r=api.GeometryInstanceSetTransformFB(h->geometry,&transform);
        if (XR_FAILED(r)) {
            LOG("Geometry transform rejected (%d), rebuilding in LOCAL",r);
            // Detach both offsets before reverting to absolute vertices.
            // The caller retries the pair within this frame.
            s.transform_failed=1;
            return r;
        }
    }
    if (!h->geometry) {
        XrGeometryInstanceCreateInfoFB ci={.type=XR_TYPE_GEOMETRY_INSTANCE_CREATE_INFO_FB,
            .layer=s.layer,.mesh=h->mesh,.baseSpace=s.local,.pose=pose,
            .scale={1,1,1}};
        XrGeometryInstanceFB geometry=0;
        r=api.CreateGeometryInstanceFB(s.session,&ci,&geometry);
        if (XR_FAILED(r)) return r;
        h->geometry=geometry;
    }
    return XR_SUCCESS;
}
static const XrCompositionLayerDepthTestFB *depth_writer(const XrCompositionLayerBaseHeader *layer) {
    if (!depth_test_enabled) return 0;
    const XrBaseInStructure *p=layer->next;
    for (unsigned i=0;p && i<32;i++,p=p->next) {
        if (p->type!=XR_TYPE_COMPOSITION_LAYER_DEPTH_TEST_FB) continue;
        const XrCompositionLayerDepthTestFB *test=(const void *)p;
        return test->depthMask ? test : 0;
    }
    return 0;
}
static int depth_requested(int negotiating) {
    if (!shell_process && !global_enabled()) return 0;
    char mode[96]={0};
    __system_property_get("debug.q3depth.mode",mode);
    // OpenXR extensions are fixed at instance creation. During boot negotiate
    // them immediately but do not start our provider until service.sh enables it.
    if (negotiating && !strcmp(mode,"boot_wait")) return 1;
    return !strcmp(mode,"depth") || !strcmp(mode,"auto") || !strcmp(mode,"both");
}
// The original Quest 3 recording shows vertically mirrored cutouts, but
// upright color and tracked hands. Reverse only raw texture row addressing,
// once per eye. Keep the rays, FOV and LOCAL-space poses in OpenXR convention.
static int bottom_up_rows(void) {
    char value[96]={0};
    __system_property_get("debug.q3depth.rows",value);
    int bottom_up=strcmp(value,"top")!=0;
    if (s.row_order!=1+bottom_up) {
        s.last.time=0;
        s.row_order=1+bottom_up;
        s.announced=0;
        LOG("Depth input rows=%s",bottom_up?"bottom":"top");
    }
    return bottom_up;
}
static int want_overlay(const XrFrameEndInfo *frame,XrCompareOpFB *compare,int *mr) {
    if (!s.focused || s.failed || s.camera_fault || !s.supported || !s.in_frame || !frame || frame->displayTime<=0 || !frame->layers ||
        !frame->layerCount || frame->layerCount>128) return 0;
    int drawable=0;
    for (unsigned i=0;i<frame->layerCount;i++) {
        const XrCompositionLayerBaseHeader *base=frame->layers[i];
        if (!base) return 0;
        if (base->type==XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB) *mr=1;
        const XrCompositionLayerDepthTestFB *writer=shell_process?NULL:depth_writer(base);
        if (writer) {
            if (writer->compareOp==XR_COMPARE_OP_LESS_FB || writer->compareOp==XR_COMPARE_OP_LESS_OR_EQUAL_FB)
                *compare=XR_COMPARE_OP_LESS_OR_EQUAL_FB;
            if (writer->compareOp==XR_COMPARE_OP_GREATER_FB || writer->compareOp==XR_COMPARE_OP_GREATER_OR_EQUAL_FB)
                *compare=XR_COMPARE_OP_GREATER_OR_EQUAL_FB;
        }
        if (base->type==XR_TYPE_COMPOSITION_LAYER_PROJECTION ||
            base->type==XR_TYPE_COMPOSITION_LAYER_QUAD) drawable=1;
    }
    return drawable;
}
static void no_overlay(void) {
    s.last.time=0;
    if (s.pt_owned) drop_layer();
    else if (s.started || s.resumed) pause_ours();
    s.announced=0;
}
static void missed_mask(void) {
    s.last.time=0;
    // Frames without an eligible foreground are immediately submitted unchanged.
    // Pause the passthrough after a short loss, retaining the depth stream so
    // it can recover without repeatedly creating a provider.
    if (s.misses<12 && ++s.misses==12) no_overlay();
}
static XrResult original_frame(XrSession session,const XrFrameEndInfo *frame,DepthAction action) {
    if (session!=s.session || (!s.attempted && action==KEEP_DEPTH)) {
        give();
        return api.EndFrame(session,frame);
    }
    // EndFrame releases the acquired image even when no foreground matched.
    // Keep the chain alive and serialize handoff through that release.
    XrResult r=api.EndFrame(session,frame);
    if (action!=KEEP_DEPTH) retire_depth();
    if (action==RETRY_DEPTH) s.next_depth_try=s.frames+240;
    if (action==RETRY_ORDER) s.depth.acquire_after=s.frames+ORDER_BACKOFF;
    give();
    return r;
}
#include "overlay.inc"
static XrResult onEndFrame(XrSession session,const XrFrameEndInfo *frame) {
    // Serialize with event polling, action sync and resource ownership
    // changes. Skipping the overlay on contention makes both hands blink.
    take();
    if (session!=s.session) return original_frame(session,frame,KEEP_DEPTH);
    int requested=depth_requested(0);
    BodySample body={0};
    if (!requested || !s.focused) { pause_body(); controller_end_session(); }
    else if (s.in_frame && frame && frame->displayTime>0) sample_body(frame->displayTime,&body);
    if (!overlay_enabled) {
        s.in_frame=0;
        give();
        return api.EndFrame(session,frame);
    }
    // Only a matching foreground and stereo projection may request another
    // private scene copy. Stop spending bandwidth when hands disappear.
    for (unsigned i=0;i<COUNT(scenes);i++) scenes[i].wanted=0;
    XrCompareOpFB compare=XR_COMPARE_OP_ALWAYS_FB;
    int mr=0;
    int overlay=requested && want_overlay(frame,&compare,&mr);
    s.in_frame=0;
    if (!overlay) {
        // Do not tear down and restart the camera for a single empty or
        // full frame. Never submit an overlay on those frames.
        if (!requested || !s.focused || s.failed || s.camera_fault>=2) {
            no_overlay();
            if (s.inactive<90) s.inactive=89;
        } else missed_mask();
        int release=(++s.inactive%90)==0;
        if (release) { close_soft(); release_hands(); }
        return original_frame(session,frame,release?RELEASE_DEPTH:KEEP_DEPTH);
    }
    s.inactive=0;
    if (++s.frames%300==0) {
        LOG("Depth stats: fresh=%u held=%u noInput=%u noSurface=%u noDepth=%u stereoRepair=%u maskMiss=%u early=%s",
            s.sampled,s.held,s.no_input,s.no_surface,s.unreadable,s.reprojected,s.mask_misses,
            s.no_early?"disabled":s.depth.provider_owned?"module":"app");
        s.sampled=s.held=s.no_input=s.no_surface=s.unreadable=s.reprojected=s.mask_misses=0;
    }
    if (s.recenter_at && frame->displayTime>=s.recenter_at) {
        s.recentered=s.recenter_at;
        s.recenter_at=0;
        s.last.time=0;
        s.announced=0;
        for (int i=0;i<2;i++) drop_geometry(&s.hand[i]);
        LOG("Projection reset: LOCAL recentered");
    }
    if (!can_render_soft(frame)) {
        missed_mask();
        return original_frame(session,frame,KEEP_DEPTH);
    }
    if (s.frames<s.retry || !prepare()) {
        if (s.frames>=s.retry) s.retry=s.frames+240;
        s.last.time=0;
        return original_frame(session,frame,KEEP_DEPTH);
    }
    FrameInput input={.body=&body};
    ControllerSample pads={0};
    sample_controllers(frame->displayTime,&pads);
    for (int i=0;i<2;++i) {
        input.tracked[i]=locate(&s.hand[i],frame->displayTime,input.hands[i]);
        unsigned bit=1u<<i;
        if (pads.grip_mask & bit) input.pad[i].grip=&pads.grip[i];
        if (pads.aim_mask & bit) input.pad[i].aim=&pads.aim[i];
        if (!input.pad[i].grip && !input.pad[i].aim) {
            if (input.tracked[i]==HAND_CONTROLLER)
                input.pad[i].hand_hint=HINT_CONTROLLER_JOINTS;
            else if (input.tracked[i]!=HAND_UNOBSTRUCTED && (pads.touch_mask&bit))
                input.pad[i].hand_hint=HINT_TOUCH;
        }
        if (input.tracked[i] || ((body.sides|pads.grip_mask|pads.aim_mask)&bit)) input.sides|=bit;
    }
    int bottom=bottom_up_rows();
    seed_missing_hands(&input,frame->displayTime,mr,bottom);
    if (!input.sides) {
        ++s.no_input;
        depth_skip(14,"no active hand tracker, controller or usable body arm",0);
        missed_mask();
        int release=(++s.idle%60)==0;
        if (release) close_soft();
        return original_frame(session,frame,release?RELEASE_DEPTH:KEEP_DEPTH);
    }
    s.idle=0;
    DepthAction action=KEEP_DEPTH;
    const uint32_t *pixels=read_depth(frame->displayTime,&action);
    Depth *d=&s.depth;
    if (pixels && d->capture_time>0 &&
        (d->capture_time<s.recentered || d->capture_time-frame->displayTime>5000000 ||
         frame->displayTime-d->capture_time>120000000)) {
        depth_skip(17,"depth outside current tracking interval",0);
        pixels=NULL;
        d->unavailable=0;
    }
    Foreground fg={0};
    int held=0;
    if (!pixels) {
        if (action!=KEEP_DEPTH || d->unavailable!=frame->displayTime ||
            !bridge_gap(frame,&input,mr,bottom)) {
            ++s.unreadable;
            missed_mask();
            return original_frame(session,frame,action);
        }
        ++s.held;
        held=1;
        memcpy(fg.views,s.last.views,sizeof(fg.views));
    } else {
        s.last.time=0;
        if (!build_frame(frame,&input,&fg,pixels,bottom)) {
            ++s.no_surface;
            missed_mask();
            return original_frame(session,frame,KEEP_DEPTH);
        }
        XrResult projection=XR_SUCCESS;
        for (int attempt=0;attempt<2;attempt++) {
            int fallback=s.transform_failed;
            for (int i=0;i<2;i++) {
                Hand *h=&s.hand[i];
                if (!fg.source[i]) { drop_geometry(h); continue; }
                projection=draw_hand(h,shapes+i,frame->displayTime);
                if (XR_FAILED(projection)) break;
            }
            if (fallback==s.transform_failed) break;
            for (int i=0;i<2;i++) drop_geometry(&s.hand[i]);
        }
        // Resume the camera only after the complete pair is ready.
        if (XR_SUCCEEDED(projection) && !s.resumed) {
            projection=api.PassthroughLayerResumeFB(s.layer);
            if (XR_SUCCEEDED(projection)) s.resumed=1;
        }
        if (XR_FAILED(projection)) {
            LOG("Depth mask projection failed %d, forwarding original frame",projection);
            drop_layer();
            s.retry=s.frames+360;
            s.announced=0;
            return original_frame(session,frame,RELEASE_DEPTH);
        }
    }
    XrCompositionLayerDepthTestFB test={.type=XR_TYPE_COMPOSITION_LAYER_DEPTH_TEST_FB,
        .depthMask=XR_FALSE,.compareOp=compare};
    int depth_test=s.layer_depth && compare!=XR_COMPARE_OP_ALWAYS_FB;
    XrCompositionLayerPassthroughFB layer={.type=XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB,
        .flags=XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT,
        .space=XR_NULL_HANDLE,.layerHandle=s.layer};
    const XrCompositionLayerBaseHeader *layers[128];
    memcpy(layers,frame->layers,frame->layerCount*sizeof(*layers));
    XrFrameEndInfo submit=*frame;
    submit.layers=layers;
    // Keep game RGB intact and replace only destination alpha with the
    // visibility V. Then compose passthrough*(1-V) + game*V, once.
    XrCompositionLayerAlphaBlendFB write={.type=XR_TYPE_COMPOSITION_LAYER_ALPHA_BLEND_FB,
        .srcFactorColor=XR_BLEND_FACTOR_ZERO_FB,.dstFactorColor=XR_BLEND_FACTOR_ONE_FB,
        .srcFactorAlpha=XR_BLEND_FACTOR_ONE_FB,.dstFactorAlpha=XR_BLEND_FACTOR_ZERO_FB};
    XrCompositionLayerAlphaBlendFB blend={.type=XR_TYPE_COMPOSITION_LAYER_ALPHA_BLEND_FB,
        .srcFactorColor=XR_BLEND_FACTOR_ONE_MINUS_DST_ALPHA_FB,.dstFactorColor=XR_BLEND_FACTOR_DST_ALPHA_FB,
        .srcFactorAlpha=XR_BLEND_FACTOR_ONE_FB,.dstFactorAlpha=XR_BLEND_FACTOR_ZERO_FB,
        .next=depth_test?&test:NULL};
    XrCompositionLayerProjection visibility={.type=XR_TYPE_COMPOSITION_LAYER_PROJECTION,
        .next=&write,.layerFlags=XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT,
        .space=s.local,.viewCount=2,.views=fg.views};
    layer.next=&blend;
    layers[submit.layerCount++]=(const void *)&visibility;
    s.misses=0;
    layers[submit.layerCount++]=(const void *)&layer;
    XrResult r=api.EndFrame(session,&submit);
    if (XR_FAILED(r)) {
        unavailable("xrEndFrame rejected mask",r);
        s.failed=1;
        close_soft();
        drop_layer();
        retire_depth();
    } else if (!held) {
        ++s.sampled;
        remember_surface(frame,&input,&fg,mr,bottom);
        unsigned hints=fg.controller_bounds & ((!!input.pad[0].hand_hint) |
                                               ((unsigned)!!input.pad[1].hand_hint<<1));
        int state=fg.source[0]+4*fg.source[1]+16*(int)fg.body_bounds+64*(int)body.fidelity+
                  256*(int)fg.controller_bounds+1024*(int)hints;
        if(!s.announced || s.last_scene!=fg.kind || (state>>4)!=(s.announced>>4) || (state!=s.announced && s.frames-s.last_report>=90) ||
           s.frames-s.last_report>=480 || (s.reason && s.frames-s.last_report>=90)) {
            static const char *const scene[]={"reference","depth","quad","depth+quad"};
            LOG("Depth mask submitted, pixels L=%u R=%u, search L=%d R=%d, provider=%s, depthTest=%d, rows=%s edge=soft filter=" FILTER_NAME " scene=%s body=%u fidelity=%s controller=%u route=soft ageMs=%d handHint=%u",
                fg.selected[0],fg.selected[1],fg.source[0],fg.source[1],d->provider_owned?"module":"Shell",depth_test,
                bottom?"bottom":"top",scene[fg.kind],
                fg.body_bounds,fidelity_name(body.fidelity),fg.controller_bounds,
                d->capture_time>0?(int)((frame->displayTime-d->capture_time)/1000000):-1,hints);
            s.last_scene=fg.kind;
            s.announced=state;
            s.last_report=s.frames;
        }
        s.reason=0;
    }
    give();
    return r;
}

static XrResult get_proc(XrInstance instance,const char *name,PFN_xrVoidFunction *out) {
    if(!name || !out) return XR_ERROR_VALIDATION_FAILURE;
    if(!strcmp(name,"xrGetInstanceProcAddr")) { *out=(PFN_xrVoidFunction)get_proc; return XR_SUCCESS; }
    if(!next_gipa) { *out=0; return XR_ERROR_FUNCTION_UNSUPPORTED; }
    XrResult r=next_gipa(instance,name,out);
    if (XR_FAILED(r) || !*out || !instance || instance!=target) return r;
#define ROUTE(fn) if (api.fn && !strcmp(name,"xr" #fn)) { *out=(PFN_xrVoidFunction)on##fn; return r; }
    ROUTE(CreateSession) ROUTE(DestroySession) ROUTE(DestroyInstance) ROUTE(PollEvent) ROUTE(BeginFrame) ROUTE(EndFrame)
    ROUTE(CreateBodyTrackerFB) ROUTE(DestroyBodyTrackerFB) ROUTE(RequestBodyTrackingFidelityMETA)
    if (!overlay_enabled) return r;
    ROUTE(DestroySpace) ROUTE(WaitFrame)
    ROUTE(CreateAction) ROUTE(CreateActionSpace) ROUTE(DestroyAction) ROUTE(DestroyActionSet) ROUTE(SyncActions) ROUTE(SuggestInteractionProfileBindings)
    ROUTE(CreateHandTrackerEXT) ROUTE(DestroyHandTrackerEXT)
    ROUTE(CreatePassthroughFB) ROUTE(DestroyPassthroughFB)
    ROUTE(PassthroughStartFB) ROUTE(PassthroughPauseFB)
    ROUTE(SetEnvironmentDepthHandRemovalMETA)
    DEPTH(ROUTE)
    if (scene_enabled) { SWAP(ROUTE) }
#undef ROUTE
    return r;
}
// Ask the downstream runtime for optional missing extensions only if it
// advertises them. Keep the original application-owned create info untouched.
static void request_extensions(XrInstanceCreateInfo *ci,const char **names) {
    static const char *const need[]={XR_META_ENVIRONMENT_DEPTH_EXTENSION_NAME,
        XR_FB_PASSTHROUGH_EXTENSION_NAME,XR_FB_TRIANGLE_MESH_EXTENSION_NAME,
        XR_EXT_HAND_TRACKING_EXTENSION_NAME,XR_FB_COMPOSITION_LAYER_DEPTH_TEST_EXTENSION_NAME,
        XR_FB_COMPOSITION_LAYER_ALPHA_BLEND_EXTENSION_NAME,
        XR_EXT_HAND_TRACKING_DATA_SOURCE_EXTENSION_NAME,
        XR_FB_BODY_TRACKING_EXTENSION_NAME,XR_META_BODY_TRACKING_FIDELITY_EXTENSION_NAME};
    if (ci->enabledExtensionCount>256-COUNT(need)) return;
    // Other graphics APIs can still request the high-fidelity body path.
    int graphics=graphics_supported(ci);
    unsigned first=graphics?0:COUNT(need)-2;
    int missing=0;
    for (unsigned i=first;i<COUNT(need);i++) missing+=!enabled(ci,need[i]);
    if (!missing) return;
    PFN_xrVoidFunction fn=0;
    if (XR_FAILED(next_gipa(XR_NULL_HANDLE,"xrEnumerateInstanceExtensionProperties",&fn)) || !fn) return;
    PFN_xrEnumerateInstanceExtensionProperties enumerate=(PFN_xrEnumerateInstanceExtensionProperties)fn;
    // No heap on the render path. Only accessed during instance negotiation.
    static XrExtensionProperties properties[512];
    uint32_t n=0;
    for (unsigned i=0;i<COUNT(properties);i++) properties[i].type=XR_TYPE_EXTENSION_PROPERTIES;
    if (enumerate(0,COUNT(properties),&n,properties)!=XR_SUCCESS || n>COUNT(properties)) return;
    int available[COUNT(need)]={0};
    for (unsigned i=first;i<COUNT(need);i++) {
        available[i]=enabled(ci,need[i]);
        for (uint32_t j=0;!available[i] && j<n;j++)
            available[i]=!strcmp(properties[j].extensionName,need[i]);
    }
    if (!shell_process && graphics && (!available[0] || !available[1] || !available[2]))
        first=COUNT(need)-2;
    if (first && (!available[first] || !available[first+1])) return;
    for (uint32_t i=0;i<ci->enabledExtensionCount;i++) names[i]=ci->enabledExtensionNames[i];
    ci->enabledExtensionNames=names;
    for (unsigned i=first;i<COUNT(need);i++) if (available[i] && !enabled(ci,need[i])) {
        if (i==COUNT(need)-1 && !enabled(ci,XR_FB_BODY_TRACKING_EXTENSION_NAME)) continue;
        if (!strcmp(need[i],XR_EXT_HAND_TRACKING_DATA_SOURCE_EXTENSION_NAME) &&
            !enabled(ci,XR_EXT_HAND_TRACKING_EXTENSION_NAME)) continue;
        LOG("Requesting advertised %s",need[i]);
        names[ci->enabledExtensionCount++]=need[i];
    }
}
static XrResult create_layer_instance(const XrInstanceCreateInfo *ci,const XrApiLayerCreateInfo *info,XrInstance *out) {
    if(!ci || !info || !info->nextInfo || !out) return XR_ERROR_INITIALIZATION_FAILED;
    XrApiLayerNextInfo *next=info->nextInfo;
    XrApiLayerCreateInfo forward=*info;
    forward.nextInfo=next->next;
    next_gipa=next->nextGetInstanceProcAddr;
    if(!next_gipa || !next->nextCreateApiLayerInstance) return XR_ERROR_INITIALIZATION_FAILED;
    if (target) return next->nextCreateApiLayerInstance(ci,&forward,out);
    int role=process_role();
    shell_process=role==SHELL_PROCESS;
    if (role==SKIP_PROCESS || !depth_requested(1)) {
        if (role==SKIP_PROCESS) LOG("Game layer inactive: device or UID");
        else if (!shell_process) LOG("Game layer inactive: scope or mode");
        return next->nextCreateApiLayerInstance(ci,&forward,out);
    }
    XrInstanceCreateInfo requested=*ci;
    const char *names[256];
    request_extensions(&requested,names);
    XrResult r=next->nextCreateApiLayerInstance(&requested,&forward,out);
    // A rejected alpha-blend extension should not silently cost us IOBT.
    // Try independent subsets of *our* additions, then the original request.
    if (XR_FAILED(r) && requested.enabledExtensionCount>ci->enabledExtensionCount) {
        enum { NO_FIDELITY=1, NO_ALPHA=2, NO_BODY=4, NO_HANDS=8, TRACKING_ONLY=16, NO_SOURCE=32 };
        static const unsigned omit[]={NO_SOURCE,NO_FIDELITY,NO_ALPHA,
            NO_SOURCE|NO_FIDELITY,NO_SOURCE|NO_ALPHA,NO_FIDELITY|NO_ALPHA,
            NO_BODY,NO_BODY|NO_ALPHA,NO_HANDS,NO_BODY|NO_HANDS,NO_BODY|NO_HANDS|NO_ALPHA,TRACKING_ONLY};
        uint32_t full=requested.enabledExtensionCount;
        unsigned added=0;
        int graphics=graphics_supported(ci);
        for (uint32_t i=ci->enabledExtensionCount;i<full;i++) {
            if (!strcmp(names[i],XR_META_BODY_TRACKING_FIDELITY_EXTENSION_NAME)) added|=NO_FIDELITY;
            if (!strcmp(names[i],XR_FB_COMPOSITION_LAYER_ALPHA_BLEND_EXTENSION_NAME)) added|=NO_ALPHA;
            if (!strcmp(names[i],XR_FB_BODY_TRACKING_EXTENSION_NAME)) added|=NO_BODY;
            if (!strcmp(names[i],XR_EXT_HAND_TRACKING_EXTENSION_NAME)) added|=NO_HANDS;
            if (!strcmp(names[i],XR_EXT_HAND_TRACKING_DATA_SOURCE_EXTENSION_NAME)) added|=NO_SOURCE;
            if (!strcmp(names[i],XR_META_ENVIRONMENT_DEPTH_EXTENSION_NAME)) added|=TRACKING_ONLY;
        }
        const char *retry[256];
        for (unsigned k=0;graphics && XR_FAILED(r) && k<COUNT(omit);k++) {
            unsigned mask=omit[k];
            if ((mask&added)!=mask) continue;
            if (mask==TRACKING_ONLY && !(added&NO_FIDELITY)) continue;
            if (mask&NO_BODY) mask|=NO_FIDELITY;
            // Keep the source query on unrelated alpha/fidelity retries.
            // Only omit names added by the layer, including dependencies.
            if (mask&NO_HANDS) mask|=NO_SOURCE;
            unsigned count=0;
            for (uint32_t i=0;i<full;i++) {
                if (i>=ci->enabledExtensionCount) {
                    if ((mask&NO_HANDS) && !strcmp(names[i],XR_EXT_HAND_TRACKING_EXTENSION_NAME)) continue;
                    if ((mask&NO_SOURCE) && !strcmp(names[i],XR_EXT_HAND_TRACKING_DATA_SOURCE_EXTENSION_NAME)) continue;
                    if ((mask&TRACKING_ONLY) && strcmp(names[i],XR_FB_BODY_TRACKING_EXTENSION_NAME) &&
                            strcmp(names[i],XR_META_BODY_TRACKING_FIDELITY_EXTENSION_NAME)) continue;
                    if ((mask&NO_FIDELITY) && !strcmp(names[i],XR_META_BODY_TRACKING_FIDELITY_EXTENSION_NAME)) continue;
                    if ((mask&NO_ALPHA) && !strcmp(names[i],XR_FB_COMPOSITION_LAYER_ALPHA_BLEND_EXTENSION_NAME)) continue;
                    if ((mask&NO_BODY) && !strcmp(names[i],XR_FB_BODY_TRACKING_EXTENSION_NAME)) continue;
                }
                retry[count++]=names[i];
            }
            if (count==ci->enabledExtensionCount) continue;
            LOG("OpenXR extensions rejected (%d), retry subset=%u",r,mask);
            forward.nextInfo=next->next;
            requested.enabledExtensionNames=retry;
            requested.enabledExtensionCount=count;
            r=next->nextCreateApiLayerInstance(&requested,&forward,out);
        }
        if (XR_SUCCEEDED(r)) {
            memcpy(names,retry,requested.enabledExtensionCount*sizeof(*names));
            requested.enabledExtensionNames=names;
        } else {
            LOG("Additional OpenXR extensions rejected (%d), retrying app request",r);
            requested=*ci;
            forward.nextInfo=next->next;
            r=next->nextCreateApiLayerInstance(ci,&forward,out);
        }
    }
    if (XR_FAILED(r)) return r;
    int pt=enabled(&requested,XR_FB_PASSTHROUGH_EXTENSION_NAME);
    int mesh=enabled(&requested,XR_FB_TRIANGLE_MESH_EXTENSION_NAME);
    int hands=enabled(&requested,XR_EXT_HAND_TRACKING_EXTENSION_NAME);
    hand_source_enabled=hands && enabled(&requested,XR_EXT_HAND_TRACKING_DATA_SOURCE_EXTENSION_NAME);
    int body=enabled(&requested,XR_FB_BODY_TRACKING_EXTENSION_NAME);
    int depth=enabled(&requested,XR_META_ENVIRONMENT_DEPTH_EXTENSION_NAME);
    fidelity_enabled=body && enabled(&requested,XR_META_BODY_TRACKING_FIDELITY_EXTENSION_NAME);
    overlay_enabled=depth && pt && mesh && graphics_supported(&requested);
    depth_test_enabled=overlay_enabled && enabled(&requested,XR_FB_COMPOSITION_LAYER_DEPTH_TEST_EXTENSION_NAME);
    if (shell_process || overlay_enabled) {
        LOG("%s extensions: passthrough=%d mesh=%d hand=%d body=%d envDepth=%d depthTest=%d fidelity=%d",
            shell_process?"Shell":"Game",pt,mesh,hands,body,depth,depth_test_enabled,fidelity_enabled);
        if (!overlay_enabled) LOG("Depth API unavailable: required extension missing");
    }
    if (!shell_process && !overlay_enabled) LOG("Game layer inactive: graphics or extension support");
    if (!overlay_enabled && !fidelity_enabled) return r;
    XrInstance instance=*out;
    memset(&api,0,sizeof(api));
#define RESOLVE(fn) LOAD(fn); if (!api.fn) { LOG("Missing xr" #fn ", forwarding unchanged"); return r; }
    CORE(RESOLVE)
#undef RESOLVE
    if (body) {
        LOAD(CreateBodyTrackerFB); LOAD(DestroyBodyTrackerFB); LOAD(LocateBodyJointsFB);
        if (!api.CreateBodyTrackerFB || !api.DestroyBodyTrackerFB || !api.LocateBodyJointsFB) {
            api.CreateBodyTrackerFB=NULL;
            api.DestroyBodyTrackerFB=NULL;
        } else if (fidelity_enabled) LOAD(RequestBodyTrackingFidelityMETA);
    }
    if (overlay_enabled && hands) {
#define LOAD_HAND(name) LOAD(name);
        HANDS(LOAD_HAND)
#undef LOAD_HAND
        if (!api.CreateHandTrackerEXT || !api.DestroyHandTrackerEXT || !api.LocateHandJointsEXT) {
            api.CreateHandTrackerEXT=NULL;
            api.DestroyHandTrackerEXT=NULL;
        }
    }
    if (overlay_enabled) {
#define LOAD_DRAW(name) LOAD(name); if (!api.name) { LOG("Depth API unavailable: missing xr" #name); overlay_enabled=0; }
        DRAW(LOAD_DRAW) DEPTH(LOAD_DRAW) DEPTH_DATA(LOAD_DRAW)
#undef LOAD_DRAW
        LOAD(LocateSpace); LOAD(SetEnvironmentDepthHandRemovalMETA);
        LOAD(GeometryInstanceSetTransformFB); LOAD(WaitFrame);
#define LOAD_CONTROLLER(name) LOAD(name);
        CONTROLLER(LOAD_CONTROLLER)
#undef LOAD_CONTROLLER
    }
    if (!overlay_enabled && !api.RequestBodyTrackingFidelityMETA) return r;
    soft_enabled=overlay_enabled && enabled(&requested,XR_FB_COMPOSITION_LAYER_ALPHA_BLEND_EXTENSION_NAME);
    if (soft_enabled) {
#define LOAD_SWAP(name) LOAD(name); if (!api.name) soft_enabled=0;
        SWAP(LOAD_SWAP) LOAD_SWAP(EnumerateSwapchainFormats) LOAD_SWAP(EnumerateSwapchainImages)
#undef LOAD_SWAP
    }
    scene_enabled=!shell_process && soft_enabled &&
        (enabled(&requested,"XR_KHR_vulkan_enable") || enabled(&requested,"XR_KHR_vulkan_enable2")) &&
        enabled(&requested,XR_KHR_COMPOSITION_LAYER_DEPTH_EXTENSION_NAME);
    if (overlay_enabled) LOG("Soft only: metaSoft=%d sceneDepth=%d",soft_enabled,scene_enabled);
    target=instance;
    LOG("%s OpenXR layer ready",shell_process?"VrShell":overlay_enabled?"Game":"IOBT");
    return r;
}

__attribute__((visibility("default")))
XrResult XRAPI_CALL xrNegotiateLoaderApiLayerInterface(const XrNegotiateLoaderInfo *loader,
        const char *name,XrNegotiateApiLayerRequest *request) {
    if(!loader || !request || !name || strcmp(name,"XR_APILAYER_LOCAL_q3depth") ||
       loader->structType!=XR_LOADER_INTERFACE_STRUCT_LOADER_INFO ||
       loader->structSize<sizeof(*loader) || loader->minInterfaceVersion>1 ||
       loader->maxInterfaceVersion<1 || loader->maxApiVersion<XR_MAKE_VERSION(1,0,0) ||
       request->structType!=XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST ||
       request->structSize<sizeof(*request)) return XR_ERROR_INITIALIZATION_FAILED;
    request->layerInterfaceVersion=1;
    request->layerApiVersion=loader->maxApiVersion<XR_CURRENT_API_VERSION ?
        loader->maxApiVersion:XR_CURRENT_API_VERSION;
    request->getInstanceProcAddr=get_proc;
    request->createApiLayerInstance=create_layer_instance;
    LOG("OpenXR layer negotiation OK (Q3Depth 0.3.12)");
    return XR_SUCCESS;
}
