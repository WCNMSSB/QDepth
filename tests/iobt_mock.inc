/* Drive the same OpenXR entry points as the app, with no app-initiated
 * body calls except where explicitly testing tracker ownership. */
static void emptyFrames(int count) {
    for (int i=0;i<count;i++) {
        int frames=ended;
        XrFrameBeginInfo begin={.type=XR_TYPE_FRAME_BEGIN_INFO};
        XrFrameEndInfo frame={.type=XR_TYPE_FRAME_END_INFO,.displayTime=(displayTime+=11111111),
            .environmentBlendMode=XR_ENVIRONMENT_BLEND_MODE_OPAQUE};
        io.emptyFrame=&frame;
        OK(beginFrame(SESSION,&begin));
        OK(endFrame(SESSION,&frame));
        CHECK(ended==frames+1 && !inFrame);
        io.emptyFrame=NULL;
    }
}

static void shellIOBT(PFN_xrPollEvent poll, int rejected) {
    scene(3,.40f,.045f);
    focus(poll,XR_SESSION_STATE_FOCUSED);
    CHECK(bodyLive && io.creates==1 && io.high==!rejected);
    int samples=bodySamples;
    warmModuleStream();
    CHECK(bodySamples==samples+WARM_FRAMES);
    submitFrame(3,NULL,XR_SUCCESS,0);
    CHECK(strstr(lastSubmission,"edge=soft filter=q3-soft"));
    CHECK(strstr(lastSubmission,rejected?"body=3 fidelity=unknown":"body=3 fidelity=high"));
    if (!rejected) {
        CHECK(!strcmp(lastIOBT,"IOBT state=active owner=module fidelity=high arms=3 result=0"));
        io.reported=XR_BODY_TRACKING_FIDELITY_LOW_META;
    }
    int renders=maskRenders;
    submitFrame(3,NULL,XR_SUCCESS,0);
    CHECK(maskRenders==renders+1 && maskLive && strstr(lastSubmission,"edge=soft filter=q3-soft"));
    CHECK(strstr(lastSubmission,rejected?"body=3 fidelity=unknown":"body=3 fidelity=low"));
    if (!rejected) CHECK(!strcmp(lastIOBT,"IOBT state=active owner=module fidelity=low arms=3 result=0"));

    /* Stale coordinates remain in the returned arrays. Each bad sample
     * must drop the overlay immediately, even after a successful frame. */
    io.confidence=.1f;
    noDepthFrames(1);
    CHECK(strstr(lastIOBT,"state=low-confidence"));
    io.confidence=.9f;
    io.inactive=1;
    noDepthFrames(1);
    io.inactive=0;
    io.stale=1;
    noDepthFrames(1);
    io.stale=0;
    io.invalid=1;
    noDepthFrames(1);
    io.invalid=0;
    submitFrame(0,NULL,XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META,0);
    CHECK(acquireAttempts==1 && !frameReads);
    scene(0,.40f,.045f);
    submitFrame(0,NULL,XR_SUCCESS,0);
    CHECK(frameReads==1);
    scene(3,.40f,.045f);
    submitFrame(3,NULL,XR_SUCCESS,0);
    io.failLocate=1;
    noDepthFrames(1);
    io.failLocate=0;
    CHECK(strstr(lastIOBT,"state=error"));
    focus(poll,XR_SESSION_STATE_VISIBLE);
    CHECK(!bodyLive && io.destroys==1 && !depthLive && !livePt);
    focus(poll,XR_SESSION_STATE_FOCUSED);
    CHECK(bodyLive && io.creates==2);
    mode="off";
    noDepthFrames(1);
    CHECK(!bodyLive && io.destroys==2 && !depthLive && !livePt);
}

