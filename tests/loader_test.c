/* Host test. Only the layer under test talks to the simulated runtime. */
#include <openxr/openxr_loader_negotiation.h>
#include <openxr/q3_body.h>
#include "depth_mask.h"
#include "depth_time.h"
#include "depth_vk.h"
#include "depth_gl.h"
#include "soft_vk.h"
#include "scene_vk.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

extern XRAPI_ATTR XrResult XRAPI_CALL xrNegotiateLoaderApiLayerInterface(
    const XrNegotiateLoaderInfo *, const char *, XrNegotiateApiLayerRequest *);

#define NAME "XR_APILAYER_LOCAL_q3depth"
#define CHECK(expr) do { if (!(expr)) { fprintf(stderr,"loader_test:%d: %s\n", __LINE__, #expr); exit(1); } } while (0)
#define OK(call) CHECK((call) == XR_SUCCESS)
#define HANDLE(t,n) ((t)(uintptr_t)(n))
#define INSTANCE HANDLE(XrInstance,1)
#define SESSION HANDLE(XrSession,2)
#define SPACE HANDLE(XrSpace,3)
#define PASSTHROUGH HANDLE(XrPassthroughFB,4)
#define LAYER HANDLE(XrPassthroughLayerFB,5)
#define BODY HANDLE(XrBodyTrackerFB,6)
#define RECONSTRUCTION HANDLE(XrPassthroughLayerFB,7)
#define PROVIDER HANDLE(XrEnvironmentDepthProviderMETA,8)
#define SWAPCHAIN HANDLE(XrEnvironmentDepthSwapchainMETA,9)
#define APP_SPACE HANDLE(XrSpace,10)

static char lastSubmission[512], lastIOBT[256];
static int submissionReports;
int __android_log_print(int priority, const char *tag, const char *fmt, ...) {
    (void)priority;
    va_list args;
    va_start(args,fmt);
    if (strstr(fmt,"IOBT state=")) {
        va_list copy;
        va_copy(copy,args);
        vsnprintf(lastIOBT,sizeof(lastIOBT),fmt,copy);
        va_end(copy);
    }
    if (strstr(fmt,"Depth mask submitted, pixels ")) {
        va_list copy;
        va_copy(copy,args);
        vsnprintf(lastSubmission,sizeof(lastSubmission),fmt,copy);
        va_end(copy);
        ++submissionReports;
    }
    fprintf(stderr,"%s: ",tag);
    int n = vfprintf(stderr,fmt,args);
    va_end(args);
    fputc('\n',stderr);
    return n;
}
static const char *mode="auto";
static const char *rows="";
static const char *iobt="";
static int isShell=1;
int q3_test_shell(void) { return isShell; }
int __system_property_get(const char *name, char *out) {
    CHECK(strcmp(name,"debug.q3depth.edge"));
    strcpy(out, !strcmp(name,"debug.q3depth.mode") ? mode :
                !strcmp(name,"debug.q3depth.iobt") ? iobt :
                !strcmp(name,"debug.q3depth.rows") ? rows : "");
    return (int)strlen(out);
}

static int nextCalls, ended, active, updates, sessionDestroyed, instanceDestroyed;
static int running, resumed, projectedLive, ptSerial;
enum { MESH_SLOTS=2 };
static int attachedCount, projectedCreated;
static uint32_t layerLimit=16;
static XrPassthroughFB livePt;
static int depthEnabled, expectDepthTest, depthLive, depthStarted, depthCalls, swapchainLive;
static int failIndices, removalCalls, removalEnabled, vkLive, vkReads, readFailure;
static struct {
    int64_t format;
    int live, reads, renders, softLive, failures;
} gl;
static int advertiseDepth, rejectExtensions, rejectDepthLayer, noCapability, badLocation;
static int noDepthTest,softTest,rejectAlpha,explicitAlpha;
enum { SOURCE_NONE, SOURCE_ACTIVE, SOURCE_REJECT_EXT, SOURCE_REJECT_CREATE, SOURCE_REJECT_LOCATE,
       SOURCE_REJECT_ALPHA, SOURCE_APP };
static struct {
    int mode, enabled, createRequests, plainCreates, locateRequests, plainLocates;
    unsigned controller, inactive;
} handSource;
static int allowPad,showMenu,quadOnly,expectHold,expectSeed, prefetches, finishes, handShift;
static int inFrame, acquireAttempts, frameReads, gotImage, spaceLocations;
static int bodyLive, bodySamples, mrLive, expectMR, expectSides;
static int bodyCap=1, fidelityCap=1, bodyArms;
static int providersCreated, providersDestroyed, chainsCreated, chainsDestroyed;
static int starts, stops, initErrors;
static int failStop, failRelease;
static enum { INIT_OK, FAIL_CHAIN, FAIL_START, FAIL_READER } failInit;
static XrResult depthResult, frameResult;
static XrTime acquireTime;
static struct {
    PFN_xrWaitFrame wait;
    PFN_xrPollEvent reset;
    XrTime predicted, recenter, age;
    int pipeline, queued, early, appTimestamp;
    int transforms, moved, reject, fallback, extra;
} home;
static XrSpace acquireSpace=SPACE;
static uint32_t acquiredIndex;
static int badIndex;
static PFN_xrBeginFrame beginFrame;
static PFN_xrEndFrame endFrame;
static const Q3VkBinding binding={
    .type=XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR,
    .instance=HANDLE(void *,100), .physicalDevice=HANDLE(void *,101), .device=HANDLE(void *,102),
    .queueFamilyIndex=2, .queueIndex=1
};
static const Q3GlBinding glBinding={
    .type=XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR,
    .display=HANDLE(void *,201),.config=HANDLE(void *,202),.context=HANDLE(void *,203)
};
static void setMockImage(Q3VkImage *image,uint32_t id) {
    CHECK(!image->next);
    if (gl.format) {
        CHECK(image->type==XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR);
        // The arm64 OpenGL ES ABI places up to four padding bytes after
        // the GLuint. A runtime may overwrite them with arbitrary data.
        image->image=UINT64_C(0xabcdef0000000000)|id;
    } else {
        CHECK(image->type==XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR);
        image->image=id;
    }
}
static XrSessionState state;
static XrPassthroughStateChangedFlagsFB cameraEvent;
static int emptyKeepsLayer;
static XrTime displayTime = 1000000000;
static XrCompositionLayerProjection projection = {
    .type=XR_TYPE_COMPOSITION_LAYER_PROJECTION, .space=SPACE,
};
static XrCompositionLayerPassthroughFB reconstruction = {
    .type=XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB,
};
// Opaque app projection and a floating menu closer than the palm.
static XrCompositionLayerQuad menu={
    .type=XR_TYPE_COMPOSITION_LAYER_QUAD,.space=SPACE,
    .eyeVisibility=XR_EYE_VISIBILITY_BOTH,.pose={{0,0,0,1},{0,0,-.25f}},.size={.75f,.50f},
    .subImage={.swapchain=HANDLE(XrSwapchain,77),.imageRect.extent={256,128}}
};
static const char *extensions[] = {
    "XR_FB_passthrough","XR_FB_triangle_mesh","XR_EXT_hand_tracking","XR_FB_body_tracking",
    "XR_KHR_vulkan_enable","XR_META_environment_depth","XR_FB_composition_layer_depth_test",
    "XR_KHR_composition_layer_depth","XR_FB_composition_layer_alpha_blend",
    XR_EXT_HAND_TRACKING_DATA_SOURCE_EXTENSION_NAME
};
/* IOBT cases start with a caller-selected extension list. Keep the
 * original mocks' exact negotiation checks for all previous scenarios. */
