#include "soft_math.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REQUIRE(x) do { if (!(x)) { fprintf(stderr,"line %d: %s\n",__LINE__,#x); exit(1); } } while (0)
#define CLOSE(actual,want) REQUIRE(fabsf((actual)-(want))<.00002f)

static const XrQuaternionf identity={0,0,0,1};
static const XrQuaternionf roll90={0,0,.70710678f,.70710678f};
static const XrFovf lens={-.785398163f,.785398163f,.785398163f,-.785398163f};

static XrCompositionLayerProjectionView camera(void) {
    return (XrCompositionLayerProjectionView){.type=XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW,
        .pose.orientation=identity,.fov=lens};
}

static void check_point(const Q3SoftEye *eye,float u,float v,float z,float eu,float ev,float ez) {
    const Q3SoftPush *p=&eye->push;
    float q[3];
    for (int i=0;i<3;i++) q[i]=(p->dx[i]*u+p->dy[i]*v+p->d0[i])*z+p->origin[i];
    CLOSE(q[0]/q[2],eu);
    CLOSE(q[1]/q[2],ev);
    CLOSE(q[2],ez);
}

static void reprojection(void) {
    Q3SoftEye eye={.push={.width=192,.slice=1,.quads=2},.scene_view=3};
    XrEnvironmentDepthImageMETA env={.type=XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_META,.nearZ=.1f,.farZ=4};
    for (int i=0;i<2;i++) {
        env.views[i].type=XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_VIEW_META;
        env.views[i].fov=lens;
        env.views[i].pose.orientation=identity;
        env.views[i].pose.position.x=i?.03f:-.03f;
    }
    XrCompositionLayerProjectionView out=camera();
    out.pose=env.views[1].pose;
    REQUIRE(q3_reproject(&eye,&env,1,&out));
    REQUIRE(eye.push.eye==1 && eye.push.width==192 && eye.push.slice==1 &&
            eye.push.quads==2 && eye.scene_view==3);
    REQUIRE(eye.push.background<4 && eye.push.background>3.9f);
    CLOSE(eye.push.z_params[0]/env.nearZ-eye.push.z_params[1],-1);
    CLOSE(eye.push.z_params[0]/env.farZ-eye.push.z_params[1],1);
    check_point(&eye,.21f,.73f,.5f,.21f,.73f,.5f);
    check_point(&eye,.9f,.1f,2,.9f,.1f,2);
    REQUIRE(q3_reproject(&eye,&env,0,&out));
    check_point(&eye,.5f,.5f,.5f,.56f,.5f,.5f);
    check_point(&eye,.5f,.5f,1,.53f,.5f,1);

    // Non-symmetric top-down rays, translation along all three axes.
    out.fov=(XrFovf){atanf(-.5f),atanf(1.5f),atanf(.8f),atanf(-.2f)};
    out.pose.position=(XrVector3f){.07f,.2f,.15f};
    env.farZ=-1;
    REQUIRE(q3_reproject(&eye,&env,0,&out));
    CLOSE(eye.push.z_params[0],-.2f);
    CLOSE(eye.push.z_params[1],-1);
    CLOSE(eye.push.background,5.f);
    check_point(&eye,.25f,.7f,1.15f,.55f,.3425f,1.f);
    out.pose=env.views[0].pose;
    env.views[0].fov=out.fov;
    env.farZ=INFINITY;
    REQUIRE(q3_reproject(&eye,&env,0,&out));
    check_point(&eye,.3f,.8f,1.f,.3f,.8f,1.f);
    CLOSE(eye.push.z_params[0],-.2f);
    CLOSE(eye.push.z_params[1],-1);

    // Opposite rotations in the display and depth cameras.
    out.fov=env.views[0].fov=lens;
    out.pose.orientation=roll90;
    REQUIRE(q3_reproject(&eye,&env,0,&out));
    check_point(&eye,.3f,.8f,2,.8f,.7f,2);
    out.pose.orientation=identity;
    env.views[0].pose.orientation=roll90;
    REQUIRE(q3_reproject(&eye,&env,0,&out));
    check_point(&eye,.3f,.8f,2,.2f,.3f,2);
    env.views[0].pose.orientation=(XrQuaternionf){0,.258819045f,0,.965925826f};
    REQUIRE(q3_reproject(&eye,&env,0,&out));
    check_point(&eye,.5f,.5f,2,.5f+.5f/sqrtf(3),.5f,sqrtf(3));

    Q3SoftEye before=eye;
    REQUIRE(!q3_reproject(&eye,&env,-1,&out));
    REQUIRE(!q3_reproject(&eye,&env,2,&out));
    env.views[0].pose.orientation=(XrQuaternionf){0};
    REQUIRE(!q3_reproject(&eye,&env,0,&out));
    env.farZ=env.nearZ;
    REQUIRE(!q3_reproject(&eye,&env,1,&out));
    env.farZ=NAN;
    REQUIRE(!q3_reproject(&eye,&env,1,&out));
    env.farZ=100;
    out.pose.position.x=NAN;
    REQUIRE(!q3_reproject(&eye,&env,1,&out));
    out=camera();
    out.fov.angleUp=out.fov.angleDown;
    REQUIRE(!q3_reproject(&eye,&env,1,&out));
    REQUIRE(!memcmp(&eye,&before,sizeof(eye)));
}

