#include "depth_mask.h"

extern float tanf(float);

typedef XrVector3f V;
typedef XrHandJointLocationEXT Joint;
typedef struct { int x0,y0,x1,y1; } Rect;
typedef struct {
    V a, axis;
    float inv_len2, radius2, seed2, z0, z1;
    Rect bounds;
} Segment;
typedef struct {
    V origin, right, up, forward;
    float left, top, dx, dy;
    float inv_near, inv_slope;
    Rect roi;
    int step, w, h;
} Camera;

/* Restrict work to the projected arm region. Native texels for a region
 * up to 384 on either axis, regular sampling for larger close-ups.
 * No allocation or large automatic arrays on the VrShell render thread. */
/* Palm + 19 finger segments, loose wrist, forearm, upper arm, and
 * five controller bounds must all fit when tracking sources overlap. */
enum { SIDE=384, MAX_SEGMENTS=28, PAD=3, PAD_SIDE=SIDE+2*PAD };
enum { OUTSIDE, POSSIBLE, SEED, VISITED, SELECTED, GAP, CHECKED };
static struct {
    float z[SIDE*SIDE];
    uint8_t state[PAD_SIDE*PAD_SIDE];  // Selection flags, then distances for padding.
    // Flood fill and SDK padding never run concurrently.
    union {
        uint32_t queue[SIDE*SIDE];
        float padded[PAD_SIDE*PAD_SIDE];
    };
    // Sliding rows of run boundaries and corner indices. Four quadrants
    // allow separate surfaces to touch one corner without sharing depth.
    uint8_t cuts[3][PAD_SIDE+1];
    uint16_t vertex[2][PAD_SIDE+1][4];
    float xray[SIDE], yray[SIDE];
    Segment segments[MAX_SEGMENTS];
} work;

static V add(V a, V b) { return (V){a.x+b.x,a.y+b.y,a.z+b.z}; }
static V sub(V a, V b) { return (V){a.x-b.x,a.y-b.y,a.z-b.z}; }
static V mul(V a, float t) { return (V){a.x*t,a.y*t,a.z*t}; }
static float dot(V a, V b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
static float norm2(V a) { return dot(a,a); }
static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }
static float clamp(float t, float a, float b) { return t<a ? a : t>b ? b : t; }
static int valid(const Joint *j) {
    return (j->locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) &&
           norm2(j->pose.position)<10000.f;
}

static int pose_axes(const XrPosef *p, V *right, V *up, V *back) {
    if (!p || !(norm2(p->position)<10000.f)) return 0;
    XrQuaternionf q=p->orientation;
    float n=q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w;
    if (!(n>.98f && n<1.02f)) return 0;
    float s=2.f/n;
    *right=(V){1-s*(q.y*q.y+q.z*q.z),s*(q.x*q.y+q.w*q.z),s*(q.x*q.z-q.w*q.y)};
    *up=(V){s*(q.x*q.y-q.w*q.z),1-s*(q.x*q.x+q.z*q.z),s*(q.y*q.z+q.w*q.x)};
    *back=(V){s*(q.x*q.z+q.w*q.y),s*(q.y*q.z-q.w*q.x),1-s*(q.x*q.x+q.y*q.y)};
    return 1;
}

/* OpenXR points down -Z. Use a positive optical depth internally.
 * D16_UNORM is perspective depth, so reciprocal Z varies linearly. The
 * extension specifies an infinite projection for farZ < nearZ. */
static int camera_init(Camera *c, const DepthView *d) {
    if (!d || !d->pixels || !d->width || !d->height || d->width>1024 ||
        d->height>1024 || d->stride<d->width || d->stride>65536 ||
        !(d->nearZ>0.f && d->nearZ<2.5f) || d->nearZ==d->farZ ||
        __builtin_isnan(d->farZ)) return 0;
    V back;
    if (!pose_axes(&d->view.pose,&c->right,&c->up,&back)) return 0;
    c->forward=mul(back,-1.f);
    c->origin=d->view.pose.position;
    XrFovf f=d->view.fov;
    if (!(f.angleLeft> -1.57079f && f.angleRight<1.57079f &&
          f.angleDown> -1.57079f && f.angleUp<1.57079f &&
          f.angleRight-f.angleLeft>.001f && f.angleUp-f.angleDown>.001f)) return 0;
    c->left=tanf(f.angleLeft);
    c->top=tanf(f.angleUp);
    c->dx=(tanf(f.angleRight)-c->left)/d->width;
    c->dy=(tanf(f.angleDown)-c->top)/d->height;
    c->inv_near=1.f/d->nearZ;
    float inv_far=d->farZ>d->nearZ ? 1.f/d->farZ : 0.f;
    c->inv_slope=(inv_far-c->inv_near)/65535.f;
    c->roi=(Rect){(int)d->width,(int)d->height,0,0};
    return __builtin_isfinite(c->inv_near);
}