static struct {
    const XrInstanceCreateInfo *original;
    int game, noHands, noBody, noFidelity, rejectFidelity, additions, appBody, rejectBlend;
    int creates, destroys, failCreate, high, low, inactive, invalid, failLocate, stale, failHigh, failDestroy;
    float confidence;
    uint32_t jointCount;
    XrBodyTrackingFidelityMETA reported;
    const XrFrameEndInfo *emptyFrame;
} io;
static XrResult fakeEnumerateInstanceExtensionProperties(const char *layer, uint32_t cap,
        uint32_t *count, XrExtensionProperties *props) {
    CHECK(!layer && advertiseDepth && count);
    if (io.original) {
        const char *names[11];
        *count=0;
        for (unsigned i=0;i<9;i++) {
            if ((i==2 && io.noHands) || (i==3 && io.noBody)) continue;
            names[(*count)++]=extensions[i];
        }
        if (!io.noFidelity) names[(*count)++]=XR_META_BODY_TRACKING_FIDELITY_EXTENSION_NAME;
        if (io.appBody) names[(*count)++]="XR_META_body_tracking_full_body";
        if (!cap) return XR_SUCCESS;
        if (cap<*count) return XR_ERROR_SIZE_INSUFFICIENT;
        for (unsigned i=0;i<*count;i++) {
            CHECK(props && props[i].type==XR_TYPE_EXTENSION_PROPERTIES);
            strcpy(props[i].extensionName,names[i]);
            props[i].extensionVersion=1;
        }
        return XR_SUCCESS;
    }
    *count=(softTest?9:8)-noDepthTest+!!handSource.mode;
    if (!cap) return XR_SUCCESS;
    if (cap<*count) return XR_ERROR_SIZE_INSUFFICIENT;
    CHECK(props);
    for (uint32_t i=0;i<*count;i++) {
        CHECK(props[i].type==XR_TYPE_EXTENSION_PROPERTIES);
        unsigned index=i;
        if (index>=6 && noDepthTest) ++index;
        if (index>=7 && !softTest) ++index;
        strcpy(props[i].extensionName,extensions[index]);
        props[i].extensionVersion=1;
    }
    return XR_SUCCESS;
}
static XrResult nextCreate(const XrInstanceCreateInfo *ci, const XrApiLayerCreateInfo *ai, XrInstance *instance) {
    CHECK(ci && ai && ai->nextInfo == NULL);
    explicitAlpha=0;
    handSource.enabled=0;
    for (unsigned i=0;i<ci->enabledExtensionCount;i++) {
        if (!strcmp(ci->enabledExtensionNames[i],XR_FB_COMPOSITION_LAYER_ALPHA_BLEND_EXTENSION_NAME))
            explicitAlpha=1;
        if (!strcmp(ci->enabledExtensionNames[i],XR_EXT_HAND_TRACKING_DATA_SOURCE_EXTENSION_NAME))
            handSource.enabled=1;
    }
    if (io.original) {
        uint32_t n=io.original->enabledExtensionCount;
        if (io.game) {
            CHECK(n==(gl.format?2u:1u) && ci->enabledExtensionCount==n+6+io.additions);
            for (unsigned i=0;i<n;i++) CHECK(!strcmp(ci->enabledExtensionNames[i],io.original->enabledExtensionNames[i]));
            const unsigned required[]={5,0,1,2,6,8,3};
            for (unsigned i=0;i<6u+!io.noBody;i++)
                CHECK(!strcmp(ci->enabledExtensionNames[i+n],extensions[required[i]]));
            if (!io.noBody)
                CHECK(!strcmp(ci->enabledExtensionNames[n+7],XR_META_BODY_TRACKING_FIDELITY_EXTENSION_NAME));
            ++nextCalls;
            *instance=INSTANCE;
            return XR_SUCCESS;
        }
        if (io.rejectBlend && ci->enabledExtensionCount>n &&
            !strcmp(ci->enabledExtensionNames[n],XR_FB_COMPOSITION_LAYER_ALPHA_BLEND_EXTENSION_NAME)) {
            ++nextCalls;
            return XR_ERROR_EXTENSION_NOT_PRESENT;
        }
        CHECK(ci && ci->type==XR_TYPE_INSTANCE_CREATE_INFO && ci->enabledExtensionCount==n+io.additions);
        for (uint32_t i=0;i<n;i++) CHECK(!strcmp(ci->enabledExtensionNames[i],io.original->enabledExtensionNames[i]));
        if (io.additions) CHECK(!strcmp(ci->enabledExtensionNames[n],XR_FB_BODY_TRACKING_EXTENSION_NAME));
        if (io.additions==2) CHECK(!strcmp(ci->enabledExtensionNames[n+1],XR_META_BODY_TRACKING_FIDELITY_EXTENSION_NAME));
        ++nextCalls;
        if (io.rejectFidelity) {
            CHECK(io.additions==2);
            io.rejectFidelity=0;
            io.additions=isShell?1:0;
            return XR_ERROR_EXTENSION_NOT_PRESENT;
        }
        *instance=INSTANCE;
        return XR_SUCCESS;
    }
    if (handSource.mode==SOURCE_REJECT_ALPHA && explicitAlpha) {
        ++nextCalls;
        return XR_ERROR_EXTENSION_NOT_PRESENT;
    }
    unsigned expected=depthEnabled?(softTest?(rejectAlpha==2?8u:9u):8u)-noDepthTest:5u;
    if (rejectExtensions && !explicitAlpha && ci->enabledExtensionCount>5) --expected;
    if (handSource.mode==SOURCE_REJECT_ALPHA) expected=8;
    CHECK(ci->type==XR_TYPE_INSTANCE_CREATE_INFO && ci->enabledExtensionCount==expected+handSource.enabled);
    for (unsigned i=0;i<ci->enabledExtensionCount;i++) {
        // The application's original source entry precedes optional alpha.
        unsigned index=i;
        if (!softTest) {
            if (index>=6 && noDepthTest) ++index;
            if (index>=7) ++index;
        }
        if (handSource.enabled && (handSource.mode==SOURCE_APP || !explicitAlpha)) {
            if (i==8) index=9;
            if (i==9) index=8;
        }
        CHECK(!strcmp(ci->enabledExtensionNames[i],extensions[index]));
    }
    ++nextCalls;
    if (handSource.enabled && handSource.mode==SOURCE_REJECT_EXT) return XR_ERROR_EXTENSION_NOT_PRESENT;
    if (rejectAlpha==1) {
        rejectAlpha=2;
        return XR_ERROR_EXTENSION_NOT_PRESENT;
    }
    if (rejectExtensions) {
        CHECK(advertiseDepth && depthEnabled);
        if (!explicitAlpha) rejectExtensions=depthEnabled=0;
        return XR_ERROR_EXTENSION_NOT_PRESENT;
    }
    *instance=INSTANCE;
    return XR_SUCCESS;
}
static XrResult fakeDestroyInstance(XrInstance instance) {
    CHECK(instance==INSTANCE && sessionDestroyed);
    instanceDestroyed++;
    return XR_SUCCESS;
}
static XrResult fakeGetSystemProperties(XrInstance i, XrSystemId id, XrSystemProperties *p) {
    CHECK(i==INSTANCE && id==42);
    p->systemId=id;
    p->graphicsProperties.maxLayerCount=layerLimit;
    XrSystemBodyTrackingPropertiesFB *body=p->next;
    if (body && body->type==XR_TYPE_SYSTEM_BODY_TRACKING_PROPERTIES_FB) {
        body->supportsBodyTracking=bodyCap;
        XrSystemPropertiesBodyTrackingFidelityMETA *fidelity=body->next;
        if (fidelity) {
            CHECK(fidelity->type==XR_TYPE_SYSTEM_PROPERTIES_BODY_TRACKING_FIDELITY_META);
            fidelity->supportsBodyTrackingFidelity=fidelityCap;
        }
        return XR_SUCCESS;
    }
    if (depthEnabled) {
        XrSystemEnvironmentDepthPropertiesMETA *env=p->next;
        CHECK(env && env->type==XR_TYPE_SYSTEM_ENVIRONMENT_DEPTH_PROPERTIES_META);
        env->supportsEnvironmentDepth=!noCapability;
        env->supportsHandRemoval=XR_TRUE;
        XrSystemPassthroughProperties2FB *pt=env->next;
        if (gl.format==0x8c43 && pt) {
            CHECK(!noDepthTest);
            noDepthTest=1;
            return XR_ERROR_VALIDATION_FAILURE;
        }
        if (noDepthTest) {
            CHECK(!pt);
            return XR_SUCCESS;
        }
        CHECK(pt && pt->type==XR_TYPE_SYSTEM_PASSTHROUGH_PROPERTIES2_FB);
        pt->capabilities=XR_PASSTHROUGH_CAPABILITY_BIT_FB | XR_PASSTHROUGH_CAPABILITY_LAYER_DEPTH_BIT_FB;
    }
    return XR_SUCCESS;
}
static XrResult fakeCreateSession(XrInstance i, const XrSessionCreateInfo *ci, XrSession *out) {
    CHECK(i==INSTANCE && ci->systemId==42);
    *out=SESSION;
    return XR_SUCCESS;
}
static XrResult fakeDestroySession(XrSession s) {
    CHECK(s==SESSION && !inFrame && !livePt && !depthLive && !swapchainLive && !vkLive && !bodyLive);
    CHECK(!gl.live && !gl.softLive);
    sessionDestroyed++;
    return XR_SUCCESS;
}
static XrResult fakePollEvent(XrInstance i, XrEventDataBuffer *buffer) {
    CHECK(i==INSTANCE);
    if (home.recenter) {
        XrEventDataReferenceSpaceChangePending ev={
            .type=XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING,.session=SESSION,
            .referenceSpaceType=XR_REFERENCE_SPACE_TYPE_LOCAL,.changeTime=home.recenter
        };
        memcpy(buffer,&ev,sizeof(ev));
        return XR_SUCCESS;
    }
    if (cameraEvent) {
        XrEventDataPassthroughStateChangedFB pt={.type=XR_TYPE_EVENT_DATA_PASSTHROUGH_STATE_CHANGED_FB,
            .flags=cameraEvent};
        memcpy(buffer,&pt,sizeof(pt));
        return XR_SUCCESS;
    }
    XrEventDataSessionStateChanged event = {
        .type=XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED, .session=SESSION,
        .state=state, .time=displayTime
    };
    memcpy(buffer,&event,sizeof(event));
    return XR_SUCCESS;
}
static XrResult fakeCreateReferenceSpace(XrSession s, const XrReferenceSpaceCreateInfo *ci, XrSpace *out) {
    CHECK(s==SESSION && ci->type==XR_TYPE_REFERENCE_SPACE_CREATE_INFO);
    *out=SPACE;
    return XR_SUCCESS;
}
static XrResult fakeDestroySpace(XrSpace space) {
    CHECK(space==SPACE);
    return XR_SUCCESS;
}
static XrResult fakeLocateSpace(XrSpace space, XrSpace base, XrTime t, XrSpaceLocation *out) {
    CHECK((space==APP_SPACE || space==SPACE) && base==SPACE && t==displayTime);
    CHECK(out && out->type==XR_TYPE_SPACE_LOCATION);
    out->locationFlags=XR_SPACE_LOCATION_POSITION_VALID_BIT;
    if (!badLocation) out->locationFlags|=XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
    out->pose=(XrPosef){{0,0,0,1},{space==APP_SPACE ? -1.f : 0.f,0,0}};
    ++spaceLocations;
    return XR_SUCCESS;
}
static XrResult fakeCreatePassthroughFB(XrSession s, const XrPassthroughCreateInfoFB *ci, XrPassthroughFB *out) {
    /* The runtime has one slot. Shell must be able to reclaim it immediately. */
    CHECK(s==SESSION && !livePt && ci->type==XR_TYPE_PASSTHROUGH_CREATE_INFO_FB);
    *out=livePt=ptSerial ? HANDLE(XrPassthroughFB,200+ptSerial) : PASSTHROUGH;
    ++ptSerial;
    running=!!(ci->flags & XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB);
    return XR_SUCCESS;
}
static XrResult fakePassthroughStartFB(XrPassthroughFB pt) {
    CHECK(pt && pt==livePt);
    running=1;
    return XR_SUCCESS;
}
static XrResult fakePassthroughPauseFB(XrPassthroughFB pt) {
    CHECK(pt && pt==livePt);
    running=0;
    return XR_SUCCESS;
}
static XrResult fakeDestroyPassthroughFB(XrPassthroughFB pt) {
    CHECK(pt && pt==livePt && !mrLive && !projectedLive);
    livePt=XR_NULL_HANDLE;
    running=0;
    return XR_SUCCESS;
}
static XrResult fakeCreatePassthroughLayerFB(XrSession s, const XrPassthroughLayerCreateInfoFB *ci,
                                              XrPassthroughLayerFB *out) {
    CHECK(s==SESSION && livePt && ci->passthrough==livePt);
    if (ci->purpose==XR_PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB) {
        CHECK(!mrLive && (ci->flags & XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB));
        mrLive=1;
        *out=RECONSTRUCTION;
        return XR_SUCCESS;
    }
    CHECK(!projectedLive && ci->purpose==XR_PASSTHROUGH_LAYER_PURPOSE_PROJECTED_FB);
    if (rejectDepthLayer==1) {
        CHECK(ci->flags & XR_PASSTHROUGH_LAYER_DEPTH_BIT_FB);
        rejectDepthLayer=2;
        return XR_ERROR_FEATURE_UNSUPPORTED;
    }
    CHECK(!!(ci->flags & XR_PASSTHROUGH_LAYER_DEPTH_BIT_FB)==(!rejectDepthLayer && !noDepthTest));
    CHECK(!ci->next && !attachedCount);
    projectedCreated++;
    projectedLive=1;
    resumed=!!(ci->flags & XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB);
    *out=LAYER;
    return XR_SUCCESS;
}
static XrResult fakePassthroughLayerResumeFB(XrPassthroughLayerFB layer) {
    CHECK(layer==LAYER);
    CHECK(attachedCount==!!(expectSides&1)+!!(expectSides&2));
    resumed=1;
    return XR_SUCCESS;
}
static XrResult fakePassthroughLayerPauseFB(XrPassthroughLayerFB layer) {
    CHECK(layer==LAYER);
    resumed=0;
    return XR_SUCCESS;
}
static XrResult fakeDestroyPassthroughLayerFB(XrPassthroughLayerFB layer) {
    if (layer==RECONSTRUCTION) {
        CHECK(mrLive);
        mrLive=0;
        return XR_SUCCESS;
    }
    CHECK(projectedLive && layer==LAYER && !attachedCount);
    projectedLive=resumed=0;
    return XR_SUCCESS;
}
static XrResult fakeCreateEnvironmentDepthProviderMETA(XrSession s,
        const XrEnvironmentDepthProviderCreateInfoMETA *ci, XrEnvironmentDepthProviderMETA *out) {
    CHECK(depthEnabled && !depthLive && s==SESSION && ci->type==XR_TYPE_ENVIRONMENT_DEPTH_PROVIDER_CREATE_INFO_META);
    *out=PROVIDER;
    CHECK(ci->createFlags==0);
    ++providersCreated;
    removalEnabled=0;
    depthLive=1;
    return XR_SUCCESS;
}
static XrResult fakeStartEnvironmentDepthProviderMETA(XrEnvironmentDepthProviderMETA provider) {
    CHECK(provider==PROVIDER && depthLive && !depthStarted);
    if (failInit==FAIL_START) {
        ++initErrors;
        return XR_ERROR_RUNTIME_FAILURE;
    }
    ++starts;
    depthStarted=1;
    return XR_SUCCESS;
}
static XrResult fakeStopEnvironmentDepthProviderMETA(XrEnvironmentDepthProviderMETA provider) {
    CHECK(provider==PROVIDER && depthLive && depthStarted);
    if (failStop) { failStop=0; return XR_ERROR_RUNTIME_FAILURE; }
    ++stops;
    depthStarted=0;
    return XR_SUCCESS;
}
static XrResult fakeDestroyEnvironmentDepthProviderMETA(XrEnvironmentDepthProviderMETA provider) {
    CHECK(provider==PROVIDER && depthLive && !depthStarted && !swapchainLive);
    ++providersDestroyed;
    depthLive=0;
    return XR_SUCCESS;
}
static XrResult fakeSetEnvironmentDepthHandRemovalMETA(XrEnvironmentDepthProviderMETA provider,
        const XrEnvironmentDepthHandRemovalSetInfoMETA *info) {
    CHECK(provider==PROVIDER && depthLive && info->type==XR_TYPE_ENVIRONMENT_DEPTH_HAND_REMOVAL_SET_INFO_META);
    ++removalCalls;
    removalEnabled=info->enabled;
    return XR_SUCCESS;
}
enum { WIDTH=128, HEIGHT=128, IMAGES=3 };
static const float nearZ=.1f, farZ=5.f;
static XrResult fakeCreateEnvironmentDepthSwapchainMETA(XrEnvironmentDepthProviderMETA p,
        const XrEnvironmentDepthSwapchainCreateInfoMETA *ci, XrEnvironmentDepthSwapchainMETA *out) {
    CHECK(depthLive && p==PROVIDER && !swapchainLive);
    CHECK(ci->type==XR_TYPE_ENVIRONMENT_DEPTH_SWAPCHAIN_CREATE_INFO_META && !ci->createFlags);
    if (failInit==FAIL_CHAIN) {
        ++initErrors;
        return XR_ERROR_LIMIT_REACHED;
    }
    *out=SWAPCHAIN;
    ++chainsCreated;
    swapchainLive=1;
    return XR_SUCCESS;
}
static XrResult fakeDestroyEnvironmentDepthSwapchainMETA(XrEnvironmentDepthSwapchainMETA sc) {
    CHECK(sc==SWAPCHAIN && swapchainLive && !vkLive && !gl.live);
    CHECK(!inFrame || !gotImage);
    if (failRelease) { failRelease=0; return XR_ERROR_RUNTIME_FAILURE; }
    ++chainsDestroyed;
    swapchainLive=0;
    return XR_SUCCESS;
}
static XrResult fakeGetEnvironmentDepthSwapchainStateMETA(XrEnvironmentDepthSwapchainMETA sc,
        XrEnvironmentDepthSwapchainStateMETA *out) {
    CHECK(sc==SWAPCHAIN && swapchainLive && out->type==XR_TYPE_ENVIRONMENT_DEPTH_SWAPCHAIN_STATE_META);
    out->width=WIDTH;
    out->height=HEIGHT;
    return XR_SUCCESS;
}
static XrResult fakeEnumerateEnvironmentDepthSwapchainImagesMETA(XrEnvironmentDepthSwapchainMETA sc,
        uint32_t capacity, uint32_t *count, XrSwapchainImageBaseHeader *images) {
    CHECK(sc==SWAPCHAIN && swapchainLive && count);
    *count=IMAGES;
    if (!capacity) return XR_SUCCESS;
    if (capacity<IMAGES) return XR_ERROR_SIZE_INSUFFICIENT;
    CHECK(images);
    Q3VkImage *out=(Q3VkImage *)images;
    for (unsigned i=0;i<IMAGES;++i) setMockImage(out+i,500+i+10*chainsCreated);
    return XR_SUCCESS;
}
static XrResult fakeWaitFrame(XrSession s,const XrFrameWaitInfo *info,XrFrameState *frame) {
    CHECK(s==SESSION && info->type==XR_TYPE_FRAME_WAIT_INFO && frame->type==XR_TYPE_FRAME_STATE);
    frame->shouldRender=XR_TRUE;
    frame->predictedDisplayTime=home.predicted;
    return XR_SUCCESS;
}
static void waitForTime(XrTime time) {
    XrFrameWaitInfo info={.type=XR_TYPE_FRAME_WAIT_INFO};
    XrFrameState frame={.type=XR_TYPE_FRAME_STATE};
    home.predicted=time;
    OK(home.wait(SESSION,&info,&frame));
    CHECK(frame.predictedDisplayTime==time && frame.shouldRender);
}
static XrResult fakeBeginFrame(XrSession s, const XrFrameBeginInfo *info) {
    CHECK(s==SESSION && !inFrame && info->type==XR_TYPE_FRAME_BEGIN_INFO);
    inFrame=1;
    frameReads=acquireAttempts=gotImage=0;
    // Simulate WaitFrame(N+1) completing before the call to BeginFrame(N) returns.
    if (home.pipeline) {
        waitForTime(displayTime+11111111);
        home.queued=1;
    }
    return XR_SUCCESS;
}
static float eyeX(int eye) { return eye ? .031f : -.031f; }
static XrResult fakeAcquireEnvironmentDepthImageMETA(XrEnvironmentDepthProviderMETA provider,
        const XrEnvironmentDepthImageAcquireInfoMETA *info, XrEnvironmentDepthImageMETA *image) {
    CHECK(provider==PROVIDER && depthStarted && swapchainLive && inFrame);
    CHECK(++acquireAttempts==1); /* Includes positive NOT_AVAILABLE and failed acquires. */
    CHECK(info->space==acquireSpace && info->displayTime==acquireTime);
    CHECK(info->type==XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_ACQUIRE_INFO_META && image->type==XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_META);
    for (int eye=0;eye<2;++eye) CHECK(image->views[eye].type==XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_VIEW_META);
    ++depthCalls;
    if (home.age) {
        Q3DepthTimestamp *stamp=(Q3DepthTimestamp *)image->next;
        CHECK(stamp && stamp->type==Q3_CAPTURE_TYPE && !stamp->next && !stamp->captureTime);
        if (depthResult==XR_SUCCESS) stamp->captureTime=acquireTime-home.age;
    }
    if (depthResult!=XR_SUCCESS) return depthResult; /* Leave output unchanged. */
    image->swapchainIndex=acquiredIndex=badIndex ? IMAGES : (uint32_t)(depthCalls%IMAGES);
    image->nearZ=nearZ;
    image->farZ=farZ;
    for (int eye=0;eye<2;++eye) {
        image->views[eye].fov=(XrFovf){-.78539816f,.78539816f,.78539816f,-.78539816f};
        float shift=acquireSpace==APP_SPACE ? 1.f : 0.f;
        image->views[eye].pose=(XrPosef){{0,0,0,1},{eyeX(eye)+shift,0,0}};
    }
    gotImage=1;
    return XR_SUCCESS;
}

/* Only GPU access is mocked. The actual depth mask code sees D16_UNORM
 * textures rendered by two pinhole cameras with a 62 mm stereo baseline.
 * The tracked joints never change, including frames with no near pixels. */
static uint32_t pixels[2*WIDTH*HEIGHT];
static float sceneZ, sceneHalfWidth;
static int expectLeftDirection, expectDiagonal, missingEye;
static uint32_t d16(float distance) {
    float d=farZ*(distance-nearZ)/((farZ-nearZ)*distance);
    return (uint32_t)(65535.f*d+.5f);
}
static void scene(int sides, float z, float halfWidth) {
    expectLeftDirection=expectDiagonal=missingEye=0;
    sceneZ=z;
    sceneHalfWidth=halfWidth;
    for (int eye=0;eye<2;eye++) for (int y=0;y<HEIGHT;y++) for (int x=0;x<WIDTH;x++) {
        float wx=eyeX(eye)+((x+.5f)*2.f/WIDTH-1.f)*z;
        float wy=(1.f-(y+.5f)*2.f/HEIGHT)*z;
        int near=(((sides&1) && fabsf(wx+.14f)<halfWidth) ||
                  ((sides&2) && fabsf(wx-.14f)<halfWidth)) && fabsf(wy)<.046f;
        pixels[(eye*HEIGHT+y)*WIDTH+x]=near ? d16(z) : y<HEIGHT/2 ? 65535u : d16(2.f);
    }
}
/* Each eye sees its own hand only. Give each palm an off-centre, outward
 * pointing fingertip, with opposite vertical directions on the two hands.
 * The broad palm and narrow finger stay within the same tracked volume
 * even when read upside down, so a bad row order still submits a layer. */
