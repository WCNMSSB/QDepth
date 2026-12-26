// A title which requested only graphics. The app's original arrays
// must be untouched even if the runtime rejects added tracking extensions.
static void testGlobalOverlay(XrNegotiateApiLayerRequest req,XrApiLayerCreateInfo *ai,XrInstanceCreateInfo ci) {
    enum { GAME_TRACKED, GAME_NO_BODY, GAME_DENIED, GAME_NO_CAPABILITY, GAME_VK1, GAME_GL, GAME_GL_SRGB };
    for (int path=GAME_TRACKED;path<=GAME_GL_SRGB;path++) {
        memset(&gl,0,sizeof(gl));
        if (path>=GAME_GL) gl.format=path==GAME_GL?0x8058:0x8c43;
        const char *names[]={gl.format?"XR_KHR_opengl_es_enable":
            path==GAME_VK1?"XR_KHR_vulkan_enable":"XR_KHR_vulkan_enable2",
            gl.format?XR_KHR_COMPOSITION_LAYER_DEPTH_EXTENSION_NAME:NULL,NULL};
        ci.enabledExtensionCount=gl.format?2:1;
        ci.enabledExtensionNames=names;
        strcpy(ci.applicationInfo.applicationName,"org.example.controller");
        memset(&io,0,sizeof(io));
        io.original=&ci;
        io.game=1;
        io.noBody=path==GAME_NO_BODY;
        io.failCreate=path==GAME_DENIED;
        io.reported=XR_BODY_TRACKING_FIDELITY_HIGH_META;
        io.confidence=.92f;
        io.additions=io.noBody?0:2;
        noCapability=path==GAME_NO_CAPABILITY;
        active=depthEnabled=advertiseDepth=bodyCap=fidelityCap=1;
        bodyArms=!io.noBody && !io.failCreate;
        isShell=noDepthTest=rejectAlpha=0;
        layerLimit=16;
        mode="depth";
        iobt="0312";
        lastSubmission[0]=0;
        XrInstance instance=NULL;
        OK(req.createApiLayerInstance(&ci,ai,&instance));
        CHECK(ci.enabledExtensionCount==(gl.format?2u:1u) && ci.enabledExtensionNames==names);
        CHECK(!names[ci.enabledExtensionCount]);
        LOAD(CreateSession); LOAD(BeginFrame); LOAD(EndFrame);
        LOAD(PollEvent); LOAD(DestroySession); LOAD(DestroyInstance);
        if (gl.format) {
            LOAD(WaitFrame);
            home.wait=callWaitFrame;
        }
        CHECK(callEndFrame!=fakeEndFrame);
        beginFrame=callBeginFrame;
        endFrame=callEndFrame;
        XrSessionCreateInfo sc={.type=XR_TYPE_SESSION_CREATE_INFO,.systemId=42,.next=&binding};
        if (gl.format) sc.next=&glBinding;
        int vkBefore=vkReads,early=prefetches;
        XrSession session=NULL;
        OK(callCreateSession(instance,&sc,&session));
        focus(callPollEvent,XR_SESSION_STATE_FOCUSED);
        CHECK(io.high==bodyArms);
        scene(3,.4f,.045f);
        if (noCapability) {
            noDepthFrames(100);
            CHECK(!lastSubmission[0] && !depthLive && !livePt && !maskLive);
        } else {
            warmModuleStream();
            submitFrame(3,NULL,XR_SUCCESS,0);
            CHECK(strstr(lastSubmission,"edge=soft filter=q3-soft"));
            CHECK(strstr(lastSubmission,bodyArms?"body=3 fidelity=high":"body=0 fidelity=unknown"));
            if (gl.format) {
                CHECK(gl.live && gl.softLive && gl.reads==1 && gl.renders==1 && !vkLive);
                // A transient GL read error may reuse the stable released
                // mask. The next depth frame must update the SDK input.
                expectHold=readFailure=1;
                submitFrame(3,NULL,XR_SUCCESS,0);
                expectHold=readFailure=0;
                CHECK(gl.reads==2 && gl.failures==1 && gl.renders==1);
                scene(3,.38f,.034f);
                submitFrame(3,NULL,XR_SUCCESS,0);
                CHECK(gl.reads==3 && gl.renders==2 && !home.early);
                // A lost GL context cannot even reuse a previous mask.
                readFailure=3;
                submitFrame(0,NULL,XR_SUCCESS,0);
                CHECK(gl.reads==4 && gl.renders==2);
                readFailure=0;
                scene(3,.4f,.045f);
                testSceneSwapchain(req,instance,session);
                CHECK(!copyLive && !virtualLive);
            }
            int created=projectedCreated;
            emptyKeepsLayer=1;
            emptyFrames(2);
            emptyKeepsLayer=0;
            submitFrame(3,NULL,XR_SUCCESS,0);
            CHECK(created==projectedCreated);
            cameraEventTest(callPollEvent,XR_PASSTHROUGH_STATE_CHANGED_REINIT_REQUIRED_BIT_FB);
            CHECK(!livePt && !projectedLive);
            submitFrame(3,NULL,XR_SUCCESS,0);
            CHECK(projectedCreated==created+1);
            // The app stays open while the Magisk button narrows scope.
            iobt="off";
            noDepthFrames(2);
            CHECK(!livePt && !maskLive && !bodyLive && !depthLive);
            CHECK(!gl.live && !gl.softLive);
            iobt="038";
            noDepthFrames(2);
            CHECK(!livePt && !bodyLive && !depthLive);
            iobt="0312";
            warmModuleStream();
            submitFrame(3,NULL,XR_SUCCESS,0);
            CHECK(strstr(lastSubmission,"edge=soft filter=q3-soft"));
            if (gl.format) CHECK(gl.live && gl.softLive && gl.renders>2);
            cameraEventTest(callPollEvent,XR_PASSTHROUGH_STATE_CHANGED_NON_RECOVERABLE_ERROR_BIT_FB);
            noDepthFrames(1);
            CHECK(!depthLive && !livePt);
        }
        OK(callDestroySession(session));
        if (gl.format) CHECK(!gl.live && !gl.softLive && vkBefore==vkReads && early==prefetches);
        home.wait=NULL;
        OK(callDestroyInstance(instance));
    }
    memset(&gl,0,sizeof(gl));
    io.original=NULL;
    isShell=1;
    bodyArms=noCapability=noDepthTest=0;
    iobt="";
    puts("Game overlays on Vulkan 1/2 and GLES RGBA8/sRGB, body denial, unsupported depth and live Magisk scope switching passed");
}
