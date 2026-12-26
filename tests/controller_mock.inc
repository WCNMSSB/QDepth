// A two-handed grip action and a right-only aim action with no subactions.
// Only the app creates actions, activates sets and invokes xrSyncActions.
#define PAD_SET HANDLE(XrActionSet,700)
#define GRIP_ACTION HANDLE(XrAction,701)
#define AIM_ACTION HANDLE(XrAction,702)
enum { LEFT_HAND=1,RIGHT_HAND,GRIP_L,GRIP_R,AIM_L,AIM_R,TOUCH,PRO,PLUS,HAND_TRACKING,GRIP_L_PARENT };
static struct {
    int enabled, actions, syncs, live, destroyed, badPose, ambiguous, failBinding;
    int active, queries, located, failSpace, app, opaque, rejectDestroy;
    XrPath profile[2];
    XrResult syncResult;
} pad;
static XrResult padStringToPath(XrInstance instance,const char *name,XrPath *out) {
    const char *const names[]={NULL,"/user/hand/left","/user/hand/right",
        "/user/hand/left/input/grip/pose","/user/hand/right/input/grip/pose",
        "/user/hand/left/input/aim/pose","/user/hand/right/input/aim/pose",
        "/interaction_profiles/oculus/touch_controller",
        "/interaction_profiles/facebook/touch_controller_pro",
        "/interaction_profiles/meta/touch_controller_plus",
        "/interaction_profiles/ext/hand_interaction_ext","/user/hand/left/input/grip"};
    CHECK(instance==INSTANCE);
    for (unsigned i=1;i<sizeof(names)/sizeof(names[0]);i++)
        if (!strcmp(name,names[i])) { *out=i; return XR_SUCCESS; }
    return XR_ERROR_PATH_INVALID;
}
static XrResult padCreateAction(XrActionSet set,const XrActionCreateInfo *ci,XrAction *out) {
    CHECK(set==PAD_SET && ci->type==XR_TYPE_ACTION_CREATE_INFO && ci->actionType==XR_ACTION_TYPE_POSE_INPUT);
    CHECK(pad.actions<2);
    *out=pad.actions++?AIM_ACTION:GRIP_ACTION;
    return XR_SUCCESS;
}
static XrResult padDestroyAction(XrAction action) {
    CHECK(action==GRIP_ACTION && !(pad.live&3));
    pad.destroyed=1;
    return XR_SUCCESS;
}
static XrResult padDestroyActionSet(XrActionSet set) {
    CHECK(set==PAD_SET && !pad.live);
    pad.destroyed=2;
    return XR_SUCCESS;
}
static XrResult padSyncActions(XrSession session,const XrActionsSyncInfo *info) {
    CHECK(session==SESSION && info->type==XR_TYPE_ACTIONS_SYNC_INFO && info->countActiveActionSets==1);
    CHECK(info->activeActionSets[0].actionSet==PAD_SET);
    ++pad.syncs;
    return pad.syncResult;
}
static XrResult padSuggestInteractionProfileBindings(XrInstance instance,
        const XrInteractionProfileSuggestedBinding *info) {
    CHECK(instance==INSTANCE && info->type==XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING);
    CHECK(info->interactionProfile>=TOUCH && info->interactionProfile<=PLUS);
    return info->countSuggestedBindings?XR_SUCCESS:XR_ERROR_PATH_UNSUPPORTED;
}
static XrResult padGetCurrentInteractionProfile(XrSession session,XrPath path,XrInteractionProfileState *out) {
    CHECK(session==SESSION && out->type==XR_TYPE_INTERACTION_PROFILE_STATE && (path==LEFT_HAND || path==RIGHT_HAND));
    out->interactionProfile=pad.profile[path-1];
    return XR_SUCCESS;
}
static XrResult padEnumerateBoundSourcesForAction(XrSession session,const XrBoundSourcesForActionEnumerateInfo *info,
                                                  uint32_t cap,uint32_t *count,XrPath *paths) {
    CHECK(session==SESSION && info->type==XR_TYPE_BOUND_SOURCES_FOR_ACTION_ENUMERATE_INFO);
    CHECK(pad.destroyed<2 && cap>=2 && paths);
    ++pad.queries;
    if (pad.failBinding) return XR_ERROR_RUNTIME_FAILURE;
    if (info->action==GRIP_ACTION) {
        CHECK(!pad.destroyed);
        paths[0]=pad.opaque?123456:GRIP_R;
        paths[1]=pad.opaque?654321:GRIP_L;
        *count=2;
    } else {
        CHECK(info->action==AIM_ACTION);
        paths[0]=isShell?123456:AIM_R;
        paths[1]=AIM_L;
        *count=1+pad.ambiguous;
    }
    return XR_SUCCESS;
}
static int padIndex(XrAction action,XrPath sub) {
    if (action==AIM_ACTION) { CHECK(!sub); return 2; }
    CHECK(action==GRIP_ACTION && (sub==LEFT_HAND || sub==RIGHT_HAND));
    return sub==RIGHT_HAND;
}
static XrResult padGetActionStatePose(XrSession session,const XrActionStateGetInfo *info,XrActionStatePose *out) {
    CHECK(session==SESSION && info->type==XR_TYPE_ACTION_STATE_GET_INFO && out->type==XR_TYPE_ACTION_STATE_POSE);
    int i=padIndex(info->action,info->subactionPath);
    out->isActive=!!(pad.active&(1<<i));
    return XR_SUCCESS;
}
static XrResult padCreateActionSpace(XrSession session,const XrActionSpaceCreateInfo *ci,XrSpace *out) {
    CHECK(session==SESSION && ci->type==XR_TYPE_ACTION_SPACE_CREATE_INFO && !ci->next);
    int i=padIndex(ci->action,ci->subactionPath);
    if (ci->poseInActionSpace.orientation.y==1) {
        CHECK(i<2 && !(pad.app&(1<<i)) && ci->poseInActionSpace.position.x==.8f);
        pad.app|=1<<i;
        *out=HANDLE(XrSpace,900+i);
        return XR_SUCCESS;
    }
    const XrPosef zero={{0,0,0,1},{0,0,0}};
    CHECK(!memcmp(&ci->poseInActionSpace,&zero,sizeof(zero)));
    CHECK(!(pad.live&(1<<i)));
    if (pad.failSpace) return XR_ERROR_LIMIT_REACHED;
    pad.live|=1<<i;
    *out=HANDLE(XrSpace,800+i);
    return XR_SUCCESS;
}
static XrResult padDestroySpace(XrSpace space) {
    if (space==SPACE) return fakeDestroySpace(space);
    int i=(int)(uintptr_t)space-800;
    if (i>=100) {
        i-=100;
        CHECK(i<2 && (pad.app&(1<<i)));
        if (pad.rejectDestroy) return XR_ERROR_RUNTIME_FAILURE;
        pad.app&=~(1<<i);
        return XR_SUCCESS;
    }
    CHECK(i>=0 && i<3 && (pad.live&(1<<i)));
    pad.live&=~(1<<i);
    return XR_SUCCESS;
}
static XrResult padLocateSpace(XrSpace space,XrSpace base,XrTime time,XrSpaceLocation *out) {
    if (space==SPACE || space==APP_SPACE) return fakeLocateSpace(space,base,time,out);
    int i=(int)(uintptr_t)space-800;
    int app=i>=100;
    if (app) i-=100;
    CHECK(i>=0 && i<3 && ((app?pad.app:pad.live)&pad.active&(1<<i)));
    CHECK(base==SPACE && time==displayTime && out->type==XR_TYPE_SPACE_LOCATION);
    pad.located|=1<<i;
    out->locationFlags=XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT |
                       XR_SPACE_LOCATION_POSITION_TRACKED_BIT | XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
    out->pose=(XrPosef){{0,0,0,1},{i?.14f:-.14f,i==2?.016f:0.f,i==2?-.47f:-.42f}};
    if (app) {
        out->pose.position.x+=.8f;
        out->pose.orientation=(XrQuaternionf){0,1,0,0};
    }
    if (pad.badPose==1) out->locationFlags&=~XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
    if (pad.badPose==2) out->pose.position.x=NAN;
    if (pad.badPose==3) out->pose.orientation.w=0;
    if (pad.badPose==5) out->locationFlags&=~XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
    return pad.badPose==4?XR_ERROR_TIME_INVALID:XR_SUCCESS;
}
static int controller_gipa(const char *name,PFN_xrVoidFunction *out) {
    if (!pad.enabled) return 0;
#define PAD_API(n) if (!strcmp(name,"xr" #n)) { PFN_xr##n fn=pad##n; *out=(PFN_xrVoidFunction)fn; return 1; }
    PAD_API(StringToPath) PAD_API(CreateAction) PAD_API(DestroyAction) PAD_API(DestroyActionSet)
    if (isShell) { PAD_API(SuggestInteractionProfileBindings) }
    PAD_API(SyncActions) PAD_API(GetCurrentInteractionProfile) PAD_API(EnumerateBoundSourcesForAction)
    PAD_API(GetActionStatePose) PAD_API(CreateActionSpace) PAD_API(LocateSpace) PAD_API(DestroySpace)
#undef PAD_API
    return 0;
}

