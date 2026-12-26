#include "depth_mask.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"depth_mask:%d: %s\n",__LINE__,#x); exit(1); } } while (0)
typedef XrVector3f V;
static DepthView image;
static DepthMesh mesh;
static XrHandJointLocationEXT joints[XR_HAND_JOINT_COUNT_EXT];
static uint32_t pixels[1024*1031];
static unsigned char painted[1024][1024];
static uint32_t storage[1024*1024+2],*const input=storage+1;

static int soft(const V *elbow, const V *shoulder) {
    unsigned n=image.width*image.height;
    memset(input,0xff,n*sizeof(*input));
    storage[0]=input[n]=0x12345678;
    int result=build_soft_input(&mesh,input,&image,joints,elbow,shoulder);
    CHECK(storage[0]==0x12345678 && input[n]==0x12345678);
    return result;
}

static uint32_t d16(float z) {
    if (!z) return 0;
    float n=image.nearZ,f=image.farZ;
    float u=(1.f-n/z)/(f>n?1.f-n/f:1.f);
    return (uint32_t)lroundf(65535.f*u) | 0xabcd0000u;
}

static void box(int x0, int y0, int x1, int y1, float z) {
    uint32_t code=d16(z);
    for (int y=y0;y<y1;y++) {
        int row=image.bottom_up ? (int)image.height-1-y : y;
        for (int x=x0;x<x1;x++) pixels[row*image.stride+x]=code;
    }
}

static void setup(unsigned size) {
    float angle=.7853981634f;
    image=(DepthView){.width=size,.height=size,.stride=size+7,.pixels=pixels,
        .nearZ=.1f,.farZ=5.f,
        .view={.type=XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_VIEW_META,
            .pose.orientation.w=1.f,.fov={-angle,angle,angle,-angle}}};
    memset(joints,0,sizeof(joints));
    joints[0].locationFlags=joints[1].locationFlags=
         XR_SPACE_LOCATION_POSITION_VALID_BIT|XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
    joints[0].pose.position=(V){0,0,-.52f};
    joints[1].pose.position=(V){0,-.045f,-.52f};
    box(0,0,size,size,2.f);
}

