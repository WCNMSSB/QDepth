// OpenGL ES 3.1 backend. All calls run on the host's current OpenXR context.
// Read only the acquired environment image and write only our mask swapchain.
#include "depth_gl.h"
#include "shaders/soft_gl.h"

extern int __android_log_print(int, const char *, const char *, ...);
#define LOG(...) ((void)__android_log_print(5, "Q3Depth", __VA_ARGS__))
extern void *malloc(__SIZE_TYPE__);
extern void free(void *);

#if __has_include(<GLES3/gl31.h>) && __has_include(<EGL/egl.h>)
#include <EGL/egl.h>
#include <GLES3/gl31.h>
#else
// Android arm64 GLES/EGL ABI subset for a freestanding Zig build.
typedef unsigned int GLenum, GLuint;
typedef int GLint;
typedef int64_t GLint64;
typedef void *GLsync;
extern void *eglGetCurrentDisplay(void);
extern void *eglGetCurrentContext(void);
extern const unsigned char *glGetString(GLenum);
extern void glGetIntegerv(GLenum,GLint *);
extern void glGetIntegeri_v(GLenum,GLuint,GLint *);
extern void glGetInteger64i_v(GLenum,GLuint,GLint64 *);
extern void glGetProgramiv(GLuint,GLenum,GLint *);
extern void glGetShaderiv(GLuint,GLenum,GLint *);
extern void glGetTexLevelParameteriv(GLenum,GLint,GLenum,GLint *);
extern void glGetBufferParameteriv(GLenum,GLenum,GLint *);
extern void glGetProgramInfoLog(GLuint,int,int *,char *);
extern void glGetShaderInfoLog(GLuint,int,int *,char *);
extern void glGenBuffers(int,GLuint *);
extern void glDeleteBuffers(int,const GLuint *);
extern void glBindBuffer(GLenum,GLuint);
extern void glBindBufferBase(GLenum,GLuint,GLuint);
extern void glBindBufferRange(GLenum,GLuint,GLuint,intptr_t,intptr_t);
extern void glBufferData(GLenum,intptr_t,const void *,GLenum);
extern void glBufferSubData(GLenum,intptr_t,intptr_t,const void *);
extern void *glMapBufferRange(GLenum,intptr_t,intptr_t,GLuint);
extern unsigned char glUnmapBuffer(GLenum);
extern void glActiveTexture(GLenum);
extern void glBindTexture(GLenum,GLuint);
extern unsigned char glIsTexture(GLuint);
extern void glGenSamplers(int,GLuint *);
extern void glBindSampler(GLuint,GLuint);
extern void glDeleteSamplers(int,const GLuint *);
extern void glSamplerParameteri(GLuint,GLenum,GLint);
extern void glPixelStorei(GLenum,GLint);
extern void glTexSubImage3D(GLenum,int,int,int,int,int,int,int,GLenum,GLenum,const void *);
extern GLuint glCreateProgram(void);
extern GLuint glCreateShader(GLenum);
extern void glShaderSource(GLuint,int,const char *const *,const int *);
extern void glCompileShader(GLuint);
extern void glAttachShader(GLuint,GLuint);
extern void glLinkProgram(GLuint);
extern void glUseProgram(GLuint);
extern void glUniform2ui(GLint,GLuint,GLuint);
extern void glDeleteShader(GLuint);
extern void glDeleteProgram(GLuint);
extern void glDispatchCompute(GLuint,GLuint,GLuint);
extern void glMemoryBarrier(GLuint);
extern GLsync glFenceSync(GLenum,GLuint);
extern GLenum glClientWaitSync(GLsync,GLuint,uint64_t);
extern void glDeleteSync(GLsync);
extern void glFlush(void);
enum {
    GL_VERSION=0x1f02, GL_CURRENT_PROGRAM=0x8b8d, GL_DELETE_STATUS=0x8b80,
    GL_COMPILE_STATUS=0x8b81, GL_LINK_STATUS=0x8b82, GL_COMPUTE_SHADER=0x91b9,
    GL_TRANSFORM_FEEDBACK_ACTIVE=0x8e24, GL_TRANSFORM_FEEDBACK_PAUSED=0x8e23,
    GL_SHADER_STORAGE_BUFFER=0x90d2, GL_SHADER_STORAGE_BUFFER_BINDING=0x90d3,
    GL_SHADER_STORAGE_BUFFER_START=0x90d4, GL_SHADER_STORAGE_BUFFER_SIZE=0x90d5,
    GL_UNIFORM_BUFFER=0x8a11, GL_UNIFORM_BUFFER_BINDING=0x8a28,
    GL_UNIFORM_BUFFER_START=0x8a29, GL_UNIFORM_BUFFER_SIZE=0x8a2a,
    GL_BUFFER_SIZE=0x8764, GL_PIXEL_UNPACK_BUFFER=0x88ec, GL_PIXEL_UNPACK_BUFFER_BINDING=0x88ef,
    GL_STREAM_DRAW=0x88e0, GL_STREAM_READ=0x88e1, GL_STREAM_COPY=0x88e2, GL_MAP_READ_BIT=1,
    GL_TEXTURE_2D_ARRAY=0x8c1a, GL_TEXTURE_BINDING_2D_ARRAY=0x8c1d, GL_SAMPLER_BINDING=0x8919,
    GL_TEXTURE0=0x84c0, GL_ACTIVE_TEXTURE=0x84e0, GL_NEAREST=0x2600,
    GL_TEXTURE_MAG_FILTER=0x2800, GL_TEXTURE_MIN_FILTER=0x2801,
    GL_TEXTURE_WIDTH=0x1000, GL_TEXTURE_HEIGHT=0x1001, GL_TEXTURE_DEPTH=0x8071,
    GL_TEXTURE_INTERNAL_FORMAT=0x1003, GL_RGBA8=0x8058, GL_SRGB8_ALPHA8=0x8c43,
    GL_RGBA=0x1908, GL_UNSIGNED_BYTE=0x1401, GL_UNPACK_ALIGNMENT=0x0cf5,
    GL_UNPACK_ROW_LENGTH=0x0cf2, GL_UNPACK_SKIP_ROWS=0x0cf3, GL_UNPACK_SKIP_PIXELS=0x0cf4,
    GL_UNPACK_SKIP_IMAGES=0x806d, GL_UNPACK_IMAGE_HEIGHT=0x806e,
    GL_BUFFER_UPDATE_BARRIER_BIT=0x200, GL_SHADER_STORAGE_BARRIER_BIT=0x2000,
    GL_PIXEL_BUFFER_BARRIER_BIT=0x80, GL_SYNC_GPU_COMMANDS_COMPLETE=0x9117,
    GL_SYNC_FLUSH_COMMANDS_BIT=1, GL_ALREADY_SIGNALED=0x911a, GL_TIMEOUT_EXPIRED=0x911b,
    GL_CONDITION_SATISFIED=0x911c
};
#endif

