// Every submitted surface is paired with the two-eye SDK visibility pass.
typedef struct {
    const BodySample *body;
    XrHandJointLocationEXT hands[2][XR_HAND_JOINT_COUNT_EXT];
    DepthController pad[2];
    int tracked[2];
    unsigned sides,inferred;
} FrameInput;
typedef struct {
    int source[2], kind;
    unsigned selected[2], body_bounds, controller_bounds;
    XrCompositionLayerProjectionView views[2];
} Foreground;

// A projected mesh extends past the measured silhouette. Never submit
// it without the corresponding SDK mask, even for a single frame.
static int can_render_soft(const XrFrameEndInfo *frame) {
    if (s.failed || s.frames<s.soft_retry) return 0;
    if (!soft_enabled) return unavailable("alpha blend or swapchain API",0);
    if (frame->environmentBlendMode!=XR_ENVIRONMENT_BLEND_MODE_OPAQUE)
        return unavailable("opaque mode required",frame->environmentBlendMode);
    if (frame->layerCount+2>s.limit || frame->layerCount+2>128)
        return unavailable("need two free layers",frame->layerCount);
    return 1;
}

static int append_surface(DepthMesh *dst,const DepthMesh *src) {
    if (dst->vertex_count+src->vertex_count>DEPTH_VERTICES ||
        dst->triangle_count+src->triangle_count>DEPTH_TRIANGLES) return 0;
    memcpy(dst->vertices+dst->vertex_count,src->vertices,src->vertex_count*sizeof(*src->vertices));
    uint32_t *indices=dst->indices+3*dst->triangle_count;
    for (unsigned k=0;k<3*src->triangle_count;k++) indices[k]=src->indices[k]+dst->vertex_count;
    dst->vertex_count+=src->vertex_count;
    dst->triangle_count+=src->triangle_count;
    return 1;
}
static DepthMesh alternate;
// One extra side only, used to avoid reprojecting the opposite hand
// across disocclusions. The scratch planes never survive as history.
static uint32_t second_side[2*1024*1024];
static int collect_foreground(const FrameInput *input,Foreground *fg,const uint32_t *pixels,
                              int bottom,uint32_t *plane) {
    const Depth *d=&s.depth;
    DepthView view={.width=d->width,.height=d->height,.stride=d->width,.bottom_up=bottom,
        .nearZ=d->image.nearZ,.farZ=d->image.farZ};
    const unsigned area=d->width*d->height;
    *fg=(Foreground){0};
    int have=0;
    for (int i=0;i<2;i++) {
        unsigned bit=1u<<i;
        if (!(input->sides&bit)) continue;
        uint32_t *side=have?second_side:plane;
        memset(side,0xff,2*area*sizeof(*side));
        unsigned eyes=0,selected=0;
        int quality=0,body=0,pad=0;
        for (int j=0;j<2;j++) {
            int eye=i^j;
            unsigned offset=eye*area;
            view.pixels=pixels+offset;
            view.view=d->image.views[eye];
            DepthMesh *out=eyes?&alternate:shapes+i;
            const XrHandJointLocationEXT *joints=input->tracked[i]?input->hands[i]:NULL;
            int valid=build_tracked_mask(out,side+offset,&view,joints,&input->body->arm[i],&input->pad[i]);
            if (!valid) continue;
            if (eyes && !append_surface(shapes+i,out)) return unavailable("stereo mesh budget",i);
            body|=out->body_bounds;
            pad|=out->controller_bounds;
            eyes|=1u<<eye;
            quality=valid;
            selected+=out->pixel_count;
        }
        if (!eyes) continue;
        if (eyes!=3) {
            // One depth camera may lose a finger, hand or controller.
            // Use the measured world surface from the other camera.
            unsigned n=q3_recover_eye(side,&d->image,eyes==1?0:1,d->width,d->height,pixels,bottom);
            if (!n) continue;
            selected+=n;
            ++s.reprojected;
        }
        if (body) fg->body_bounds|=bit;
        if (pad) fg->controller_bounds|=bit;
        fg->source[i]=quality;
        fg->selected[i]=selected;
        if (have) for (unsigned k=0;k<2*area;k++)
            if (side[k]<plane[k]) plane[k]=side[k];
        have=1;
    }
    return have;
}