static V camera_space(const Camera *c, V p) {
    V x=sub(p,c->origin);
    return (V){dot(x,c->right),dot(x,c->up),dot(x,c->forward)};
}

static V unproject(const Camera *c, float x, float y, float z) {
    V ray=add(c->forward,add(mul(c->right,c->left+c->dx*x),mul(c->up,c->top+c->dy*y)));
    return add(c->origin,mul(ray,z));
}

/* Project a conservative box containing the capsule, clipped at 7 cm.
 * This only bounds the search. No vertex is made from a joint position. */
static int add_segment(Camera *c, const DepthView *d, int n, V from, V to,
                       float radius, float seed) {
    if (n>=MAX_SEGMENTS) return n;
    V a=camera_space(c,from), b=camera_space(c,to);
    float z0=(a.z<b.z?a.z:b.z)-radius, z1=(a.z>b.z?a.z:b.z)+radius;
    if (z1<.07f || z0>2.5f) return n;
    if (z0<.07f) z0=.07f;
    float x0=(a.x<b.x?a.x:b.x)-radius, x1=(a.x>b.x?a.x:b.x)+radius;
    float y0=(a.y<b.y?a.y:b.y)-radius, y1=(a.y>b.y?a.y:b.y)+radius;
    float u0=(x0/(x0<0?z0:z1)-c->left)/c->dx;
    float u1=(x1/(x1<0?z1:z0)-c->left)/c->dx;
    float v0=(y1/(y1<0?z1:z0)-c->top)/c->dy;
    float v1=(y0/(y0<0?z0:z1)-c->top)/c->dy;
    Rect r={(int)clamp(u0-1,0,d->width),(int)clamp(v0-1,0,d->height),
            (int)clamp(u1+2,0,d->width),(int)clamp(v1+2,0,d->height)};
    if (r.x0>=r.x1 || r.y0>=r.y1) return n;
    V axis=sub(b,a);
    float len2=norm2(axis);
    if (!(len2>1.e-7f)) return n;
    work.segments[n]=(Segment){a,axis,1.f/len2,radius*radius,seed*seed,z0,z1,r};
    c->roi.x0=imin(c->roi.x0,r.x0);
    c->roi.y0=imin(c->roi.y0,r.y0);
    c->roi.x1=imax(c->roi.x1,r.x1);
    c->roi.y1=imax(c->roi.y1,r.y1);
    return n+1;
}

static int span(const V *a, const V *b, float min, float max) {
    if (!a || !b || !(norm2(*a)<10000.f && norm2(*b)<10000.f)) return 0;
    float length2=norm2(sub(*a,*b));
    return length2>=min*min && length2<=max*max;
}

static int tracked_hand(const Joint *j) {
    if (!j) return 0;
    const Joint *p=j+XR_HAND_JOINT_PALM_EXT, *w=j+XR_HAND_JOINT_WRIST_EXT;
    return valid(p) && valid(w) &&
        ((p->locationFlags|w->locationFlags) & XR_SPACE_LOCATION_POSITION_TRACKED_BIT) &&
        span(&w->pose.position,&p->pose.position,.012f,.125f);
}

/* Prefer the body tracker's own wrist/elbow pair. A tracked EXT wrist
 * can complete a partial body pose. The twist joint may be partway
 * along the forearm, so stop there instead of inventing a wrist. */
static const V *forearm_end(const DepthArm *arm, const V *tracked_wrist) {
    if (span(arm->wrist,arm->elbow,.145f,.39f)) return arm->wrist;
    if (span(tracked_wrist,arm->elbow,.145f,.39f)) return tracked_wrist;
    if (span(arm->twist,arm->elbow,.075f,.39f)) return arm->twist;
    return NULL;
}

int depth_arm_valid(const DepthArm *arm) {
    return arm && (forearm_end(arm,NULL) || span(arm->elbow,arm->shoulder,.16f,.44f) ||
                   span(arm->wrist,arm->palm,.012f,.125f));
}

static int add_hand(Camera *c, const DepthView *d, const Joint *j,
                    V wrist, V palm, int extend) {
    V along=sub(palm,wrist);
    along=mul(along,1.f/__builtin_sqrtf(norm2(along)));
    int n=add_segment(c,d,0,wrist,add(palm,mul(along,.033f)),.083f,.052f);
    static const int start[]={XR_HAND_JOINT_THUMB_METACARPAL_EXT,XR_HAND_JOINT_INDEX_METACARPAL_EXT,
        XR_HAND_JOINT_MIDDLE_METACARPAL_EXT,XR_HAND_JOINT_RING_METACARPAL_EXT,
        XR_HAND_JOINT_LITTLE_METACARPAL_EXT};
    for (int i=0;j && i<5;++i) {
        for (int k=0;k<(i?4:3);++k) {
            const Joint *a=j+start[i]+k,*b=a+1;
            if (!valid(a) || !valid(b)) continue;
            V x=a->pose.position,y=b->pose.position;
            if (norm2(sub(x,wrist))<.26f*.26f && norm2(sub(y,wrist))<.26f*.26f &&
                norm2(sub(x,y))<.11f*.11f)
                n=add_segment(c,d,n,x,y,.044f,.028f);
        }
    }
    if (extend) {
        /* A loose extension can grow from a depth-confirmed hand. It has
         * no seeds and cannot generate a standalone estimated arm. */
        return add_segment(c,d,n,wrist,sub(wrist,mul(along,.145f)),.087f,0.f);
    }
    return n;
}