_Static_assert(sizeof(Q3GlBinding)==40 && sizeof(Q3VkImage)==24 &&
               sizeof(Q3SoftPush)==128, "requires Android arm64 and std140 Soft params");

enum { MAX_IMAGES=16 };
enum { INPUT=0, MOMENTS, QUADS, COLOR, PARAMS, BUFFER_COUNT };
typedef struct {
    void *display, *context;
    uint32_t width, height, count, ow, oh;
    GLuint texture[MAX_IMAGES], sampler, program[3];
    GLuint samples, buffers[BUFFER_COUNT];
    uint32_t *pixels, *mask;
    GLsync read_fence, mask_fence;
    int failed, prepared;
} GlState;
static GlState g;

int q3_gl_current(void) {
    return g.context && eglGetCurrentContext()==g.context && eglGetCurrentDisplay()==g.display;
}
static int can_dispatch(void) {
    if (!q3_gl_current() || g.failed) return 0;
    GLint active=0,paused=0,program=0;
    glGetIntegerv(GL_TRANSFORM_FEEDBACK_ACTIVE,&active);
    if (active) {
        glGetIntegerv(GL_TRANSFORM_FEEDBACK_PAUSED,&paused);
        if (!paused) return 0;
    }
    // A pending-delete or failed-relink program cannot be restored by glUseProgram.
    glGetIntegerv(GL_CURRENT_PROGRAM,&program);
    if (program) {
        GLint deleted=0,linked=0;
        glGetProgramiv(program,GL_DELETE_STATUS,&deleted);
        glGetProgramiv(program,GL_LINK_STATUS,&linked);
        if (deleted || !linked) return 0;
    }
    return 1;
}