static V sub(V a, V b) { return (V){a.x-b.x,a.y-b.y,a.z-b.z}; }
static float dot(V a, V b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
static V cross(V a, V b) {
    return (V){a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
}
static void check_mesh(void) {
    CHECK(mesh.pixel_count>0 && mesh.vertex_count>0 && mesh.vertex_count<=DEPTH_VERTICES);
    CHECK(mesh.triangle_count>0 && mesh.triangle_count<=DEPTH_TRIANGLES);
    for (unsigned i=0;i<mesh.triangle_count;i++) {
        uint32_t *idx=mesh.indices+3*i;
        for (int k=0;k<3;k++) CHECK(idx[k]<mesh.vertex_count);
        V a=mesh.vertices[idx[0]],b=mesh.vertices[idx[1]],c=mesh.vertices[idx[2]];
        V normal=cross(sub(b,a),sub(c,a));
        CHECK(dot(normal,sub(image.view.pose.position,a))>0);
    }
}

/* Project the indexed triangles back to the 90-degree test camera. */
typedef struct { float x,y; } Point;
static Point project(unsigned index) {
    V v=mesh.vertices[index];
    return (Point){(1.f-v.x/v.z)*.5f*image.width,(1.f+v.y/v.z)*.5f*image.height};
}
static float side(Point a, Point b, Point p) {
    return (b.y-a.y)*(p.x-a.x)-(b.x-a.x)*(p.y-a.y);
}
static int inside(Point a,Point b,Point c,Point p) {
    // A sample on a shared edge can belong to either triangle.
    return side(a,b,p)>=-.0001f && side(b,c,p)>=-.0001f && side(c,a,p)>=-.0001f;
}
static int covered(float x,float y) {
    for (unsigned i=0;i<3*mesh.triangle_count;i+=3) {
        uint32_t *t=mesh.indices+i;
        if (inside(project(t[0]),project(t[1]),project(t[2]),(Point){x,y})) return 1;
    }
    return 0;
}
static void rasterize(void) {
    check_mesh();
    memset(painted,0,image.height*sizeof(*painted));
    for (unsigned i=0;i<mesh.vertex_count;i++) {
        Point p=project(i);
        CHECK(p.x>=-.001f && p.x<=image.width+.001f && p.y>=-.001f && p.y<=image.height+.001f);
    }
    for (unsigned i=0;i<3*mesh.triangle_count;i+=3) {
        uint32_t *t=mesh.indices+i;
        Point a=project(t[0]),b=project(t[1]),c=project(t[2]);
        int x0=(int)fminf(a.x,fminf(b.x,c.x)),y0=(int)fminf(a.y,fminf(b.y,c.y));
        int x1=(int)fmaxf(a.x,fmaxf(b.x,c.x)),y1=(int)fmaxf(a.y,fmaxf(b.y,c.y));
        for (int y=y0;y<=y1 && y<(int)image.height;y++)
            for (int x=x0;x<=x1 && x<(int)image.width;x++)
                if (inside(a,b,c,(Point){x+.5f,y+.5f})) painted[y][x]=1;
    }
}
static void check_pixels(float depth) {
    rasterize();
    for (unsigned i=0;i<mesh.vertex_count;i++) CHECK(fabsf(mesh.vertices[i].z+depth)<.0001f);
    for (unsigned y=0;y<image.height;y++) {
        unsigned row=image.bottom_up?image.height-1-y:y;
        for (unsigned x=0;x<image.width;x++)
            CHECK(painted[y][x]==(pixels[image.stride*row+x]==d16(depth)));
    }
}

static void check_input(float depth) {
    rasterize();
    unsigned count=0;
    uint32_t code=d16(depth);
    for (unsigned y=0;y<image.height;y++) {
        unsigned row=image.bottom_up?image.height-1-y:y;
        for (unsigned x=0;x<image.width;x++) {
            int selected=pixels[row*image.stride+x]==code;
            CHECK(input[y*image.width+x]==(selected?(code&65535u):UINT32_MAX));
            if (selected) {
                CHECK(painted[y][x]);
                count++;
            }
        }
    }
    CHECK(count==mesh.pixel_count);
}

static void selection(void) {
    setup(256);
    CHECK(!build_depth_mask(&mesh,&image,joints,NULL,NULL));
    box(118,118,138,138,.50f);
    box(120,106,123,118,.50f);
    box(132,106,135,118,.50f);
    box(126,126,130,130,2.f);
    CHECK(build_depth_mask(&mesh,&image,joints,NULL,NULL)==1);
    CHECK(mesh.pixel_count==456);
    check_pixels(.50f);
    unsigned previous=mesh.triangle_count;

    /* Only depth samples change, the joint poses remain bit-identical. */
    box(0,0,256,256,2.f);
    box(114,116,135,142,.48f);
    CHECK(build_depth_mask(&mesh,&image,joints,NULL,NULL)==1);
    CHECK(mesh.pixel_count==21*26 && mesh.triangle_count!=previous);
    check_pixels(.48f);
    box(0,0,256,256,.5f);
    CHECK(!build_depth_mask(&mesh,&image,joints,NULL,NULL)); /* featureless plane */
    CHECK(!mesh.vertex_count && !mesh.triangle_count && !mesh.pixel_count);
    box(0,0,256,256,0.f);
    box(127,127,128,128,.5f); /* isolated noise */
    CHECK(!build_depth_mask(&mesh,&image,joints,NULL,NULL));
    box(118,118,138,138,5.f); /* far plane saturation */
    CHECK(!build_depth_mask(&mesh,&image,joints,NULL,NULL));
    box(118,118,138,138,.33f); /* object between hand and camera */
    CHECK(!build_depth_mask(&mesh,&image,joints,NULL,NULL));
    box(118,118,138,138,.5f);
    box(145,125,147,129,.5f); /* within loose bounds, detached, unseeded */
    CHECK(build_depth_mask(&mesh,&image,joints,NULL,NULL)==1);
    CHECK(mesh.pixel_count==400);

    /* Adjacent foreground samples separated by a real depth step must
     * never be stitched into one triangle. */
    box(128,118,138,138,.535f);
    for (int mode=0;mode<2;mode++) {
        if (mode==0) CHECK(build_depth_mask(&mesh,&image,joints,NULL,NULL)==1);
        else {
            CHECK(soft(NULL,NULL)==1);
            CHECK(input[125*256+145]==UINT32_MAX);
            CHECK(input[125*256+127]==(d16(.5f)&65535u));
            CHECK(input[125*256+128]==(d16(.535f)&65535u));
        }
        CHECK(mesh.pixel_count==400);
        rasterize();
        for (int y=118;y<138;y++) for (int x=118;x<138;x++) CHECK(painted[y][x]);
        for (unsigned i=0;i<mesh.triangle_count;i++) {
            uint32_t *t=mesh.indices+3*i;
            for (int k=1;k<3;k++)
                CHECK(fabsf(mesh.vertices[t[k]].z-mesh.vertices[t[0]].z)<.0001f);
        }
    }
}

/* Reproject into a displaced eye, converged at the centre of the palm.
 * Supersample the interior so even a fraction of a depth texel shows up
 * when two triangles use different 3D positions for a shared edge. */
static void check_displaced_eye(float dx,float dy) {
    enum { SCALE=32, MARGIN=119, WIDTH=(137-MARGIN)*SCALE };
    memset(painted,0,WIDTH*sizeof(*painted));
    for (unsigned i=0;i<3*mesh.triangle_count;i+=3) {
        Point p[3];
        int left=WIDTH,right=0,top=WIDTH,bottom=0;
        for (int k=0;k<3;k++) {
            unsigned j=mesh.indices[i+k];
            Point v=project(j);
            float disparity=128.f*(2.f+1.f/mesh.vertices[j].z);
            p[k]=(Point){(v.x+dx*disparity-MARGIN)*SCALE,(v.y-dy*disparity-MARGIN)*SCALE};
            left=fminf(left,p[k].x); right=fmaxf(right,p[k].x);
            top=fminf(top,p[k].y); bottom=fmaxf(bottom,p[k].y);
        }
        for (int y=top<0 ? 0 : top;y<=bottom && y<WIDTH;y++)
            for (int x=left<0 ? 0 : left;x<=right && x<WIDTH;x++)
                if (inside(p[0],p[1],p[2],(Point){x+.5f,y+.5f})) painted[y][x]=1;
    }
    for (int y=0;y<WIDTH;y++) for (int x=0;x<WIDTH;x++) CHECK(painted[y][x]);
}

static void reprojection(void) {
    setup(256);
    // A varying, connected slope and unequal run lengths in adjacent rows.
    for (int y=118;y<138;y++) for (int x=118;x<138;x++)
        box(x,y,x+1,y+1,.50f+.003f*(((x+3*y)%7)-3));
    box(124,107,127,118,.50f);
    box(128,107,131,118,.50f);
    for (int mode=0;mode<2;mode++) {
        if (mode) CHECK(soft(NULL,NULL)==1);
        else CHECK(build_tracked_mask(&mesh,NULL,&image,joints,NULL,NULL)==1);
        check_mesh();
        check_displaced_eye(.034f,.026f);
        check_displaced_eye(-.034f,-.026f);
        if (mode) CHECK(input[111*256+127]==UINT32_MAX);
        else CHECK(covered(126.5f,111.5f) && !covered(127.5f,111.5f) && covered(128.5f,111.5f));
    }
    puts("Displaced eyes, subpixel palm coverage and a one-texel finger gap passed");
}

static void isolated_dropouts(void) {
    for (int pass=0;pass<2;pass++) {
        setup(256);
        image.bottom_up=pass;
        box(118,118,138,138,.50f);
        box(121,122,122,123,0.f); // Completely enclosed and invalid.
        box(125,125,126,126,5.f);
        box(127,127,128,128,2.f); // Valid background.
        box(130,129,132,130,0.f); // Two samples.
        box(129,118,130,119,0.f); // Reaches the perimeter.
        box(120,132,121,133,0.f); // Next to a steep depth change.
        box(120,133,121,134,.515f);
        CHECK(build_tracked_mask(&mesh,NULL,&image,joints,NULL,NULL)==1);
        rasterize();
        CHECK(painted[122][121] && painted[125][125]);
        CHECK(!painted[127][127] && !painted[129][130] && !painted[129][131]);
        CHECK(!painted[118][129] && !painted[132][120]);
        CHECK(soft(NULL,NULL)==1);
        CHECK(input[122*256+121]==(d16(.5f)&65535u));
        CHECK(input[125*256+125]==(d16(.5f)&65535u));
        CHECK(input[127*256+127]==UINT32_MAX && input[129*256+130]==UINT32_MAX);
        CHECK(input[118*256+129]==UINT32_MAX && input[132*256+120]==UINT32_MAX);
    }
    puts("Isolated invalid D16 repairs and measured openings passed");
}

static void pose_and_rows(void) {
    setup(256);
    image.view.pose=(XrPosef){{0,.70710678f,0,.70710678f},{1,2,3}};
    image.view.fov=(XrFovf){-atanf(.5f),atanf(1.5f),atanf(.75f),-atanf(1.25f)};
    image.bottom_up=1;
    image.farZ=-1.f;
    joints[0].pose.position=(V){.58f,2,3};
    joints[1].pose.position=(V){.58f,1.955f,3};
    box(0,0,256,256,2.f);
    box(54,86,74,106,.40f);
    CHECK(build_depth_mask(&mesh,&image,joints,NULL,NULL)==1);
    check_mesh();
    CHECK(mesh.pixel_count==400);
    for (unsigned i=0;i<mesh.vertex_count;i++) CHECK(fabsf(mesh.vertices[i].x-.6f)<.0001f);
    V first=mesh.vertices[0];
    CHECK(fabsf(first.y-2.03125f)<.0001f && fabsf(first.z-3.03125f)<.0001f);
    CHECK(soft(NULL,NULL)==1);
    check_mesh();
    CHECK(mesh.pixel_count==400);
    CHECK(input[86*256+54]==(d16(.40f)&65535u));
    CHECK(input[(255-86)*256+54]==UINT32_MAX);
    image.bottom_up=0;
    CHECK(!soft(NULL,NULL));
    CHECK(!build_depth_mask(&mesh,&image,joints,NULL,NULL));
    image.bottom_up=1;
    image.farZ=INFINITY;
    CHECK(build_depth_mask(&mesh,&image,joints,NULL,NULL)==1);
    CHECK(mesh.pixel_count==400);
    image.farZ=0;
    CHECK(build_depth_mask(&mesh,&image,joints,NULL,NULL)==1);
}

static void arm_and_finger(void) {
    setup(256);
    box(120,116,136,214,.50f);
    box(136,199,175,214,.50f);
    V elbow={0,-.31f,-.52f},shoulder={.25f,-.31f,-.52f};
    CHECK(build_depth_mask(&mesh,&image,joints,NULL,NULL)==1);
    unsigned wrist=mesh.pixel_count;
    CHECK(build_depth_mask(&mesh,&image,joints,&elbow,NULL)==2);
    unsigned lower=mesh.pixel_count;
    CHECK(build_depth_mask(&mesh,&image,joints,&elbow,&shoulder)==3);
    CHECK(wrist<lower && lower<mesh.pixel_count);
    check_pixels(.50f);
    CHECK(soft(&elbow,NULL)==2 && mesh.pixel_count==lower);
    CHECK(soft(&elbow,&shoulder)==3);
    check_input(.50f);
    elbow.y=NAN;
    CHECK(build_depth_mask(&mesh,&image,joints,&elbow,&shoulder)==1);
    CHECK(mesh.pixel_count==wrist);

    setup(256);
    box(126,88,130,107,.50f);
    CHECK(build_depth_mask(&mesh,&image,joints,NULL,NULL)==0);
    int base=XR_HAND_JOINT_INDEX_DISTAL_EXT;
    joints[base].locationFlags=joints[base+1].locationFlags=joints[0].locationFlags;
    joints[base].pose.position=(V){0,.09f,-.515f};
    joints[base+1].pose.position=(V){0,.15f,-.515f};
    CHECK(build_depth_mask(&mesh,&image,joints,NULL,NULL)==1);
    CHECK(mesh.pixel_count==4*19);
    check_pixels(.50f);
}

static void check_arm(const XrHandJointLocationEXT *hand, const DepthArm *arm, int quality) {
    CHECK(build_arm_mask(&mesh,NULL,&image,hand,arm)==quality);
    check_pixels(.50f);
    unsigned reference_pixels=mesh.pixel_count,n=image.width*image.height;
    storage[0]=input[n]=0x12345678;
    memset(input,0xff,n*sizeof(*input));
    CHECK(build_arm_mask(&mesh,input,&image,hand,arm)==quality);
    CHECK(mesh.pixel_count==reference_pixels);
    CHECK(storage[0]==0x12345678 && input[n]==0x12345678);
    check_input(.50f);
}

static void body_only(void) {
    V wrist={0,-.045f,-.52f},palm={0,0,-.52f},twist={0,-.18f,-.52f};
    V elbow={0,-.31f,-.52f},shoulder={.25f,-.31f,-.52f};
    DepthArm body={.wrist=&wrist,.palm=&palm,.twist=&twist,.elbow=&elbow,.shoulder=&shoulder};
    CHECK(depth_arm_valid(&body));
    setup(256);
    image.bottom_up=1;
    box(120,116,136,214,.50f);
    box(136,199,175,214,.50f);
    check_arm(NULL,&body,3);
    joints[0].pose.position.x=NAN;
    check_arm(joints,&body,3);  // Unusable EXT data must not block IOBT.

    setup(256);
    DepthArm upper={.elbow=&elbow,.shoulder=&shoulder};
    CHECK(depth_arm_valid(&upper));
    box(149,199,175,214,.50f);
    box(190,199,198,214,.51f);  // Separate object at the shoulder.
    check_arm(NULL,&upper,3);
    CHECK(!build_depth_mask(&mesh,&image,NULL,&elbow,&shoulder));

    setup(256);
    DepthArm lower={.wrist=&wrist,.elbow=&elbow};
    CHECK(depth_arm_valid(&lower));
    box(120,149,136,209,.50f);
    check_arm(NULL,&lower,2);
    lower.wrist=NULL;
    CHECK(!depth_arm_valid(&lower));
    CHECK(!build_arm_mask(&mesh,NULL,&image,NULL,&lower));
    check_arm(joints,&lower,2);  // Only FB elbow supplied.
    joints[0].locationFlags=0;
    check_arm(joints,&lower,2);  // Only EXT wrist still tracked.
    joints[1].locationFlags=XR_SPACE_LOCATION_POSITION_VALID_BIT;
    CHECK(!build_arm_mask(&mesh,NULL,&image,joints,&lower));

    lower.twist=&twist;
    CHECK(depth_arm_valid(&lower));
    box(120,149,136,177,2.f);
    check_arm(NULL,&lower,2);
    setup(256);
    DepthArm hand={.wrist=&wrist,.palm=&palm};
    CHECK(depth_arm_valid(&hand));
    box(120,116,136,143,.50f);
    check_arm(NULL,&hand,1);
    CHECK(mesh.body_bounds);
    check_arm(joints,NULL,1);
    CHECK(!mesh.body_bounds);
    check_arm(joints,&hand,1);  // Only the EXT palm was used.
    CHECK(!mesh.body_bounds);
    V outside={1.f,-.31f,-.52f},outside_shoulder={1.25f,-.31f,-.52f};
    DepthArm away={.elbow=&outside,.shoulder=&outside_shoulder};
    CHECK(depth_arm_valid(&away));
    CHECK(build_arm_mask(&mesh,NULL,&image,joints,&away));
    CHECK(!mesh.body_bounds);  // Valid FB segment projected outside this eye.

    /* EXT finger and IOBT upper arm contribute independently. */
    box(126,88,130,107,.50f);
    box(156,199,175,214,.50f);
    int base=XR_HAND_JOINT_INDEX_DISTAL_EXT;
    joints[base].locationFlags=joints[base+1].locationFlags=joints[0].locationFlags;
    joints[base].pose.position=(V){0,.09f,-.515f};
    joints[base+1].pose.position=(V){0,.15f,-.515f};
    check_arm(joints,&body,3);
    CHECK(mesh.body_bounds);
    CHECK(build_arm_mask(&mesh,NULL,&image,joints,&body)==3 && mesh.body_bounds);
    box(0,0,256,256,2.f);
    CHECK(!build_arm_mask(&mesh,NULL,&image,joints,&body));
    CHECK(!mesh.body_bounds);  // No measured foreground, clear previous result.
    puts("IOBT arm, missing EXT hands, partial joints and EXT finger fusion passed");
}

static void conflicting_wrist(void) {
    setup(256);
    V wrist={.19f,-.045f,-.52f},palm={.19f,0,-.52f},twist={.19f,-.14f,-.52f};
    V elbow={0,-.31f,-.52f},shoulder={.25f,-.31f,-.52f};
    DepthArm arm={.wrist=&wrist,.palm=&palm,.twist=&twist,.elbow=&elbow,.shoulder=&shoulder};
    box(174,135,180,143,.51f);  // A separate object at the FB wrist.
    CHECK(build_tracked_mask(&mesh,NULL,&image,NULL,&arm,NULL)==3);
    CHECK(mesh.pixel_count==48 && mesh.body_bounds);
    CHECK(!build_tracked_mask(&mesh,NULL,&image,joints,&arm,NULL));
    CHECK(!mesh.body_bounds && !mesh.vertex_count && !mesh.pixel_count);
    box(121,119,135,141,.50f);
    box(124,157,132,190,.50f);  // On the EXT wrist to FB elbow line.
    box(150,202,171,210,.50f);
    check_arm(joints,&arm,3);   // Both inputs must ignore the FB wrist.
    joints[0].locationFlags=0;
    check_arm(joints,&arm,3);   // A measured EXT wrist alone is sufficient.
    joints[0].locationFlags=joints[1].locationFlags;
    elbow=(V){.42f,-.19f,-.52f};  // Fits FB, too far from EXT.
    shoulder=(V){.22f,-.19f,-.52f};
    CHECK(build_tracked_mask(&mesh,NULL,&image,joints,&arm,NULL)==1);
    CHECK(!mesh.body_bounds && mesh.pixel_count==14*22);

    setup(256);
    elbow=(V){0,-.31f,-.52f};
    arm=(DepthArm){.wrist=&wrist,.elbow=&elbow};
    box(158,136,164,142,.50f);
    wrist.x=.09f;
    CHECK(build_tracked_mask(&mesh,NULL,&image,joints,&arm,NULL)==2);
    wrist.x=.091f;
    CHECK(!build_tracked_mask(&mesh,NULL,&image,joints,&arm,NULL));
    joints[1].locationFlags=XR_SPACE_LOCATION_POSITION_VALID_BIT;
    CHECK(build_tracked_mask(&mesh,NULL,&image,joints,&arm,NULL)==2);
    puts("Measured EXT wrist, 9 cm FB disagreement and elbow validation passed");
}

static void invalid_body(void) {
    setup(256);
    V wrist={0,-.045f,-.52f},elbow={0,-.31f,-.52f};
    V bad={NAN,0,-.52f},far={1,-.31f,-.52f},huge={0,-.31f,200.f};
    DepthArm arm={.wrist=&wrist,.elbow=&elbow};
    unsigned n=image.width*image.height;
    memset(input,0x55,n*sizeof(*input));
    CHECK(!build_arm_mask(&mesh,input,&image,NULL,&arm));  // Distant background.
    box(0,0,256,256,.50f);
    CHECK(!build_arm_mask(&mesh,input,&image,NULL,&arm));  // Flat wall at arm depth.
    box(0,0,256,256,0.f);
    CHECK(!build_arm_mask(&mesh,input,&image,NULL,&arm));
    box(120,149,136,209,.50f);
    CHECK(!depth_arm_valid(NULL));
    CHECK(!build_arm_mask(&mesh,input,&image,NULL,NULL));
    const DepthArm invalid[]={
        {0},{.wrist=&wrist},{.elbow=&elbow},{.wrist=&wrist,.palm=&wrist},
        {.wrist=&wrist,.elbow=&bad},{.elbow=&elbow,.shoulder=&far},
        {.twist=&bad,.elbow=&elbow},{.wrist=&wrist,.elbow=&far},
        {.elbow=&huge,.shoulder=&(V){.25f,-.31f,200.f}}
    };
    for (unsigned i=0;i<sizeof(invalid)/sizeof(*invalid);i++) {
        CHECK(!depth_arm_valid(&invalid[i]));
        CHECK(!build_arm_mask(&mesh,input,&image,NULL,&invalid[i]));
        CHECK(!mesh.vertex_count && !mesh.triangle_count && !mesh.pixel_count);
    }
    for (unsigned i=0;i<n;i++) CHECK(input[i]==0x55555555u);
    CHECK(!build_arm_mask(NULL,input,&image,NULL,&arm));
    CHECK(!build_arm_mask(&mesh,input,NULL,NULL,&arm));
    arm.shoulder=&bad;
    arm.palm=&far;
    CHECK(depth_arm_valid(&arm));
    check_arm(NULL,&arm,2);
}

static void controller_mask(void) {
    /* +90 degrees about X puts the handle below the grip. The aim ray
     * starts nearer the housing, with a different orientation. */
    XrPosef grip={{.70710678f,0,0,.70710678f},{0,0,-.52f}};
    XrPosef aim={{.38268343f,0,0,.92387953f},{0,.04667f,-.54404f}};
    XrPosef bad=grip;
    bad.orientation.w=NAN;
    DepthController cases[]={{.grip=&grip},{.aim=&aim},{.grip=&grip,.aim=&aim},{.grip=&bad,.aim=&aim}};
    for (unsigned i=0;i<sizeof(cases)/sizeof(*cases);i++) {
        setup(256);
        image.bottom_up=i&1;
        box(116,113,140,123,.5f);  // upper housing
        box(114,125,142,140,.5f);  // fist, separated by a depth gap
        box(124,140,132,151,.5f);  // end of handle
        box(118,130,121,133,2.f);  // real hole
        CHECK(build_tracked_mask(&mesh,NULL,&image,NULL,NULL,cases+i)==1);
        CHECK(mesh.controller_bounds && !mesh.body_bounds);
        check_pixels(.5f);
        memset(input,0xff,256*256*sizeof(*input));
        CHECK(build_tracked_mask(&mesh,input,&image,NULL,NULL,cases+i)==1);
        CHECK(mesh.controller_bounds && !mesh.body_bounds);
        check_input(.5f);
        /* The rear trigger is a distinct surface behind the grip. */
        box(125,119,131,125,.558f);
        memset(input,0xff,256*256*sizeof(*input));
        CHECK(build_tracked_mask(&mesh,input,&image,NULL,NULL,cases+i)==1);
        CHECK(input[123*256+128]==(d16(.558f)&65535u));
        CHECK(input[132*256+118]==UINT32_MAX);
    }
    // With open fingers the farther edge of the button face can be
    // the only seeded component. Both grip and aim must find it.
    for (int i=0;i<2;i++) {
        setup(256);
        box(122,104,134,108,.50f);
        CHECK(build_tracked_mask(&mesh,NULL,&image,NULL,NULL,cases+i)==1);
        check_pixels(.50f);
        memset(input,0xff,256*256*sizeof(*input));
        CHECK(build_tracked_mask(&mesh,input,&image,NULL,NULL,cases+i)==1);
        check_input(.50f);
    }
    /* Rotate to put the handle on the right. Only the measured patch
     * on that axis can seed. A valid grip overrides an unrelated aim. */
    setup(256);
    box(150,126,153,130,.5f);
    CHECK(!build_tracked_mask(&mesh,NULL,&image,NULL,NULL,cases));
    CHECK(!mesh.controller_bounds);
    XrPosef sideways={{0,.70710678f,0,.70710678f},{0,0,-.52f}};
    DepthController right={.grip=&sideways,.aim=&aim};
    box(126,150,130,153,.5f);
    CHECK(build_tracked_mask(&mesh,NULL,&image,NULL,NULL,&right)==1);
    CHECK(mesh.controller_bounds && mesh.pixel_count==12);
    rasterize();
    CHECK(painted[128][151] && !painted[151][128]);

    /* The old wrist-only extension cannot seed a detached forearm.
     * A current grip and elbow can, even with neither hand nor wrist. */
    setup(256);
    V elbow={0,-.31f,-.52f};
    DepthArm arm={.elbow=&elbow};
    box(121,185,135,209,.5f);
    CHECK(!build_arm_mask(&mesh,NULL,&image,NULL,&arm));
    CHECK(!build_tracked_mask(&mesh,NULL,&image,NULL,NULL,cases));
    CHECK(build_tracked_mask(&mesh,NULL,&image,NULL,&arm,cases)==2);
    CHECK(mesh.controller_bounds && mesh.body_bounds);
    check_pixels(.5f);
    box(116,113,140,123,.5f);
    CHECK(build_tracked_mask(&mesh,NULL,&image,joints,&arm,cases)==2);
    CHECK(mesh.controller_bounds && mesh.body_bounds);
    check_pixels(.5f);
    puts("Touch Plus grip, aim, rotation, trigger, partial body and hand fusion passed");
}

static void button_housing(void) {
    // Four rotations about the view ray, plus the same first view from
    // aim only. The button face is nearer than the trigger and fingers.
    XrPosef poses[]={
        {{.70710678f,0,0,.70710678f},{0,0,-.52f}},
        {{.5f,.5f,.5f,.5f},{0,0,-.52f}},
        {{0,.70710678f,.70710678f,0},{0,0,-.52f}},
        {{.5f,-.5f,-.5f,.5f},{0,0,-.52f}},
        {{.38268343f,0,0,.92387953f},{0,.04667f,-.54404f}}
    };
    int dx[]={0,-1,0,1,0},dy[]={-1,0,1,0,-1};
    for (int k=0;k<5;k++) {
        setup(256);
        image.bottom_up=k&1;
        DepthController pad=k==4?(DepthController){.aim=poses+k}:(DepthController){.grip=poses+k};
        int x=128+13*dx[k],y=128+13*dy[k];
        int gx=128-6*dx[k],gy=128-6*dy[k];
        box(gx-5,gy-5,gx+5,gy+5,.50f);
        box(x-6,y-6,x+6,y+6,.49f);
        box(x-2,y-2,x+2,y+2,k&1 ? 5.f : 0.f); // 0 or 65535
        memset(input,0xff,256*256*sizeof(*input));
        CHECK(build_tracked_mask(&mesh,input,&image,NULL,NULL,&pad)==1);
        CHECK(mesh.pixel_count==244 && mesh.controller_bounds);
        rasterize();
        for (int i=y-6;i<y+6;i++) for (int j=x-6;j<x+6;j++) {
            CHECK(input[256*i+j]==(d16(.49f)&65535u));
            CHECK(painted[i][j]);
        }
        CHECK(input[256*(128+5*dy[k])+128+5*dx[k]]==UINT32_MAX); // open space

        // Raised controls can be measured ~60 mm ahead of grip depth.
        // A visible finger and trigger must retain their different depths.
        int side=dx[k] ? 256 : 1;
        box(x-6,y-6,x+6,y+6,.46f);
        if (dx[k]) {
            box(x-6,y-6,x+6,y-3,.558f);
            box(x-6,y+3,x+6,y+6,.50f);
        } else {
            box(x-6,y-6,x-3,y+6,.558f);
            box(x+3,y-6,x+6,y+6,.50f);
        }
        memset(input,0xff,256*256*sizeof(*input));
        CHECK(build_tracked_mask(&mesh,input,&image,NULL,NULL,&pad)==1);
        CHECK(input[256*y+x]==(d16(.46f)&65535u));
        CHECK(input[256*y+x-4*side]==(d16(.558f)&65535u));
        CHECK(input[256*y+x+4*side]==(d16(.50f)&65535u));
    }

    DepthController pad={.grip=poses};
    for (int k=0;k<7;k++) {
        setup(256);
        box(122,109,134,121,.49f);
        if (k!=0) box(123,129,133,139,.50f); // no measured grip on pass 0
        box(126,113,130,117,0.f);
        if (k==1) box(126,113,130,117,2.f);  // valid background
        if (k==2) box(128,109,129,114,0.f);  // open-ended gap
        if (k==3) box(123,113,133,117,0.f);  // too wide
        if (k==4) box(130,112,134,118,.514f); // incompatible rim
        if (k==5) box(126,113,130,117,.32f); // nearer real occluder
        DepthController hint={.hand_hint=HINT_CONTROLLER_JOINTS};
        memset(input,0xff,256*256*sizeof(*input));
        CHECK(build_tracked_mask(&mesh,input,&image,joints,NULL,k==6?&hint:&pad)==1);
        CHECK(input[115*256+128]==UINT32_MAX); // hint alone never authorizes repair
    }
    puts("Rotated button faces, separate controls, grip-supported repairs and real gaps passed");
}

static void controller_hint(void) {
    setup(256);
    // A disconnected button housing beyond the ordinary hand seed region.
    box(122,102,134,106,.50f);
    CHECK(!build_tracked_mask(&mesh,NULL,&image,joints,NULL,NULL));
    DepthController pad={.hand_hint=HINT_TOUCH};
    CHECK(!build_tracked_mask(&mesh,NULL,&image,NULL,NULL,&pad));
    CHECK(build_tracked_mask(&mesh,NULL,&image,joints,NULL,&pad)==1);
    CHECK(mesh.controller_bounds && !mesh.body_bounds);
    check_pixels(.50f);
    DepthArm arm={.wrist=&joints[1].pose.position,.palm=&joints[0].pose.position};
    memset(input,0xff,256*256*sizeof(*input));
    CHECK(build_tracked_mask(&mesh,input,&image,NULL,&arm,&pad)==1);
    CHECK(mesh.controller_bounds && mesh.body_bounds);
    check_input(.50f);
    joints[0].locationFlags=joints[1].locationFlags=XR_SPACE_LOCATION_POSITION_VALID_BIT;
    CHECK(!build_tracked_mask(&mesh,NULL,&image,joints,NULL,&pad));
    pad.hand_hint=HINT_CONTROLLER_JOINTS;
    CHECK(build_tracked_mask(&mesh,NULL,&image,joints,NULL,&pad)==1);
    check_pixels(.50f);
    joints[0].locationFlags=0;
    CHECK(!build_tracked_mask(&mesh,NULL,&image,joints,NULL,&pad));
    joints[0].locationFlags=XR_SPACE_LOCATION_POSITION_VALID_BIT;
    joints[0].pose.position=joints[1].pose.position;
    CHECK(!build_tracked_mask(&mesh,NULL,&image,joints,NULL,&pad));
    setup(256);
    box(0,0,256,256,.50f);
    CHECK(!build_tracked_mask(&mesh,NULL,&image,joints,NULL,&pad));
    box(0,0,256,256,0.f);
    CHECK(!build_tracked_mask(&mesh,NULL,&image,joints,NULL,&pad));
    puts("Controller-sourced palms and Touch + wrist/palm housing search passed");
}

static void invalid_controller(void) {
    setup(256);
    XrPosef grip={{0,0,0,1},{0,0,-.52f}};
    DepthController controller={.grip=&grip};
    memset(input,0x55,256*256*sizeof(*input));
    CHECK(!build_tracked_mask(&mesh,input,&image,NULL,NULL,&controller));
    box(0,0,256,256,.50f);
    CHECK(!build_tracked_mask(&mesh,input,&image,NULL,NULL,&controller));
    box(0,0,256,256,0.f);
    CHECK(!build_tracked_mask(&mesh,input,&image,NULL,NULL,&controller));
    box(106,106,150,150,.28f); // unrelated surface in front
    CHECK(!build_tracked_mask(&mesh,input,&image,NULL,NULL,&controller));
    box(118,118,138,138,.50f);
    XrPosef invalid[]={
        {{0,0,0,0},{0,0,-.52f}},{{1,0,0,1},{0,0,-.52f}},{{0,0,0,NAN},{0,0,-.52f}},
        {{0,0,0,1},{NAN,0,-.52f}},{{0,0,0,1},{0,0,INFINITY}},{{0,0,0,1},{2,0,-.52f}}
    };
    for (unsigned i=0;i<sizeof(invalid)/sizeof(*invalid);i++) {
        controller.grip=controller.aim=invalid+i;
        CHECK(!build_tracked_mask(&mesh,input,&image,NULL,NULL,&controller));
        CHECK(!mesh.controller_bounds && !mesh.pixel_count && !mesh.vertex_count);
        CHECK(build_tracked_mask(&mesh,NULL,&image,joints,NULL,&controller)==1);
        CHECK(!mesh.controller_bounds);
    }
    for (unsigned i=0;i<256*256;i++) CHECK(input[i]==0x55555555u);
    controller.grip=&grip;
    CHECK(build_tracked_mask(&mesh,NULL,&image,NULL,NULL,&controller)==1);
    CHECK(mesh.controller_bounds);
    CHECK(!build_tracked_mask(&mesh,NULL,&image,NULL,NULL,NULL));
    CHECK(!mesh.controller_bounds && !mesh.body_bounds && !mesh.vertex_count);
}

static void invalid(void) {
    setup(256);
    box(118,118,138,138,.50f);
    CHECK(build_depth_mask(&mesh,&image,joints,NULL,NULL)==1);
    CHECK(!build_tracked_mask(NULL,NULL,&image,joints,NULL,NULL));
    CHECK(!build_tracked_mask(&mesh,NULL,NULL,joints,NULL,NULL));
    CHECK(!build_tracked_mask(&mesh,NULL,&image,NULL,NULL,NULL));
    CHECK(!mesh.vertex_count && !mesh.triangle_count && !mesh.pixel_count);
    CHECK(!build_depth_mask(NULL,&image,joints,NULL,NULL));
    CHECK(!build_depth_mask(&mesh,NULL,joints,NULL,NULL));
    CHECK(!build_depth_mask(&mesh,&image,NULL,NULL,NULL));
    CHECK(!mesh.vertex_count && !mesh.triangle_count && !mesh.pixel_count);
    DepthView valid=image;
#define INVALID(field,value) do { image=valid; image.field=value; \
    CHECK(!build_depth_mask(&mesh,&image,joints,NULL,NULL)); } while (0)
    INVALID(nearZ,0.f);
    INVALID(nearZ,NAN);
    INVALID(farZ,NAN);
    INVALID(farZ,.1f);
    INVALID(pixels,NULL);
    INVALID(width,0);
    INVALID(width,1025);
    INVALID(height,0);
    INVALID(height,1025);
    INVALID(stride,128);
    INVALID(view.pose.orientation.w,0.f);
    INVALID(view.pose.position.x,INFINITY);
    INVALID(view.fov.angleLeft,NAN);
    INVALID(view.fov.angleDown,1.f);
#undef INVALID
    image=valid;
    joints[0].locationFlags=joints[1].locationFlags=XR_SPACE_LOCATION_POSITION_VALID_BIT;
    CHECK(!build_depth_mask(&mesh,&image,joints,NULL,NULL));
    joints[0].locationFlags|=XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
    joints[1].pose.position.z=NAN;
    CHECK(!build_depth_mask(&mesh,&image,joints,NULL,NULL));
}

/* Each eye fits by itself before reduction, but the two detailed surfaces
 * together would overflow one mutable FB mesh. The padded mesh may simplify
 * while the shader keeps every measured depth and the one-pixel finger gap. */
static void stereo_budget(void) {
    unsigned vertices=0,triangles=0;
    for (int eye=0;eye<2;eye++) {
        setup(256);
        image.bottom_up=eye;
        box(123,107,127,115,.50f);
        box(128,107,132,115,.50f);
        for (int y=115;y<155;y++) for (int x=113;x<143;x++) {
            float ripple=.0005f*((x/5+y/7)%3-1);
            box(x,y,x+1,y+1,.50f+ripple+((x+eye)&1 ? .0104f : -.0104f));
        }
        CHECK(soft(NULL,NULL)==1);
        CHECK(mesh.pixel_count==30*40+8*8);
        CHECK(mesh.vertex_count<=DEPTH_VERTICES/2 && mesh.triangle_count<=DEPTH_TRIANGLES/2);
        vertices+=mesh.vertex_count;
        triangles+=mesh.triangle_count;
        rasterize();
        for (int y=0;y<256;y++) for (int x=0;x<256;x++) {
            int row=eye ? 255-y : y;
            unsigned sample=pixels[row*image.stride+x];
            unsigned expected=sample==d16(2.f) ? UINT32_MAX : sample&65535u;
            CHECK(input[256*y+x]==expected);
            if (expected!=UINT32_MAX) CHECK(painted[y][x]);
        }
        CHECK(input[111*256+127]==UINT32_MAX);
        check_displaced_eye(eye ? .034f : -.034f,eye ? .026f : -.026f);
    }
    CHECK(vertices<=DEPTH_VERTICES && triangles<=DEPTH_TRIANGLES);
    puts("Stereo mesh budget, native shader depths, palm coverage and finger gap passed");
}

static void capacity(void) {
    // Enough adjacent depth jumps to force reduction. All columns are
    // foreground, so rejecting every mixed-depth block would erase the palm.
    setup(512);
    for (int x=234;x<278;x++) box(x,228,x+1,284,x&1 ? .50f : .535f);
    CHECK(build_tracked_mask(&mesh,NULL,&image,joints,NULL,NULL)==1);
    rasterize();
    for (int y=230;y<282;y++) for (int x=236;x<276;x++) CHECK(painted[y][x]);
    CHECK(soft(NULL,NULL)==1);
    rasterize();
    for (int y=228;y<284;y++) for (int x=234;x<278;x++) {
        CHECK(painted[y][x]);
        CHECK(input[y*512+x]==(d16(x&1 ? .50f : .535f)&65535u));
    }

    setup(1024);
    joints[0].pose.position.z=joints[1].pose.position.z=-.75f;
    for (int y=453;y<565;y++) {
        int phase=((y-453)/4)%8,dx=phase<4?phase:7-phase;
        for (int x=476;x<548;x+=12) box(x+dx,y,x+dx+6,y+1,.73f);
    }
    CHECK(soft(NULL,NULL)==1);
    CHECK(mesh.pixel_count==6*6*112);
    check_input(.73f);

    /* Thousands of short runs. The unpadded mesh may not cross a missing column.
     * Soft may project there, but no hole may appear in the shader input
     * as a foreground sample. */
    box(0,0,1024,1024,2.f);
    for (int x=476;x<548;x+=6) box(x,453,x+4,565,.73f);
    {
        int result=build_depth_mask(&mesh,&image,joints,NULL,NULL);
        CHECK(result==1 && mesh.pixel_count==12*4*112);
        rasterize();
        unsigned seen=0;
        for (int y=0;y<1024;y++) for (int x=0;x<1024;x++) if (painted[y][x]) {
            CHECK(x>=476 && x<548 && (x-476)%6<4);
            seen|=1u<<((x-476)/6);
        }
        CHECK(seen==0xfff);
    }
    CHECK(soft(NULL,NULL)==1);
    CHECK(mesh.pixel_count==12*4*112);
    check_input(.73f);

    /* Even after three texels of padding, the eight strips in each row
     * would require more than the mesh budget. Keep every native sample. */
    box(0,0,1024,1024,2.f);
    for (int x=479;x<=542;x+=9) box(x,452,x+2,592,.73f);
    CHECK(soft(NULL,NULL)==1);
    CHECK(mesh.pixel_count==8*2*140);
    check_input(.73f);
}

static void subsampling(void) {
    /* Both 2x2 and 3x3 searches. Recover original low bits in accepted
     * blocks, rejecting discontinuities and invalid depth within them. */
    for (int pass=0;pass<2;pass++) {
        setup(1024);
        image.width=973;
        image.height=949;
        image.bottom_up=pass;
        float depth=pass?.18f:.48f;
        joints[0].pose.position.z=joints[1].pose.position.z=-(depth+.02f);
        box(0,0,973,949,0.f);
        box(450,440,525,510,depth);
        for (int y=452;y<490;y++) for (int x=462;x<488;x++)
            box(x,y,x+1,y+1,depth+.001f*((x+3*y)%7));
        box(490,472,491,473,0.f);
        box(495,476,496,477,5.f);
        box(500,480,501,481,1.2f);
        box(505,484,506,485,.12f);
        CHECK(build_depth_mask(&mesh,&image,joints,NULL,NULL)==1);
        unsigned samples=mesh.pixel_count;
        rasterize();
        CHECK(painted[482][471]);
        CHECK(soft(NULL,NULL)==1);
        CHECK(mesh.pixel_count>samples*3);
        rasterize();
        unsigned native=0;
        for (unsigned y=0;y<image.height;y++) for (unsigned x=0;x<image.width;x++) {
            uint32_t v=input[y*image.width+x];
            if (x>=462 && x<488 && y>=452 && y<490) CHECK(v!=UINT32_MAX);
            if (v==UINT32_MAX) continue;
            unsigned row=image.bottom_up ? image.height-1-y : y;
            CHECK(v==(pixels[row*image.stride+x]&65535u));
            CHECK(v>=(d16(depth)&65535u) && v<=(d16(depth+.0061f)&65535u));
            CHECK(painted[y][x]);
            native++;
        }
        CHECK(native==mesh.pixel_count);
        box(0,0,973,949,depth);
        CHECK(!build_depth_mask(&mesh,&image,joints,NULL,NULL));
        CHECK(!soft(NULL,NULL));
        CHECK(!mesh.pixel_count && !mesh.triangle_count && !mesh.vertex_count);
        for (unsigned i=0;i<image.width*image.height;i++) CHECK(input[i]==UINT32_MAX);
    }
}

static void soft_edges(void) {
    setup(256);
    box(118,118,138,138,.50f);
    box(120,106,121,118,.50f); // one-texel finger
    box(125,108,130,118,.50f);
    box(126,126,130,130,2.f); // interior hole
    box(123,133,124,134,2.f); // one-texel hole
    CHECK(build_tracked_mask(&mesh,NULL,&image,joints,NULL,NULL)==1);
    check_pixels(.50f);
    // The base of a finger must remain connected across internal strip cuts.
    for (int i=0;i<180;i++) CHECK(covered(119.05f+.1f*i,118.9f));
    CHECK(covered(120.5f,118.1f) && covered(120.5f,117.9f));
    CHECK(soft(NULL,NULL)==1);
    check_input(.50f);
    CHECK(painted[103][120] && !painted[102][120]);
    CHECK(painted[120][115] && !painted[120][114]);
    CHECK(painted[140][140] && !painted[141][141]);
    CHECK(painted[127][127] && input[127*256+127]==UINT32_MAX);
    CHECK(painted[133][123] && input[133*256+123]==UINT32_MAX);
    // A three-texel gap. Choose Z from the spatially closest side, breaking
    // the central tie in favour of the nearer hand surface.
    box(118,118,127,138,.535f);
    box(127,118,130,138,2.f);
    CHECK(soft(NULL,NULL)==1);
    rasterize();
    for (int x=127;x<130;x++) {
        CHECK(painted[122][x] && input[122*256+x]==UINT32_MAX);
        for (unsigned i=0;i<3*mesh.triangle_count;i+=3) {
            uint32_t *t=mesh.indices+i;
            if (!inside(project(t[0]),project(t[1]),project(t[2]),(Point){x+.5f,122.5f})) continue;
            float expected=x==127?.535f:.5f;
            for (int j=0;j<3;j++) CHECK(fabsf(mesh.vertices[t[j]].z+expected)<.0001f);
        }
    }
    CHECK(!build_soft_input(&mesh,NULL,&image,joints,NULL,NULL));
    CHECK(!mesh.vertex_count && !mesh.triangle_count && !mesh.pixel_count);
    CHECK(!build_soft_input(NULL,input,&image,joints,NULL,NULL));
    box(0,0,256,256,0);
    CHECK(!soft(NULL,NULL));
    CHECK(!mesh.vertex_count && !mesh.triangle_count && !mesh.pixel_count);
    for (int i=0;i<256*256;i++) CHECK(input[i]==UINT32_MAX);

    for (int sx=-1;sx<=1;sx+=2) for (int sy=-1;sy<=1;sy+=2) {
        setup(256);
        image.bottom_up=sx<0;
        joints[0].pose.position=(V){.47f*sx,.47f*sy,-.52f};
        joints[1].pose.position=(V){.47f*sx,.47f*sy-.045f,-.52f};
        int x=sx<0?0:242,y=sy>0?0:241;
        box(x,y,x+14,y+15,.50f);
        CHECK(build_tracked_mask(&mesh,NULL,&image,joints,NULL,NULL)==1);
        CHECK(mesh.pixel_count==210);
        check_pixels(.50f);
        CHECK(soft(NULL,NULL)==1);
        CHECK(mesh.pixel_count==210);
        check_input(.50f);
    }
    puts("D16 plane, native resolution, padded mesh, holes, empty frames and clipping passed");
}

static void two_hands(void) {
    setup(256);
    image.bottom_up=1;
    box(90,112,102,128,.50f);
    box(152,115,168,132,.51f);
    joints[0].pose.position.x=joints[1].pose.position.x=-.125f;
    CHECK(soft(NULL,NULL)==1);
    CHECK(mesh.pixel_count==12*16);
    check_input(.50f);
    for (int i=0;i<2;i++) {
        joints[0].pose.position.x=joints[1].pose.position.x=i?.125f:0.f;
        int quality=build_soft_input(&mesh,input,&image,joints,NULL,NULL);
        CHECK(quality==i);
        CHECK(mesh.pixel_count==(unsigned)(i*16*17));
        if (i) check_mesh();
        else CHECK(!mesh.vertex_count && !mesh.triangle_count);
        for (int y=0;y<256;y++) for (int x=0;x<256;x++) {
            uint32_t expected=UINT32_MAX;
            if (x>=90 && x<102 && y>=112 && y<128) expected=d16(.50f)&65535u;
            if (i && x>=152 && x<168 && y>=115 && y<132) expected=d16(.51f)&65535u;
            CHECK(input[y*256+x]==expected);
        }
    }
    puts("independent hand contributions and an empty second search passed");
}

/* Exercise all 3x3 binary neighbourhoods. The reference selection
 * excluding isolated noise must exactly match the shader input. */
static void corner_patterns(void) {
    setup(256);
    box(119,119,137,137,.50f);
    for (unsigned bits=0;bits<512;bits++) {
        for (int k=0;k<9;k++) {
            int x=127+k%3,y=127+k/3;
            box(x,y,x+1,y+1,(bits&(1u<<k))?.50f:2.f);
        }
        CHECK(build_depth_mask(&mesh,&image,joints,NULL,NULL)==1);
        rasterize();
        unsigned count=mesh.pixel_count;
        CHECK(soft(NULL,NULL)==1);
        CHECK(mesh.pixel_count==count);
        for (int y=116;y<140;y++) for (int x=116;x<140;x++) {
            uint32_t expected=painted[y][x]?(d16(.5f)&65535u):UINT32_MAX;
            CHECK(input[256*y+x]==expected);
        }
    }
}

static void diagonal_fingers(void) {
    // Consecutive rows share just one texel. Check the full path from
    // fingertip to palm in both directions, including subpixel seams.
    for (int dir=-1;dir<=1;dir+=2) {
        setup(256);
        box(120,124,136,133,.50f);
        for (int t=0;t<10;t++) {
            int x=127+dir*(t-7);
            box(x,114+t,x+2,115+t,.50f);
        }
        CHECK(build_depth_mask(&mesh,&image,joints,NULL,NULL)==1);
        check_pixels(.50f);
        for (int i=0;i<=80;i++) {
            float t=i*.125f;
            CHECK(covered(128+dir*(t-7),114.5f+t));
        }
        CHECK(soft(NULL,NULL)==1);
        check_input(.50f);
    }
    setup(256);
    for (int x=113;x<143;x++) box(x,118+(x-113)/4,x+1,140,.50f);
    CHECK(soft(NULL,NULL)==1);
    check_input(.50f);
    puts("Diagonal finger connectivity, subpixel seams and SDK input passed");
}

int main(void) {
    selection();
    reprojection();
    isolated_dropouts();
    pose_and_rows();
    arm_and_finger();
    body_only();
    conflicting_wrist();
    invalid_body();
    controller_mask();
    button_housing();
    controller_hint();
    invalid_controller();
    invalid();
    stereo_budget();
    capacity();
    subsampling();
    soft_edges();
    two_hands();
    corner_patterns();
    diagonal_fingers();
    puts("depth mask tests passed");
    return 0;
}