static void appIOBT(XrNegotiateApiLayerRequest req, XrInstance instance, PFN_xrPollEvent poll) {
    int samples=bodySamples;
    io.failCreate=1;
    focus(poll,XR_SESSION_STATE_FOCUSED);
    CHECK(io.creates==1 && !bodyLive && !io.high);
    io.failCreate=0;
    emptyFrames(119);
    CHECK(io.creates==1 && bodySamples==samples);
    emptyFrames(1);
    CHECK(io.creates==2 && bodyLive && io.high==1 && bodySamples==samples+1);
    CHECK(!strcmp(lastIOBT,"IOBT state=active owner=module fidelity=high arms=3 result=0"));
    if (!io.appBody) {
        /* No body extensions in the original app. The module keeps
         * sampling even while the app submits frames without layers. */
        emptyFrames(125);
        CHECK(bodySamples==samples+126 && io.creates==2 && io.high==1);
        // A valid request may be ignored or fail. Throttle retries and
        // distinguish the actual reported state from the preference.
        io.reported=XR_BODY_TRACKING_FIDELITY_LOW_META;
        emptyFrames(359);
        CHECK(io.high==1 && strstr(lastIOBT,"fidelity=low"));
        io.failHigh=1;
        emptyFrames(1);
        CHECK(io.high==2 && bodyLive && io.creates==2);
        io.failHigh=0;
        emptyFrames(360);
        CHECK(io.high==3 && strstr(lastIOBT,"fidelity=low"));
        io.reported=XR_BODY_TRACKING_FIDELITY_HIGH_META;
        emptyFrames(480);
        CHECK(io.high==3 && strstr(lastIOBT,"fidelity=high"));
        iobt="";
        io.failDestroy=1;
        emptyFrames(1);
        CHECK(bodyLive && strstr(lastIOBT,"state=error"));
        io.failDestroy=0;
        emptyFrames(89);
        CHECK(bodyLive);
        emptyFrames(1);
        CHECK(!bodyLive && io.destroys==1 && bodySamples==samples+1326);
        return;
    }

    /* The app needs the slot. Its 84-joint layout must be preserved.
     * An unfocused or disabled layer must not change its fidelity. */
    LOAD(CreateBodyTrackerFB); LOAD(DestroyBodyTrackerFB);
    XrBodyTrackerCreateInfoFB info={.type=XR_TYPE_BODY_TRACKER_CREATE_INFO_FB,
        .bodyJointSet=XR_BODY_JOINT_SET_FULL_BODY_META};
    XrBodyTrackerFB tracker=NULL;
    OK(callCreateBodyTrackerFB(SESSION,&info,&tracker));
    CHECK(bodyLive && io.creates==3 && io.destroys==1 && io.jointCount==XR_FULL_BODY_JOINT_COUNT_META);
    focus(poll,XR_SESSION_STATE_VISIBLE);
    emptyFrames(2);
    CHECK(bodyLive && io.high==1 && !io.low && bodySamples==samples+1);
    mode="off";
    focus(poll,XR_SESSION_STATE_FOCUSED);
    emptyFrames(2);
    CHECK(bodyLive && io.high==1 && !io.low && bodySamples==samples+1);
    mode="depth";
    emptyFrames(1);
    CHECK(io.high==2 && bodySamples==samples+2 && strstr(lastIOBT,"owner=app fidelity=high"));
    focus(poll,XR_SESSION_STATE_VISIBLE);
    CHECK(bodyLive && io.low==1 && io.destroys==1);
    focus(poll,XR_SESSION_STATE_FOCUSED);
    CHECK(io.high==3);
    // If the application already prefers HIGH, never lower it on pause.
    LOAD(RequestBodyTrackingFidelityMETA);
    OK(callRequestBodyTrackingFidelityMETA(tracker,XR_BODY_TRACKING_FIDELITY_HIGH_META));
    focus(poll,XR_SESSION_STATE_VISIBLE);
    CHECK(io.low==1 && bodyLive);
    focus(poll,XR_SESSION_STATE_FOCUSED);
    CHECK(io.high==5);
    OK(callDestroyBodyTrackerFB(tracker));
    CHECK(!bodyLive && io.destroys==2);
    emptyFrames(1);
    CHECK(bodyLive && io.creates==4 && io.high==6 && io.jointCount==XR_BODY_JOINT_COUNT_FB);
    CHECK(bodySamples==samples+3 && strstr(lastIOBT,"owner=module fidelity=high"));
    iobt="";
    emptyFrames(2);
    CHECK(!bodyLive && io.destroys==3 && bodySamples==samples+3);
}