// glBindBufferBase/Range also change their generic binding. Preserve both
// kinds, including nonzero offsets. Never consume the host's GL error queue.
typedef struct { GLint name; GLint64 start, size; } Range;
static const GLenum unpack[]={GL_UNPACK_ALIGNMENT,GL_UNPACK_ROW_LENGTH,GL_UNPACK_SKIP_ROWS,
                               GL_UNPACK_SKIP_PIXELS,GL_UNPACK_IMAGE_HEIGHT,GL_UNPACK_SKIP_IMAGES};
typedef struct {
    GLint program, active, sampler, array, storage, uniform, pbo;
    GLint pixel[sizeof(unpack)/sizeof(*unpack)];
    Range buffers[4],params;
} Saved;
static Range get_range(GLenum target,GLuint index) {
    Range r={0};
    int ssbo=target==GL_SHADER_STORAGE_BUFFER;
    glGetIntegeri_v(ssbo?GL_SHADER_STORAGE_BUFFER_BINDING:GL_UNIFORM_BUFFER_BINDING,index,&r.name);
    if (r.name) {
        glGetInteger64i_v(ssbo?GL_SHADER_STORAGE_BUFFER_START:GL_UNIFORM_BUFFER_START,index,&r.start);
        glGetInteger64i_v(ssbo?GL_SHADER_STORAGE_BUFFER_SIZE:GL_UNIFORM_BUFFER_SIZE,index,&r.size);
    }
    return r;
}
static void restore_range(GLenum target,GLuint index,Range r) {
    if (r.name && r.size>0) glBindBufferRange(target,index,r.name,r.start,r.size);
    else glBindBufferBase(target,index,r.name);
}
static void save(Saved *s,int render) {
    glGetIntegerv(GL_CURRENT_PROGRAM,&s->program);
    glGetIntegerv(GL_ACTIVE_TEXTURE,&s->active);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY,&s->array);
    glGetIntegerv(GL_SAMPLER_BINDING,&s->sampler);
    glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&s->storage);
    for (unsigned i=0;i<(render?4u:1u);i++) s->buffers[i]=get_range(GL_SHADER_STORAGE_BUFFER,i);
    if (!render) return;
    glGetIntegerv(GL_UNIFORM_BUFFER_BINDING,&s->uniform);
    s->params=get_range(GL_UNIFORM_BUFFER,0);
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING,&s->pbo);
    for (unsigned i=0;i<sizeof(unpack)/sizeof(*unpack);i++) glGetIntegerv(unpack[i],s->pixel+i);
}
static void restore(const Saved *s,int render) {
    glUseProgram(s->program);
    glBindTexture(GL_TEXTURE_2D_ARRAY,s->array);
    glBindSampler(0,s->sampler);
    glActiveTexture(s->active);
    for (unsigned i=0;i<(render?4u:1u);i++) restore_range(GL_SHADER_STORAGE_BUFFER,i,s->buffers[i]);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER,s->storage);
    if (!render) return;
    restore_range(GL_UNIFORM_BUFFER,0,s->params);
    glBindBuffer(GL_UNIFORM_BUFFER,s->uniform);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER,s->pbo);
    for (unsigned i=0;i<sizeof(unpack)/sizeof(*unpack);i++) glPixelStorei(unpack[i],s->pixel[i]);
}