static void directionalScene(int bottomFirst) {
    sceneZ=.4f;
    sceneHalfWidth=.035f;
    for (int i=0;i<2*WIDTH*HEIGHT;i++) pixels[i]=65535u;
    for (int eye=0;eye<2;eye++) {
        int center=eye?81:46, outward=eye?1:-1;
        for (int h=0;h<8;h++) {
            int y=eye ? 61-h : 66+h;
            int row=bottomFirst ? y : HEIGHT-1-y;
            for (int dx=-5;dx<=5;dx++) {
                if (h>=4 && (dx<1 || dx>3)) continue;
                pixels[(eye*HEIGHT+row)*WIDTH+center+outward*dx]=d16(sceneZ);
            }
        }
    }
}
/* A one-texel staircase with an opposing slope in each eye. Check the
 * source stays unchanged while the missing eye is reprojected. */
static void diagonalScene(void) {
    scene(0,.4f,.042f);
    expectDiagonal=1;
    for (int eye=0;eye<2;eye++) {
        int center=eye?81:46, sign=eye?1:-1;
        for (int h=0;h<12;h++) for (int x=-4;x<=4;x++) {
            int col=center+sign*(x+h/2-3);
            pixels[(eye*HEIGHT+58+h)*WIDTH+col]=d16(sceneZ);
        }
    }
}
int q3_vk_open(const Q3VkBinding *b, const Q3VkImage *images, uint32_t n, uint32_t w, uint32_t h) {
    CHECK(!gl.format && !vkLive && swapchainLive && n==IMAGES && w==WIDTH && h==HEIGHT);
    CHECK(b->instance==binding.instance && b->physicalDevice==binding.physicalDevice && b->device==binding.device);
    CHECK(b->queueFamilyIndex==binding.queueFamilyIndex && b->queueIndex==binding.queueIndex);
    for (uint32_t i=0;i<n;i++) {
        CHECK(images[i].type==XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR);
        CHECK(images[i].image==500+i+10*chainsCreated);
    }
    if (failInit==FAIL_READER) {
        ++initErrors;
        return 0;
    }
    return vkLive=1;
}
const uint32_t *q3_vk_read(uint32_t index) {
    CHECK(vkLive && inFrame && gotImage && depthStarted && swapchainLive);
    CHECK(index==acquiredIndex && index<IMAGES && ++frameReads==1);
    ++vkReads;
    return readFailure ? NULL : pixels;
}
static int prefetchedAt, prefetchedIndex;
int q3_vk_prefetch(uint32_t index) {
    CHECK(index==acquiredIndex && vkLive && inFrame && gotImage);
    CHECK(!frameReads && !removalEnabled);
    prefetchedAt=ended;
    prefetchedIndex=(int)index;
    ++prefetches;
    return 1;
}
const uint32_t *q3_vk_finish(uint32_t index) {
    CHECK(prefetchedAt==ended && prefetchedIndex==(int)index && vkLive);
    ++finishes;
    return q3_vk_read(index);
}
int q3_vk_failed(void) { return readFailure==2; }
void q3_vk_close(void) { vkLive=0; }
int q3_gl_open(const Q3GlBinding *b,const Q3VkImage *images,uint32_t n,uint32_t w,uint32_t h) {
    CHECK(gl.format && !gl.live && !vkLive && swapchainLive && n==IMAGES && w==WIDTH && h==HEIGHT);
    CHECK(b->type==glBinding.type && b->display==glBinding.display && b->config==glBinding.config);
    CHECK(!b->next && b->context==glBinding.context);
    for (uint32_t i=0;i<n;i++) {
        CHECK(images[i].type==XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR);
        CHECK(images[i].image==500+i+10*chainsCreated);
    }
    return gl.live=1;
}
const uint32_t *q3_gl_read(uint32_t index) {
    CHECK(gl.live && !vkLive && inFrame && gotImage && depthStarted && swapchainLive);
    CHECK(index==acquiredIndex && index<IMAGES && ++frameReads==1);
    ++gl.reads;
    return readFailure ? NULL : pixels;
}
int q3_gl_current(void) { return gl.live && readFailure!=3; }
int q3_gl_failed(void) {
    CHECK(gl.live && readFailure);
    ++gl.failures;
    return readFailure==2;
}
void q3_gl_close(void) { gl.live=0; }
#include "soft_mock.inc"

static XrResult fakeCreateBodyTrackerFB(XrSession s, const XrBodyTrackerCreateInfoFB *ci, XrBodyTrackerFB *out) {
    CHECK(!bodyLive && s==SESSION && ci->type==XR_TYPE_BODY_TRACKER_CREATE_INFO_FB);
    ++io.creates;
    if (io.failCreate) return XR_ERROR_RUNTIME_FAILURE;
    if (io.original && ci->bodyJointSet==XR_BODY_JOINT_SET_FULL_BODY_META)
        io.jointCount=XR_FULL_BODY_JOINT_COUNT_META;
    else {
        CHECK(ci->bodyJointSet==XR_BODY_JOINT_SET_DEFAULT_FB);
        io.jointCount=XR_BODY_JOINT_COUNT_FB;
    }
    *out=BODY;
    bodyLive=1;
    return XR_SUCCESS;
}
static XrResult fakeDestroyBodyTrackerFB(XrBodyTrackerFB body) {
    CHECK(bodyLive && body==BODY);
    if (io.failDestroy) return XR_ERROR_RUNTIME_FAILURE;
    bodyLive=0;
    ++io.destroys;
    return XR_SUCCESS;
}
static XrResult fakeRequestBodyTrackingFidelityMETA(XrBodyTrackerFB body,XrBodyTrackingFidelityMETA value) {
    CHECK(bodyLive && body==BODY && io.original && !io.noFidelity && fidelityCap);
    if (value==XR_BODY_TRACKING_FIDELITY_HIGH_META) {
        CHECK(state==XR_SESSION_STATE_FOCUSED && !strcmp(mode,"depth"));
        ++io.high;
        if (io.failHigh) return XR_ERROR_RUNTIME_FAILURE;
    } else {
        CHECK(value==XR_BODY_TRACKING_FIDELITY_LOW_META);
        ++io.low;
    }
    return XR_SUCCESS;
}
static XrResult fakeLocateBodyJointsFB(XrBodyTrackerFB body, const XrBodyJointsLocateInfoFB *info,
                                       XrBodyJointLocationsFB *out) {
    CHECK(bodyLive && body==BODY && info->time==displayTime && info->baseSpace==SPACE);
    CHECK(out->jointCount==io.jointCount && out->jointLocations);
    CHECK(info->type==XR_TYPE_BODY_JOINTS_LOCATE_INFO_FB && out->type==XR_TYPE_BODY_JOINT_LOCATIONS_FB);
    ++bodySamples;
    if (io.failLocate) return XR_ERROR_RUNTIME_FAILURE;
    if (out->next) {
        XrBodyTrackingFidelityStatusMETA *status=out->next;
        CHECK(status->type==XR_TYPE_BODY_TRACKING_FIDELITY_STATUS_META);
        CHECK(io.original && !io.noFidelity && fidelityCap);
        status->fidelity=io.reported;
    } else CHECK(!io.original || (io.additions<2 && !io.appBody) || !fidelityCap);
    out->isActive=!io.inactive;
    out->confidence=io.original ? io.confidence : .9f;
    out->time=displayTime-(io.stale ? 200000000 : 0);
    memset(out->jointLocations,0,out->jointCount*sizeof(*out->jointLocations));
    if (bodyArms) {
        for (unsigned side=0;side<2;side++) {
            float x=side?.14f:-.14f;
            XrBodyJointLocationFB joint={
                .locationFlags=io.invalid?0:XR_SPACE_LOCATION_POSITION_VALID_BIT|XR_SPACE_LOCATION_POSITION_TRACKED_BIT,
                .pose={{0,0,0,1},{x,0,-.42f}}};
            out->jointLocations[side?XR_BODY_JOINT_RIGHT_HAND_PALM_FB:XR_BODY_JOINT_LEFT_HAND_PALM_FB]=joint;
            joint.pose.position.y=-.045f;
            out->jointLocations[side?XR_BODY_JOINT_RIGHT_HAND_WRIST_FB:XR_BODY_JOINT_LEFT_HAND_WRIST_FB]=joint;
            joint.pose.position.y=-.26f;
            out->jointLocations[side?XR_BODY_JOINT_RIGHT_ARM_LOWER_FB:XR_BODY_JOINT_LEFT_ARM_LOWER_FB]=joint;
        }
        return XR_SUCCESS;
    }
    out->jointLocations[XR_BODY_JOINT_LEFT_ARM_LOWER_FB]=(XrBodyJointLocationFB){
        .locationFlags=XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_POSITION_TRACKED_BIT,
        .pose={{0,0,0,1},{-.14f,-.25f,-.31f}}
    };
    return XR_SUCCESS;
}
static XrResult fakeCreateHandTrackerEXT(XrSession s, const XrHandTrackerCreateInfoEXT *ci, XrHandTrackerEXT *out) {
    CHECK(s==SESSION && (ci->hand==XR_HAND_LEFT_EXT || ci->hand==XR_HAND_RIGHT_EXT));
    if (ci->next) {
        const XrHandTrackingDataSourceInfoEXT *src=ci->next;
        CHECK(handSource.enabled && src->type==XR_TYPE_HAND_TRACKING_DATA_SOURCE_INFO_EXT && !src->next);
        CHECK(src->requestedDataSourceCount==2 && src->requestedDataSources);
        CHECK(src->requestedDataSources[0]==XR_HAND_TRACKING_DATA_SOURCE_UNOBSTRUCTED_EXT);
        CHECK(src->requestedDataSources[1]==XR_HAND_TRACKING_DATA_SOURCE_CONTROLLER_EXT);
        ++handSource.createRequests;
        if (handSource.mode==SOURCE_REJECT_CREATE) return XR_ERROR_FEATURE_UNSUPPORTED;
    } else ++handSource.plainCreates;
    *out=HANDLE(XrHandTrackerEXT,100+ci->hand);
    return XR_SUCCESS;
}
static XrResult fakeDestroyHandTrackerEXT(XrHandTrackerEXT hand) {
    CHECK((uintptr_t)hand==101 || (uintptr_t)hand==102);
    return XR_SUCCESS;
}
static XrResult fakeLocateHandJointsEXT(XrHandTrackerEXT hand, const XrHandJointsLocateInfoEXT *info,
                                        XrHandJointLocationsEXT *out) {
    CHECK(info->baseSpace==SPACE && info->time==displayTime);
    CHECK(out->jointCount==XR_HAND_JOINT_COUNT_EXT && out->jointLocations);
    unsigned side=(uintptr_t)hand==101?1u:2u;
    if (out->next) {
        XrHandTrackingDataSourceStateEXT *src=out->next;
        CHECK(handSource.enabled && src->type==XR_TYPE_HAND_TRACKING_DATA_SOURCE_STATE_EXT && !src->next);
        ++handSource.locateRequests;
        if (handSource.mode==SOURCE_REJECT_LOCATE) return XR_ERROR_VALIDATION_FAILURE;
        src->isActive=active && !(side&handSource.inactive);
        src->dataSource=side&handSource.controller?XR_HAND_TRACKING_DATA_SOURCE_CONTROLLER_EXT:
            XR_HAND_TRACKING_DATA_SOURCE_UNOBSTRUCTED_EXT;
    } else ++handSource.plainLocates;
    out->isActive=active;
    if (!active) return XR_SUCCESS; /* Stale joint positions must be ignored. */
    float sign=(uintptr_t)hand==101 ? -1.f : 1.f;
    float x=sign*.14f+handShift*.01f;
    XrHandJointLocationEXT *j=out->jointLocations;
    for (unsigned i=0;i<out->jointCount;i++) {
        j[i]=(XrHandJointLocationEXT){
            .locationFlags=XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_POSITION_TRACKED_BIT,
            .pose={{0,0,0,1},{x,0,-.4f}}, .radius=.009f
        };
    }
    j[0].pose.position.z=-.42f;
    j[0].radius=.030f;
    j[1].pose.position=(XrVector3f){x,-.045f,-.42f};
    j[1].radius=.027f;
    for (unsigned i=0;i<4;i++) {
        j[2+i].pose.position=(XrVector3f){x+sign*(.02f+i*.013f),.01f*i,-.42f};
        for (unsigned k=0;k<5;k++)
            j[6+i*5+k].pose.position=(XrVector3f){x+sign*(.03f-.02f*i),.03f+k*.018f,-.42f};
    }
    return XR_SUCCESS;
}

