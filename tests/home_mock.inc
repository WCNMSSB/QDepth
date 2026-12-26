// VrShell advertises explicit blending but did not request it. The mask
// stays active across both MR and virtual environment transitions.
static void testHomeSoft(XrNegotiateApiLayerRequest req,XrApiLayerCreateInfo *ai,XrInstanceCreateInfo ci) {
    isShell=advertiseDepth=softTest=depthEnabled=active=1;
    noDepthTest=rejectDepthLayer=rejectAlpha=0;
    layerLimit=16;
    mode="depth";
    ci.enabledExtensionCount=8;
    home.transforms=1;
    XrInstance instance=NULL;
    OK(req.createApiLayerInstance(&ci,ai,&instance));
    CHECK(explicitAlpha && ci.enabledExtensionCount==8 && ci.enabledExtensionNames==extensions);
    LOAD(CreateSession); LOAD(PollEvent); LOAD(WaitFrame); LOAD(BeginFrame); LOAD(EndFrame);
    LOAD(CreatePassthroughFB); LOAD(PassthroughPauseFB); LOAD(PassthroughStartFB);
    LOAD(CreatePassthroughLayerFB); LOAD(DestroyPassthroughLayerFB); LOAD(DestroyPassthroughFB);
    LOAD(DestroySession); LOAD(DestroyInstance);
    beginFrame=callBeginFrame;
    endFrame=callEndFrame;
    home.wait=callWaitFrame;
    CHECK(home.wait!=fakeWaitFrame);
    XrSession session=NULL;
    XrSessionCreateInfo sc={.type=XR_TYPE_SESSION_CREATE_INFO,.systemId=42,.next=&binding};
    OK(callCreateSession(instance,&sc,&session));
    focus(callPollEvent,XR_SESSION_STATE_FOCUSED);
    XrPassthroughCreateInfoFB pci={.type=XR_TYPE_PASSTHROUGH_CREATE_INFO_FB,
        .flags=XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB};
    XrPassthroughFB pt=NULL;
    OK(callCreatePassthroughFB(session,&pci,&pt));
    XrPassthroughLayerCreateInfoFB lci={.type=XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB,.passthrough=pt,
        .purpose=XR_PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB,
        .flags=XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB};
    int renders;
    OK(callCreatePassthroughLayerFB(session,&lci,&reconstruction.layerHandle));
    diagonalScene();
    warmModuleStream();
    home.age=20000000;
    submitFrame(3,NULL,XR_SUCCESS,0);
    CHECK(maskLive && strstr(lastSubmission,"edge=soft filter=q3-soft scene=reference"));
    CHECK(strstr(lastSubmission,"route=soft ageMs=20"));
    int pref=prefetches,done=finishes;
    scene(3,.38f,.034f);
    home.pipeline=1;
    submitFrame(3,NULL,XR_SUCCESS,0);
    CHECK(home.early && home.moved==2);
    home.pipeline=0;
    scene(3,.4f,.045f);
    submitFrame(3,NULL,XR_SUCCESS,0);
    CHECK(home.early && home.moved==4 && prefetches==pref+2 && finishes==done+2);

    // A missing image bridges two stationary frames. After an early miss,
    // allow the sensor to advance until EndFrame before sampling again.
    expectHold=1;
    submitFrame(3,NULL,XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META,0);
    CHECK(home.early);
    submitFrame(3,NULL,XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META,0);
    CHECK(!home.early);
    expectHold=0;
    submitFrame(0,NULL,XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META,0);
    submitFrame(3,NULL,XR_SUCCESS,0);
    home.age=130000000;
    submitFrame(0,NULL,XR_SUCCESS,0);
    home.age=-6000000;
    submitFrame(0,NULL,XR_SUCCESS,0);
    home.age=20000000;
    submitFrame(3,NULL,XR_SUCCESS,0);
    testSceneSwapchain(req,instance,session);
    renders=maskRenders;
    for (int k=0;k<2;k++) {
        int created=projectedCreated;
        OK(callDestroyPassthroughLayerFB(reconstruction.layerHandle));
        OK(callPassthroughPauseFB(pt));
        CHECK(!running && !resumed && !attachedCount && !projectedLive);
        submitFrame(0,NULL,XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META,0);
        submitFrame(3,NULL,XR_SUCCESS,0);
        CHECK(running && resumed && attachedCount==2 && projectedCreated==created+1);
        ++renders;
        CHECK(maskLive && maskRenders==renders && strstr(lastSubmission,"filter=q3-soft scene=reference"));
        if (!k) {
            int reports=submissionReports;
            maskTimeout=1;
            submitFrame(0,NULL,XR_SUCCESS,0);
            CHECK(maskHeld && maskRenders==renders && submissionReports==reports);
            maskTimeout=0;
            submitFrame(3,NULL,XR_SUCCESS,0);
            ++renders;
            CHECK(!maskHeld && maskRenders==renders && strstr(lastSubmission,"route=soft"));
        }
        OK(callPassthroughStartFB(pt));
        OK(callCreatePassthroughLayerFB(session,&lci,&reconstruction.layerHandle));
        submitFrame(3,NULL,XR_SUCCESS,0);
        ++renders;
        CHECK(!maskReady && maskRenders==renders && strstr(lastSubmission,"route=soft"));
    }
    OK(callDestroyPassthroughLayerFB(reconstruction.layerHandle));
    for (int k=0;k<30;++k) submitFrame(3,NULL,XR_SUCCESS,0);
    // An origin change arriving after prefetch invalidates a revision 1
    // pose. Revision 2 also rejects a capture made before the change.
    home.age=0;
    home.reset=callPollEvent;
    submitFrame(0,NULL,XR_SUCCESS,0);
    CHECK(home.early && acquireAttempts==1 && !frameReads && !attachedCount);
    home.age=20000000;
    submitFrame(0,NULL,XR_SUCCESS,0);
    CHECK(!attachedCount);
    submitFrame(3,NULL,XR_SUCCESS,0);
    CHECK(attachedCount==2);
    // Failure updating the second origin requires a complete pair rebuilt
    // with absolute LOCAL positions. Never leave a mixed pair visible.
    home.reject=home.extra=2;
    submitFrame(3,NULL,XR_SUCCESS,0);
    CHECK(home.fallback && attachedCount==2);
    submitFrame(3,NULL,XR_SUCCESS,0);
    CHECK(maskLive && maskRenders>renders && strstr(lastSubmission,"route=soft"));
    OK(callDestroyPassthroughFB(pt));
    OK(callDestroySession(session));
    CHECK(!maskLive && !maskHeld);
    OK(callDestroyInstance(instance));
    memset(&home,0,sizeof(home));
    puts("Home menu over scene depth, SDK Soft through MR transitions, timeout recovery, pause, prefetch, capture age, recenter and transforms passed");
}

