#ifndef Q3_SOFT_MATH_H
#define Q3_SOFT_MATH_H

#include "soft_vk.h"

// All poses must already be in the same LOCAL space. The caller zeroes the
// eye at the start of a frame. Each function changes only its own fields,
// and leaves the eye untouched when it rejects malformed inputs.
int q3_reproject(Q3SoftEye *eye, const XrEnvironmentDepthImageMETA *env, int index,
                 const XrCompositionLayerProjectionView *output);
int q3_window(Q3SoftEye *eye, const XrCompositionLayerDepthInfoKHR *depth);
int q3_quad(Q3SoftEye *eye, const XrCompositionLayerProjectionView *output,
            const XrCompositionLayerQuad *quad);

// Fill a missing eye in a pair of selected D16 planes (one tracked side).
// The caller clears the missing plane to UINT32_MAX. On a rejected
// reprojection the plane remains empty. Both outputs are always top-down.
unsigned q3_recover_eye(uint32_t *side,const XrEnvironmentDepthImageMETA *env,int from,
                        unsigned w,unsigned h,const uint32_t *raw,int bottom);
#endif
