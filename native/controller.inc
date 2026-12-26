// Observe the application's own pose actions. Never attach a set, change a
// binding or sync input on the application's behalf. Action handles belong to
// the instance. Both borrowed and layer-owned spaces belong to the session.
typedef struct {
    XrPosef grip[2], aim[2];
    unsigned grip_mask, aim_mask, touch_mask;
} ControllerSample;
typedef struct {
    XrAction action;
    XrActionSet set;
    unsigned hands, split, active;
    unsigned bindings[3];
} ControllerAction;
typedef struct {
    XrAction action;
    XrSpace space;
    unsigned retry;
} ControllerSpace;
typedef struct {
    XrAction action;
    XrPath sub;
    XrSpace space;
    XrPosef inverse;
} AppControllerSpace;
static struct {
    XrPath hand[2], source[2][2], parent[2][2], profile[3];
    ControllerAction actions[64];
    ControllerSpace spaces[2][2];
    AppControllerSpace app[64];
    unsigned count, borrowed, synced, sync_tick, suggested_profiles;
} controllers;

// Shared rigid transforms defined in depth_stream.inc.
static XrPosef in_local(XrPosef base,XrPosef pose);
static int controller_pose_valid(XrPosef pose) {
    XrVector3f v=pose.position;
    XrQuaternionf q=pose.orientation;
    float norm=q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w;
    return __builtin_isfinite(v.x) && __builtin_isfinite(v.y) && __builtin_isfinite(v.z) &&
        norm>0.99f && norm<1.01f;
}
// The application keeps ownership through focus loss and mode switches.
static void controller_clear_spaces(void) {
    controllers.borrowed=0;
}
static void controller_forget_space(XrSpace space) {
    for (unsigned k=0;k<controllers.borrowed;k++) if (controllers.app[k].space==space) {
        controllers.app[k]=controllers.app[--controllers.borrowed];
        break;
    }
}
static void controller_drop(ControllerSpace *p) {
    if (p->space) api.DestroySpace(p->space);
    *p=(ControllerSpace){0};
}
static void controller_end_session(void) {
    controllers.synced=0;
    for (int i=0;i<2;i++) for (int j=0;j<2;j++)
        controller_drop(&controllers.spaces[i][j]);
}
static void controller_end_instance(void) {
    memset(&controllers,0,sizeof(controllers));
}
static XrPath controller_path(const char *name) {
    XrPath path=XR_NULL_PATH;
    return api.StringToPath(target,name,&path)==XR_SUCCESS?path:XR_NULL_PATH;
}
static int controller_paths(void) {
    if (controllers.hand[0] && controllers.hand[1]) return 1;
    if (!api.GetCurrentInteractionProfile || !api.StringToPath) return 0;
    controllers.hand[0]=controller_path("/user/hand/left");
    controllers.hand[1]=controller_path("/user/hand/right");
    controllers.source[0][0]=controller_path("/user/hand/left/input/grip/pose");
    controllers.source[1][0]=controller_path("/user/hand/right/input/grip/pose");
    controllers.source[0][1]=controller_path("/user/hand/left/input/aim/pose");
    controllers.source[1][1]=controller_path("/user/hand/right/input/aim/pose");
    controllers.parent[0][0]=controller_path("/user/hand/left/input/grip");
    controllers.parent[1][0]=controller_path("/user/hand/right/input/grip");
    controllers.parent[0][1]=controller_path("/user/hand/left/input/aim");
    controllers.parent[1][1]=controller_path("/user/hand/right/input/aim");
    controllers.profile[0]=controller_path("/interaction_profiles/oculus/touch_controller");
    controllers.profile[1]=controller_path("/interaction_profiles/facebook/touch_controller_pro");
    controllers.profile[2]=controller_path("/interaction_profiles/meta/touch_controller_plus");
    return controllers.hand[0] && controllers.hand[1];
}
static unsigned controller_hands(XrPath path) {
    if (!path) return 3;
    return (path==controllers.hand[0]) | ((unsigned)(path==controllers.hand[1])<<1);
}
static XrResult onCreateAction(XrActionSet set,const XrActionCreateInfo *ci,XrAction *out) {
    XrResult r=api.CreateAction(set,ci,out);
    if (r!=XR_SUCCESS || !ci || ci->actionType!=XR_ACTION_TYPE_POSE_INPUT || !out || !*out)
        return r;
    take();
    if (controllers.count<COUNT(controllers.actions) && api.DestroyAction && api.DestroyActionSet &&
        api.SyncActions && api.GetActionStatePose && api.CreateActionSpace && api.LocateSpace && controller_paths()) {
        unsigned hands=ci->countSubactionPaths?0:3;
        for (uint32_t k=0;k<ci->countSubactionPaths;k++)
            hands|=controller_hands(ci->subactionPaths[k]);
        if (hands) controllers.actions[controllers.count++]=(ControllerAction){
            .action=*out,.set=set,.hands=hands,.split=!!ci->countSubactionPaths};
    }
    give();
    return r;
}
static XrResult onCreateActionSpace(XrSession session,const XrActionSpaceCreateInfo *ci,XrSpace *out) {
    XrResult r=api.CreateActionSpace(session,ci,out);
    if (r!=XR_SUCCESS || !ci || !out || !*out || !controller_pose_valid(ci->poseInActionSpace)) return r;
    take();
    if (session==s.session && controllers.borrowed<COUNT(controllers.app)) {
        for (unsigned k=0;k<controllers.count;k++) {
            const ControllerAction *a=&controllers.actions[k];
            if (a->action!=ci->action || !(a->hands&controller_hands(ci->subactionPath))) continue;
            // Remove the app's grip/tool origin, including a rotated offset.
            XrQuaternionf q=ci->poseInActionSpace.orientation;
            XrVector3f v=ci->poseInActionSpace.position;
            XrPosef inverse=in_local((XrPosef){.orientation={-q.x,-q.y,-q.z,q.w}},
                (XrPosef){.orientation.w=1,.position={-v.x,-v.y,-v.z}});
            controllers.app[controllers.borrowed++]=(AppControllerSpace){
                .action=ci->action,.sub=ci->subactionPath,.space=*out,.inverse=inverse};
            break;
        }
    }
    give();
    return r;
}
static const AppControllerSpace *controller_borrow(const ControllerAction *a,int i) {
    XrPath sub=a->split?controllers.hand[i]:XR_NULL_PATH;
    for (unsigned k=0;k<controllers.borrowed;k++) {
        const AppControllerSpace *p=&controllers.app[k];
        if (p->action==a->action && p->sub==sub) return p;
    }
    return NULL;
}
// OpenXR permits /input/grip in place of /input/grip/pose. Record
// successful suggestions per Touch profile, never action names. A later
// successful call replaces the entire previous list for that profile.
static int controller_profile_index(XrPath path) {
    if (path) for (unsigned k=0;k<COUNT(controllers.profile);k++)
        if (path==controllers.profile[k]) return (int)k;
    return -1;
}
static unsigned controller_source(XrPath path) {
    if (path) for (int i=0;i<2;i++) for (int j=0;j<2;j++)
        if (path==controllers.source[i][j] || path==controllers.parent[i][j])
            return 1u<<(2*i+j);
    return 16; // Some other pose, e.g. palm or a tracked accessory.
}
static XrResult onSuggestInteractionProfileBindings(XrInstance instance,
        const XrInteractionProfileSuggestedBinding *info) {
    XrResult r=api.SuggestInteractionProfileBindings(instance,info);
    if (r!=XR_SUCCESS || instance!=target || !info) return r;
    take();
    int profile=controller_profile_index(info->interactionProfile);
    if (profile>=0) controllers.suggested_profiles|=1u<<profile;
    if (profile>=0) for (unsigned k=0;k<controllers.count;k++) {
        ControllerAction *a=&controllers.actions[k];
        a->bindings[profile]=0;
        for (uint32_t n=0;n<info->countSuggestedBindings;n++) {
            const XrActionSuggestedBinding *b=&info->suggestedBindings[n];
            if (b->action==a->action) a->bindings[profile]|=controller_source(b->binding);
        }
    }
    give();
    return r;
}
static XrResult controller_destroy(XrAction action,XrActionSet set,int whole) {
    take();
    for (int i=0;i<2;i++) for (int j=0;j<2;j++) {
        ControllerSpace *p=&controllers.spaces[i][j];
        if (!p->action) continue;
        for (unsigned k=0;k<controllers.count;k++) {
            ControllerAction *a=&controllers.actions[k];
            if (p->action==a->action && (whole?a->set==set:a->action==action)) {
                controller_drop(p);
                break;
            }
        }
    }
    XrResult r=whole?api.DestroyActionSet(set):api.DestroyAction(action);
    if (XR_SUCCEEDED(r)) for (unsigned k=controllers.count;k>0;k--) {
        ControllerAction *a=&controllers.actions[k-1];
        if (whole?a->set==set:a->action==action) {
            for (unsigned n=controllers.borrowed;n>0;n--)
                if (controllers.app[n-1].action==a->action)
                    controllers.app[n-1]=controllers.app[--controllers.borrowed];
            *a=controllers.actions[--controllers.count];
        }
    }
    give();
    return r;
}
static XrResult onDestroyAction(XrAction action) {
    return controller_destroy(action,XR_NULL_HANDLE,0);
}
static XrResult onDestroyActionSet(XrActionSet set) {
    return controller_destroy(XR_NULL_HANDLE,set,1);
}
static XrResult onSyncActions(XrSession session,const XrActionsSyncInfo *info) {
    take();
    XrResult r=api.SyncActions(session,info);
    if (session==s.session) {
        controllers.synced=0;
        if (r==XR_SUCCESS && s.focused && info) {
            controllers.synced=1;
            controllers.sync_tick=s.body.tick;
            for (unsigned k=0;k<controllers.count;k++) {
                ControllerAction *a=&controllers.actions[k];
                a->active=0;
                for (uint32_t n=0;n<info->countActiveActionSets;n++) {
                    const XrActiveActionSet *set=&info->activeActionSets[n];
                    if (a->set==set->actionSet) a->active|=controller_hands(set->subactionPath);
                }
                a->active&=a->hands;
            }
        }
    }
    give();
    return r;
}
static int controller_profile(int i) {
    XrInteractionProfileState profile={.type=XR_TYPE_INTERACTION_PROFILE_STATE};
    if (api.GetCurrentInteractionProfile(s.session,controllers.hand[i],&profile)!=XR_SUCCESS)
        return -1;
    return controller_profile_index(profile.interactionProfile);
}
static int controller_locate(const ControllerAction *a,int i,int j,XrTime time,XrPosef *pose,
                             const AppControllerSpace *app) {
    XrActionStateGetInfo get={.type=XR_TYPE_ACTION_STATE_GET_INFO,.action=a->action,
        .subactionPath=a->split?controllers.hand[i]:XR_NULL_PATH};
    XrActionStatePose state={.type=XR_TYPE_ACTION_STATE_POSE};
    if (api.GetActionStatePose(s.session,&get,&state)!=XR_SUCCESS || !state.isActive) return -1;
    ControllerSpace *p=&controllers.spaces[i][j];
    if (!app && p->action!=a->action) {
        controller_drop(p);
        p->action=a->action;
    }
    if (!app && !p->space) {
        if (s.frames<p->retry) return 0;
        XrActionSpaceCreateInfo ci={.type=XR_TYPE_ACTION_SPACE_CREATE_INFO,.action=a->action,
            .subactionPath=get.subactionPath,.poseInActionSpace.orientation.w=1};
        XrSpace space=XR_NULL_HANDLE;
        if (api.CreateActionSpace(s.session,&ci,&space)!=XR_SUCCESS || !space) {
            p->retry=s.frames+60;
            return 0;
        }
        p->space=space;
    }
    XrSpaceLocation loc={.type=XR_TYPE_SPACE_LOCATION};
    const XrSpaceLocationFlags required=XR_SPACE_LOCATION_POSITION_VALID_BIT |
        XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_TRACKED_BIT |
        XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
    if (api.LocateSpace(app?app->space:p->space,s.local,time,&loc)!=XR_SUCCESS ||
        (loc.locationFlags&required)!=required || !controller_pose_valid(loc.pose)) return 0;
    *pose=app?in_local(loc.pose,app->inverse):loc.pose;
    return controller_pose_valid(*pose);
}
// Resolve an active action for the current profiles. Split actions with
// explicit bindings need no source enumeration. On runtimes which expose
// canonical source paths we can also recognize bindings missing from the
// observed list. Never persist source IDs: OpenXR permits opaque values.
enum { OPAQUE_TOUCH=32 };
static unsigned controller_bindings(const ControllerAction *a,const int profile[2]) {
    unsigned bindings=0;
    for (int i=0;i<2;i++) if (profile[i]>=0) {
        unsigned mask=a->split?(3u<<(2*i)):~0u;
        unsigned suggested=a->bindings[profile[i]];
        // Touch Plus and Pro can use an application's original Touch
        // bindings. Only use a unique kind for the relevant hand.
        if (!(controllers.suggested_profiles&(1u<<profile[i]))) {
            for (unsigned n=0;n<COUNT(a->bindings);n++) suggested|=a->bindings[n];
        }
        bindings|=suggested&mask;
    }
    if ((!a->split || !bindings) && api.EnumerateBoundSourcesForAction) {
        XrBoundSourcesForActionEnumerateInfo query={
            .type=XR_TYPE_BOUND_SOURCES_FOR_ACTION_ENUMERATE_INFO,.action=a->action};
        XrPath sources[8];
        uint32_t count=0;
        if (api.EnumerateBoundSourcesForAction(s.session,&query,COUNT(sources),&count,sources)==XR_SUCCESS) {
            if (!count || count>COUNT(sources) || (!a->split && count!=1)) return 0;
            unsigned known=0;
            for (uint32_t k=0;k<count;k++) known|=controller_source(sources[k]);
            if (known&15) bindings=known;
        }
    }
    if (!bindings && a->split && !(a->bindings[0]|a->bindings[1]|a->bindings[2]))
        return OPAQUE_TOUCH;
    // Without subactions the space could refer to either hand.
    if (!a->split && (bindings&(bindings-1))) return 0;
    return bindings;
}
static void sample_controllers(XrTime time,ControllerSample *out) {
    *out=(ControllerSample){0};
    if (!s.focused || !s.local) return;
    // Apps need not sync input at the compositor rate. Beyond the normal
    // sync window, accept only an app space located anew at display time.
    int recent=s.body.tick-controllers.sync_tick<=2;
    if (!controllers.synced || (!recent && !controllers.borrowed) || !controller_paths()) {
        if (s.frames%300==0) LOG("Touch actions=%u appSpaces=%u sync=%u recent=%d",
            controllers.count,controllers.borrowed,controllers.synced,recent);
        return;
    }
    int profile[2]={controller_profile(0),controller_profile(1)};
    unsigned pads=(profile[0]>=0) | (unsigned)(profile[1]>=0)<<1;
    // A profile identifies the input device, never proof of a tracked pose.
    // Only expose a recent profile as context for a separate tracked source.
    if (recent) out->touch_mask=pads;
    unsigned attempted[2]={0};
    ControllerSample fallback={0};
    for (unsigned k=0;k<controllers.count && pads;k++) {
        ControllerAction *a=&controllers.actions[k];
        if (!(a->active&pads)) continue;
        unsigned bindings=controller_bindings(a,profile);
        for (int i=0;i<2;i++) {
            unsigned bit=1u<<i;
            if (!(bit&a->active&pads)) continue;
            const AppControllerSpace *app=controller_borrow(a,i);
            if (!app && !recent) continue;
            // A genuine hand-specific Touch pose space is also usable when
            // the runtime returns opaque source IDs. Its origin is only a
            // search seed. Prefer any identified grip or aim over it.
            if (bindings==OPAQUE_TOUCH) {
                if (app && !((fallback.grip_mask|out->grip_mask|out->aim_mask)&bit) &&
                    controller_locate(a,i,0,time,&fallback.grip[i],app)>0)
                    fallback.grip_mask|=bit;
                continue;
            }
            unsigned kind=(bindings>>(2*i))&3u;
            if (!kind || kind==3) continue;
            // A previous set may have hit the runtime's space limit.
            // A later app-owned space can still supply this pose.
            if (kind&attempted[i]) {
                unsigned found=kind==1?out->grip_mask:out->aim_mask;
                if (!app || (found&bit)) continue;
            }
            unsigned j=kind-1;
            XrPosef *pose=j?&out->aim[i]:&out->grip[i];
            int ok=controller_locate(a,i,j,time,pose,app);
            if (ok<0) continue;
            if (ok) {
                if (j) out->aim_mask|=bit;
                else out->grip_mask|=bit;
            }
            // Multiple application sets can expose the same Touch pose.
            // Bound space churn even when tracking or allocation fails.
            attempted[i]|=kind;
            if ((out->aim_mask&out->grip_mask)&bit) pads&=~bit;
        }
    }
    fallback.grip_mask&=~(out->grip_mask|out->aim_mask);
    for (int i=0;i<2;i++) if (fallback.grip_mask&(1u<<i)) out->grip[i]=fallback.grip[i];
    out->grip_mask|=fallback.grip_mask;
    if (s.frames%300==0) {
        unsigned active=0;
        for (unsigned k=0;k<controllers.count;k++) active+=!!controllers.actions[k].active;
        LOG("Touch actions=%u activeSetsPoses=%u appSpaces=%u profile=%d,%d grip=%u aim=%u opaque=%u",
            controllers.count,active,controllers.borrowed,profile[0],profile[1],out->grip_mask,
            out->aim_mask,fallback.grip_mask);
    }
}
