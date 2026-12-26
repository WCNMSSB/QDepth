#ifndef Q3_DEPTH_GL_H
#define Q3_DEPTH_GL_H
#include "soft_vk.h"

// ARM64 mirror of XrGraphicsBindingOpenGLESAndroidKHR. The OpenXR GL
// image struct occupies the same stride as Q3VkImage on Android arm64.
// Zero its padding before enumeration; the GL texture name is 32 bits.
typedef struct {
    XrStructureType type;
    const void *next;
    void *display, *config, *context;
} Q3GlBinding;

// No EGL context switches. All drawing calls require the XR binding's
// display and GLES 3.1+ context current on the calling thread.
int q3_gl_open(const Q3GlBinding *binding, const Q3VkImage *images,
               uint32_t count, uint32_t width, uint32_t height);
const uint32_t *q3_gl_read(uint32_t index);
int q3_gl_failed(void);
int q3_gl_current(void);
void q3_gl_close(void);
uint32_t *q3_gl_soft_begin(uint32_t width, uint32_t height,
                           uint32_t out_width, uint32_t out_height);
int q3_gl_soft_render(const Q3SoftEye eyes[2], uint32_t depth_index, uint64_t output_image);
void q3_gl_soft_close(void);
#endif
