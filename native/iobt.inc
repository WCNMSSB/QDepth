// Included by layer.c. All calls hold the session lock. The local joint
// storage belongs to one frame and is never exposed to another process.
typedef struct {
    DepthArm arm[2];
    XrBodyJointLocationFB joints[XR_FULL_BODY_JOINT_COUNT_META];
    XrBodyTrackingFidelityMETA fidelity;
    unsigned sides;
} BodySample;

static int depth_requested(int negotiating);
static int global_enabled(void) {
    char value[96]={0};
    return __system_property_get("debug.q3depth.iobt",value)>0 && !strcmp(value,"0312");
}
static const char *fidelity_name(XrBodyTrackingFidelityMETA f) {
    return f==XR_BODY_TRACKING_FIDELITY_HIGH_META?"high":
        f==XR_BODY_TRACKING_FIDELITY_LOW_META?"low":"unknown";
}
static const char *body_owner(void) {
    return !s.body.handle?"none":s.body.owned?"module":"app";
}
static void body_report(const char *state,XrBodyTrackingFidelityMETA fidelity,
                        unsigned sides,XrResult result) {
    BodyState *b=&s.body;
    unsigned code=(sides<<4) | (b->owned?8u:b->handle?4u:0u) |
        (fidelity==XR_BODY_TRACKING_FIDELITY_HIGH_META?2u:
         fidelity==XR_BODY_TRACKING_FIDELITY_LOW_META?1u:0u);
    if (b->state && !strcmp(b->state,state) && b->code==code && b->result==result &&
            b->tick-b->report<480) return;
    LOG("IOBT state=%s owner=%s fidelity=%s arms=%u result=%d",
        state,body_owner(),fidelity_name(fidelity),sides,result);
    b->state=state;
    b->code=code;
    b->result=result;
    b->report=b->tick;
}