static void padFrame(PFN_xrSyncActions sync,XrPath path,int sides) {
    XrActiveActionSet set={.actionSet=PAD_SET,.subactionPath=path};
    XrActionsSyncInfo info={.type=XR_TYPE_ACTIONS_SYNC_INFO,.countActiveActionSets=1,.activeActionSets=&set};
    int before=pad.syncs;
    pad.located=0;
    CHECK(sync(SESSION,&info)==pad.syncResult);
    submitFrame(sides,NULL,XR_SUCCESS,0);
    CHECK(pad.syncs==before+1 && set.subactionPath==path);
}
static void testControllers(XrNegotiateApiLayerRequest req,XrApiLayerCreateInfo *ai,XrInstanceCreateInfo ci) {
    for (int game=0;game<=1;game++) {
        memset(&pad,0,sizeof(pad));
        memset(&io,0,sizeof(io));
        pad.enabled=allowPad=depthEnabled=advertiseDepth=1;
        active=bodyArms=noCapability=noDepthTest=0;
        isShell=!game;
        io.original=&ci;
        io.game=game;
        io.noBody=1;
        io.noHands=!game;
        const char *names[]={extensions[4],extensions[0],extensions[1],extensions[5],extensions[6],extensions[8]};
        ci.enabledExtensionCount=game?1:6;
        ci.enabledExtensionNames=names;
        mode="depth";
        iobt="0312";
        lastSubmission[0]=0;
        XrInstance instance=NULL;
        OK(req.createApiLayerInstance(&ci,ai,&instance));
        LOAD(CreateSession); LOAD(DestroySession); LOAD(PollEvent); LOAD(DestroyInstance);
        LOAD(BeginFrame); LOAD(EndFrame); LOAD(CreateAction); LOAD(DestroyAction);
        LOAD(DestroyActionSet); LOAD(SyncActions); LOAD(CreateActionSpace); LOAD(DestroySpace);
        beginFrame=callBeginFrame;
        endFrame=callEndFrame;
        XrPath paths[]={RIGHT_HAND,LEFT_HAND};
        XrActionCreateInfo action={.type=XR_TYPE_ACTION_CREATE_INFO,.actionType=XR_ACTION_TYPE_POSE_INPUT,
            .countSubactionPaths=2,.subactionPaths=paths};
        XrAction grip,aim;
        OK(callCreateAction(PAD_SET,&action,&grip));
        action.countSubactionPaths=0;
        action.subactionPaths=NULL;
        OK(callCreateAction(PAD_SET,&action,&aim));
        CHECK(grip==GRIP_ACTION && aim==AIM_ACTION && pad.actions==2);
        if (isShell) {
            LOAD(SuggestInteractionProfileBindings);
            XrActionSuggestedBinding bindings[]={{grip,GRIP_R},{grip,GRIP_L_PARENT},{aim,AIM_R}};
            XrInteractionProfileSuggestedBinding suggest={.type=XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING,
                .suggestedBindings=bindings};
            // Legacy Touch suggestions must work on a Touch Plus headset.
            suggest.interactionProfile=TOUCH;
            suggest.countSuggestedBindings=3;
            OK(callSuggestInteractionProfileBindings(instance,&suggest));
            suggest.countSuggestedBindings=0;
            CHECK(callSuggestInteractionProfileBindings(instance,&suggest)==XR_ERROR_PATH_UNSUPPORTED);
            memset(bindings,0,sizeof(bindings));
        }
        XrSessionCreateInfo sc={.type=XR_TYPE_SESSION_CREATE_INFO,.systemId=42,.next=&binding};
        XrSession session=NULL;
        OK(callCreateSession(instance,&sc,&session));
        focus(callPollEvent,XR_SESSION_STATE_FOCUSED);
        scene(3,.4f,.045f);
        pad.active=7;
        pad.profile[0]=TOUCH;
        pad.profile[1]=PLUS;
        noDepthFrames(1);
        CHECK(!pad.queries && !pad.live);
        OK(callSyncActions(SESSION,&(XrActionsSyncInfo){.type=XR_TYPE_ACTIONS_SYNC_INFO,
            .countActiveActionSets=1,.activeActionSets=&(XrActiveActionSet){.actionSet=PAD_SET}}));
        emptyFrames(4);
        noDepthFrames(1);
        CHECK(!pad.queries && !pad.live);
        for (unsigned k=0;k<WARM_FRAMES;k++) padFrame(callSyncActions,0,0);
        padFrame(callSyncActions,0,3);
        CHECK(pad.live==7 && pad.located==7 && strstr(lastSubmission,"controller=3"));
        int rendered=maskRenders;
        padFrame(callSyncActions,0,3);
        CHECK(maskRenders==rendered+1 && strstr(lastSubmission,"controller=3 route=soft"));
        // Both raised housings are 73 mm forward of their grip origins.
        // Verify all their measured pixels reach the SDK in both eyes,
        // including when the right depth camera loses the controllers.
        scene(3,.493f,.028f);
        padFrame(callSyncActions,0,3);
        missingEye=2;
        for (int i=WIDTH*HEIGHT;i<2*WIDTH*HEIGHT;i++) pixels[i]=65535u;
        padFrame(callSyncActions,0,3);
        CHECK(maskRenders==rendered+3 && strstr(lastSubmission,"controller=3 route=soft"));
        scene(0,.4f,.045f);
        padFrame(callSyncActions,0,0);
        CHECK(pad.located==7 && frameReads==1);
        scene(3,.4f,.045f);
        pad.active=0;
        padFrame(callSyncActions,0,0);
        CHECK(!pad.located);
        pad.active=7;
        pad.profile[0]=HAND_TRACKING;
        padFrame(callSyncActions,0,2);
        CHECK(pad.located==6);
        pad.profile[0]=PRO;
        padFrame(callSyncActions,LEFT_HAND,1);
        CHECK(pad.located==1);
        pad.active=4;
        padFrame(callSyncActions,0,2);
        CHECK(pad.located==4 && strstr(lastSubmission,"controller=2"));
        pad.ambiguous=1;
        padFrame(callSyncActions,0,0);
        CHECK(!pad.located);
        pad.ambiguous=0;
        pad.active=7;
        for (pad.badPose=1;pad.badPose<=5;pad.badPose++) padFrame(callSyncActions,0,0);
        pad.badPose=0;
        pad.failBinding=1;
        pad.active=4;
        padFrame(callSyncActions,0,isShell?2:0);
        pad.failBinding=0;
        pad.active=7;
        pad.syncResult=XR_SESSION_NOT_FOCUSED;
        padFrame(callSyncActions,0,0);
        CHECK(!pad.located);
        pad.syncResult=XR_SUCCESS;
        padFrame(callSyncActions,0,3);
        submitFrame(3,NULL,XR_SUCCESS,0);
        noDepthFrames(2);
        focus(callPollEvent,XR_SESSION_STATE_VISIBLE);
        CHECK(!pad.live);
        focus(callPollEvent,XR_SESSION_STATE_FOCUSED);
        noDepthFrames(1);
        pad.failSpace=1;
        padFrame(callSyncActions,0,0);
        CHECK(!pad.live);
        // No spare runtime spaces. Reuse the application's two rotated,
        // offset spaces, including when bound-source IDs are opaque.
        XrSpace app[2];
        for (int i=0;i<2;i++) {
            XrActionSpaceCreateInfo ciSpace={.type=XR_TYPE_ACTION_SPACE_CREATE_INFO,
                .action=grip,.subactionPath=i?RIGHT_HAND:LEFT_HAND,
                .poseInActionSpace={{0,1,0,0},{.8f,0,0}}};
            OK(callCreateActionSpace(session,&ciSpace,&app[i]));
            CHECK(ciSpace.poseInActionSpace.position.x==.8f && ciSpace.poseInActionSpace.orientation.y==1);
        }
        pad.active=3;
        pad.opaque=1;
        for (unsigned k=0;k<WARM_FRAMES;k++) padFrame(callSyncActions,0,0);
        padFrame(callSyncActions,0,3);
        CHECK(pad.app==3 && !pad.live && pad.located==3);
        for (int k=0;k<4;k++) {
            pad.located=0;
            submitFrame(3,NULL,XR_SUCCESS,0);
            CHECK(pad.located==3);
        }
        pad.badPose=1;
        noDepthFrames(1);
        pad.badPose=5;
        noDepthFrames(1);
        pad.badPose=0;
        pad.active=0;
        padFrame(callSyncActions,0,0);
        CHECK(!pad.located);
        pad.active=3;
        pad.profile[0]=HAND_TRACKING;
        pad.profile[1]=XR_NULL_PATH;
        padFrame(callSyncActions,0,0);
        CHECK(!pad.located);
        pad.profile[1]=PLUS;
        padFrame(callSyncActions,0,2);
        CHECK(pad.located==2);
        pad.profile[0]=PRO;
        padFrame(callSyncActions,LEFT_HAND,1);
        CHECK(pad.located==1);
        pad.syncResult=XR_SESSION_NOT_FOCUSED;
        padFrame(callSyncActions,0,0);
        CHECK(!pad.located);
        pad.syncResult=XR_SUCCESS;
        focus(callPollEvent,XR_SESSION_STATE_VISIBLE);
        CHECK(pad.app==3 && !pad.live);
        focus(callPollEvent,XR_SESSION_STATE_FOCUSED);
        pad.rejectDestroy=1;
        CHECK(callDestroySpace(app[0])==XR_ERROR_RUNTIME_FAILURE);
        for (unsigned k=0;k<WARM_FRAMES;k++) padFrame(callSyncActions,0,0);
        padFrame(callSyncActions,0,3);
        pad.rejectDestroy=0;
        OK(callDestroySpace(app[0]));
        padFrame(callSyncActions,0,2);
        CHECK(pad.app==2 && pad.located==2);
        pad.opaque=0;
        pad.active=7;
        pad.failSpace=0;
        OK(callDestroySession(session));
        CHECK(pad.app==2);
        pad.app=0;
        // The instance's actions survive a session restart, its spaces do not.
        OK(callCreateSession(instance,&sc,&session));
        focus(callPollEvent,XR_SESSION_STATE_FOCUSED);
        padFrame(callSyncActions,0,0);
        CHECK(pad.live==7 && pad.located==7);
        OK(callDestroyAction(grip));
        CHECK(pad.live==4);
        padFrame(callSyncActions,0,0);
        CHECK(pad.located==4);
        OK(callDestroyActionSet(PAD_SET));
        CHECK(!pad.live);
        OK(callDestroySession(session));
        OK(callDestroyInstance(instance));
    }
    allowPad=pad.enabled=0;
    io.original=NULL;
    isShell=1;
    iobt="";
    puts("Shell and game Touch grip/aim, SDK masks, opaque app spaces, tracking loss and action lifetime passed");
}