static void testIOBT(XrNegotiateApiLayerRequest req, XrApiLayerCreateInfo *ai, XrInstanceCreateInfo ci) {
    enum { SHELL_NO_HANDS, SHELL_HANDS_IDLE, SHELL_NO_BLEND, SHELL_RETRY, APP_OFF, APP_NO_BODY, APP_NO_FIDELITY,
           APP_RETRY, APP_NO_BODY_CAP, APP_NO_FIDELITY_CAP, APP_TRACK, APP_OWN };
    for (int path=SHELL_NO_HANDS;path<=APP_OWN;path++) {
        memset(&io,0,sizeof(io));
        io.original=&ci;
        io.confidence=.9f;
        io.reported=XR_BODY_TRACKING_FIDELITY_HIGH_META;
        isShell=depthEnabled=path<=SHELL_RETRY;
        active=0;
        bodyArms=advertiseDepth=1;
        bodyCap=path!=APP_NO_BODY_CAP;
        fidelityCap=path!=APP_NO_FIDELITY_CAP;
        mode="depth";
        iobt=path==APP_OFF || isShell ? "" : "0312";
        io.noHands=path!=SHELL_HANDS_IDLE;
        io.rejectBlend=path==SHELL_NO_BLEND;
        io.noBody=path==APP_NO_BODY;
        io.noFidelity=path==APP_NO_FIDELITY;
        io.appBody=path==APP_OWN;
        int retry=io.rejectFidelity=path==SHELL_RETRY || path==APP_RETRY;
        io.additions=(path==APP_OFF || io.noBody || io.noFidelity || io.appBody)?0:2;
        lastIOBT[0]=lastSubmission[0]=0;
        const char *original[10]={0};
        unsigned n=0;
        if (isShell) {
            for (unsigned i=0;i<9;i++)
                if (i!=3 && (i!=2 || !io.noHands) && (i!=8 || !io.rejectBlend)) original[n++]=extensions[i];
        } else if (io.appBody) {
            original[n++]=XR_FB_BODY_TRACKING_EXTENSION_NAME;
            original[n++]=XR_META_BODY_TRACKING_FIDELITY_EXTENSION_NAME;
            original[n++]="XR_META_body_tracking_full_body";
        }
        ci.enabledExtensionCount=n;
        ci.enabledExtensionNames=n?original:NULL;
        strcpy(ci.applicationInfo.applicationName,isShell?"com.oculus.vrshell":"org.example.xr");
        XrInstance instance=NULL;
        int calls=nextCalls;
        OK(req.createApiLayerInstance(&ci,ai,&instance));
        CHECK(nextCalls==calls+1+retry+2*io.rejectBlend && instance==INSTANCE && !io.rejectFidelity);
        CHECK(ci.enabledExtensionCount==n && ci.enabledExtensionNames==(n?original:NULL));
        CHECK(!original[n] && !original[n+1]);
        LOAD(CreateSession); LOAD(BeginFrame); LOAD(EndFrame);
        LOAD(PollEvent); LOAD(DestroySession); LOAD(DestroyInstance);
        beginFrame=callBeginFrame;
        endFrame=callEndFrame;
        int passthrough=path>=APP_OFF && path<=APP_RETRY;
        CHECK((callCreateSession==fakeCreateSession)==passthrough && (endFrame==fakeEndFrame)==passthrough);
        XrSessionCreateInfo sc={.type=XR_TYPE_SESSION_CREATE_INFO,.systemId=42,.next=isShell?&binding:NULL};
        XrSession session=NULL;
        OK(callCreateSession(instance,&sc,&session));
        CHECK(!bodyLive && !io.creates && !io.high);
        if (io.rejectBlend) {
            scene(3,.40f,.045f);
            focus(callPollEvent,XR_SESSION_STATE_FOCUSED);
            noDepthFrames(WARM_FRAMES+2);
            CHECK(!lastSubmission[0] && !maskLive && !livePt);
            CHECK(bodyLive && io.high && strstr(lastIOBT,"fidelity=high arms=3"));
        }
        else if (isShell) shellIOBT(callPollEvent,retry);
        else if (path==APP_TRACK || path==APP_OWN) appIOBT(req,instance,callPollEvent);
        else {
            int samples=bodySamples;
            focus(callPollEvent,XR_SESSION_STATE_FOCUSED);
            emptyFrames(3);
            CHECK(!bodyLive && !io.creates && !io.high && samples==bodySamples);
        }
        OK(callDestroySession(session));
        OK(callDestroyInstance(instance));
        CHECK(!bodyLive && !maskLive && !livePt && !depthLive);
    }
    io.original=NULL;
    puts("IOBT negotiation, stereo body-only masks, fidelity reports, global sessions, retries and app ownership passed");
}