// Query separately from environment depth. Runtimes rejecting an optional
// fidelity structure may still support FB poses and the existing depth path.
static void body_capabilities(XrInstance instance,XrSystemId id) {
    BodyState *b=&s.body;
    if (!api.CreateBodyTrackerFB) return;
    XrSystemPropertiesBodyTrackingFidelityMETA f={
        .type=XR_TYPE_SYSTEM_PROPERTIES_BODY_TRACKING_FIDELITY_META};
    XrSystemBodyTrackingPropertiesFB body={.type=XR_TYPE_SYSTEM_BODY_TRACKING_PROPERTIES_FB,
        .next=fidelity_enabled?&f:NULL};
    XrSystemProperties p={.type=XR_TYPE_SYSTEM_PROPERTIES,.next=&body};
    XrResult r=api.GetSystemProperties(instance,id,&p);
    if (XR_FAILED(r) && body.next) {
        body.next=NULL;
        r=api.GetSystemProperties(instance,id,&p);
    }
    b->supported=XR_SUCCEEDED(r) && body.supportsBodyTracking;
    b->status=b->supported && body.next!=NULL && f.supportsBodyTrackingFidelity;
    b->can_request=b->status && api.RequestBodyTrackingFidelityMETA;
    LOG("IOBT capabilities body=%d fidelity=%d request=%d result=%d",
        b->supported,b->status,b->can_request,r);
}
static void body_set(XrBodyTrackerFB handle,unsigned count,int owned) {
    BodyState *b=&s.body;
    b->handle=handle;
    b->count=count;
    b->owned=owned;
    b->restore=0;
    b->app_request=0;
    b->create_at=b->request_at=b->locate_at=b->stop_retry=0;
    b->state=NULL;
}
static XrResult release_body(void) {
    BodyState *b=&s.body;
    XrResult r=XR_SUCCESS;
    if (b->owned && b->handle) {
        r=api.DestroyBodyTrackerFB(b->handle);
        if (r==XR_ERROR_HANDLE_INVALID) r=XR_SUCCESS;
        if (XR_SUCCEEDED(r)) body_set(NULL,0,0);
        else LOG("IOBT destroy failed result=%d",r);
    } else if (b->handle && b->restore) {
        r=api.RequestBodyTrackingFidelityMETA(b->handle,b->restore);
        LOG("IOBT restore=%s owner=app result=%d",fidelity_name(b->restore),r);
        if (XR_SUCCEEDED(r)) b->restore=0;
    }
    b->create_at=b->request_at=b->locate_at=0;
    return r;
}
static void pause_body(void) {
    BodyState *b=&s.body;
    if (!b->running && !b->owned && !b->restore) return;
    if (b->stop_retry && --b->stop_retry) return;
    b->running=0;
    XrResult r=release_body();
    if (XR_FAILED(r)) b->stop_retry=90;
    body_report(XR_FAILED(r)?"error":"paused",0,0,r);
}
static XrResult onCreateBodyTrackerFB(XrSession session,const XrBodyTrackerCreateInfoFB *ci,XrBodyTrackerFB *out) {
    take();
    // Give up our slot before the application asks. Don't alter its joint set.
    if (session==s.session && s.body.owned) release_body();
    XrResult r=api.CreateBodyTrackerFB(session,ci,out);
    if (XR_SUCCEEDED(r) && session==s.session && ci && out && *out) {
        unsigned count=ci->bodyJointSet==XR_BODY_JOINT_SET_DEFAULT_FB?XR_BODY_JOINT_COUNT_FB:
            ci->bodyJointSet==XR_BODY_JOINT_SET_FULL_BODY_META?XR_FULL_BODY_JOINT_COUNT_META:0;
        body_set(*out,count,0);
        LOG("IOBT app tracker joints=%u",count);
    }
    give();
    return r;
}
static XrResult onDestroyBodyTrackerFB(XrBodyTrackerFB body) {
    take();
    XrResult r=api.DestroyBodyTrackerFB(body);
    if (body && body==s.body.handle && XR_SUCCEEDED(r)) body_set(NULL,0,0);
    give();
    return r;
}
static XrResult onRequestBodyTrackingFidelityMETA(XrBodyTrackerFB body,XrBodyTrackingFidelityMETA fidelity) {
    take();
    XrResult r=api.RequestBodyTrackingFidelityMETA(body,fidelity);
    if (body && body==s.body.handle && !s.body.owned && XR_SUCCEEDED(r)) {
        // Preserve the last preference accepted on behalf of the application.
        s.body.app_request=fidelity;
        s.body.restore=0;
    }
    give();
    return r;
}

