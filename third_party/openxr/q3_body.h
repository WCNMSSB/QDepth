#ifndef Q3_BODY_H
#define Q3_BODY_H
/* Copyright 2017-2026 The Khronos Group Inc.
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 * OpenXR registry 1.1.65, subset for the bundled pre-fidelity header.
 * https://github.com/KhronosGroup/OpenXR-SDK/blob/main/include/openxr/openxr.h
 */
#include "openxr.h"
#ifndef XR_META_body_tracking_full_body
#define XR_BODY_JOINT_SET_FULL_BODY_META ((XrBodyJointSetFB)1000274000)
#define XR_FULL_BODY_JOINT_COUNT_META 84
#endif
#ifndef XR_META_body_tracking_fidelity
#define XR_TYPE_BODY_TRACKING_FIDELITY_STATUS_META ((XrStructureType)1000284000)
#define XR_TYPE_SYSTEM_PROPERTIES_BODY_TRACKING_FIDELITY_META ((XrStructureType)1000284001)
// XR_META_body_tracking_fidelity is a preprocessor guard. Do not pass it to API calls.
#define XR_META_body_tracking_fidelity 1
#define XR_META_body_tracking_fidelity_SPEC_VERSION 1
#define XR_META_BODY_TRACKING_FIDELITY_EXTENSION_NAME "XR_META_body_tracking_fidelity"

typedef enum XrBodyTrackingFidelityMETA {
    XR_BODY_TRACKING_FIDELITY_LOW_META = 1,
    XR_BODY_TRACKING_FIDELITY_HIGH_META = 2,
    XR_BODY_TRACKING_FIDELITY_MAX_ENUM_META = 0x7FFFFFFF
} XrBodyTrackingFidelityMETA;
// XrSystemPropertiesBodyTrackingFidelityMETA extends XrSystemProperties
typedef struct XrSystemPropertiesBodyTrackingFidelityMETA {
    XrStructureType       type;
    void* XR_MAY_ALIAS    next;
    XrBool32              supportsBodyTrackingFidelity;
} XrSystemPropertiesBodyTrackingFidelityMETA;

// XrBodyTrackingFidelityStatusMETA extends XrBodyJointLocationsFB
typedef struct XrBodyTrackingFidelityStatusMETA {
    XrStructureType               type;
    void* XR_MAY_ALIAS            next;
    XrBodyTrackingFidelityMETA    fidelity;
} XrBodyTrackingFidelityStatusMETA;

typedef XrResult (XRAPI_PTR *PFN_xrRequestBodyTrackingFidelityMETA)(XrBodyTrackerFB bodyTracker, const XrBodyTrackingFidelityMETA fidelity);
#endif
#endif