typedef struct {
    enum { MESH_FREE, MESH_UNDEFINED, MESH_TOPOLOGY, MESH_READY } state;
    uint32_t count, triangles;
    XrPassthroughLayerFB attached;
    XrTime updatedAt;
    XrVector3f vertices[DEPTH_VERTICES];
    uint32_t indices[3*DEPTH_TRIANGLES];
} Mesh;
static Mesh meshes[MESH_SLOTS];
static Mesh *getMesh(XrTriangleMeshFB handle) {
    for (int i=0;i<MESH_SLOTS;i++) if (handle==(XrTriangleMeshFB)(uintptr_t)(meshes+i)) {
        CHECK(meshes[i].state!=MESH_FREE);
        return meshes+i;
    }
    CHECK(0);
    return NULL;
}
static XrResult fakeCreateTriangleMeshFB(XrSession s, const XrTriangleMeshCreateInfoFB *ci, XrTriangleMeshFB *out) {
    CHECK(s==SESSION && (ci->flags & XR_TRIANGLE_MESH_MUTABLE_BIT_FB));
    CHECK(ci->type==XR_TYPE_TRIANGLE_MESH_CREATE_INFO_FB && ci->windingOrder==XR_WINDING_ORDER_CCW_FB);
    CHECK(ci->vertexCount==DEPTH_VERTICES && ci->triangleCount==DEPTH_TRIANGLES);
    CHECK(!ci->vertexBuffer && !ci->indexBuffer);
    int freeSlot=0;
    while (freeSlot<MESH_SLOTS && meshes[freeSlot].state!=MESH_FREE) ++freeSlot;
    CHECK(freeSlot<MESH_SLOTS);
    Mesh *m=meshes+freeSlot;
    m->state=MESH_UNDEFINED;
    /* Unwritten components remain NaNs or out-of-range indices. */
    memset(m->vertices,0xff,sizeof(m->vertices));
    memset(m->indices,0xff,sizeof(m->indices));
    *out=(XrTriangleMeshFB)(uintptr_t)m;
    return XR_SUCCESS;
}
static XrResult fakeDestroyTriangleMeshFB(XrTriangleMeshFB handle) {
    Mesh *m=getMesh(handle);
    CHECK(!m->attached); /* A failed update may be discarded without committing it. */
    memset(m,0,sizeof(*m));
    return XR_SUCCESS;
}
static XrResult fakeTriangleMeshBeginUpdateFB(XrTriangleMeshFB handle) {
    Mesh *m=getMesh(handle);
    CHECK(m->state==MESH_UNDEFINED || m->state==MESH_READY);
    m->state=MESH_TOPOLOGY;
    memset(m->vertices,0xff,sizeof(m->vertices));
    memset(m->indices,0xff,sizeof(m->indices));
    return XR_SUCCESS;
}
static XrResult fakeTriangleMeshGetIndexBufferFB(XrTriangleMeshFB handle, uint32_t **indices) {
    Mesh *m=getMesh(handle);
    CHECK(m->state==MESH_TOPOLOGY);
    if (failIndices) return XR_ERROR_RUNTIME_FAILURE;
    *indices=m->indices;
    return XR_SUCCESS;
}
static void checkVertices(const Mesh *m) {
    for (uint32_t i=0;i<m->count;i++) {
        XrVector3f v=m->vertices[i];
        CHECK(isfinite(v.x) && isfinite(v.y) && isfinite(v.z));
    }
}
static XrResult fakeTriangleMeshEndUpdateFB(XrTriangleMeshFB handle, uint32_t count, uint32_t triangles) {
    Mesh *m=getMesh(handle);
    CHECK(m->state==MESH_TOPOLOGY && count>0 && triangles>0);
    CHECK(count<=DEPTH_VERTICES && triangles<=DEPTH_TRIANGLES);
    CHECK(frameReads==1 && !readFailure && !removalEnabled);
    ++updates;
    m->updatedAt=displayTime;
    m->count=count;
    m->triangles=triangles;
    checkVertices(m);
    for (uint32_t i=0;i<3*triangles;i+=3) {
        uint32_t a=m->indices[i], b=m->indices[i+1], c=m->indices[i+2];
        CHECK(a<count && b<count && c<count && a!=b && b!=c && c!=a);
    }
    m->state=MESH_READY;
    return XR_SUCCESS;
}
static XrResult fakeTriangleMeshGetVertexBufferFB(XrTriangleMeshFB handle, XrVector3f **vertices) {
    Mesh *m=getMesh(handle);
    CHECK(m->state==MESH_TOPOLOGY);
    *vertices=m->vertices;
    return XR_SUCCESS;
}
// Apply the OpenXR instance pose to the just-written vertices so every
// coverage assertion below checks what the compositor would receive.
static void worldVertices(Mesh *m,XrPosef pose,XrVector3f scale) {
    CHECK(pose.orientation.w==1 && !pose.orientation.x && !pose.orientation.y && !pose.orientation.z);
    CHECK(scale.x==1 && scale.y==1 && scale.z==1);
    XrVector3f t=pose.position;
    if (!home.transforms || home.fallback) {
        CHECK(!t.x && !t.y && !t.z);
        return;
    }
    CHECK(fabsf(t.z+sceneZ)<.008f && fabsf(fabsf(t.x)-.14f)<.01f);
    for (unsigned i=0;i<m->count;++i) {
        XrVector3f *v=m->vertices+i;
        CHECK(fabsf(v->x)<.08f && fabsf(v->y)<.08f && fabsf(v->z)<.008f);
        v->x+=t.x; v->y+=t.y; v->z+=t.z;
    }
}
static XrResult fakeGeometryInstanceSetTransformFB(XrGeometryInstanceFB geometry,
                                                   const XrGeometryInstanceTransformFB *transform) {
    Mesh *m=getMesh((XrTriangleMeshFB)(uintptr_t)geometry);
    CHECK(home.transforms && !home.fallback && m->attached && m->updatedAt==displayTime);
    CHECK(transform->type==XR_TYPE_GEOMETRY_INSTANCE_TRANSFORM_FB &&
          transform->time==displayTime && transform->baseSpace==SPACE);
    ++home.moved;
    if (home.reject && !--home.reject) {
        home.fallback=1;
        return XR_ERROR_FEATURE_UNSUPPORTED;
    }
    worldVertices(m,transform->pose,transform->scale);
    return XR_SUCCESS;
}
static XrResult fakeCreateGeometryInstanceFB(XrSession s, const XrGeometryInstanceCreateInfoFB *ci,
                                             XrGeometryInstanceFB *out) {
    CHECK(s==SESSION && ci->baseSpace==SPACE);
    Mesh *m=getMesh(ci->mesh);
    CHECK(m->state==MESH_READY && !m->attached);
    CHECK(projectedLive && ci->layer==LAYER);
    CHECK(++attachedCount<=MESH_SLOTS);
    worldVertices(m,ci->pose,ci->scale);
    m->attached=ci->layer;
    *out=(XrGeometryInstanceFB)(uintptr_t)m;
    return XR_SUCCESS;
}
static XrResult fakeDestroyGeometryInstanceFB(XrGeometryInstanceFB geometry) {
    Mesh *m=getMesh((XrTriangleMeshFB)(uintptr_t)geometry);
    CHECK(m->attached);
    CHECK(m->attached==LAYER && projectedLive && --attachedCount>=0);
    m->attached=0;
    return XR_SUCCESS;
}
/* Test the submitted triangles in LOCAL, independently of how the layer
 * sampled the image. At z=-0.4 these 90-degree views span 0.8 metres. */
static int covers(const Mesh *m,float x,float y) {
    for (uint32_t t=0;t<m->triangles;t++) {
        const uint32_t *idx=m->indices+3*t;
        int inside=1;
        for (int e=0;e<3;e++) {
            XrVector3f a=m->vertices[idx[e]],b=m->vertices[idx[(e+1)%3]];
            if ((b.x-a.x)*(y-a.y)-(b.y-a.y)*(x-a.x)<-1.e-8f) { inside=0; break; }
        }
        if (inside) return 1;
    }
    return 0;
}
static void checkDirection(const Mesh *m) {
    int right=m->vertices[0].x>0;
    int direction=right ? -expectLeftDirection : expectLeftDirection;
    // Occlusion lives in the unpadded SDK input. The projected camera
    // surface must cover it, including the narrow, off-centre fingertip.
    int eye=right;
    for (int dy=-11;dy<=11;dy++) for (int dx=-7;dx<=7;dx++) {
        float wx=eyeX(right)+((right?81.5f:46.5f)+dx-WIDTH*.5f)*(.8f/WIDTH);
        float wy=(dy+.5f)*(.8f/HEIGHT);
        float height=(dy+.5f)*direction;
        int outward=right?dx:-dx;
        int palm=height>2 && height<6 && abs(dx)<=5;
        int finger=height>6 && height<10 && outward>=1 && outward<=3;
        int x=(right?81:46)+dx, y=HEIGHT/2-1-dy;
        CHECK((handInput[(eye*HEIGHT+y)*WIDTH+x]!=UINT32_MAX)==(palm || finger));
        if (palm || finger) CHECK(covers(m,wx,wy));
    }
}
static void checkDiagonal(const Mesh *m,int eye) {
    // The padded mesh may be larger than a measured hand. Check the
    // exact staircase in the SDK plane, plus actual geometry coverage.
    int center=eye?81:46;
    for (int y=56;y<=71;y++) for (int x=center-9;x<=center+9;x++) {
        float wx=eyeX(eye)+(x+.5f-WIDTH*.5f)*(2.f*sceneZ/WIDTH);
        float wy=(y+.5f-HEIGHT*.5f)*(2.f*sceneZ/HEIGHT);
        int selected=pixels[(eye*HEIGHT+y)*WIDTH+x]==d16(sceneZ);
        CHECK((handInput[(eye*HEIGHT+HEIGHT-1-y)*WIDTH+x]!=UINT32_MAX)==selected);
        if (selected) CHECK(covers(m,wx,wy));
    }
}
static XrResult fakeEndFrame(XrSession s, const XrFrameEndInfo *f) {
    CHECK(s==SESSION && f->displayTime==displayTime && f->environmentBlendMode==XR_ENVIRONMENT_BLEND_MODE_OPAQUE);
    CHECK(inFrame);
    if (io.emptyFrame) {
        CHECK(f==io.emptyFrame && !f->layers && !f->layerCount);
        CHECK(!acquireAttempts && !frameReads);
        if (emptyKeepsLayer) CHECK(livePt && maskLive && depthLive && running && resumed);
        else CHECK(!livePt && !maskLive && !depthLive);
        inFrame=0;
        ++ended;
        return frameResult;
    }
    unsigned originals=!quadOnly+expectMR+showMenu;
    CHECK(f->layerCount==originals+(expectSides?2u:0u) && f->layerCount<=layerLimit);
    if (expectMR) {
        CHECK(running && mrLive && reconstruction.layerHandle==RECONSTRUCTION);
        CHECK(f->layers[0]==(const XrCompositionLayerBaseHeader *)&reconstruction);
    }
    if (!quadOnly) CHECK(f->layers[expectMR]==(const XrCompositionLayerBaseHeader *)&projection);
    if (showMenu) CHECK(f->layers[originals-1]==(const XrCompositionLayerBaseHeader *)&menu);
    if (expectSides) {
        CHECK(explicitAlpha && !maskTimeout);
        if (expectHold) {
            CHECK(maskLive && !maskReady && !maskHeld);
            maskReady=1; // checkSoftFrame inspects the last released buffer
        }
        checkSoftFrame(f);
        const XrCompositionLayerPassthroughFB *pt=(const void *)f->layers[f->layerCount-1];
        CHECK(pt && pt->type==XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB);
        CHECK(pt->flags==XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT && !pt->space);
        CHECK(pt->layerHandle==LAYER && projectedLive && resumed);
        const void *next=pt->next;
        {
            const XrCompositionLayerAlphaBlendFB *blend=next;
            CHECK(blend && blend->type==XR_TYPE_COMPOSITION_LAYER_ALPHA_BLEND_FB);
            CHECK(blend->srcFactorColor==XR_BLEND_FACTOR_ONE_MINUS_DST_ALPHA_FB);
            CHECK(blend->dstFactorColor==XR_BLEND_FACTOR_DST_ALPHA_FB);
            CHECK(blend->srcFactorAlpha==XR_BLEND_FACTOR_ONE_FB && blend->dstFactorAlpha==XR_BLEND_FACTOR_ZERO_FB);
            next=blend->next;
        }
        if (expectDepthTest) {
            const XrCompositionLayerDepthTestFB *test=next;
            CHECK(test && test->type==XR_TYPE_COMPOSITION_LAYER_DEPTH_TEST_FB);
            CHECK(test->depthMask==XR_FALSE && test->compareOp==XR_COMPARE_OP_LESS_OR_EQUAL_FB);
        } else CHECK(!next);
        CHECK(running && (active || bodyArms || allowPad || expectSeed));
        if (expectSeed) CHECK(isShell && !active && !bodyArms && !allowPad && !expectHold);
        if (expectHold) CHECK((depthResult==XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META && !gotImage) ||
                              (readFailure==1 && frameReads==1));
        else CHECK(gotImage && frameReads==1 && !readFailure);
        CHECK(acquireTime==displayTime && !removalEnabled);
        int sides=0;
        for (unsigned k=0;k<MESH_SLOTS;k++) {
            Mesh *m=meshes+k;
            if (m->attached!=pt->layerHandle) continue;
            CHECK(m->state==MESH_READY && m->count && (expectHold?m->updatedAt<displayTime:m->updatedAt==displayTime));
            int hand=m->vertices[0].x<0 ? 0 : 1;
            CHECK(!(sides & (1<<hand)));
            sides |= 1<<hand;
            // Coverage and the independently checked D16 shader input
            // are both required on the only supported rendering path.
            if (expectLeftDirection) checkDirection(m);
            if (expectDiagonal) checkDiagonal(m,hand);
            float halfWidth=0.f;
            for (unsigned j=0;j<m->count;j++) {
                XrVector3f v=m->vertices[j];
                CHECK(fabsf(v.z+sceneZ)<.008f);
                float dx=fabsf(fabsf(v.x)-.14f);
                if (dx>halfWidth) halfWidth=dx;
                CHECK(fabsf(v.y)<.09f);
            }
            CHECK(halfWidth>=sceneHalfWidth-.008f && halfWidth<=sceneHalfWidth+.035f);
        }
        CHECK(sides==expectSides);
    } else if (maskReady) {
        // A topology failure after mask release must forward an intact
        // application frame, never submit an orphaned alpha layer.
        CHECK(failIndices);
        maskReady=0;
    }
    inFrame=0;
    ended++;
    return frameResult;
}

/* Check each mock's prototype before erasing its type. */
static int controller_gipa(const char *name,PFN_xrVoidFunction *out);
static XrResult fakeGipa(XrInstance instance, const char *name, PFN_xrVoidFunction *out) {
    (void)instance;
    if (controller_gipa(name,out)) return XR_SUCCESS;
#define PROVIDE(n) if (!strcmp(name,"xr" #n)) { PFN_xr##n fn=fake##n; *out=(PFN_xrVoidFunction)fn; return XR_SUCCESS; }
    if (advertiseDepth) {
        PROVIDE(EnumerateInstanceExtensionProperties)
    }
    PROVIDE(EnumerateSwapchainFormats) PROVIDE(EnumerateSwapchainImages)
    PROVIDE(CreateSwapchain) PROVIDE(DestroySwapchain)
    PROVIDE(AcquireSwapchainImage) PROVIDE(WaitSwapchainImage) PROVIDE(ReleaseSwapchainImage)
    PROVIDE(GetSystemProperties)
    PROVIDE(CreateSession) PROVIDE(DestroySession) PROVIDE(DestroyInstance)
    PROVIDE(PollEvent) PROVIDE(WaitFrame) PROVIDE(BeginFrame) PROVIDE(EndFrame)
    if (home.transforms) { PROVIDE(GeometryInstanceSetTransformFB) }
    PROVIDE(CreateReferenceSpace) PROVIDE(DestroySpace) PROVIDE(LocateSpace)
    PROVIDE(CreatePassthroughFB) PROVIDE(DestroyPassthroughFB)
    PROVIDE(PassthroughStartFB) PROVIDE(PassthroughPauseFB)
    PROVIDE(CreatePassthroughLayerFB) PROVIDE(DestroyPassthroughLayerFB)
    PROVIDE(PassthroughLayerResumeFB) PROVIDE(PassthroughLayerPauseFB)
    /* SDK Soft must not adjust default passthrough opacity or colour. */
    CHECK(strcmp(name,"xrPassthroughLayerSetStyleFB")!=0);
    if (depthEnabled) {
        PROVIDE(CreateEnvironmentDepthProviderMETA) PROVIDE(DestroyEnvironmentDepthProviderMETA)
        PROVIDE(StartEnvironmentDepthProviderMETA) PROVIDE(StopEnvironmentDepthProviderMETA)
        PROVIDE(CreateEnvironmentDepthSwapchainMETA) PROVIDE(DestroyEnvironmentDepthSwapchainMETA)
        PROVIDE(GetEnvironmentDepthSwapchainStateMETA) PROVIDE(EnumerateEnvironmentDepthSwapchainImagesMETA)
        PROVIDE(AcquireEnvironmentDepthImageMETA) PROVIDE(SetEnvironmentDepthHandRemovalMETA)
    }
    if (!io.noHands) {
        PROVIDE(CreateHandTrackerEXT) PROVIDE(DestroyHandTrackerEXT) PROVIDE(LocateHandJointsEXT)
    }
    PROVIDE(CreateBodyTrackerFB) PROVIDE(DestroyBodyTrackerFB) PROVIDE(LocateBodyJointsFB)
    if (io.original && !io.noFidelity && (io.additions==2 || io.appBody)) {
        PROVIDE(RequestBodyTrackingFidelityMETA)
    }
    PROVIDE(CreateTriangleMeshFB) PROVIDE(DestroyTriangleMeshFB)
    PROVIDE(TriangleMeshBeginUpdateFB) PROVIDE(TriangleMeshGetIndexBufferFB) PROVIDE(TriangleMeshEndUpdateFB)
    PROVIDE(TriangleMeshGetVertexBufferFB)
    PROVIDE(CreateGeometryInstanceFB) PROVIDE(DestroyGeometryInstanceFB)
#undef PROVIDE
    *out=NULL;
    return XR_ERROR_FUNCTION_UNSUPPORTED;
}