static int build_frame(const XrFrameEndInfo *frame,const FrameInput *input,Foreground *fg,
                       const uint32_t *pixels,int bottom) {
    const Depth *d=&s.depth;
    uint32_t w=d->width>512?1024:2*d->width, h=d->height>512?1024:2*d->height;
    if (!open_output(w,h)) {
        s.soft_retry=s.frames+30;
        return 0;
    }
    uint32_t *plane=s.gl.context?q3_gl_soft_begin(d->width,d->height,w,h):
                                 q3_soft_begin(d->width,d->height,w,h);
    if (!plane) {
        // A busy fence is transient. Never block the next 30 frames.
        ++s.mask_misses;
        return unavailable(s.gl.context?"GLES mask buffers or pipeline":"Vulkan mask buffers or pipeline",0);
    }
    if (!collect_foreground(input,fg,pixels,bottom,plane)) {
        depth_skip(15,"no matching foreground pixels",0);
        return 0;
    }
    if (submit_mask(frame,fg->views,&fg->kind)) return 1;
    ++s.mask_misses;
    // Wait timeouts keep the acquisition. Retry that exact image next frame.
    if (!output.acquired) s.soft_retry=s.frames+2;
    return 0;
}

static Anchor anchor_for(const FrameInput *in,int i) {
    Anchor a={.hand_source=in->tracked[i],.hand_hint=in->pad[i].hand_hint};
    if (in->tracked[i]) {
        static const int joints[]={XR_HAND_JOINT_PALM_EXT,XR_HAND_JOINT_WRIST_EXT,
            XR_HAND_JOINT_THUMB_TIP_EXT,XR_HAND_JOINT_INDEX_TIP_EXT,XR_HAND_JOINT_MIDDLE_TIP_EXT,
            XR_HAND_JOINT_RING_TIP_EXT,XR_HAND_JOINT_LITTLE_TIP_EXT};
        for (unsigned k=0;k<COUNT(joints);k++) {
            const XrHandJointLocationEXT *j=in->hands[i]+joints[k];
            if (!(j->locationFlags&XR_SPACE_LOCATION_POSITION_VALID_BIT)) continue;
            if (k<2 && a.hand_source!=HAND_CONTROLLER &&
                !(j->locationFlags&XR_SPACE_LOCATION_POSITION_TRACKED_BIT)) continue;
            a.points[k]=j->pose.position;
            a.valid|=1u<<k;
        }
    }
    const DepthArm *arm=in->body->arm+i;
    const XrVector3f *v[]={arm->wrist,arm->palm,arm->twist,arm->elbow,arm->shoulder};
    for (unsigned k=0;k<COUNT(v);k++) if (v[k]) {
        a.points[ANCHOR_BODY+k]=*v[k];
        a.valid|=1u<<(ANCHOR_BODY+k);
    }
    const DepthController *pad=in->pad+i;
    const XrPosef *pose=pad->grip?pad->grip:pad->aim;
    if (pose) {
        unsigned k=pad->grip?ANCHOR_GRIP:ANCHOR_AIM;
        a.valid|=1u<<k;
        a.points[k]=pose->position;
        a.orientation=pose->orientation;
    }
    return a;
}
static int anchor_stable(const Anchor *a,const Anchor *b) {
    if (a->hand_source!=b->hand_source || a->hand_hint!=b->hand_hint) return 0;
    if (a->valid!=b->valid || (!(a->valid&3u) && !(a->valid>>ANCHOR_BODY))) return 0;
    for (unsigned i=0;i<COUNT(a->points);i++) if (a->valid&(1u<<i)) {
        XrVector3f p=a->points[i],q=b->points[i];
        float x=p.x-q.x,y=p.y-q.y,z=p.z-q.z;
        if (!(x*x+y*y+z*z<=.012f*.012f)) return 0;
    }
    if (a->valid & (3u<<ANCHOR_GRIP)) {
        XrQuaternionf p=a->orientation,q=b->orientation;
        if (!(__builtin_fabsf(p.x*q.x+p.y*q.y+p.z*q.z+p.w*q.w)>.999f)) return 0;
    }
    return 1;
}
// After a short loss of optical tracking, use the last observed joints
// only as a search region in a newly acquired, two-eye depth image.
// A previous depth hold, competing pose source or camera change ends it.
static void seed_missing_hands(FrameInput *in,XrTime time,int mr,int rows) {
    const Continuity *c=&s.last;
    if (!shell_process || !c->time || time<=c->time || c->mr!=mr || c->rows!=rows ||
        c->gaps || !s.depth.running || !s.depth.gpu || s.depth.removal) return;
    for (int i=0;i<2;i++) {
        unsigned bit=1u<<i;
        if ((in->sides&bit) || in->pad[i].hand_hint || !c->seed_time[i] ||
            time-c->seed_time[i]>45000000 || c->seed_gaps[i]>=2) continue;
        memcpy(in->hands[i],c->seed[i],sizeof(c->seed[i]));
        in->tracked[i]=c->anchor[i].hand_source;
        in->sides|=bit;
        in->inferred|=bit;
    }
}
// Only bridge a transient sensor miss or fence timeout. Keep the already
// submitted LOCAL mesh (and our released mask for reference-only Soft).
// Never touch a released environment image. A fresh empty image, a changed
// window, motion, invalid tracking, or a lifecycle change ends continuity.
static void remember_surface(const XrFrameEndInfo *frame,const FrameInput *input,
                             const Foreground *fg,int mr,int rows) {
    // The Home mask is independent of menu geometry and window contents.
    // Never carry over visibility computed using an application's depth.
    if (fg->kind || (!shell_process && frame->layerCount!=1u+(unsigned)mr)) return;
    Continuity *c=&s.last;
    XrTime original[2]={c->seed_time[0],c->seed_time[1]};
    unsigned gaps[2]={c->seed_gaps[0],c->seed_gaps[1]};
    *c=(Continuity){.time=frame->displayTime,.layer_count=frame->layerCount,
                    .mr=mr,.rows=rows};
    for (int i=0;i<2;i++) if (fg->source[i]) {
        c->sides|=1u<<i;
        c->anchor[i]=anchor_for(input,i);
        if (shell_process && input->tracked[i] && input->tracked[i]!=HAND_CONTROLLER &&
            !(input->pad[i].hand_hint || input->pad[i].aim || input->pad[i].grip) &&
            (c->anchor[i].valid&3u)==3u) {
            memcpy(c->seed[i],input->hands[i],sizeof(c->seed[i]));
            if (input->inferred&(1u<<i)) {
                c->seed_time[i]=original[i];
                c->seed_gaps[i]=gaps[i]+1;
            } else c->seed_time[i]=frame->displayTime;
        }
    }
    memcpy(c->views,fg->views,sizeof(c->views));
}
static int bridge_gap(const XrFrameEndInfo *frame,const FrameInput *input,int mr,int rows) {
    Continuity *c=&s.last;
    if ((s.gl.context && !q3_gl_current()) || input->inferred || c->seed_gaps[0] || c->seed_gaps[1] ||
        !c->time || frame->displayTime<=c->time || frame->displayTime-c->time>45000000 ||
        c->gaps>=2 || c->mr!=mr || c->rows!=rows || (!shell_process && c->layer_count!=frame->layerCount) ||
        frame->environmentBlendMode!=XR_ENVIRONMENT_BLEND_MODE_OPAQUE ||
        !s.running || !s.resumed || !s.layer || !s.depth.running || !s.depth.gpu ||
        s.depth.removal || !c->sides ||
        !output.handle || output.acquired || output.handle!=c->views[0].subImage.swapchain)
        return 0;
    for (int i=0;i<2;i++) if (c->sides&(1u<<i)) {
        if (!s.hand[i].geometry || !(input->sides&(1u<<i))) return 0;
        Anchor current=anchor_for(input,i);
        if (!anchor_stable(&c->anchor[i],&current)) return 0;
    }
    c->gaps++;
    if (s.frames>=s.next_gap_log) {
        LOG("Depth gap: stable LOCAL surface retained, ageMs=%d",(int)((frame->displayTime-c->time)/1000000));
        s.next_gap_log=s.frames+180;
    }
    return 1;
}
