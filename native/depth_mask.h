#ifndef Q3_DEPTH_MASK_H
#define Q3_DEPTH_MASK_H

#include <openxr/openxr.h>

/* One eye of an XR_META_environment_depth image. Each word contains an
 * unfiltered D16_UNORM sample in the low 16 bits. Stride is in words.
 * A top row at y=0 is the default. Set bottom_up for bottom row first.
 * The acquire space and the joint location space must be the same. */
typedef struct {
    const uint32_t *pixels;
    uint32_t width, height, stride;
    int bottom_up;
    float nearZ, farZ;
    XrEnvironmentDepthImageViewMETA view;
} DepthView;

#define DEPTH_VERTICES 4096
#define DEPTH_TRIANGLES 2048
typedef struct {
    uint32_t vertex_count, triangle_count, pixel_count;
    XrVector3f vertices[DEPTH_VERTICES];
    uint32_t indices[3*DEPTH_TRIANGLES];
    /* A successful mask used at least one projected FB body search
     * segment. This does not attribute individual pixels to a tracker. */
    int body_bounds;
    int controller_bounds;   /* A controller search bound projected into this eye. */
} DepthMesh;

/* Current XR_FB_body_tracking positions for one side in the same space as
 * the depth camera. The caller checks tracker activity, confidence and
 * position flags. Omit missing joints with NULL. The arm-lower and
 * arm-upper origins are the elbow and shoulder respectively. */
typedef struct {
    const XrVector3f *wrist, *palm, *twist, *elbow, *shoulder;
} DepthArm;

/* True when at least one body segment can seed a search without EXT hands. */
int depth_arm_valid(const DepthArm *arm);

/* Current OpenXR grip/aim poses for the same side, time and space as
 * the hand and arm. Pass NULL for an unlocated or inactive source. */
enum { HINT_NONE, HINT_TOUCH, HINT_CONTROLLER_JOINTS };
typedef struct {
    const XrPosef *grip, *aim;
    // With no pose, a current Touch profile may accompany tracked
    // wrists/palms. Explicit controller-sourced joints can be inferred
    // by the runtime (VALID without TRACKED). Neither is a grip pose.
    int hand_hint;
} DepthController;

/* Serialized calls, one side and one eye at a time. The controller
 * can seed an independent search if hands disappear. Clear each eye's
 * width*height D16 plane (one uint32_t per texel, top row first) to
 * 0xffffffff before adding hands. Zero means no reliable foreground and
 * leaves dst intact. Otherwise 1/2/3 indicate hand or controller, elbow,
 * or upper arm search bounds. The CCW mesh covers the SDK footprint.
 * pixel_count includes repairs and precedes any geometry budget reduction.
 * A null dst is accepted exclusively in tests for unpadded comparisons. */
int build_tracked_mask(DepthMesh *out, uint32_t *dst, const DepthView *view,
                       const XrHandJointLocationEXT *joints, const DepthArm *arm,
                       const DepthController *controller);

#ifdef Q3_TEST
int build_arm_mask(DepthMesh *out, uint32_t *dst, const DepthView *view,
                   const XrHandJointLocationEXT *joints, const DepthArm *arm);

int build_depth_mask(DepthMesh *out, const DepthView *view,
                     const XrHandJointLocationEXT *joints,
                     const XrVector3f *elbow, const XrVector3f *shoulder);

/* One hand, one eye. Clear dst to 0xffffffff once per eye per frame
 * before accumulating hands. Foreground D16 is stored top-down, one
 * uint32_t per texel, stride view->width. At native resolution isolated
 * 0/65535 samples enclosed by eight selected neighbours within a 10 mm
 * depth range use their mean depth. Valid samples are unchanged. The
 * returned mesh covers the filter footprint and pixel_count counts the
 * native samples written for this hand. A zero return leaves dst intact. */
int build_soft_input(DepthMesh *out, uint32_t *dst, const DepthView *view,
                     const XrHandJointLocationEXT *joints,
                     const XrVector3f *elbow, const XrVector3f *shoulder);
#endif
#endif