typedef struct { V grip, right, up, back; } ControllerFrame;

static int controller_frame(ControllerFrame *frame, const XrPosef *pose, int aim) {
    V right,up,back;
    if (!pose_axes(pose,&right,&up,&back)) return 0;
    *frame=(ControllerFrame){pose->position,right,up,back};
    if (aim) {
        /* Touch Plus aim points forward of the grip. Approximate the
         * symmetric part of the target-ray to grip transform (IWER
         * meta-quest-touch-plus). Bounds absorb left/right offsets. */
        frame->grip=add(frame->grip,add(mul(up,-.016f),mul(back,.050f)));
        frame->up=mul(add(up,back),.70710678f);
        frame->back=mul(sub(back,up),.70710678f);
    }
    return 1;
}

static V button_face(const ControllerFrame *f) {
    return add(sub(f->grip,mul(f->back,.050f)),mul(f->up,.030f));
}

/* Grip-space distances in metres. The Touch Plus handle runs toward +Z.
 * Search the handle, closed hand, transverse upper housing and trigger
 * separately so a depth step at the knuckles need not sever the housing.
 * Bounds only seed and constrain the measured depth components. */
static int add_controller(Camera *c, const DepthView *d, int n, const ControllerFrame *f) {
    V p=f->grip;
    V tail=add(p,mul(f->back,.073f));
    // Allow the button face to seed independently out to 96 mm from
    // the grip. Opening the fingers can detach it from the handle.
    V top=sub(p,mul(f->back,.050f));
    V trigger=sub(top,mul(f->up,.036f));
    V across=mul(f->right,.029f);
    n=add_segment(c,d,n,p,tail,.049f,.033f);
    n=add_segment(c,d,n,p,add(p,mul(f->back,.031f)),.079f,.056f);
    n=add_segment(c,d,n,sub(top,across),add(top,across),.060f,.046f);
    // The raised controls can sit in front of both the shell and the
    // fingers. Allow a separate seed on the button side of the grip.
    V face=button_face(f), half=mul(f->right,.021f);
    n=add_segment(c,d,n,sub(face,half),add(face,half),.041f,.033f);
    return add_segment(c,d,n,trigger,add(trigger,mul(f->back,.033f)),.050f,.037f);
}

/* Some applications supply a controller hand skeleton but no grip or
 * aim pose. Search beyond the knuckles for a separate housing component.
 * Do not infer grip rotation or seed a detached controller from a profile
 * alone. No part of this search bypasses foreground depth validation. */
static int add_controller_hint(Camera *c,const DepthView *view,int n,int hint,
                               const Joint *j,const DepthArm *arm) {
    const V *w=NULL,*p=NULL;
    if (j && (tracked_hand(j) || (hint==HINT_CONTROLLER_JOINTS &&
            valid(j+XR_HAND_JOINT_WRIST_EXT) && valid(j+XR_HAND_JOINT_PALM_EXT)))) {
        w=&j[XR_HAND_JOINT_WRIST_EXT].pose.position;
        p=&j[XR_HAND_JOINT_PALM_EXT].pose.position;
    } else if (arm) {
        w=arm->wrist;
        p=arm->palm;
        if (j && w && valid(j+XR_HAND_JOINT_WRIST_EXT) &&
            (j[XR_HAND_JOINT_WRIST_EXT].locationFlags&XR_SPACE_LOCATION_POSITION_TRACKED_BIT) &&
            norm2(sub(*w,j[XR_HAND_JOINT_WRIST_EXT].pose.position))>.09f*.09f) return n;
    }
    if (!span(w,p,.012f,.125f)) return n;
    V direction=sub(*p,*w);
    V top=add(*p,mul(direction,.064f/__builtin_sqrtf(norm2(direction))));
    return add_segment(c,view,n,*w,top,.065f,.044f);
}

