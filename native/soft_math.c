// OpenXR uses -Z forward. The shader uses positive optical depth and
// top-down UVs for both the virtual scene and the environment.
#include "soft_math.h"

extern float tanf(float);

typedef XrVector3f V;
typedef struct { V right, up, forward; } Basis;
typedef struct { float left, top, dx, dy; } Frustum;
typedef struct { V du, dv, base; } Rays;

static V add(V a, V b) { return (V){a.x+b.x,a.y+b.y,a.z+b.z}; }
static V sub(V a, V b) { return (V){a.x-b.x,a.y-b.y,a.z-b.z}; }
static V mul(V a, float t) { return (V){a.x*t,a.y*t,a.z*t}; }
static float dot(V a, V b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
static int finite3(V v) {
    return __builtin_isfinite(v.x) && __builtin_isfinite(v.y) && __builtin_isfinite(v.z);
}
static void store(float dst[4], V v) {
    dst[0]=v.x;
    dst[1]=v.y;
    dst[2]=v.z;
}

static int basis(Basis *b, XrPosef pose) {
    XrQuaternionf q=pose.orientation;
    float n=q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w;
    if (!(n>.98f && n<1.02f) || !finite3(pose.position)) return 0;
    float s=2.f/n;
    b->right=(V){1-s*(q.y*q.y+q.z*q.z),s*(q.x*q.y+q.z*q.w),s*(q.x*q.z-q.y*q.w)};
    b->up=(V){s*(q.x*q.y-q.z*q.w),1-s*(q.x*q.x+q.z*q.z),s*(q.y*q.z+q.x*q.w)};
    b->forward=(V){-s*(q.x*q.z+q.y*q.w),-s*(q.y*q.z-q.x*q.w),s*(q.x*q.x+q.y*q.y)-1};
    return 1;
}

static int frustum(Frustum *f, XrFovf angles) {
    if (!(__builtin_fabsf(angles.angleLeft)<1.57079f && __builtin_fabsf(angles.angleRight)<1.57079f &&
          __builtin_fabsf(angles.angleUp)<1.57079f && __builtin_fabsf(angles.angleDown)<1.57079f)) return 0;
    f->left=tanf(angles.angleLeft);
    f->top=tanf(angles.angleUp);
    f->dx=tanf(angles.angleRight)-f->left;
    f->dy=tanf(angles.angleDown)-f->top;
    return __builtin_fabsf(f->dx)>1.e-6f && __builtin_fabsf(f->dy)>1.e-6f;
}

// LOCAL position = eye origin + (base + u*du + v*dv) * scene optical Z.
// Keep the rays unnormalized so their optical Z in the display view is one.
static int rays(Rays *r, const XrCompositionLayerProjectionView *output) {
    Basis b;
    Frustum f;
    if (!output || !basis(&b,output->pose) || !frustum(&f,output->fov)) return 0;
    r->du=mul(b.right,f.dx);
    r->dv=mul(b.up,f.dy);
    r->base=add(b.forward,add(mul(b.right,f.left),mul(b.up,f.top)));
    return 1;
}

// Homogeneous environment coordinates (u*Z, v*Z, Z). Project the ray and
// eye-to-camera translation separately so translation does not scale with Z.
static V project(V delta, const Basis *b, const Frustum *f) {
    float z=dot(delta,b->forward);
    return (V){(dot(delta,b->right)-f->left*z)/f->dx,
               (dot(delta,b->up)-f->top*z)/f->dy,z};
}

int q3_reproject(Q3SoftEye *eye, const XrEnvironmentDepthImageMETA *env, int index,
                 const XrCompositionLayerProjectionView *output) {
    if (!eye || !env || index<0 || index>=2) return 0;
    float n=env->nearZ, f=env->farZ;
    if (!(n>0.f && n<5.f) || __builtin_isnan(f) || f==n) return 0;
    // XR_META_environment_depth defines f < n as an infinite far plane.
    // Solve the SDK's ndc = factor / Z - offset for NDC -1 at n, +1 at f.
    double ratio=f>n ? (double)n/f : 0.;
    float factor=(float)(-2.*n/(1.-ratio)), offset=(float)(-(1.+ratio)/(1.-ratio));
    float background=5.f;
    if (f>n && __builtin_isfinite(f) && f<=5.f)
        background=f-.01f*(f-n);
    if (!(background>n && (f<n || background<f)) ||
        !__builtin_isfinite(factor) || !__builtin_isfinite(offset)) return 0;
    const XrEnvironmentDepthImageViewMETA *view=&env->views[index];
    Basis b;
    Frustum lens;
    Rays r;
    if (!rays(&r,output) || !basis(&b,view->pose) || !frustum(&lens,view->fov)) return 0;
    V dx=project(r.du,&b,&lens), dy=project(r.dv,&b,&lens), d0=project(r.base,&b,&lens);
    V origin=project(sub(output->pose.position,view->pose.position),&b,&lens);
    if (!finite3(dx) || !finite3(dy) || !finite3(d0) || !finite3(origin)) return 0;
    Q3SoftPush *p=&eye->push;
    p->eye=(float)index;
    p->z_params[0]=factor;
    p->z_params[1]=offset;
    p->background=background;
    store(p->dx,dx);
    store(p->dy,dy);
    store(p->d0,d0);
    store(p->origin,origin);
    return 1;
}

int q3_window(Q3SoftEye *eye, const XrCompositionLayerDepthInfoKHR *depth) {
    if (!eye || !depth) return 0;
    double lo=depth->minDepth, hi=depth->maxDepth, n=depth->nearZ, f=depth->farZ;
    XrRect2Di rect=depth->subImage.imageRect;
    if (!(lo>=0. && lo<hi && hi<=1. && n>0. && f>0. && n!=f) ||
        rect.offset.x<0 || rect.offset.y<0 || rect.extent.width<=0 || rect.extent.height<=0 ||
        rect.extent.width>INT32_MAX-rect.offset.x || rect.extent.height>INT32_MAX-rect.offset.y ||
        depth->subImage.imageArrayIndex>1) return 0;
    // XR_KHR_composition_layer_depth uses minDepth < maxDepth even for
    // reversed Z. Either physical plane may be +infinity (reciprocal zero).
    float slope=(float)((1./f-1./n)/(hi-lo));
    float intercept=(float)((hi/n-lo/f)/(hi-lo));
    if (!__builtin_isfinite(slope) || !__builtin_isfinite(intercept) || slope==0.f) return 0;
    Q3SoftPush *p=&eye->push;
    p->inv_intercept=intercept;
    p->inv_slope=slope;
    p->rect[0]=rect.offset.x;
    p->rect[1]=rect.offset.y;
    p->rect[2]=rect.extent.width;
    p->rect[3]=rect.extent.height;
    p->slice=(float)depth->subImage.imageArrayIndex;
    return 1;
}

// Dot a LOCAL-space ray against one plane axis. The resulting vector is
// evaluated in the shader against (u,v,1).
static V coefficients(const Rays *r, V axis) {
    return (V){dot(r->du,axis),dot(r->dv,axis),dot(r->base,axis)};
}

int q3_quad(Q3SoftEye *eye, const XrCompositionLayerProjectionView *output,
            const XrCompositionLayerQuad *quad) {
    Basis b;
    Rays r;
    if (!eye || !quad || !(eye->push.quads>=0 && eye->push.quads<Q3_MAX_QUADS) ||
        !basis(&b,quad->pose) || !rays(&r,output)) return 0;
    unsigned i=(unsigned)eye->push.quads;
    float w=quad->size.width, h=quad->size.height;
    // OpenXR quads have a visible +Z side only. A plane through the eye
    // has no usable area in projection.
    V shift=sub(output->pose.position,quad->pose.position);
    float distance=-dot(shift,b.forward);
    if (i!=eye->push.quads || !(distance>0.f && w>0.f && h>0.f) ||
        !__builtin_isfinite(distance) || !__builtin_isfinite(w) || !__builtin_isfinite(h)) return 0;
    V right=mul(b.right,2.f/w), up=mul(b.up,2.f/h);
    V u=coefficients(&r,right), v=coefficients(&r,up);
    V invZ=coefficients(&r,mul(b.forward,1.f/distance));
    float u0=dot(shift,right), v0=dot(shift,up);
    if (!finite3(u) || !finite3(v) || !finite3(invZ) ||
        !__builtin_isfinite(u0) || !__builtin_isfinite(v0)) return 0;
    float (*planes)[4]=eye->planes[i];
    store(planes[0],u); planes[0][3]=u0;
    store(planes[1],v); planes[1][3]=v0;
    store(planes[2],invZ); planes[2][3]=0.f;
    eye->push.quads=(float)(i+1);
    return 1;
}

// Reconstruct only a missing eye, never dilate a valid two-eye silhouette.
// side[] contains just the selected foreground for one hand. Reproject
// texel centers by the calibrated baseline and cull nearer occluders.
unsigned q3_recover_eye(uint32_t *side,const XrEnvironmentDepthImageMETA *env,int from,
                        unsigned w,unsigned h,const uint32_t *raw,int bottom) {
    if (!side || !env || !raw || (unsigned)from>1 || !w || !h || w>1024 || h>1024) return 0;
    for (int i=0;i<2;i++) {
        XrFovf f=env->views[i].fov;
        if (!(f.angleRight-f.angleLeft>.001f && f.angleUp-f.angleDown>.001f)) return 0;
    }
    XrCompositionLayerProjectionView src={.pose=env->views[from].pose,.fov=env->views[from].fov};
    Q3SoftEye eye={0};
    if (!q3_reproject(&eye,env,1-from,&src)) return 0;
    Q3SoftPush *p=&eye.push;
    unsigned area=w*h,count=0;
    unsigned first[3];
    const uint32_t *input=side+from*area;
    uint32_t *out=side+(1-from)*area;
    const uint32_t *observed=raw+(1-from)*area;
    float zn=1.f/env->nearZ;
    float zf=env->farZ>env->nearZ?1.f/env->farZ:0.f;
    float slope=(zf-zn)/65535.f;
    for (unsigned y=0;y<h;y++) {
        float v=(y+.5f)/h;
        for (unsigned x=0;x<w;x++) {
            uint32_t d=input[y*w+x];
            if (!d || d>=65535) continue;
            float u=(x+.5f)/w,z=1.f/(zn+slope*d);
            float q[3];
            for (int k=0;k<3;k++) q[k]=(p->dx[k]*u+p->dy[k]*v+p->d0[k])*z+p->origin[k];
            if (!(q[2]>=.07f && q[2]<=2.5f && q[0]>=0 && q[0]<q[2] && q[1]>=0 && q[1]<q[2])) continue;
            unsigned a=(unsigned)(q[0]*w/q[2]), b=(unsigned)(q[1]*h/q[2]);
            if (a>=w || b>=h) continue;
            unsigned hit=observed[(bottom?h-1-b:b)*w+a]&65535u;
            if (hit && hit!=65535 && 1.f/(zn+slope*hit)+.025f<q[2]) continue;
            float code=(1.f/q[2]-zn)/slope;
            if (!(code>=.5f && code<65534.5f)) continue;
            unsigned k=b*w+a;
            if (out[k]==UINT32_MAX) {
                if (count<3) first[count]=k;
                ++count;
            }
            unsigned value=(unsigned)(code+.5f);
            if (value<out[k]) out[k]=value;
        }
    }
    if (count>=4) return count;
    for (unsigned i=0;i<count;i++) out[first[i]]=UINT32_MAX;
    return 0;
}