static GLuint compile(const char *source) {
    GLuint shader=glCreateShader(GL_COMPUTE_SHADER),program=0;
    if (!shader) return 0;
    glShaderSource(shader,1,&source,NULL);
    glCompileShader(shader);
    GLint ok=0;
    glGetShaderiv(shader,GL_COMPILE_STATUS,&ok);
    char info[384]={0};
    if (!ok) {
        glGetShaderInfoLog(shader,sizeof(info),NULL,info);
        LOG("GLES compute compile failed: %s",info);
    } else if ((program=glCreateProgram())) {
        glAttachShader(program,shader);
        glLinkProgram(program);
        glGetProgramiv(program,GL_LINK_STATUS,&ok);
        if (!ok) {
            glGetProgramInfoLog(program,sizeof(info),NULL,info);
            LOG("GLES compute link failed: %s",info);
            glDeleteProgram(program);
            program=0;
        }
    }
    glDeleteShader(shader);
    return program;
}
static int allocate(GLuint name,int bytes,GLenum use) {
    if (!name) return 0;
    glBindBuffer(GL_SHADER_STORAGE_BUFFER,name);
    glBufferData(GL_SHADER_STORAGE_BUFFER,bytes,NULL,use);
    GLint size=0;
    glGetBufferParameteriv(GL_SHADER_STORAGE_BUFFER,GL_BUFFER_SIZE,&size);
    return size==bytes;
}
static int complete(GLsync *fence,uint64_t timeout) {
    if (!*fence) return 1;
    GLenum result=glClientWaitSync(*fence,GL_SYNC_FLUSH_COMMANDS_BIT,timeout);
    if (result==GL_TIMEOUT_EXPIRED) return 0;
    glDeleteSync(*fence);
    *fence=NULL;
    if (result==GL_ALREADY_SIGNALED || result==GL_CONDITION_SATISFIED) return 1;
    g.failed=1;
    return 0;
}

int q3_gl_failed(void) { return g.failed; }
void q3_gl_soft_close(void) {
    g.prepared=0;
    // Some sessions tear down on a different thread. Never change current
    // EGL contexts or delete a name in another context.
    if (!q3_gl_current()) return;
    complete(&g.mask_fence,UINT64_MAX);
    if (g.ow) glDeleteBuffers(BUFFER_COUNT,g.buffers);
    g.ow=g.oh=0;
}
void q3_gl_close(void) {
    if (q3_gl_current()) {
        q3_gl_soft_close();
        complete(&g.read_fence,UINT64_MAX);
        if (g.samples) glDeleteBuffers(1,&g.samples);
        if (g.sampler) glDeleteSamplers(1,&g.sampler);
        for (int i=0;i<3;i++) if (g.program[i]) glDeleteProgram(g.program[i]);
    } else if (g.context) LOG("GLES context not current on close, deferring GL cleanup to context destruction");
    free(g.pixels);
    free(g.mask);
    g=(GlState){0};
}

// Raw OpenGL rows. The mask builder translates to top-down exactly once.
static const char reader[]=
    "#version 310 es\n"
    "layout(local_size_x=8,local_size_y=8) in;\n"
    "layout(binding=0) uniform highp sampler2DArray source;\n"
    "layout(binding=0,std430) writeonly buffer Pixels { uint data[]; };\n"
    "layout(location=0) uniform uvec2 wh;\n"
    "void main(){ uvec3 p=gl_GlobalInvocationID;"
    " if (any(greaterThanEqual(p.xy,wh))) return;"
    " float z=texelFetch(source,ivec3(p),0).r;"
    " data[(p.z*wh.y+p.y)*wh.x+p.x]=uint(z*65535.0+0.5); }\n";