static int search_bounds(Camera *c, const DepthView *d, const Joint *j,
                         const DepthArm *arm, const ControllerFrame *controller,
                         int *quality, int *body_bounds) {
    const Joint *w=j ? j+XR_HAND_JOINT_WRIST_EXT : NULL;
    int hand=tracked_hand(j);
    int measured=w && valid(w) && (w->locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT);
    const V *wrist=hand || measured ? &w->pose.position : NULL;
    /* An estimated FB wrist far from the measured EXT wrist can seed a
     * second silhouette. Discard that wrist, palm and twist together.
     * Keep the current elbow and upper arm only if the forearm fits. */
    DepthArm aligned;
    if (measured && arm && arm->wrist && norm2(*arm->wrist)<10000.f &&
        norm2(sub(*wrist,*arm->wrist))>.09f*.09f) {
        aligned=(DepthArm){.elbow=arm->elbow,.shoulder=arm->shoulder};
        arm=span(wrist,arm->elbow,.145f,.39f) ? &aligned : NULL;
    }
    const V *end=arm ? forearm_end(arm,wrist) : NULL;
    /* A tracked grip can bridge a missing wrist to a current elbow.
     * Never reuse previous joint or depth data on a tracking loss. */
    if (!end && controller && arm && span(&controller->grip,arm->elbow,.185f,.45f))
        end=&controller->grip;
    int n=0,ext_segments=0;
    if (hand) {
        *quality=1;
        n=add_hand(c,d,j,*wrist,j[XR_HAND_JOINT_PALM_EXT].pose.position,!end);
        ext_segments=n;
    } else if (arm && span(arm->wrist,arm->palm,.012f,.125f)) {
        *quality=1;
        n=add_hand(c,d,NULL,*arm->wrist,*arm->palm,0);
    }
    if (end) {
        *quality=2;
        n=add_segment(c,d,n,*end,*arm->elbow,.104f,.070f);
    }
    if (arm && span(arm->elbow,arm->shoulder,.16f,.44f)) {
        *quality=3;
        /* Leave the shoulder end out to avoid seeding the torso. */
        V axis=sub(*arm->shoulder,*arm->elbow);
        V stop=sub(*arm->shoulder,mul(axis,.13f/__builtin_sqrtf(norm2(axis))));
        n=add_segment(c,d,n,*arm->elbow,stop,.116f,.080f);
    }
    *body_bounds=n>ext_segments;
    return n;
}

static int sample(int origin, int end, int i, int step) {
    return imin(origin+i*step+step/2,end-1);
}

static const uint32_t *depth_row(const DepthView *d, uint32_t y) {
    return d->pixels+(d->bottom_up ? d->height-1-y : y)*d->stride;
}

static float depth_m(const Camera *c, unsigned raw) {
    float z=(raw && raw<65535u) ? 1.f/(c->inv_near+c->inv_slope*raw) : 0.f;
    return (z>=.07f && z<=2.5f) ? z : 0.f;
}

static void classify(Camera *c, const DepthView *d, int count) {
    Rect r=c->roi;
    int step=c->step=(imax(r.x1-r.x0,r.y1-r.y0)+SIDE-1)/SIDE;
    int w=c->w=(r.x1-r.x0+step-1)/step;
    int h=c->h=(r.y1-r.y0+step-1)/step;
    for (int x=0;x<w;++x)
        work.xray[x]=c->left+c->dx*(sample(r.x0,r.x1,x,step)+.5f);
    for (int y=0;y<h;++y) {
        int sy=sample(r.y0,r.y1,y,step);
        work.yray[y]=c->top+c->dy*(sy+.5f);
        const uint32_t *row=depth_row(d,sy);
        for (int x=0;x<w;++x) {
            unsigned raw=row[sample(r.x0,r.x1,x,step)]&65535u;
            work.z[y*w+x]=depth_m(c,raw);
            work.state[y*w+x]=OUTSIDE;
        }
    }
    for (int k=0;k<count;k++) {
        const Segment *s=work.segments+k;
        int x0=(s->bounds.x0-r.x0)/step,x1=(s->bounds.x1-r.x0+step-1)/step;
        int y0=(s->bounds.y0-r.y0)/step,y1=(s->bounds.y1-r.y0+step-1)/step;
        for (int y=y0;y<y1;y++) {
            for (int x=x0;x<x1;x++) {
                int i=y*w+x;
                float z=work.z[i];
                if (z<s->z0 || z>s->z1 || work.state[i]==SEED) continue;
                V rel=sub((V){work.xray[x]*z,work.yray[y]*z,z},s->a);
                float t=clamp(dot(rel,s->axis)*s->inv_len2,0,1);
                V offset=sub(rel,mul(s->axis,t));
                float dd=norm2(offset);
                if (offset.z>.040f || dd>s->radius2) continue;
                work.state[i]=dd<s->seed2 ? SEED : POSSIBLE;
            }
        }
    }
}

static int continuous(float a, float b) {
    return __builtin_fabsf(a-b)<.016f+.014f*(a<b?a:b);
}

/* Flood only from measured samples near a tracked joint. The perimeter
 * must include real discontinuities. A same-depth wall clipped entirely
 * by a search bound must not turn into a hand-shaped cutout. */