static void missing_eye(void) {
    enum { W=32,H=20,A=W*H };
    uint32_t selected[2*A],raw[2*A];
    XrEnvironmentDepthImageMETA env={.nearZ=.1f,.farZ=-1};
    for (int i=0;i<2;i++) {
        env.views[i].fov=lens;
        env.views[i].pose.orientation=identity;
        env.views[i].pose.position.x=i?.03125f:-.03125f;
    }
    // Z=0.5m maps to 52428 with an infinite far plane. With these
    // intrinsics the disparity is exactly 2 pixels in each direction.
    for (int from=0;from<2;from++) for (int flip=0;flip<2;flip++) {
        int to=1-from,dx=from?2:-2;
        memset(selected,0xff,sizeof(selected));
        memset(raw,0xff,sizeof(raw));
        for (int x=10;x<=15;x++) selected[A*from+5*W+x]=52428;
        // One 20 cm occluder on the receiving side, on the raw row.
        raw[A*to+(flip?H-6:5)*W+12+dx]=32768;
        REQUIRE(q3_recover_eye(selected,&env,from,W,H,raw,flip)==5);
        for (int i=0;i<A;i++) {
            int valid=i/W==5 && i%W>=10+dx && i%W<=15+dx && i%W!=12+dx;
            REQUIRE(selected[to*A+i]==(valid?52428u:UINT32_MAX));
        }
        REQUIRE(selected[from*A+5*W+12]==52428);
        memset(selected+to*A,0xff,A*sizeof(uint32_t));
        selected[from*A+5*W+14]=selected[from*A+5*W+15]=UINT32_MAX;
        REQUIRE(!q3_recover_eye(selected,&env,from,W,H,raw,flip));
        for (int i=0;i<A;i++) REQUIRE(selected[to*A+i]==UINT32_MAX);
    }
    REQUIRE(!q3_recover_eye(NULL,&env,1,W,H,raw,0));
    REQUIRE(!q3_recover_eye(selected,&env,2,W,H,raw,0));
    REQUIRE(!q3_recover_eye(selected,&env,1,W,1025,raw,0));
    REQUIRE(!q3_recover_eye(selected,&env,1,0,H,raw,0));
    REQUIRE(!q3_recover_eye(selected,&env,1,W,H,NULL,0));
    memset(raw,0xff,sizeof(raw));
    env.views[0].fov.angleRight=-1.f;
    REQUIRE(!q3_recover_eye(selected,&env,1,W,H,raw,0));
    env.views[0].fov=lens;
    env.views[1].pose.position.y=NAN;
    REQUIRE(!q3_recover_eye(selected,&env,1,W,H,raw,0));
}