static int valid_texture(GLuint texture,uint32_t w,uint32_t h,int output) {
    if (!glIsTexture(texture)) return 0;
    glBindTexture(GL_TEXTURE_2D_ARRAY,texture);
    GLint bound=0,width=0,height=0,layers=0,format=0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY,&bound);
    if ((GLuint)bound!=texture) return 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D_ARRAY,0,GL_TEXTURE_WIDTH,&width);
    glGetTexLevelParameteriv(GL_TEXTURE_2D_ARRAY,0,GL_TEXTURE_HEIGHT,&height);
    glGetTexLevelParameteriv(GL_TEXTURE_2D_ARRAY,0,GL_TEXTURE_DEPTH,&layers);
    glGetTexLevelParameteriv(GL_TEXTURE_2D_ARRAY,0,GL_TEXTURE_INTERNAL_FORMAT,&format);
    if (width!=(int)w || height!=(int)h || layers!=2) return 0;
    if (output) return format==GL_RGBA8 || format==GL_SRGB8_ALPHA8;
    // Normalized depth-component or red-channel textures. Never sample an
    // integer texture with a floating-point sampler.
    return format==0x81a5 || format==0x81a6 || format==0x8cac || // D16 / D24 / D32F
           format==0x822a || format==0x822d || format==0x822e; // R16 / R16F / R32F
}

int q3_gl_open(const Q3GlBinding *binding,const Q3VkImage *images,
               uint32_t count,uint32_t w,uint32_t h) {
    if (!binding || !binding->context || !binding->display || !images ||
        binding->type!=XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR ||
        binding->context!=eglGetCurrentContext() || binding->display!=eglGetCurrentDisplay() ||
        !count || count>MAX_IMAGES || !w || !h || w>1024 || h>1024) return 0;
    const unsigned char *v=glGetString(GL_VERSION);
    if (!v || __builtin_strncmp((const char *)v,"OpenGL ES 3.",12) || v[12]<'1') return 0;
    q3_gl_close();
    g.context=binding->context;
    g.display=binding->display;
    g.width=w; g.height=h; g.count=count;
    GLint array=0,storage=0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY,&array);
    glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&storage);
    int valid=1;
    for (uint32_t i=0;i<count;i++) {
        g.texture[i]=(GLuint)images[i].image;
        if (images[i].type!=XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR ||
            !valid_texture(g.texture[i],w,h,0)) { valid=0; break; }
    }
    glBindTexture(GL_TEXTURE_2D_ARRAY,array);
    if (!valid) goto fail;
    g.pixels=malloc(8*w*h);
    g.mask=malloc(8*w*h);
    if (!g.pixels || !g.mask) goto fail;
    glGenBuffers(1,&g.samples);
    valid=allocate(g.samples,8*w*h,GL_STREAM_READ);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER,storage);
    if (!valid) goto fail;
    glGenSamplers(1,&g.sampler);
    if (!g.sampler) goto fail;
    glSamplerParameteri(g.sampler,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glSamplerParameteri(g.sampler,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    if (!(g.program[0]=compile(reader)) || !(g.program[1]=compile(q3_gl_preprocess)) ||
        !(g.program[2]=compile(q3_gl_visibility))) goto fail;
    return 1;
fail:
    q3_gl_close();
    return 0;
}

const uint32_t *q3_gl_read(uint32_t index) {
    if (index>=g.count || !can_dispatch() || !complete(&g.read_fence,0)) return NULL;
    Saved state;
    save(&state,0);
    glBindTexture(GL_TEXTURE_2D_ARRAY,g.texture[index]);
    glBindSampler(0,g.sampler);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER,0,g.samples);
    glUseProgram(g.program[0]);
    glUniform2ui(0,g.width,g.height);
    glDispatchCompute((g.width+7)/8,(g.height+7)/8,2);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    g.read_fence=glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
    if (!g.read_fence) g.failed=1;
    int ok=0;
    if (!g.failed && complete(&g.read_fence,12000000)) {
        intptr_t bytes=8*g.width*g.height;
        const void *map=glMapBufferRange(GL_SHADER_STORAGE_BUFFER,0,bytes,GL_MAP_READ_BIT);
        if (map) {
            __builtin_memcpy(g.pixels,map,bytes);
            ok=glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
        }
        if (!ok) g.failed=1;
    }
    restore(&state,0);
    return ok?g.pixels:NULL;
}