static unsigned select_components(int w, int h) {
    unsigned pixels=0;
    for (int seed=0;seed<w*h;seed++) {
        if (work.state[seed]!=SEED) continue;
        int tail=1,seeds=1,edges=0,breaks=0;
        work.state[seed]=VISITED;
        work.queue[0]=seed;
        for (int head=0;head<tail;++head) {
            int i=(int)work.queue[head],x=i%w;
            int neighbor[4]={x?i-1:-1,x+1<w?i+1:-1,i-w,i+w};
            for (int k=0;k<4;k++) {
                int j=neighbor[k];
                if (j<0 || j>=w*h) continue;
                uint8_t st=work.state[j];
                if (!continuous(work.z[i],work.z[j])) {
                    edges++; breaks++;
                } else if (st==OUTSIDE) {
                    edges++;
                } else if (st==POSSIBLE || st==SEED) {
                    seeds+=st==SEED;
                    work.state[j]=VISITED;
                    work.queue[tail++]=j;
                }
            }
        }
        if (seeds<2 || tail<4 || !breaks || 4*breaks<edges) continue;
        pixels+=(unsigned)tail;
        for (int k=0;k<tail;++k) work.state[work.queue[k]]=SELECTED;
    }
    return pixels;
}

/* Only repair an isolated invalid D16 texel. A valid background sample,
 * a gap reaching the perimeter or a depth step always stays open. Use
 * the original selection flags so a repair cannot seed another one. */
static unsigned repair_invalid(const Camera *c,const DepthView *view) {
    if (c->step!=1) return 0;
    int w=c->w;
    unsigned count=0;
    for (int y=1;y<c->h-1;y++) {
        const uint32_t *row=depth_row(view,c->roi.y0+y)+c->roi.x0;
        for (int x=1;x<w-1;x++) {
            int i=y*w+x;
            if (work.z[i] || !work.z[i-1] || !work.z[i+1]) continue;
            unsigned raw=row[x]&65535u;
            if (raw && raw!=65535u) continue;
            float lo=2.5f,hi=0.f,sum=0.f;
            int n=0;
            for (int v=i-w;v<=i+w;v+=w) for (int j=v-1;j<=v+1;j++) {
                if (work.state[j]!=SELECTED) continue;
                float z=work.z[j];
                if (z<lo) lo=z;
                if (z>hi) hi=z;
                sum+=z;
                n++;
            }
            if (n==8 && hi-lo<=.010f) {
                work.z[i]=sum*.125f;
                count++;
            }
        }
    }
    return count;
}

/* Dark controls can return several adjacent invalid samples. Only bridge
 * a small enclosed island on a pose-located button face with a measured
 * grip. No inferred hand hint, valid background texel, open perimeter or
 * incompatible border can authorize a repair. The queue is free here. */
static unsigned repair_housing(const Camera *c,const DepthView *view,const ControllerFrame *f) {
    if (c->step!=1) return 0;
    int w=c->w,h=c->h;
    V grip=camera_space(c,add(f->grip,mul(f->back,.025f)));
    V face=camera_space(c,button_face(f));
    if (!(face.z>.07f && face.z<2.5f)) return 0;
    int support=0;
    for (int y=0;y<h && support<6;y++) for (int x=0;x<w;x++) {
        int i=y*w+x;
        if (work.state[i]!=SELECTED) continue;
        float z=work.z[i];
        V p={work.xray[x]*z,work.yray[y]*z,z};
        if (norm2(sub(p,grip))<.043f*.043f) ++support;
    }
    if (support<6) return 0;

    // Keep a one-texel guard around the candidate area. Even a diagonal
    // opening onto an invalid background disqualifies the whole island.
    int first=w*h,last=-1;
    for (int y=1;y<h-1;y++) {
        float dy=work.yray[y]*face.z-face.y;
        if (__builtin_fabsf(dy)>.030f) continue;
        const uint32_t *row=depth_row(view,c->roi.y0+y)+c->roi.x0;
        for (int x=1;x<w-1;x++) {
            int i=y*w+x;
            if (work.z[i]) continue;
            unsigned raw=row[x]&65535u;
            if (raw && raw!=65535u) continue;
            float dx=work.xray[x]*face.z-face.x;
            if (dx*dx+dy*dy>.030f*.030f) continue;
            work.state[i]=GAP;
            first=imin(first,i);
            last=i;
        }
    }
    unsigned repaired=0;
    for (int seed=first;seed<=last;seed++) {
        if (work.state[seed]!=GAP) continue;
        int l=w,t=h,r=0,b=0,tail=1,closed=1,rim=0;
        float lo=2.5f,hi=0.f,sum=0.f;
        work.queue[0]=seed;
        work.state[seed]=CHECKED;
        for (int head=0;head<tail;head++) {
            int i=(int)work.queue[head],x=i%w,y=i/w;
            l=imin(l,x); r=imax(r,x); t=imin(t,y); b=imax(b,y);
            for (int v=i-w;v<=i+w;v+=w) for (int j=v-1;j<=v+1;j++) {
                if (work.state[j]==CHECKED) continue;
                if (work.state[j]==GAP) {
                    work.queue[tail++]=j;
                    work.state[j]=CHECKED;
                    continue;
                }
                float z=work.z[j];
                if (work.state[j]!=SELECTED || __builtin_fabsf(z-face.z)>.042f) {
                    closed=0;
                    continue;
                }
                if (z<lo) lo=z;
                if (z>hi) hi=z;
                sum+=z;
                ++rim;
            }
        }
        if (!closed || !rim || tail<2 || hi-lo>.018f ||
            (r-l+1)*c->dx*face.z>.032f || (b-t+1)*-c->dy*face.z>.032f) continue;
        float mean=sum/rim;
        for (int j=0;j<tail;j++) work.z[work.queue[j]]=mean;
        repaired+=(unsigned)tail;
    }
    return repaired;
}