// Ask as soon as input focus is granted, before we start passthrough. Retry
// transient failures on the frame clock, even when there is no projection.
static int ensure_body(void) {
    BodyState *b=&s.body;
    b->stop_retry=0;
    b->running=1;
    if (!b->supported || (!overlay_enabled && !b->can_request)) {
        body_report("unavailable",0,0,XR_ERROR_FEATURE_UNSUPPORTED);
        return 0;
    }
    if (!b->handle) {
        if (b->tick<b->create_at) return 0;
        XrBodyTrackerCreateInfoFB ci={.type=XR_TYPE_BODY_TRACKER_CREATE_INFO_FB,
            .bodyJointSet=XR_BODY_JOINT_SET_DEFAULT_FB};
        XrBodyTrackerFB body=NULL;
        XrResult r=api.CreateBodyTrackerFB(s.session,&ci,&body);
        if (XR_FAILED(r) || !body) {
            b->create_at=b->tick+120;
            body_report("waiting",0,0,r);
            return 0;
        }
        body_set(body,XR_BODY_JOINT_COUNT_FB,1);
    }
    if (!b->count) {
        body_report("unavailable",0,0,XR_ERROR_FEATURE_UNSUPPORTED);
        return 0;
    }
    if (b->can_request && b->tick>=b->request_at) {
        XrResult r=api.RequestBodyTrackingFidelityMETA(b->handle,XR_BODY_TRACKING_FIDELITY_HIGH_META);
        LOG("IOBT request=high owner=%s result=%d",body_owner(),r);
        if (XR_SUCCEEDED(r) && !b->owned && b->app_request!=XR_BODY_TRACKING_FIDELITY_HIGH_META)
            b->restore=b->app_request?b->app_request:XR_BODY_TRACKING_FIDELITY_LOW_META;
        b->request_at=b->tick+360;
    }
    return 1;
}
static XrResult ensure_local(void) {
    if (s.local) return XR_SUCCESS;
    XrReferenceSpaceCreateInfo ci={.type=XR_TYPE_REFERENCE_SPACE_CREATE_INFO,
        .referenceSpaceType=XR_REFERENCE_SPACE_TYPE_LOCAL,.poseInReferenceSpace.orientation.w=1};
    XrSpace local=NULL;
    XrResult r=api.CreateReferenceSpace(s.session,&ci,&local);
    if (XR_SUCCEEDED(r)) s.local=local;
    return r;
}
static const XrVector3f *body_pos(const BodySample *sample,XrBodyJointFB index) {
    const XrBodyJointLocationFB *j=&sample->joints[index];
    return (j->locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)?&j->pose.position:NULL;
}
static void sample_body(XrTime time,BodySample *sample) {
    BodyState *b=&s.body;
    ++b->tick;
    if (!ensure_body() || b->tick<b->locate_at) return;
    XrResult r=ensure_local();
    if (XR_FAILED(r)) {
        b->locate_at=b->tick+120;
        body_report("error",0,0,r);
        return;
    }
    XrBodyJointsLocateInfoFB info={.type=XR_TYPE_BODY_JOINTS_LOCATE_INFO_FB,
        .baseSpace=s.local,.time=time};
    XrBodyTrackingFidelityStatusMETA f={.type=XR_TYPE_BODY_TRACKING_FIDELITY_STATUS_META};
    XrBodyJointLocationsFB loc={.type=XR_TYPE_BODY_JOINT_LOCATIONS_FB,
        .jointCount=b->count,.jointLocations=sample->joints,.next=b->status?&f:NULL};
    r=api.LocateBodyJointsFB(b->handle,&info,&loc);
    if (r!=XR_SUCCESS) {
        if (r==XR_ERROR_VALIDATION_FAILURE && b->status) {
            b->status=0; // Older runtime, retry FB without the optional output.
        } else if (r==XR_ERROR_HANDLE_INVALID && b->owned) {
            body_set(NULL,0,0);
            b->create_at=b->tick+120;
        } else b->locate_at=b->tick+30;
        body_report("error",0,0,r);
        return;
    }
    if (!loc.isActive || loc.jointCount!=b->count || loc.time<=0 ||
        (loc.time>time?loc.time-time:time-loc.time)>100000000) {
        body_report("inactive",0,0,r);
        return;
    }
    if (f.fidelity!=XR_BODY_TRACKING_FIDELITY_HIGH_META && f.fidelity!=XR_BODY_TRACKING_FIDELITY_LOW_META)
        f.fidelity=0;
    sample->fidelity=f.fidelity;
    if (f.fidelity==XR_BODY_TRACKING_FIDELITY_HIGH_META) b->request_at=b->tick+360;
    if (!(loc.confidence>=.40f && loc.confidence<=1.f)) {
        body_report("low-confidence",f.fidelity,0,r);
        return;
    }
    for (int i=0;i<2;i++) {
#define JOINT(name) body_pos(sample,i?XR_BODY_JOINT_RIGHT_##name##_FB:XR_BODY_JOINT_LEFT_##name##_FB)
        sample->arm[i]=(DepthArm){.wrist=JOINT(HAND_WRIST),.palm=JOINT(HAND_PALM),
            .twist=JOINT(HAND_WRIST_TWIST),.elbow=JOINT(ARM_LOWER),.shoulder=JOINT(ARM_UPPER)};
#undef JOINT
        if (depth_arm_valid(&sample->arm[i])) sample->sides|=1u<<i;
    }
    body_report(sample->sides?"active":"no-joints",f.fidelity,sample->sides,r);
}