uint32_t *q3_gl_soft_begin(uint32_t w,uint32_t h,uint32_t ow,uint32_t oh) {
    g.prepared=0;
    if (!q3_gl_current() || g.failed || w!=g.width || h!=g.height || !ow || !oh ||
        ow>2048 || oh>2048 || !complete(&g.mask_fence,1000000)) return NULL;
    if (g.ow!=ow || g.oh!=oh) {
        q3_gl_soft_close();
        GLint storage=0;
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&storage);
        g.ow=ow; g.oh=oh;
        glGenBuffers(BUFFER_COUNT,g.buffers);
        int valid=allocate(g.buffers[INPUT],8*w*h,GL_STREAM_DRAW) &&
            allocate(g.buffers[MOMENTS],16*w*h,GL_STREAM_COPY) &&
            allocate(g.buffers[QUADS],sizeof(((Q3SoftEye *)0)->planes),GL_STREAM_DRAW) &&
            allocate(g.buffers[COLOR],8*ow*oh,GL_STREAM_COPY) &&
            allocate(g.buffers[PARAMS],sizeof(Q3SoftPush),GL_STREAM_DRAW);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER,storage);
        if (!valid) { q3_gl_soft_close(); return NULL; }
    }
    g.prepared=1;
    return g.mask;
}

int q3_gl_soft_render(const Q3SoftEye eyes[2],uint32_t depth_index,uint64_t output_image) {
    if (!g.prepared || !eyes || depth_index>=g.count || !output_image ||
        output_image>UINT32_MAX || !can_dispatch()) return 0;
    for (unsigned i=0;i<2;i++) {
        const Q3SoftPush *p=&eyes[i].push;
        if (p->width!=g.width || p->height!=g.height || p->out_width!=g.ow ||
            p->out_height!=g.oh || p->eye!=i || !(p->quads>=0 && p->quads<=Q3_MAX_QUADS) ||
            p->rect[2] || p->rect[3] || eyes[i].scene_view) return 0;
    }
    Saved state;
    save(&state,1);
    if (!valid_texture((GLuint)output_image,g.ow,g.oh,1)) {
        restore(&state,1);
        return 0;
    }
    g.prepared=0;
    // The translated shader retains a scene sampler. Its scene rect is
    // always empty on GLES. Bind a complete texture on that sampler unit.
    glBindTexture(GL_TEXTURE_2D_ARRAY,g.texture[depth_index]);
    glBindSampler(0,g.sampler);
    for (unsigned i=0;i<4;i++) glBindBufferBase(GL_SHADER_STORAGE_BUFFER,i,g.buffers[i]);
    glBindBufferBase(GL_UNIFORM_BUFFER,0,g.buffers[PARAMS]);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER,g.buffers[INPUT]);
    glBufferSubData(GL_SHADER_STORAGE_BUFFER,0,8*g.width*g.height,g.mask);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER,g.buffers[QUADS]);
    for (int pass=0;pass<2;pass++) {
        if (pass) glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
        glUseProgram(g.program[1+pass]);
        uint32_t w=pass?g.ow:g.width,h=pass?g.oh:g.height;
        for (int eye=0;eye<2;eye++) {
            glBufferSubData(GL_UNIFORM_BUFFER,0,sizeof(Q3SoftPush),&eyes[eye].push);
            if (pass) glBufferSubData(GL_SHADER_STORAGE_BUFFER,0,sizeof(eyes[eye].planes),eyes[eye].planes);
            glDispatchCompute((w+7)/8,(h+7)/8,1);
        }
    }
    glMemoryBarrier(GL_PIXEL_BUFFER_BARRIER_BIT);
    glBindTexture(GL_TEXTURE_2D_ARRAY,(GLuint)output_image);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER,g.buffers[COLOR]);
    for (unsigned i=0;i<sizeof(unpack)/sizeof(*unpack);i++) glPixelStorei(unpack[i],i?0:4);
    glTexSubImage3D(GL_TEXTURE_2D_ARRAY,0,0,0,0,g.ow,g.oh,2,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
    g.mask_fence=glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
    if (!g.mask_fence) g.failed=1;
    restore(&state,1);
    glFlush();
    return !g.failed;
}