/* Preserve the measured sample separately from the passthrough mesh. Both
 * hands add to the same top-down plane. For a subsampled search, inspect
 * each native texel of an accepted cell against its measured centre. */
static unsigned write_input(uint32_t *dst, const DepthView *view, const Camera *c) {
    unsigned count=0;
    Rect r=c->roi;
    for (int y=0;y<c->h;y++) {
        int y0=r.y0+y*c->step, y1=imin(y0+c->step,r.y1);
        for (int sy=y0;sy<y1;sy++) {
            const uint32_t *src=depth_row(view,sy);
            uint32_t *row=dst+sy*view->width;
            for (int x=0;x<c->w;x++) {
                float ref=work.z[y*c->w+x];
                if (!ref) continue;
                int x0=r.x0+x*c->step, x1=imin(x0+c->step,r.x1);
                for (int sx=x0;sx<x1;sx++) {
                    unsigned raw=src[sx]&65535u;
                    if (c->step>1 && !continuous(ref,depth_m(c,raw))) continue;
                    // Only bounded repairs can accept a missing native sample.
                    if (!raw || raw==65535u)
                        raw=(unsigned)clamp((1.f/ref-c->inv_near)/c->inv_slope+.5f,1.f,65534.f);
                    row[sx]=raw;
                    count++;
                }
            }
        }
    }
    return count;
}

/* The GPU computes visibility. The projected surface behind it must also
 * cover the filter footprint outside the measured silhouette. Extend only
 * the mesh, taking Z from the nearest selected cell and preferring the
 * nearer surface on ties. Never use padded values in the shader input. */
static void pad_surface(Camera *c, const DepthView *view) {
    int w=c->w, h=c->h, step=c->step;
    int radius=(PAD+step-1)/step;
    int dx=imin(radius,(c->roi.x0+step-1)/step);
    int dy=imin(radius,(c->roi.y0+step-1)/step);
    c->roi.x0-=dx*step;
    c->roi.y0-=dy*step;
    c->roi.x1=imin(view->width,c->roi.x1+PAD);
    c->roi.y1=imin(view->height,c->roi.y1+PAD);
    c->w=(c->roi.x1-c->roi.x0+step-1)/step;
    c->h=(c->roi.y1-c->roi.y0+step-1)/step;
    for (int i=0;i<c->w*c->h;i++) {
        work.padded[i]=0.f;
        work.state[i]=255;  // Squared distance, at most 2*PAD*PAD.
    }
    for (int y=0;y<h;y++) for (int x=0;x<w;x++) {
        int i=y*w+x;
        float z=work.z[i];
        if (!z) continue;
        int px=x+dx, py=y+dy;
        int center=py*c->w+px;
        work.state[center]=0;
        work.padded[center]=z;
        // Only a boundary cell can be closest to an unselected neighbour.
        if (x && x+1<w && y && y+1<h && work.z[i-1] && work.z[i+1] &&
            work.z[i-w] && work.z[i+w]) continue;
        for (int v=imax(0,py-radius);v<=imin(c->h-1,py+radius);v++) {
            for (int u=imax(0,px-radius);u<=imin(c->w-1,px+radius);u++) {
                int j=v*c->w+u, dist=(u-px)*(u-px)+(v-py)*(v-py);
                if (dist<work.state[j] || (dist==work.state[j] && z<work.padded[j])) {
                    work.state[j]=dist;
                    work.padded[j]=z;
                }
            }
        }
    }
}

/* Number the cells at a corner NW, NE, SW, SE. Find the entire connected
 * sector, including transitive neighbours on slopes. Every triangle in it
 * must reference the same 3D vertex even after a change of eye pose. */