#define LOAD(n) PFN_xrVoidFunction raw##n=NULL; \
    OK(req.getInstanceProcAddr(instance,"xr" #n,&raw##n)); CHECK(raw##n); \
    PFN_xr##n call##n=(PFN_xr##n)raw##n

static void submitFrame(int sides, PFN_xrAcquireEnvironmentDepthImageMETA acquire,
                        XrResult result, int stale) {
    int before=updates, frames=ended;
    expectMR=mrLive;
    expectSides=sides;
    displayTime+=11111111;
    acquireTime=displayTime-(stale ? 11111111 : 0);
    depthResult=result;
    XrFrameBeginInfo begin={.type=XR_TYPE_FRAME_BEGIN_INFO};
    if (home.wait && !home.queued) waitForTime(displayTime);
    home.queued=0;
    OK(beginFrame(SESSION,&begin));
    home.early=acquireAttempts;
    if (home.reset) {
        XrEventDataBuffer buffer={.type=XR_TYPE_EVENT_DATA_BUFFER};
        home.recenter=displayTime;
        OK(home.reset(INSTANCE,&buffer));
        CHECK(buffer.type==XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING);
        home.recenter=0;
        home.reset=NULL;
    }
    if (submitDepth) renderScene();
    if (acquire) {
        XrEnvironmentDepthImageAcquireInfoMETA info={
            .type=XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_ACQUIRE_INFO_META,.space=acquireSpace,.displayTime=acquireTime
        };
        XrEnvironmentDepthImageMETA image={
            .type=XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_META,.swapchainIndex=UINT32_MAX,
            .views={{.type=XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_VIEW_META},{.type=XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_VIEW_META}}
        };
        Q3DepthTimestamp stamp={.type=Q3_CAPTURE_TYPE};
        if (home.appTimestamp) image.next=&stamp;
        CHECK(acquire(PROVIDER,&info,&image)==result);
        CHECK(image.next==(home.appTimestamp?&stamp:NULL));
        CHECK(stamp.captureTime==(home.appTimestamp && result==XR_SUCCESS ? acquireTime-home.age:0));
        CHECK(image.swapchainIndex==(result==XR_SUCCESS ? acquiredIndex : UINT32_MAX));
        /* Shell owns these arguments. No pointers to them survive the call. */
        memset(&image,0,sizeof(image));
        memset(&info,0,sizeof(info));
    }
    const XrCompositionLayerBaseHeader *layers[3];
    unsigned count=0;
    CHECK(!quadOnly || showMenu);
    if (expectMR) layers[count++]=(const XrCompositionLayerBaseHeader *)&reconstruction;
    if (!quadOnly) layers[count++]=(const XrCompositionLayerBaseHeader *)&projection;
    if (showMenu) layers[count++]=(const XrCompositionLayerBaseHeader *)&menu;
    XrFrameEndInfo frame={
        .type=XR_TYPE_FRAME_END_INFO,.displayTime=displayTime,.environmentBlendMode=XR_ENVIRONMENT_BLEND_MODE_OPAQUE,
        .layerCount=count,.layers=layers
    };
    CHECK(endFrame(SESSION,&frame)==frameResult);
    CHECK(ended==frames+1 && !inFrame);
    CHECK(frame.layerCount==count && frame.layers==layers);
    CHECK(updates-before==(expectHold?0:!!(sides&1)+!!(sides&2))+home.extra);
    home.extra=0;
    if (sides && !expectHold) CHECK(acquireAttempts==1 && frameReads==1);
    if (acquire) CHECK(acquireAttempts==1);
    if (result!=XR_SUCCESS || stale || removalEnabled || badIndex) CHECK(!frameReads);
}
static void testDepthRows(void) {
    /* No reload between changes. The first three frames use the very same
     * D16 samples, with both hands fixed. Also check a top-first source. */
    // Monocular source hands must still yield two SDK planes. The
    // opposite-eye projection must preserve direction and stereo shift.
    directionalScene(1);
    rows="";
    expectLeftDirection=1;
    submitFrame(3,NULL,XR_SUCCESS,0);
    rows="top";
    expectLeftDirection=-1;
    submitFrame(3,NULL,XR_SUCCESS,0);
    rows="bottom";
    expectLeftDirection=1;
    submitFrame(3,NULL,XR_SUCCESS,0);
    directionalScene(0);
    rows="top";
    submitFrame(3,NULL,XR_SUCCESS,0);
    rows="";
    expectLeftDirection=-1;
    submitFrame(3,NULL,XR_SUCCESS,0);
    puts("SDK stereo row order and reprojected fingertip coverage passed");
}
static void focus(PFN_xrPollEvent poll, XrSessionState requested) {
    XrEventDataBuffer event={.type=XR_TYPE_EVENT_DATA_BUFFER};
    state=requested;
    OK(poll(INSTANCE,&event));
    CHECK(event.type==XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED);
}
static void cameraEventTest(PFN_xrPollEvent poll,XrPassthroughStateChangedFlagsFB flags) {
    XrEventDataBuffer event={.type=XR_TYPE_EVENT_DATA_BUFFER};
    cameraEvent=flags;
    OK(poll(INSTANCE,&event));
    CHECK(event.type==XR_TYPE_EVENT_DATA_PASSTHROUGH_STATE_CHANGED_FB &&
          ((XrEventDataPassthroughStateChangedFB *)(void *)&event)->flags==flags);
    cameraEvent=0;
}
static void noDepthFrames(int count) {
    for (int i=0;i<count;i++) {
        submitFrame(0,NULL,XR_SUCCESS,0);
        CHECK(!acquireAttempts && !frameReads);
    }
}
/* A provider started at frame N can first be sampled by the layer at N+24.
 * Reproduce the reported -37 if a layer tries to acquire at startup. */
enum { WARM_FRAMES=24, ORDER_INTERVAL=12, ORDER_LIMIT=8, ORDER_BACKOFF=600 };
static void warmModuleStream(void) {
    int created=providersCreated, owned=!depthLive;
    int chains=chainsCreated, needChain=!swapchainLive;
    int started=starts, needStart=!depthStarted;
    submitFrame(0,NULL,XR_ERROR_CALL_ORDER_INVALID,0);
    CHECK(!acquireAttempts && !frameReads && depthLive && depthStarted && swapchainLive);
    noDepthFrames(WARM_FRAMES-1);
    CHECK(depthLive && depthStarted && swapchainLive);
    CHECK(providersCreated==created+owned && chainsCreated==chains+needChain && starts==started+needStart);
}
static void expectOrderRetry(void) {
    int created=providersCreated, chains=chainsCreated, started=starts;
    submitFrame(0,NULL,XR_ERROR_CALL_ORDER_INVALID,0);
    CHECK(acquireAttempts==1 && !frameReads && depthStarted && swapchainLive);
    noDepthFrames(ORDER_INTERVAL-1);
    CHECK(depthLive && depthStarted && swapchainLive);
    CHECK(providersCreated==created && chainsCreated==chains && starts==started);
}
static void awaitDepth(int frameLimit) {
    /* Allow the layer a short grace period. The first acquire has no data,
     * then two hands must actually be submitted on the next valid image. */
    for (int i=0;i<frameLimit;i++) {
        submitFrame(0,NULL,XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META,0);
        if (acquireAttempts) break;
    }
    CHECK(acquireAttempts==1 && depthStarted && swapchainLive);
    submitFrame(3,NULL,XR_SUCCESS,0);
}
static void testShellDepth(XrNegotiateApiLayerRequest req, XrInstance instance, XrSession session) {
    LOAD(PollEvent);
    LOAD(CreatePassthroughFB);
    LOAD(DestroyPassthroughFB);
    LOAD(CreateEnvironmentDepthProviderMETA);
    LOAD(CreateEnvironmentDepthSwapchainMETA);
    LOAD(StartEnvironmentDepthProviderMETA);
    LOAD(AcquireEnvironmentDepthImageMETA);
    LOAD(SetEnvironmentDepthHandRemovalMETA);
    LOAD(StopEnvironmentDepthProviderMETA);
    LOAD(DestroyEnvironmentDepthSwapchainMETA);
    LOAD(DestroyEnvironmentDepthProviderMETA);
    XrEnvironmentDepthProviderCreateInfoMETA pci={.type=XR_TYPE_ENVIRONMENT_DEPTH_PROVIDER_CREATE_INFO_META};
    XrEnvironmentDepthSwapchainCreateInfoMETA sci={.type=XR_TYPE_ENVIRONMENT_DEPTH_SWAPCHAIN_CREATE_INFO_META};
    XrEnvironmentDepthProviderMETA p=XR_NULL_HANDLE;
    XrEnvironmentDepthSwapchainMETA sc=XR_NULL_HANDLE;
    int created=providersCreated, removed=removalCalls, chains=chainsCreated, started=starts;
    mode="depth";
    scene(3,.40f,.045f);

    /* VrShell creates passthrough and an idle provider with no swapchain.
     * Ineligible frames must not trigger allocation or start the provider. */
    XrPassthroughCreateInfoFB ptInfo={.type=XR_TYPE_PASSTHROUGH_CREATE_INFO_FB};
    XrPassthroughFB pt=XR_NULL_HANDLE;
    OK(callCreatePassthroughFB(session,&ptInfo,&pt));
    OK(callCreateEnvironmentDepthProviderMETA(session,&pci,&p));
    active=0;
    noDepthFrames(65);
    active=1;
    focus(callPollEvent,XR_SESSION_STATE_VISIBLE);
    noDepthFrames(65);
    focus(callPollEvent,XR_SESSION_STATE_FOCUSED);
    noDepthFrames(30);
    CHECK(chainsCreated==chains && starts==started);
    warmModuleStream();
    expectOrderRetry();
    awaitDepth(1);
    CHECK(chainsCreated==chains+1 && starts==started+1 && removalCalls==removed);
    CHECK(livePt==pt && running);
    focus(callPollEvent,XR_SESSION_STATE_VISIBLE);
    CHECK(depthLive && !vkLive && !depthStarted && !swapchainLive);
    CHECK(livePt==pt && !running);
    focus(callPollEvent,XR_SESSION_STATE_FOCUSED);
    awaitDepth(61);
    active=0;
    // A new empty image invalidates the last tracked hand immediately.
    scene(0,.40f,.045f);
    submitFrame(0,NULL,XR_SUCCESS,0);
    CHECK(frameReads==1);
    scene(3,.40f,.045f);
    noDepthFrames(61);
    CHECK(depthLive && !vkLive && !depthStarted && !swapchainLive);
    active=1;
    awaitDepth(61);

    /* Shell can request hand removal while the layer supplies both resources.
     * The layer must release them and never change this preference itself. */
    XrEnvironmentDepthHandRemovalSetInfoMETA removal={
        .type=XR_TYPE_ENVIRONMENT_DEPTH_HAND_REMOVAL_SET_INFO_META,.enabled=XR_TRUE
    };
    OK(callSetEnvironmentDepthHandRemovalMETA(p,&removal));
    chains=chainsCreated;
    started=starts;
    noDepthFrames(65);
    CHECK(depthLive && !vkLive && !depthStarted && !swapchainLive);
    CHECK(chainsCreated==chains && starts==started && removalEnabled && removalCalls==removed+1);
    removal.enabled=XR_FALSE;
    OK(callSetEnvironmentDepthHandRemovalMETA(p,&removal));
    awaitDepth(61);

    /* Transfer the existing start exactly once. Replacing the temporary
     * chain must close the GPU views before Shell gets the sole chain slot. */
    started=starts;
    chains=chainsCreated;
    OK(callStartEnvironmentDepthProviderMETA(p));
    OK(callCreateEnvironmentDepthSwapchainMETA(p,&sci,&sc));
    CHECK(starts==started && chainsCreated==chains+1 && !vkLive);
    submitFrame(3,callAcquireEnvironmentDepthImageMETA,XR_SUCCESS,0);
    mode="off";
    noDepthFrames(1);
    CHECK(depthStarted && swapchainLive && !vkLive);

    /* Only the start is missing. A Shell stop must get a fresh grace period.
     * The existing chain belongs to Shell even after the module starts it. */
    mode="depth";
    submitFrame(3,NULL,XR_SUCCESS,0);
    OK(callStopEnvironmentDepthProviderMETA(p));
    noDepthFrames(30);
    CHECK(!depthStarted && swapchainLive);
    chains=chainsCreated;
    warmModuleStream();
    awaitDepth(1);
    mode="off";
    noDepthFrames(1);
    CHECK(!depthStarted && swapchainLive && !vkLive && chainsCreated==chains);

    /* Only the swapchain is missing. Off leaves Shell's start intact. */
    OK(callDestroyEnvironmentDepthSwapchainMETA(sc));
    OK(callStartEnvironmentDepthProviderMETA(p));
    started=starts;
    mode="depth";
    noDepthFrames(30);
    warmModuleStream();
    awaitDepth(1);
    mode="off";
    noDepthFrames(1);
    CHECK(depthStarted && !swapchainLive && !vkLive && starts==started);
    OK(callStopEnvironmentDepthProviderMETA(p));

    /* Shell can also request the chain before it calls start. */
    mode="depth";
    awaitDepth(61);
    chains=chainsCreated;
    started=starts;
    OK(callCreateEnvironmentDepthSwapchainMETA(p,&sci,&sc));
    CHECK(chainsCreated==chains+1 && !vkLive);
    OK(callStartEnvironmentDepthProviderMETA(p));
    CHECK(starts==started);
    submitFrame(3,callAcquireEnvironmentDepthImageMETA,XR_SUCCESS,0);
    OK(callStopEnvironmentDepthProviderMETA(p));
    OK(callDestroyEnvironmentDepthSwapchainMETA(sc));

    /* Fail each stage in turn. Roll back just the borrowed resources,
     * throttle retries, then recover without recreating the provider. */
    for (int failure=FAIL_CHAIN;failure<=FAIL_READER;failure++) {
        int errors=initErrors;
        failInit=failure;
        noDepthFrames(90);
        CHECK(initErrors==errors+1 && depthLive && !depthStarted && !swapchainLive && !vkLive);
        failInit=INIT_OK;
        awaitDepth(300);
        mode="off";
        noDepthFrames(1);
        CHECK(depthLive && !vkLive && !depthStarted && !swapchainLive);
        mode="depth";
    }
    /* A failed handoff must reach Shell as an error. A later failed layer
     * start must preserve Shell's chain, and never delay a real Shell start. */
    awaitDepth(61);
    failInit=FAIL_CHAIN;
    CHECK(callCreateEnvironmentDepthSwapchainMETA(p,&sci,&sc)==XR_ERROR_LIMIT_REACHED);
    CHECK(depthLive && !vkLive && !depthStarted && !swapchainLive);
    failInit=FAIL_START;
    OK(callCreateEnvironmentDepthSwapchainMETA(p,&sci,&sc));
    int errors=initErrors;
    noDepthFrames(61);
    CHECK(initErrors==errors+1 && depthLive && !depthStarted && swapchainLive && !vkLive);
    failInit=INIT_OK;
    OK(callStartEnvironmentDepthProviderMETA(p));
    submitFrame(3,callAcquireEnvironmentDepthImageMETA,XR_SUCCESS,0);
    OK(callStopEnvironmentDepthProviderMETA(p));
    OK(callDestroyEnvironmentDepthSwapchainMETA(sc));

    /* A failed layer acquire differs from NOT_AVAILABLE during warmup. */
    awaitDepth(61);
    submitFrame(0,NULL,XR_ERROR_RUNTIME_FAILURE,0);
    CHECK(acquireAttempts==1 && depthLive && !vkLive && !depthStarted && !swapchainLive);
    noDepthFrames(60);
    awaitDepth(300);
    /* A fatal GPU error requires release AFTER EndFrame and a fresh reader. */
    readFailure=2;
    submitFrame(0,NULL,XR_SUCCESS,0);
    CHECK(frameReads==1 && depthLive && !vkLive && !depthStarted && !swapchainLive);
    readFailure=0;
    noDepthFrames(60);
    awaitDepth(300);
    /* An unsuccessful cleanup must preserve ownership for a later retry. */
    failStop=failRelease=1;
    mode="off";
    noDepthFrames(1);
    CHECK(!vkLive && depthStarted && swapchainLive && !failStop && !failRelease);
    noDepthFrames(90);
    CHECK(depthLive && !depthStarted && !swapchainLive);
    mode="depth";
    awaitDepth(61);
    /* Destroying Shell's own provider must drain and release our resources. */
    OK(callDestroyEnvironmentDepthProviderMETA(p));
    CHECK(!depthLive && !vkLive && !depthStarted && !swapchainLive);
    CHECK(providersCreated==created+1 && providersCreated==providersDestroyed);
    CHECK(starts==stops && chainsCreated==chainsDestroyed && removalCalls==removed+2);
    mode="off";
    noDepthFrames(1);
    CHECK(livePt==pt && !running);
    OK(callDestroyPassthroughFB(pt));
    CHECK(!livePt);
    mode="depth";
    puts("idle Shell depth provider recovery, handoff and rollback passed");
}
static void testAcquireOrder(XrNegotiateApiLayerRequest req, XrInstance instance, XrSession session) {
    LOAD(CreateEnvironmentDepthProviderMETA);
    LOAD(CreateEnvironmentDepthSwapchainMETA);
    LOAD(StartEnvironmentDepthProviderMETA);
    LOAD(AcquireEnvironmentDepthImageMETA);
    LOAD(StopEnvironmentDepthProviderMETA);
    LOAD(DestroyEnvironmentDepthSwapchainMETA);
    LOAD(DestroyEnvironmentDepthProviderMETA);
    XrEnvironmentDepthProviderCreateInfoMETA pci={.type=XR_TYPE_ENVIRONMENT_DEPTH_PROVIDER_CREATE_INFO_META};
    XrEnvironmentDepthSwapchainCreateInfoMETA sci={.type=XR_TYPE_ENVIRONMENT_DEPTH_SWAPCHAIN_CREATE_INFO_META};
    XrEnvironmentDepthProviderMETA p=XR_NULL_HANDLE;
    XrEnvironmentDepthSwapchainMETA sc=XR_NULL_HANDLE;
    CHECK(!depthLive && active && !livePt);
    scene(3,.40f,.045f);

    /* Disable in the middle of warm-up. No stale reader or delayed request
     * may survive either the off transition or a new stream generation. */
    noDepthFrames(4);
    CHECK(depthLive && depthStarted && swapchainLive);
    mode="off";
    noDepthFrames(WARM_FRAMES);
    CHECK(!depthLive && !swapchainLive && !vkLive);
    mode="depth";

    /* A NOT_AVAILABLE interrupts consecutive errors. The next -37 is the
     * first in a new sequence and must not exhaust the retry budget. */
    warmModuleStream();
    for (int i=1;i<ORDER_LIMIT;i++) expectOrderRetry();
    submitFrame(0,NULL,XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META,0);
    CHECK(acquireAttempts==1 && depthStarted && swapchainLive);
    expectOrderRetry();
    submitFrame(3,NULL,XR_SUCCESS,0);
    mode="off";
    noDepthFrames(1);
    CHECK(!depthLive && !livePt);
    mode="depth";

    /* Sustained call-order errors are bounded. Do not spin, sample an old
     * image, or recycle a provider until all attempts have been used. */
    int created=providersCreated, calls=depthCalls;
    warmModuleStream();
    for (int i=1;i<ORDER_LIMIT;i++) expectOrderRetry();
    submitFrame(0,NULL,XR_ERROR_CALL_ORDER_INVALID,0);
    CHECK(acquireAttempts==1 && !vkLive && !depthLive && !swapchainLive && !livePt);
    noDepthFrames(ORDER_BACKOFF-1);
    CHECK(providersCreated==created+1 && depthCalls==calls+ORDER_LIMIT && !depthLive);
    warmModuleStream();
    expectOrderRetry();
    submitFrame(3,NULL,XR_SUCCESS,0);
    CHECK(providersCreated==created+2 && depthCalls==calls+ORDER_LIMIT+2);
    mode="off";
    noDepthFrames(1);
    CHECK(!depthLive && !vkLive && !livePt);
    mode="depth";

    /* The Shell requests the provider slot during warm-up and starts using
     * its own chain immediately. Its acquire wins even on the first frame. */
    noDepthFrames(3);
    CHECK(depthStarted && swapchainLive);
    OK(callCreateEnvironmentDepthProviderMETA(session,&pci,&p));
    CHECK(!depthStarted && !swapchainLive && !vkLive);
    OK(callCreateEnvironmentDepthSwapchainMETA(p,&sci,&sc));
    OK(callStartEnvironmentDepthProviderMETA(p));
    submitFrame(3,callAcquireEnvironmentDepthImageMETA,XR_SUCCESS,0);
    submitFrame(3,NULL,XR_SUCCESS,0);
    OK(callStopEnvironmentDepthProviderMETA(p));

    /* The layer supplies a start for Shell's existing chain. Shell can take
     * it over before the warm-up deadline, without another runtime start. */
    noDepthFrames(30+3);
    CHECK(depthStarted && swapchainLive);
    int started=starts;
    OK(callStartEnvironmentDepthProviderMETA(p));
    CHECK(starts==started);
    submitFrame(3,callAcquireEnvironmentDepthImageMETA,XR_SUCCESS,0);
    /* With the provider, chain and start now owned by Shell, there is no
     * intervening lifecycle callback to reset the module's retry timer. */
    submitFrame(0,NULL,XR_ERROR_CALL_ORDER_INVALID,0);
    CHECK(acquireAttempts==1 && depthStarted && swapchainLive);
    noDepthFrames(2);
    submitFrame(3,callAcquireEnvironmentDepthImageMETA,XR_SUCCESS,0);
    /* Even an exhausted retry budget must not stop the Shell's provider or
     * discard a new image it supplies during the module's long backoff. */
    int chains=chainsCreated;
    for (int i=1;i<ORDER_LIMIT;i++) expectOrderRetry();
    submitFrame(0,NULL,XR_ERROR_CALL_ORDER_INVALID,0);
    CHECK(acquireAttempts==1 && !vkLive && depthLive && depthStarted && swapchainLive);
    noDepthFrames(2);
    submitFrame(0,callAcquireEnvironmentDepthImageMETA,XR_ERROR_CALL_ORDER_INVALID,0);
    CHECK(!vkLive);
    submitFrame(3,callAcquireEnvironmentDepthImageMETA,XR_SUCCESS,0);
    CHECK(starts==started && chainsCreated==chains);

    /* A successful Shell acquire must not restart a failing Vulkan reader
     * every frame. Keep forwarding Shell's images throughout the cooldown. */
    readFailure=2;
    submitFrame(0,callAcquireEnvironmentDepthImageMETA,XR_SUCCESS,0);
    readFailure=0;
    CHECK(!vkLive && depthStarted && swapchainLive);
    int errors=initErrors;
    failInit=FAIL_READER;
    for (int i=0;i<239;i++) {
        submitFrame(0,callAcquireEnvironmentDepthImageMETA,XR_SUCCESS,0);
        CHECK(!vkLive && !frameReads && initErrors==errors);
    }
    failInit=INIT_OK;
    submitFrame(3,callAcquireEnvironmentDepthImageMETA,XR_SUCCESS,0);
    CHECK(starts==started && chainsCreated==chains);
    OK(callStopEnvironmentDepthProviderMETA(p));

    /* A retry deadline applies only to the module. If Shell starts reading
     * mid-retry, its current image must be used once, without reacquisition. */
    noDepthFrames(30);
    warmModuleStream();
    submitFrame(0,NULL,XR_ERROR_CALL_ORDER_INVALID,0);
    CHECK(acquireAttempts==1 && depthStarted && swapchainLive);
    noDepthFrames(2);
    started=starts;
    OK(callStartEnvironmentDepthProviderMETA(p));
    CHECK(starts==started);
    submitFrame(3,callAcquireEnvironmentDepthImageMETA,XR_SUCCESS,0);
    OK(callStopEnvironmentDepthProviderMETA(p));
    OK(callDestroyEnvironmentDepthSwapchainMETA(sc));
    OK(callDestroyEnvironmentDepthProviderMETA(p));
    mode="off";
    noDepthFrames(1);
    mode="depth";
    CHECK(starts==stops && chainsCreated==chainsDestroyed && providersCreated==providersDestroyed);
    puts("delayed depth acquire, bounded -37 retries, recovery and Shell takeover passed");
}
static void testDepth(XrNegotiateApiLayerRequest req, XrApiLayerCreateInfo *ai, XrInstanceCreateInfo ci) {
    depthEnabled=1;
    mode="auto";
    const char *depthNames[8];
    memcpy(depthNames,extensions,7*sizeof(*depthNames));
    depthNames[7]=extensions[8];
    ci.enabledExtensionCount=8;
    ci.enabledExtensionNames=depthNames;
    XrInstance instance=XR_NULL_HANDLE;
    OK(req.createApiLayerInstance(&ci,ai,&instance));
    CHECK(instance==INSTANCE && nextCalls==2);
    LOAD(CreateSession);
    LOAD(PollEvent);
    LOAD(CreatePassthroughFB);
    LOAD(CreatePassthroughLayerFB);
    LOAD(CreateEnvironmentDepthProviderMETA);
    LOAD(CreateEnvironmentDepthSwapchainMETA);
    LOAD(StartEnvironmentDepthProviderMETA);
    LOAD(AcquireEnvironmentDepthImageMETA);
    LOAD(SetEnvironmentDepthHandRemovalMETA);
    LOAD(StopEnvironmentDepthProviderMETA);
    LOAD(DestroyEnvironmentDepthSwapchainMETA);
    LOAD(DestroyEnvironmentDepthProviderMETA);
    LOAD(BeginFrame);
    LOAD(EndFrame);
    LOAD(DestroyPassthroughLayerFB);
    LOAD(DestroyPassthroughFB);
    LOAD(DestroySession);
    LOAD(DestroyInstance);
    CHECK(callBeginFrame!=fakeBeginFrame && callEndFrame!=fakeEndFrame);
    beginFrame=callBeginFrame;
    endFrame=callEndFrame;
    XrSessionCreateInfo sessionInfo={.type=XR_TYPE_SESSION_CREATE_INFO,.systemId=42,.next=&binding};
    XrSession session=XR_NULL_HANDLE;
    OK(callCreateSession(instance,&sessionInfo,&session));
    focus(callPollEvent,XR_SESSION_STATE_FOCUSED);
    active=0;
    submitFrame(0,NULL,XR_SUCCESS,0);
    CHECK(!livePt && !depthLive);

    /* The virtual home has no provider. Own one temporarily, waiting for
     * depth before displaying anything. A positive result is not an image. */
    active=1;
    scene(3,.40f,.045f);
    warmModuleStream();
    expectOrderRetry();
    expectOrderRetry();
    submitFrame(0,NULL,XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META,0);
    CHECK(acquireAttempts==1 && depthStarted && swapchainLive && !removalEnabled && removalCalls==1);
    XrCompositionLayerDepthTestFB writer={
        .type=XR_TYPE_COMPOSITION_LAYER_DEPTH_TEST_FB,.depthMask=XR_TRUE,.compareOp=XR_COMPARE_OP_LESS_OR_EQUAL_FB
    };
    projection.next=&writer;
    // Shell menu geometry must not cut through visible fingers.
    showMenu=1;
    submitFrame(3,NULL,XR_SUCCESS,0);
    CHECK(livePt && projection.next==&writer && writer.depthMask==XR_TRUE);
    projection.next=NULL;
    quadOnly=1;
    submitFrame(3,NULL,XR_SUCCESS,0);
    CHECK(!expectMR && strstr(lastSubmission,"scene=reference"));
    quadOnly=showMenu=0;
    testDepthRows();
    /* Only the textures change. Check the actual Z of every submitted vertex
     * and the disappearance of individual silhouettes on distant background. */
    scene(3,.38f,.034f);
    submitFrame(3,NULL,XR_SUCCESS,0);
    /* Rendering the same near pixels in one eye only still provides a
     * valid stereo surface via the other camera's pose and FOV. */
    for(int i=0;i<WIDTH*HEIGHT;++i) pixels[i]=65535u;
    missingEye=1;
    submitFrame(3,NULL,XR_SUCCESS,0);
    scene(1,.40f,.045f);
    submitFrame(1,NULL,XR_SUCCESS,0);
    scene(0,.40f,.045f);
    submitFrame(0,NULL,XR_SUCCESS,0);
    CHECK(frameReads==1);
    scene(3,.40f,.045f);
    submitFrame(3,NULL,XR_SUCCESS,0);
    XrPassthroughFB temporary=livePt;
    CHECK(temporary && providersCreated==1 && chainsCreated==1);

    /* The runtime exposes a single provider and a single passthrough slot.
     * A transition into Shell MR must yield both slots, including GPU views. */
    XrEnvironmentDepthProviderCreateInfoMETA providerInfo={.type=XR_TYPE_ENVIRONMENT_DEPTH_PROVIDER_CREATE_INFO_META};
    XrEnvironmentDepthProviderMETA provider=XR_NULL_HANDLE;
    OK(callCreateEnvironmentDepthProviderMETA(session,&providerInfo,&provider));
    CHECK(provider==PROVIDER && providersDestroyed==1 && chainsDestroyed==1 && !vkLive);
    XrEnvironmentDepthSwapchainCreateInfoMETA scInfo={.type=XR_TYPE_ENVIRONMENT_DEPTH_SWAPCHAIN_CREATE_INFO_META};
    XrEnvironmentDepthSwapchainMETA swapchain=XR_NULL_HANDLE;
    OK(callCreateEnvironmentDepthSwapchainMETA(provider,&scInfo,&swapchain));
    XrPassthroughCreateInfoFB ptInfo={
        .type=XR_TYPE_PASSTHROUGH_CREATE_INFO_FB,.flags=XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB
    };
    XrPassthroughFB pt=XR_NULL_HANDLE;
    OK(callCreatePassthroughFB(session,&ptInfo,&pt));
    CHECK(livePt==pt && pt!=temporary && !projectedLive);
    XrPassthroughLayerCreateInfoFB layerInfo={
        .type=XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB,.passthrough=pt,
        .purpose=XR_PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB,
        .flags=XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB
    };
    OK(callCreatePassthroughLayerFB(session,&layerInfo,&reconstruction.layerHandle));
    submitFrame(0,NULL,XR_SUCCESS,0);
    CHECK(!depthStarted && !acquireAttempts);
    OK(callStartEnvironmentDepthProviderMETA(provider));
    PFN_xrAcquireEnvironmentDepthImageMETA acquire=callAcquireEnvironmentDepthImageMETA;
    submitFrame(3,acquire,XR_SUCCESS,0);
    // Runtime v2 can fill either our private timestamp or the caller's.
    home.age=20000000;
    submitFrame(3,acquire,XR_SUCCESS,0);
    home.appTimestamp=1;
    submitFrame(3,acquire,XR_SUCCESS,0);
    home.age=130000000;
    submitFrame(0,acquire,XR_SUCCESS,0);
    submitFrame(0,acquire,XR_ERROR_RUNTIME_FAILURE,0);
    home.appTimestamp=0;
    home.age=0;
    submitFrame(3,acquire,XR_SUCCESS,0);
    int p0=prefetches,f0=finishes;
    submitFrame(3,acquire,XR_SUCCESS,0);
    CHECK(prefetches==p0+1 && finishes==f0+1);
    /* A running borrowed provider also works when Shell skips this frame.
     * Never create a second provider or change Shell's hand-removal flag. */
    submitFrame(3,NULL,XR_SUCCESS,0);
    CHECK(providersCreated==2 && chainsCreated==2 && removalCalls==1);
    /* A transform from the Shell's acquisition space to LOCAL is needed. */
    acquireSpace=APP_SPACE;
    int locations=spaceLocations;
    submitFrame(3,acquire,XR_SUCCESS,0);
    CHECK(spaceLocations>locations);
    badLocation=1;
    submitFrame(0,acquire,XR_SUCCESS,0);
    CHECK(!frameReads);
    badLocation=0;
    acquireSpace=SPACE;
    submitFrame(0,acquire,XR_SUCCESS,1);
    submitFrame(0,acquire,XR_ERROR_RUNTIME_FAILURE,0);
    /* Exceed 0.2.0's fallback threshold. A skeleton alone is never visible. */
    for (int i=0;i<50;i++) submitFrame(0,acquire,XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META,0);
    CHECK(!resumed && depthStarted && running);
    mode="both";
    submitFrame(3,acquire,XR_SUCCESS,0);
    CHECK(resumed);
    mode="depth";
    submitFrame(3,acquire,XR_SUCCESS,0);
    XrEnvironmentDepthHandRemovalSetInfoMETA removal={
        .type=XR_TYPE_ENVIRONMENT_DEPTH_HAND_REMOVAL_SET_INFO_META,.enabled=XR_TRUE
    };
    OK(callSetEnvironmentDepthHandRemovalMETA(provider,&removal));
    submitFrame(0,acquire,XR_SUCCESS,0);
    CHECK(removalCalls==2 && removalEnabled==XR_TRUE);
    removal.enabled=XR_FALSE;
    OK(callSetEnvironmentDepthHandRemovalMETA(provider,&removal));
    submitFrame(3,acquire,XR_SUCCESS,0);
    badIndex=1;
    submitFrame(0,acquire,XR_SUCCESS,0);
    badIndex=0;
    /* Shell may replace the swapchain without replacing the provider.
     * The mock reuses the handle with entirely different VkImages. */
    OK(callStopEnvironmentDepthProviderMETA(provider));
    OK(callDestroyEnvironmentDepthSwapchainMETA(swapchain));
    CHECK(!vkLive && depthLive);
    OK(callCreateEnvironmentDepthSwapchainMETA(provider,&scInfo,&swapchain));
    OK(callStartEnvironmentDepthProviderMETA(provider));
    submitFrame(3,acquire,XR_SUCCESS,0);
    CHECK(providersCreated==2 && chainsCreated==3);
    mode="native";
    submitFrame(0,acquire,XR_SUCCESS,0);
    CHECK(!frameReads && livePt==pt && running && depthStarted && swapchainLive);
    mode="off";
    submitFrame(0,acquire,XR_SUCCESS,0);
    CHECK(!frameReads && livePt==pt && running && depthStarted && swapchainLive);
    OK(callStopEnvironmentDepthProviderMETA(provider));
    OK(callDestroyEnvironmentDepthSwapchainMETA(swapchain));
    OK(callDestroyEnvironmentDepthProviderMETA(provider));
    CHECK(!depthLive && !vkLive && removalCalls==3);
    OK(callDestroyPassthroughLayerFB(reconstruction.layerHandle));
    OK(callDestroyPassthroughFB(pt));

    /* No Shell provider remains. Exercise focus loss, idle release, mode
     * changes and GPU readback failure with the original frame intact. */
    mode="depth";
    rejectDepthLayer=1;
    warmModuleStream();
    submitFrame(3,NULL,XR_SUCCESS,0);
    CHECK(rejectDepthLayer==2); /* Depth samples remain mandatory without the optional compositor flag. */
    focus(callPollEvent,XR_SESSION_STATE_VISIBLE);
    submitFrame(0,NULL,XR_SUCCESS,0);
    CHECK(!vkLive && !depthLive && !livePt && !acquireAttempts);
    focus(callPollEvent,XR_SESSION_STATE_FOCUSED);
    warmModuleStream();
    submitFrame(3,NULL,XR_SUCCESS,0);
    // Never combine a missed hand update with a missed depth image.
    active=0;
    submitFrame(0,NULL,XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META,0);
    CHECK(acquireAttempts==1 && !frameReads);
    noDepthFrames(1);
    active=1;
    submitFrame(3,NULL,XR_SUCCESS,0);
    expectHold=1;
    submitFrame(3,NULL,XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META,0);
    expectHold=0;
    active=0;
    noDepthFrames(1);
    active=1;
    submitFrame(3,NULL,XR_SUCCESS,0);
    active=0;
    // Two missed tracking updates may use the last hand as a search
    // seed. Each mesh and SDK plane must follow the NEW depth samples.
    int rendered=maskRenders;
    expectSeed=1;
    scene(3,.38f,.034f);
    submitFrame(3,NULL,XR_SUCCESS,0);
    scene(3,.40f,.045f);
    submitFrame(3,NULL,XR_SUCCESS,0);
    expectSeed=0;
    CHECK(rendered+2==maskRenders);
    noDepthFrames(61);
    CHECK(!depthLive && !vkLive && !livePt);
    active=1;
    warmModuleStream();
    submitFrame(3,NULL,XR_SUCCESS,0);
    mode="off";
    submitFrame(0,NULL,XR_SUCCESS,0);
    CHECK(!depthLive && !vkLive && !livePt && !bodyLive);
    mode="depth";
    warmModuleStream();
    readFailure=1;
    submitFrame(0,NULL,XR_SUCCESS,0);
    CHECK(frameReads==1);
    readFailure=0;
    submitFrame(3,NULL,XR_SUCCESS,0);
    OK(callDestroySession(session));
    rejectDepthLayer=0;

    /* Reproduce an idle Shell provider from the start of a fresh session. */
    OK(callCreateSession(instance,&sessionInfo,&session));
    focus(callPollEvent,XR_SESSION_STATE_FOCUSED);
    testShellDepth(req,instance,session);
    testAcquireOrder(req,instance,session);
    /* Simulate a topology write failure after Shell released its objects. */
    warmModuleStream();
    failIndices=1;
    submitFrame(0,NULL,XR_SUCCESS,0);
    failIndices=0;
    CHECK(frameReads==1 && !livePt && !projectedLive && !running);
    CHECK(meshes[0].state==MESH_FREE && meshes[1].state==MESH_FREE);
    OK(callDestroySession(session));
    OK(callDestroyInstance(instance));
    CHECK(sessionDestroyed==3 && instanceDestroyed==2);
    CHECK(providersCreated==providersDestroyed && chainsCreated==chainsDestroyed);
    CHECK(vkReads>0 && depthCalls>vkReads && bodySamples>0);
}

static void testNegotiation(XrNegotiateApiLayerRequest req, XrApiLayerCreateInfo *ai,
                            XrInstanceCreateInfo ci) {
    /* Shell asks for only the first five extensions. The runtime advertises
     * depth, alpha, and optionally depth testing. If every expanded list
     * fails, retain Shell's original request and disable the overlay. */
    const char *shellNames[7]={0};
    memcpy(shellNames,extensions,5*sizeof(*shellNames));
    ci.enabledExtensionNames=shellNames;
    advertiseDepth=active=1;
    scene(3,.40f,.045f);
    for (int path=0;path<3;++path) {
        int reject=path==2;
        noDepthTest=path==1; /* Depth API alone still works without the optional depth-test extension. */
        int before=nextCalls;
        depthEnabled=1;
        rejectExtensions=reject;
        mode=path==0?"boot_wait":"depth";
        XrInstance instance=XR_NULL_HANDLE;
        OK(req.createApiLayerInstance(&ci,ai,&instance));
        CHECK(instance==INSTANCE && nextCalls==before+1+2*reject);
        CHECK(ci.enabledExtensionCount==5 && ci.enabledExtensionNames==shellNames);
        CHECK(!shellNames[5] && !shellNames[6]);
        CHECK(!rejectExtensions && depthEnabled==!reject);
        LOAD(CreateSession);
        LOAD(PollEvent);
        LOAD(BeginFrame);
        LOAD(EndFrame);
        LOAD(DestroySession);
        LOAD(DestroyInstance);
        CHECK((callEndFrame==fakeEndFrame)==reject);
        beginFrame=callBeginFrame;
        endFrame=callEndFrame;
        XrSessionCreateInfo sc={.type=XR_TYPE_SESSION_CREATE_INFO,.systemId=42,.next=&binding};
        XrSession session=XR_NULL_HANDLE;
        if (!reject) {
            /* A Vulkan binding and the device capability are independently required. */
            for (int i=0;i<2;i++) {
                sc.next=i ? &binding : NULL;
                noCapability=i;
                OK(callCreateSession(instance,&sc,&session));
                focus(callPollEvent,XR_SESSION_STATE_FOCUSED);
                submitFrame(0,NULL,XR_SUCCESS,0);
                CHECK(!depthLive && !acquireAttempts && !frameReads);
                OK(callDestroySession(session));
            }
            noCapability=0;
        }
        OK(callCreateSession(instance,&sc,&session));
        focus(callPollEvent,XR_SESSION_STATE_FOCUSED);
        if (!path) {
            /* Session stays alive while Android boots. Extension negotiation
             * must work, but no tracking/depth work starts in boot_wait. */
            noDepthFrames(120);
            CHECK(!depthLive && !bodyLive && !vkLive && !livePt);
            mode="depth";
        }
        if (!reject) warmModuleStream();
        submitFrame(reject ? 0 : 3,NULL,XR_SUCCESS,0);
        CHECK(depthLive==!reject && frameReads==!reject);
        OK(callDestroySession(session));
        OK(callDestroyInstance(instance));
    }
    CHECK(providersCreated==providersDestroyed && chainsCreated==chainsDestroyed);
}

static void testSceneSwapchain(XrNegotiateApiLayerRequest req, XrInstance instance, XrSession session) {
    // The same depth chain and foreground have different roles. The
    // Shell menu is never a depth cutter. Games retain their scene
    // depth only when a current frame supplied a released depth image.
    int previous=copies;
    showMenu=isShell;
    XrCompositionLayerDepthTestFB writer={
        .type=XR_TYPE_COMPOSITION_LAYER_DEPTH_TEST_FB,.depthMask=XR_TRUE,
        .compareOp=XR_COMPARE_OP_LESS_OR_EQUAL_FB
    };
    projection.next=&writer;
    expectDepthTest=!isShell && !noDepthTest;
    LOAD(CreateSwapchain); LOAD(DestroySwapchain);
    LOAD(AcquireSwapchainImage); LOAD(WaitSwapchainImage); LOAD(ReleaseSwapchainImage);
    appAcquire=callAcquireSwapchainImage; appWait=callWaitSwapchainImage; appRelease=callReleaseSwapchainImage;
    XrSwapchainCreateInfo ci={.type=XR_TYPE_SWAPCHAIN_CREATE_INFO,.width=WIDTH,.height=HEIGHT,
        .format=gl.format?0x81a5:124,.usageFlags=XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
        .sampleCount=1,.faceCount=1,.mipCount=1,.arraySize=2};
    XrSwapchain chain=XR_NULL_HANDLE;
    OK(callCreateSwapchain(session,&ci,&chain));
    CHECK(chain==SCENE_HANDLE && ci.usageFlags==XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
    XrCompositionLayerProjectionView views[2]={0};
    XrCompositionLayerDepthInfoKHR depth[2]={0};
    for (unsigned i=0;i<2;i++) {
        depth[i]=(XrCompositionLayerDepthInfoKHR){.type=XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR,
            .nearZ=INFINITY,.farZ=.1f,.maxDepth=1,.subImage={.swapchain=chain,.imageArrayIndex=i,
            .imageRect.extent={WIDTH,HEIGHT}}};
        views[i]=(XrCompositionLayerProjectionView){.type=XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW,
            .pose={{0,0,0,1},{eyeX(i),0,0}},.fov={-.78539816f,.78539816f,.78539816f,-.78539816f},.next=depth+i};
    }
    projection.viewCount=2; projection.views=views;
    submitDepth=1;
    submitFrame(3,NULL,XR_SUCCESS,0);
    CHECK(copies==previous);
    useDepth=!isShell && !gl.format;
    submitFrame(3,NULL,XR_SUCCESS,0);
    CHECK(copies==previous+useDepth);
    CHECK(strstr(lastSubmission,useDepth?"scene=depth":"scene=reference"));
    CHECK(projection.next==&writer && writer.depthMask==XR_TRUE);
    useDepth=submitDepth=0;
    submitFrame(3,NULL,XR_SUCCESS,0);
    CHECK(strstr(lastSubmission,"scene=reference"));
    if (isShell) {
        // Closing and reopening a menu during a short depth gap must leave
        // the uncut Home mask intact. Do not render a released image.
        int renders=maskRenders;
        expectHold=1;
        showMenu=0;
        submitFrame(3,NULL,XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META,0);
        showMenu=1;
        submitFrame(3,NULL,XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META,0);
        expectHold=0;
        CHECK(renders==maskRenders && maskLive && !maskHeld && !maskReady);
    }
    OK(callDestroySwapchain(chain));
    projection.next=NULL;
    views[0].next=views[1].next=NULL;
    expectDepthTest=0;
    // A quad-only app can occupy the whole display. An opaque game
    // quad over a projection can occlude, a transparent menu cannot.
    showMenu=quadOnly=1;
    submitFrame(3,NULL,XR_SUCCESS,0);
    CHECK(strstr(lastSubmission,"scene=reference"));
    quadOnly=0;
    submitFrame(3,NULL,XR_SUCCESS,0);
    CHECK(strstr(lastSubmission,isShell?"scene=reference":"scene=quad"));
    menu.layerFlags=XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    submitFrame(3,NULL,XR_SUCCESS,0);
    CHECK(strstr(lastSubmission,"scene=reference"));
    menu.layerFlags=0;
    showMenu=0;
    projection.viewCount=0; projection.views=NULL;
}

static void testSoftEdges(XrNegotiateApiLayerRequest req, XrApiLayerCreateInfo *ai,
                          XrInstanceCreateInfo ci) {
    isShell=0;
    iobt="0312";
    depthEnabled=active=1;
    advertiseDepth=softTest=1;
    noDepthTest=rejectDepthLayer=0;
    ci.enabledExtensionCount=8; // game requests all extensions except explicit blending
    for (int reject=0;reject<=1;reject++) {
        mode="depth";
        /* A camera background consumes one of four available slots. */
        layerLimit=reject?16:4;
        XrInstance instance=XR_NULL_HANDLE;
        OK(req.createApiLayerInstance(&ci,ai,&instance));
        LOAD(CreateSession);
        LOAD(PollEvent);
        LOAD(BeginFrame);
        LOAD(EndFrame);
        LOAD(CreatePassthroughFB);
        LOAD(CreatePassthroughLayerFB);
        LOAD(DestroyPassthroughLayerFB);
        LOAD(DestroyPassthroughFB);
        LOAD(DestroySession);
        LOAD(DestroyInstance);
        beginFrame=callBeginFrame;
        endFrame=callEndFrame;
        XrSession session=XR_NULL_HANDLE;
        XrSessionCreateInfo sc={.type=XR_TYPE_SESSION_CREATE_INFO,.systemId=42,.next=&binding};
        OK(callCreateSession(instance,&sc,&session));
        focus(callPollEvent,XR_SESSION_STATE_FOCUSED);
        XrPassthroughCreateInfoFB pci={
            .type=XR_TYPE_PASSTHROUGH_CREATE_INFO_FB,.flags=XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB
        };
        XrPassthroughFB pt=XR_NULL_HANDLE;
        OK(callCreatePassthroughFB(session,&pci,&pt));
        XrPassthroughLayerCreateInfoFB lci={
            .type=XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB,.passthrough=pt,
            .purpose=XR_PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB,
            .flags=XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB
        };
        OK(callCreatePassthroughLayerFB(session,&lci,&reconstruction.layerHandle));
        scene(3,.4f,.045f);
        warmModuleStream();
        int providers=providersCreated, chains=chainsCreated;
        diagonalScene();
        int layersCreated=projectedCreated, reports=submissionReports;
        submitFrame(3,NULL,XR_SUCCESS,0);
        CHECK(projectedLive && resumed && attachedCount==2);
        CHECK(submissionReports==reports+1);
        CHECK(strstr(lastSubmission,"rows=bottom edge=soft filter=q3-soft") && strstr(lastSubmission,"route=soft"));
        CHECK(maskLive);
        if (!reject) {
            // With a menu and camera layer the game leaves one free slot.
            // Wait for two slots without disturbing the application's menu.
            showMenu=1;
            int before=maskRenders;
            noDepthFrames(1);
            CHECK(before==maskRenders && !maskReady && !maskHeld);
            showMenu=0;
            submitFrame(3,NULL,XR_SUCCESS,0);
            CHECK(before+1==maskRenders && projectedCreated==layersCreated+1);
        }
        OK(callDestroyPassthroughLayerFB(reconstruction.layerHandle));
        scene(3,.4f,.045f);
        submitFrame(3,NULL,XR_SUCCESS,0);
        CHECK(maskLive && strstr(lastSubmission,"edge=soft filter=q3-soft scene=reference"));
        CHECK(strstr(lastSubmission,"route=soft"));
        reports=submissionReports;
        if (!reject) {
            XrCompositionLayerDepthTestFB writer={
                .type=XR_TYPE_COMPOSITION_LAYER_DEPTH_TEST_FB,.depthMask=XR_TRUE,
                .compareOp=XR_COMPARE_OP_LESS_OR_EQUAL_FB
            };
            projection.next=&writer;
            expectDepthTest=1;
            for (int i=1;i<=2;i++) {
                scene(i,.4f,.045f);
                submitFrame(i,NULL,XR_SUCCESS,0);
            }
            CHECK(projection.next==&writer && writer.depthMask==XR_TRUE);
            projection.next=NULL;
            expectDepthTest=0;
            scene(0,.4f,.045f);
            submitFrame(0,NULL,XR_SUCCESS,0);
            CHECK(frameReads==1);
            testDepthRows();
            scene(3,.4f,.045f);
            handShift=3;
            submitFrame(0,NULL,XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META,0);
            handShift=0;
            submitFrame(3,NULL,XR_SUCCESS,0);
            cameraEventTest(callPollEvent,XR_PASSTHROUGH_STATE_CHANGED_RECOVERABLE_ERROR_BIT_FB);
            noDepthFrames(2);
            CHECK(running && livePt==pt);
            cameraEventTest(callPollEvent,XR_PASSTHROUGH_STATE_CHANGED_RESTORED_ERROR_BIT_FB);
            submitFrame(3,NULL,XR_SUCCESS,0);
            // Reproduce gaps in the 12-17 second interval. Stable hand
            // poses can bridge at most two misses, never motion or new data.
            expectHold=1;
            submitFrame(3,NULL,XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META,0);
            submitFrame(3,NULL,XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META,0);
            expectHold=0;
            submitFrame(0,NULL,XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META,0);
            submitFrame(3,NULL,XR_SUCCESS,0);
            readFailure=expectHold=1;
            submitFrame(3,NULL,XR_SUCCESS,0);
            expectHold=0;
            handShift=3;
            submitFrame(0,NULL,XR_SUCCESS,0);
            handShift=readFailure=0;
            submitFrame(3,NULL,XR_SUCCESS,0);
            scene(0,.4f,.045f);
            submitFrame(0,NULL,XR_SUCCESS,0);
            submitFrame(0,NULL,XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META,0);
            scene(3,.4f,.045f);
            submitFrame(3,NULL,XR_SUCCESS,0);
            displayTime+=50000000;
            submitFrame(0,NULL,XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META,0);
            // No camera-only fallback even if the same mask acquisition
            // times out repeatedly. Resume with that exact image.
            scene(3,.4f,.045f);
            int renders=maskRenders;
            maskTimeout=1;
            int oldReports=submissionReports;
            for (int timeout=0;timeout<12;timeout++) submitFrame(0,NULL,XR_SUCCESS,0);
            CHECK(maskHeld && renders==maskRenders && running);
            CHECK(oldReports==submissionReports && !maskReady);
            maskTimeout=0;
            submitFrame(3,NULL,XR_SUCCESS,0);
            CHECK(!maskHeld && renders+1==maskRenders);
            // A busy GPU fence skips only this frame. A failed dispatch
            // releases the waited image, then reopens a clean mask.
            renders=maskRenders;
            oldReports=submissionReports;
            maskBusy=1;
            submitFrame(0,NULL,XR_SUCCESS,0);
            maskBusy=0;
            CHECK(frameReads==1 && maskLive && !maskHeld && !maskReady);
            CHECK(renders==maskRenders && oldReports==submissionReports);
            submitFrame(3,NULL,XR_SUCCESS,0);
            CHECK(renders+1==maskRenders);
            int releases=maskReleases, failures=failedRenders;
            oldReports=submissionReports;
            maskRenderFailure=1;
            submitFrame(0,NULL,XR_SUCCESS,0);
            maskRenderFailure=0;
            CHECK(!maskLive && !maskHeld && !maskReady);
            CHECK(maskReleases==releases+1 && failedRenders==failures+1);
            CHECK(renders+1==maskRenders && oldReports==submissionReports);
            noDepthFrames(1);
            submitFrame(3,NULL,XR_SUCCESS,0);
            CHECK(maskLive && !maskHeld && renders+2==maskRenders);
            // Games must stop when their hand tracker is inactive.
            active=0;
            noDepthFrames(1);
            active=1;
            testSceneSwapchain(req,instance,session);
            submitFrame(3,NULL,XR_SUCCESS,0);
            OK(callCreatePassthroughLayerFB(session,&lci,&reconstruction.layerHandle));
            submitFrame(3,NULL,XR_SUCCESS,0);
            CHECK(strstr(lastSubmission,"route=soft"));
        } else {
            /* A failed EndFrame consumes the frame. Do not submit it again,
             * announce success, or retain stale foreground geometry. */
            frameResult=XR_ERROR_LAYER_INVALID;
            submitFrame(3,NULL,XR_SUCCESS,0);
            frameResult=XR_SUCCESS;
            CHECK(submissionReports==reports);
            CHECK(!projectedLive && !resumed && !attachedCount && running && !mrLive);
            CHECK(!depthLive && !vkLive);
            noDepthFrames(3);
            CHECK(submissionReports==reports && !maskLive && !projectedLive);
            OK(callCreatePassthroughLayerFB(session,&lci,&reconstruction.layerHandle));
        }
        CHECK(projectedCreated==layersCreated+1);
        CHECK(providersCreated==providers && chainsCreated==chains);
        mode="off";
        noDepthFrames(1);
        CHECK(running && mrLive && livePt==pt && !resumed && !vkLive && !depthLive);
        OK(callDestroyPassthroughLayerFB(reconstruction.layerHandle));
        OK(callDestroyPassthroughFB(pt));
        CHECK(!projectedLive);
        for (int i=0;i<MESH_SLOTS;i++) CHECK(meshes[i].state==MESH_FREE);
        if (!reject) {
            /* In the virtual scene the module owns passthrough. A rejected
             * compositor depth flag does not preclude soft Depth API masks.
             * Off releases all layers without explicit calls from the game. */
            mode="depth";
            warmModuleStream();
            rejectDepthLayer=1;
            submitFrame(3,NULL,XR_SUCCESS,0);
            CHECK(projectedLive && running && rejectDepthLayer==2);
            rejectDepthLayer=0;
            mode="off";
            noDepthFrames(1);
            CHECK(!livePt && !projectedLive && !depthLive && !vkLive);
            for (int i=0;i<MESH_SLOTS;i++) CHECK(meshes[i].state==MESH_FREE);
        }
        OK(callDestroySession(session));
        OK(callDestroyInstance(instance));
    }
    CHECK(providersCreated==providersDestroyed && chainsCreated==chainsDestroyed && starts==stops);
    CHECK(!maskLive && !virtualLive && !copyLive && maskRenders>10);
    for (int i=0;i<2;i++) {
        // No explicit alpha or no second slot. Preserve the app's frame
        // without spending sensor bandwidth or submitting raw geometry.
        int reports=submissionReports;
        mode="depth";
        rejectAlpha=i;
        layerLimit=i?16:2;
        XrInstance instance=XR_NULL_HANDLE;
        OK(req.createApiLayerInstance(&ci,ai,&instance));
        if (i) CHECK(rejectAlpha==2);
        LOAD(CreateSession); LOAD(BeginFrame); LOAD(EndFrame);
        LOAD(PollEvent); LOAD(DestroySession); LOAD(DestroyInstance);
        beginFrame=callBeginFrame;
        endFrame=callEndFrame;
        XrSession session=XR_NULL_HANDLE;
        XrSessionCreateInfo sc={.type=XR_TYPE_SESSION_CREATE_INFO,.systemId=42,.next=&binding};
        OK(callCreateSession(instance,&sc,&session));
        focus(callPollEvent,XR_SESSION_STATE_FOCUSED);
        scene(3,.4f,.045f);
        noDepthFrames(WARM_FRAMES+2);
        CHECK(!maskLive && !livePt && !depthLive && reports==submissionReports);
        OK(callDestroySession(session));
        OK(callDestroyInstance(instance));
    }
    isShell=1;
    iobt="";
    puts("MR SDK overlay, bounded gap handling, timeout and one-slot pass-through passed");
    puts("SDK mask composition, scene copy lifetime, busy GPU, dispatch failure and rejection passed");
}

#include "home_mock.inc"
#include "iobt_mock.inc"
#include "game_mock.inc"
#include "controller_mock.inc"

int main(void) {
    XrNegotiateLoaderInfo loader={
        .structType=XR_LOADER_INTERFACE_STRUCT_LOADER_INFO,
        .structVersion=XR_LOADER_INFO_STRUCT_VERSION,.structSize=sizeof(loader),
        .minInterfaceVersion=1,.maxInterfaceVersion=XR_CURRENT_LOADER_API_LAYER_VERSION,
        .minApiVersion=XR_MAKE_VERSION(1,0,0),.maxApiVersion=XR_CURRENT_API_VERSION
    };
    XrNegotiateApiLayerRequest req={
        .structType=XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST,
        .structVersion=XR_API_LAYER_INFO_STRUCT_VERSION,.structSize=sizeof(req)
    };
    OK(xrNegotiateLoaderApiLayerInterface(&loader,NAME,&req));
    CHECK(req.layerInterfaceVersion==1 && req.getInstanceProcAddr && req.createApiLayerInstance);
    PFN_xrVoidFunction init=NULL;
    CHECK(req.getInstanceProcAddr(XR_NULL_HANDLE,"xrInitializeLoaderKHR",&init)==XR_ERROR_FUNCTION_UNSUPPORTED && !init);
    XrApiLayerNextInfo next={
        .structType=XR_LOADER_INTERFACE_STRUCT_API_LAYER_NEXT_INFO,
        .structVersion=XR_API_LAYER_NEXT_INFO_STRUCT_VERSION,.structSize=sizeof(next),
        .layerName=NAME,.nextGetInstanceProcAddr=fakeGipa,.nextCreateApiLayerInstance=nextCreate
    };
    XrApiLayerCreateInfo ai={
        .structType=XR_LOADER_INTERFACE_STRUCT_API_LAYER_CREATE_INFO,
        .structVersion=XR_API_LAYER_CREATE_INFO_STRUCT_VERSION,.structSize=sizeof(ai),.nextInfo=&next
    };
    XrInstanceCreateInfo ci={
        .type=XR_TYPE_INSTANCE_CREATE_INFO,.enabledExtensionCount=5,.enabledExtensionNames=extensions,
        .applicationInfo={.applicationName="com.oculus.vrshell",.apiVersion=XR_MAKE_VERSION(1,0,0)}
    };
    XrInstance instance=XR_NULL_HANDLE;
    OK(req.createApiLayerInstance(&ci,&ai,&instance));
    CHECK(nextCalls==1 && instance==INSTANCE && ai.nextInfo==&next);

    /* No depth extension and no advertised additions. Even with valid
     * joints, leave all downstream functions and frames untouched. */
    LOAD(CreateSession);
    LOAD(EndFrame);
    LOAD(DestroySession);
    LOAD(DestroyInstance);
    CHECK(callCreateSession==fakeCreateSession && callEndFrame==fakeEndFrame);
    XrSessionCreateInfo sc={.type=XR_TYPE_SESSION_CREATE_INFO,.systemId=42,.next=&binding};
    XrSession session=XR_NULL_HANDLE;
    OK(callCreateSession(instance,&sc,&session));
    beginFrame=fakeBeginFrame;
    endFrame=callEndFrame;
    active=1;
    submitFrame(0,NULL,XR_SUCCESS,0);
    CHECK(!depthCalls && !updates && !vkReads);
    OK(callDestroySession(session));
    OK(callDestroyInstance(instance));
    testDepth(req,&ai,ci);
    testNegotiation(req,&ai,ci);
    testHomeSoft(req,&ai,ci);
    testHomeSources(req,&ai,ci);
    testSoftEdges(req,&ai,ci);
    testIOBT(req,&ai,ci);
    testGlobalOverlay(req,&ai,ci);
    testControllers(req,&ai,ci);
    puts("loader and stereo depth integration tests passed");
    return 0;
}
