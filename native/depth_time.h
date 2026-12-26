#ifndef Q3_DEPTH_TIME_H
#define Q3_DEPTH_TIME_H
#include <openxr/openxr.h>
/* The bundled OpenXR headers predate XR_META_environment_depth revision 2.
 * Revision 1 runtimes may ignore this output, which starts at zero. */
#define Q3_CAPTURE_TYPE ((XrStructureType)1000291008)
typedef struct {
    XrStructureType type;
    const void *next;
    XrTime captureTime;
} Q3DepthTimestamp;
#endif