static uint32_t vertex(DepthMesh *out,const Camera *c,const float *depth,
                       int x,int y,int quadrant) {
    uint16_t *id=work.vertex[y&1][x];
    if (id[quadrant]) return id[quadrant]-1;
    int w=c->w,h=c->h,i=y*w+x;
    float z[]={x && y ? depth[i-w-1] : 0.f, x<w && y ? depth[i-w] : 0.f,
               x && y<h ? depth[i-1] : 0.f, x<w && y<h ? depth[i] : 0.f};
    unsigned mask=1u<<quadrant;
    for (int pass=0;pass<3;pass++) {
        unsigned old=mask;
        for (int k=0;k<4;k++) if (z[k] && !(mask&(1u<<k))) {
            int a=k^1,b=k^2;
            if (((mask&(1u<<a)) && continuous(z[k],z[a])) ||
                ((mask&(1u<<b)) && continuous(z[k],z[b]))) mask|=1u<<k;
        }
        if (mask==old) break;
    }
    uint32_t index=out->vertex_count++;
    float sum=0.f;
    int n=0;
    for (int k=0;k<4;k++) if (mask&(1u<<k)) {
        id[k]=index+1;
        sum+=z[k];
        n++;
    }
    // Padding can move a partial cell past the image edge.
    int u=imax(0,imin(c->roi.x0+x*c->step,c->roi.x1));
    int v=imax(0,imin(c->roi.y0+y*c->step,c->roi.y1));
    out->vertices[index]=unproject(c,u,v,sum/n);
    return index;
}

static void triangle(DepthMesh *out,uint32_t a,uint32_t b,uint32_t c) {
    uint32_t *idx=out->indices+3*out->triangle_count++;
    idx[0]=a; idx[1]=b; idx[2]=c;
}

/* Mark both ends of each run, including splits needed for depth accuracy. */
static void split_row(uint8_t *cuts,const Camera *c,const float *depth,int y,
                      float tolerance) {
    int w=c->w,row=y*w;
    for (int x=0;x<=w;x++) cuts[x]=0;
    if (y<0 || y>=c->h) return;
    for (int x=0;x<w;) {
        if (!depth[row+x]) { ++x; continue; }
        int a=x++;
        float z0=depth[row+a],lo=-10.f,hi=10.f;
        while (x<w && depth[row+x]) {
            float z=depth[row+x];
            if (!continuous(z,depth[row+x-1])) break;
            float l=(z-z0-tolerance)/(x-a), r=(z-z0+tolerance)/(x-a);
            if (l>hi || r<lo) break;
            if (l>lo) lo=l;
            if (r<hi) hi=r;
            ++x;
        }
        cuts[a]=cuts[x]=1;
    }
}

/* Triangulate each row using the union of cuts on each shared edge. A cut
 * on the row above advances the top edge only, one below advances the
 * bottom. This avoids T-junctions without propagating cuts across the mask. */
static int emit(DepthMesh *out,const Camera *c,const float *depth,float tolerance,
                unsigned eyes) {
    // SDK appends both eyes to one mutable FB mesh per hand.
    const unsigned vertices=DEPTH_VERTICES/eyes,triangles=DEPTH_TRIANGLES/eyes;
    int w=c->w,h=c->h;
    out->vertex_count=out->triangle_count=0;
    split_row(work.cuts[0],c,depth,-1,tolerance);
    split_row(work.cuts[1],c,depth,0,tolerance);
    for (int y=0;y<h;y++) {
        uint8_t *above=work.cuts[y%3],*here=work.cuts[(y+1)%3],*below=work.cuts[(y+2)%3];
        split_row(below,c,depth,y+1,tolerance);
        for (int x=0;x<=w;x++) for (int k=0;k<4;k++) {
            if (!y) work.vertex[0][x][k]=0;
            work.vertex[(y+1)&1][x][k]=0;
        }
        for (int x=0;x<w;) {
            if (!depth[y*w+x]) { ++x; continue; }
            if (out->vertex_count+2>vertices) return 0;
            uint32_t a=vertex(out,c,depth,x,y,3);
            uint32_t b=vertex(out,c,depth,x,y+1,1);
            do {
                x++;
                int top=here[x] || above[x],bottom=here[x] || below[x];
                if (!top && !bottom) continue;
                if (out->vertex_count+top+bottom>vertices ||
                    out->triangle_count+top+bottom>triangles) return 0;
                uint32_t u=top ? vertex(out,c,depth,x,y,2) : a;
                uint32_t v=bottom ? vertex(out,c,depth,x,y+1,0) : b;
                if (top) triangle(out,a,b,u);
                if (bottom) triangle(out,u,b,v);
                a=u; b=v;
            } while (!here[x]);
        }
    }
    return 1;
}

static float nearest(float a,float b) {
    return !b || (a && a<b) ? a : b;
}