// A source-tagged, active hand can identify a tracked controller even if
// Home has no OpenXR pose actions. Ordinary hands remain available on error.
static void testHomeSources(XrNegotiateApiLayerRequest req,XrApiLayerCreateInfo *ai,XrInstanceCreateInfo ci) {
    const char *names[9];
    memcpy(names,extensions,8*sizeof(*names));
    names[8]=XR_EXT_HAND_TRACKING_DATA_SOURCE_EXTENSION_NAME;
    ci.enabledExtensionNames=names;
    for (int path=SOURCE_ACTIVE;path<=SOURCE_APP;path++) {
        memset(&handSource,0,sizeof(handSource));
        handSource.mode=path;
        handSource.controller=1;
        layerLimit=16;
        rejectAlpha=path==SOURCE_APP;
        ci.enabledExtensionCount=path==SOURCE_APP?9:8;
        int calls=nextCalls;
        XrInstance instance=NULL;
        OK(req.createApiLayerInstance(&ci,ai,&instance));
        int retries=path==SOURCE_REJECT_ALPHA?2:(path==SOURCE_REJECT_EXT || path==SOURCE_APP);
        CHECK(nextCalls==calls+1+retries);
        CHECK(handSource.enabled==(path!=SOURCE_REJECT_EXT));
        CHECK(explicitAlpha==(path!=SOURCE_APP && path!=SOURCE_REJECT_ALPHA));
        CHECK(ci.enabledExtensionNames==names && !strcmp(names[8],XR_EXT_HAND_TRACKING_DATA_SOURCE_EXTENSION_NAME));
        LOAD(CreateSession); LOAD(PollEvent); LOAD(BeginFrame); LOAD(EndFrame);
        LOAD(CreateHandTrackerEXT); LOAD(DestroyHandTrackerEXT); LOAD(DestroySession); LOAD(DestroyInstance);
        beginFrame=callBeginFrame;
        endFrame=callEndFrame;
        XrSession session=NULL;
        XrSessionCreateInfo sc={.type=XR_TYPE_SESSION_CREATE_INFO,.systemId=42,.next=&binding};
        OK(callCreateSession(instance,&sc,&session));
        focus(callPollEvent,XR_SESSION_STATE_FOCUSED);
        XrHandTrackerEXT app=XR_NULL_HANDLE;
        if (path==SOURCE_ACTIVE) {
            XrHandTrackerCreateInfoEXT create={.type=XR_TYPE_HAND_TRACKER_CREATE_INFO_EXT,
                .hand=XR_HAND_LEFT_EXT,.handJointSet=XR_HAND_JOINT_SET_DEFAULT_EXT};
            OK(callCreateHandTrackerEXT(session,&create,&app));
            CHECK(!create.next && handSource.plainCreates==1 && !handSource.createRequests);
        }
        scene(3,.4f,.045f);
        if (!explicitAlpha) {
            int reports=submissionReports;
            noDepthFrames(WARM_FRAMES+2);
            CHECK(reports==submissionReports && !maskLive && !livePt && !app);
            OK(callDestroySession(session));
            OK(callDestroyInstance(instance));
            continue;
        }
        warmModuleStream();
        submitFrame(3,NULL,XR_SUCCESS,0);
        CHECK(maskLive && strstr(lastSubmission,"route=soft"));
        CHECK(handSource.createRequests==(path==SOURCE_ACTIVE?1:path==SOURCE_REJECT_EXT?0:2));
        if (path==SOURCE_REJECT_CREATE || path==SOURCE_REJECT_EXT) CHECK(handSource.plainCreates==2);
        if (path==SOURCE_REJECT_LOCATE || path==SOURCE_REJECT_EXT) {
            CHECK(handSource.locateRequests==(path==SOURCE_REJECT_LOCATE?2:0));
            CHECK(handSource.plainLocates>2 && strstr(lastSubmission,"handHint=0"));
        } else {
            CHECK(handSource.locateRequests>2 && !handSource.plainLocates);
            CHECK(strstr(lastSubmission,"controller=1 ") && strstr(lastSubmission,"handHint=1"));
            handSource.inactive=1;
            submitFrame(3,NULL,XR_SUCCESS,0);
            CHECK(strstr(lastSubmission,"controller=0 ") && strstr(lastSubmission,"handHint=0"));
            handSource.controller=2;
            handSource.inactive=0;
            submitFrame(3,NULL,XR_SUCCESS,0);
            CHECK(strstr(lastSubmission,"controller=2 ") && strstr(lastSubmission,"handHint=2"));
            // Controller-derived joints may never seed a missing hand.
            // In a mixed pair only the left bare hand can be recovered.
            active=0;
            expectSeed=1;
            submitFrame(1,NULL,XR_SUCCESS,0);
            expectSeed=0;
            active=1;
            handSource.controller=3;
            submitFrame(3,NULL,XR_SUCCESS,0);
            CHECK(strstr(lastSubmission,"controller=3 ") && strstr(lastSubmission,"handHint=3"));
            active=0;
            noDepthFrames(1);
            active=1;
        }
        if (app) OK(callDestroyHandTrackerEXT(app));
        OK(callDestroySession(session));
        OK(callDestroyInstance(instance));
    }
    memset(&handSource,0,sizeof(handSource));
    layerLimit=16;
    rejectAlpha=0;
    puts("Home controller-sourced hands, ordinary hands, app extension, tracker fallback and unavailable blending passed");
}