static void window_depth(void) {
    Q3SoftEye eye={.push={.width=2048,.eye=1},.scene_view=7};
    XrCompositionLayerDepthInfoKHR depth={.type=XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR,
        .subImage={.imageRect={{17,4},{96,54}},.imageArrayIndex=1},
        .nearZ=.2f,.farZ=4.f,.minDepth=.2f,.maxDepth=.8f};
    REQUIRE(q3_window(&eye,&depth));
    Q3SoftPush *p=&eye.push;
    REQUIRE(p->eye==1 && p->width==2048 && p->slice==1 && eye.scene_view==7);
    REQUIRE(p->rect[0]==17 && p->rect[1]==4 && p->rect[2]==96 && p->rect[3]==54);
    CLOSE(p->inv_intercept+p->inv_slope*.2f,5);
    CLOSE(p->inv_intercept+p->inv_slope*.5f,2.625f);
    CLOSE(p->inv_intercept+p->inv_slope*.8f,.25f);
    depth.nearZ=INFINITY; depth.farZ=.1f;
    REQUIRE(q3_window(&eye,&depth));
    CLOSE(p->inv_intercept+p->inv_slope*.2f,0);
    CLOSE(p->inv_intercept+p->inv_slope*.8f,10);
    depth.nearZ=10;
    REQUIRE(q3_window(&eye,&depth));
    CLOSE(p->inv_intercept+p->inv_slope*.2f,.1f);
    CLOSE(p->inv_intercept+p->inv_slope*.8f,10);
    depth.farZ=INFINITY;
    REQUIRE(q3_window(&eye,&depth));
    CLOSE(p->inv_intercept+p->inv_slope*.2f,.1f);
    CLOSE(p->inv_intercept+p->inv_slope*.8f,0);
    Q3SoftEye before=eye;
    depth.nearZ=INFINITY;
    REQUIRE(!q3_window(&eye,&depth));
    depth.nearZ=0;
    REQUIRE(!q3_window(&eye,&depth));
    depth.nearZ=NAN;
    REQUIRE(!q3_window(&eye,&depth));
    depth.nearZ=.1f; depth.maxDepth=.2f;
    REQUIRE(!q3_window(&eye,&depth));
    depth.maxDepth=1.1f;
    REQUIRE(!q3_window(&eye,&depth));
    depth.maxDepth=1.f; depth.minDepth=-.1f;
    REQUIRE(!q3_window(&eye,&depth));
    depth.minDepth=0; depth.subImage.imageRect.extent.width=INT32_MAX;
    REQUIRE(!q3_window(&eye,&depth));
    REQUIRE(!memcmp(&eye,&before,sizeof(eye)));
}

static float evaluate(const float plane[4],float u,float v) {
    return plane[0]*u+plane[1]*v+plane[2];
}

static void quads(void) {
    XrCompositionLayerProjectionView out=camera();
    out.pose.position=(XrVector3f){.5f,1,2};
    XrCompositionLayerQuad quad={.type=XR_TYPE_COMPOSITION_LAYER_QUAD,
        .pose={.orientation=identity,.position={1,1,0}},.size={1,2}};
    Q3SoftEye eye={.push={.eye=1}};
    REQUIRE(q3_quad(&eye,&out,&quad) && eye.push.quads==1);
    float (*a)[4]=eye.planes[0];
    CLOSE(evaluate(a[2],.625f,.5f),.5f);
    CLOSE(evaluate(a[0],.625f,.5f)*2+a[0][3],0);
    CLOSE(evaluate(a[0],.5f,.5f)*2+a[0][3],-1);
    CLOSE(evaluate(a[1],.625f,.25f)*2+a[1][3],1);
    REQUIRE(evaluate(a[0],.8f,.5f)*2+a[0][3]>1);
    quad.size.width=2;
    quad.pose.position.x=.5f;
    quad.pose.orientation=(XrQuaternionf){0,.38268343f,0,.92387953f};
    REQUIRE(q3_quad(&eye,&out,&quad) && eye.push.quads==2);
    float (*b)[4]=eye.planes[1];
    float inv=evaluate(b[2],.6f,.45f);
    CLOSE(inv,.4f);
    CLOSE(evaluate(b[0],.6f,.45f)/inv+b[0][3],sqrtf(.5f));
    CLOSE(evaluate(b[1],.6f,.45f)/inv+b[1][3],.25f);
    quad.pose.orientation=(XrQuaternionf){0,1,0,0};
    REQUIRE(!q3_quad(&eye,&out,&quad)); // Back face.
    quad.pose.orientation=identity;
    quad.pose.position.z=out.pose.position.z;
    REQUIRE(!q3_quad(&eye,&out,&quad));
    quad.pose.position.z=0;
    quad.size.width=0;
    REQUIRE(!q3_quad(&eye,&out,&quad));
    quad.size.width=1;
    REQUIRE(eye.push.quads==2);
    for (int i=2;i<Q3_MAX_QUADS;++i) REQUIRE(q3_quad(&eye,&out,&quad));
    REQUIRE(!q3_quad(&eye,&out,&quad) && eye.push.quads==Q3_MAX_QUADS && eye.push.eye==1);
}

int main(void) {
    reprojection();
    missing_eye();
    window_depth();
    quads();
    puts("Soft occlusion stereo reprojection, monocular recovery, depth ranges and quad intersections passed");
    return 0;
}