/* Keep fully occupied blocks even across a depth jump, using the nearer
 * measured surface there. Dropping the entire block would open an interior
 * hole. Only the SDK path can cover partial blocks because its shader still
 * receives the native foreground, including genuine gaps. */
static void reduce(Camera *c,float *depth,int padded) {
    int w=c->w,h=c->h;
    c->w=(w+1)/2;
    c->h=(h+1)/2;
    c->step*=2;
    for (int y=0;y<c->h;y++) {
        for (int x=0;x<c->w;x++) {
            int left=2*x,right=imin(left+1,w-1);
            int top=2*y*w,bottom=imin(2*y+1,h-1)*w;
            float a=depth[top+left],b=depth[top+right],d=depth[bottom+left],e=depth[bottom+right];
            int full=a && b && d && e;
            int smooth=full && continuous(a,b) && continuous(a,d) &&
                       continuous(b,e) && continuous(d,e);
            depth[y*c->w+x]=smooth ? .25f*(a+b+d+e) :
                (full || padded) ? nearest(nearest(a,b),nearest(d,e)) : 0.f;
        }
    }
}

int build_tracked_mask(DepthMesh *out,uint32_t *dst,const DepthView *view,const Joint *joints,
                       const DepthArm *arm,const DepthController *controller) {
    if (!out) return 0;
    out->vertex_count=out->triangle_count=out->pixel_count=out->body_bounds=0;
    out->controller_bounds=0;
#ifndef Q3_TEST
    if (!dst) return 0;
#endif
    Camera c;
    int quality=0,body_bounds=0;
    if (!camera_init(&c,view)) return 0;
    ControllerFrame frame;
    int have_pose=controller && (controller_frame(&frame,controller->grip,0) ||
                                 controller_frame(&frame,controller->aim,1));
    int base=search_bounds(&c,view,joints,arm,have_pose?&frame:NULL,&quality,&body_bounds);
    int count=have_pose ? add_controller(&c,view,base,&frame) : base;
    if (!have_pose && controller && controller->hand_hint)
        count=add_controller_hint(&c,view,base,controller->hand_hint,joints,arm);
    if (!count) return 0;
    classify(&c,view,count);
    unsigned pixels=select_components(c.w,c.h);
    if (!pixels) return 0;
    // Keep only accepted depths. The padding pass reuses the state array.
    for (int i=0;i<c.w*c.h;i++) if (work.state[i]!=SELECTED) work.z[i]=0.f;
    pixels+=repair_invalid(&c,view);
    if (have_pose && count>base) pixels+=repair_housing(&c,view,&frame);
    Camera surface=c;
    float *depth=work.padded;
    unsigned eyes=2;
#ifdef Q3_TEST
    // Test the unpadded selection and shared seams separately. The
    // render path has only the padded pair with SDK visibility.
    if (!dst) {
        depth=work.z;
        eyes=1;
    } else
#endif
    pad_surface(&surface,view);
    while (!emit(out,&surface,depth,.004f,eyes) &&
           !emit(out,&surface,depth,.010f,eyes)) {
        reduce(&surface,depth,eyes==2);
    }
    if (!out->triangle_count) return 0;
#ifdef Q3_TEST
    if (!dst) out->pixel_count=pixels;
    else
#endif
    out->pixel_count=write_input(dst,view,&c);
    out->body_bounds=body_bounds;
    out->controller_bounds=count>base;
    return quality ? quality : 1;
}
#ifdef Q3_TEST
int build_arm_mask(DepthMesh *out,uint32_t *dst,const DepthView *view,const Joint *joints,
                   const DepthArm *arm) {
    return build_tracked_mask(out,dst,view,joints,arm,NULL);
}
/* Hand-only tests require a connected forearm before accepting a shoulder. */
static DepthArm hand_arm(const Joint *joints, const V *elbow, const V *shoulder) {
    if (!tracked_hand(joints) || !span(&joints[XR_HAND_JOINT_WRIST_EXT].pose.position,elbow,.145f,.39f))
        return (DepthArm){0};
    return (DepthArm){.elbow=elbow,.shoulder=shoulder};
}
int build_depth_mask(DepthMesh *out, const DepthView *view, const Joint *joints,
                     const V *elbow, const V *shoulder) {
    DepthArm arm=hand_arm(joints,elbow,shoulder);
    return build_arm_mask(out,NULL,view,joints,&arm);
}
int build_soft_input(DepthMesh *out, uint32_t *dst, const DepthView *view, const Joint *joints,
                     const V *elbow, const V *shoulder) {
    if (!dst) {
        if (out) {
            out->vertex_count=out->triangle_count=out->pixel_count=out->body_bounds=0;
            out->controller_bounds=0;
        }
        return 0;
    }
    DepthArm arm=hand_arm(joints,elbow,shoulder);
    return build_arm_mask(out,dst,view,joints,&arm);
}
#endif
