// Optional standalone test on EGL/GLES 3.1+, e.g. Mesa surfaceless llvmpipe.
// cc -std=c11 -O2 -Ithird_party -Inative native/depth_gl.c tests/gl_test.c -lEGL -lGLESv2 -o /tmp/q3_gl
#define _POSIX_C_SOURCE 200809L
#include "depth_gl.h"
#include <EGL/egl.h>
#include <GLES3/gl31.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "soft_reference.inc"

#define REQUIRE(c) do { if (!(c)) { fprintf(stderr,"Failed at line %d: %s\n",__LINE__,#c); exit(1); } } while (0)
int __android_log_print(int p,const char *tag,const char *format,...) {
    (void)p;
    va_list args;
    va_start(args,format);
    fprintf(stderr,"%s ",tag);
    int n=vfprintf(stderr,format,args);
    va_end(args);
    fputc('\n',stderr);
    return n;
}
enum { W=257, H=129, OW=2*W+1, OH=2*H+1, WORDS=2*W*H, SAMPLE=49151 };
static GLuint app_buffers[8],app_textures[2],app_sampler,app_program;
static GLint get(GLenum key) { GLint n=0; glGetIntegerv(key,&n); return n; }
static GLint indexed(GLenum key,int i) { GLint n=0; glGetIntegeri_v(key,i,&n); return n; }

static void app_state(void) {
    const char *source="#version 310 es\nlayout(local_size_x=1) in; void main(){}\n";
    GLuint shader=glCreateShader(GL_COMPUTE_SHADER);
    glShaderSource(shader,1,&source,NULL);
    glCompileShader(shader);
    app_program=glCreateProgram();
    glAttachShader(app_program,shader);
    glLinkProgram(app_program);
    glDeleteShader(shader);
    glUseProgram(app_program);
    glGenBuffers(8,app_buffers);
    for (int i=0;i<8;i++) {
        glBindBuffer(GL_SHADER_STORAGE_BUFFER,app_buffers[i]);
        glBufferData(GL_SHADER_STORAGE_BUFFER,2048,NULL,GL_STREAM_DRAW);
        if (i<4) glBindBufferRange(GL_SHADER_STORAGE_BUFFER,i,app_buffers[i],256,512);
    }
    glBindBufferRange(GL_UNIFORM_BUFFER,0,app_buffers[4],512,256);
    glBindBuffer(GL_UNIFORM_BUFFER,app_buffers[5]);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER,app_buffers[6]);
    glPixelStorei(GL_UNPACK_ALIGNMENT,8);
    glPixelStorei(GL_UNPACK_ROW_LENGTH,17);
    glPixelStorei(GL_UNPACK_SKIP_ROWS,3);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS,2);
    glPixelStorei(GL_UNPACK_IMAGE_HEIGHT,31);
    glPixelStorei(GL_UNPACK_SKIP_IMAGES,1);
    glGenTextures(2,app_textures);
    glGenSamplers(1,&app_sampler);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_ARRAY,app_textures[0]);
    glBindSampler(0,app_sampler);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D_ARRAY,app_textures[1]);
    REQUIRE(glGetError()==GL_NO_ERROR);
}
static void check_state(void) {
    REQUIRE((GLuint)get(GL_CURRENT_PROGRAM)==app_program);
    for (int i=0;i<4;i++) {
        REQUIRE((GLuint)indexed(GL_SHADER_STORAGE_BUFFER_BINDING,i)==app_buffers[i]);
        REQUIRE(indexed(GL_SHADER_STORAGE_BUFFER_START,i)==256);
        REQUIRE(indexed(GL_SHADER_STORAGE_BUFFER_SIZE,i)==512);
    }
    REQUIRE((GLuint)get(GL_SHADER_STORAGE_BUFFER_BINDING)==app_buffers[7]);
    REQUIRE((GLuint)indexed(GL_UNIFORM_BUFFER_BINDING,0)==app_buffers[4]);
    REQUIRE(indexed(GL_UNIFORM_BUFFER_START,0)==512);
    REQUIRE(indexed(GL_UNIFORM_BUFFER_SIZE,0)==256);
    REQUIRE((GLuint)get(GL_UNIFORM_BUFFER_BINDING)==app_buffers[5]);
    REQUIRE((GLuint)get(GL_PIXEL_UNPACK_BUFFER_BINDING)==app_buffers[6]);
    REQUIRE(get(GL_UNPACK_ALIGNMENT)==8 && get(GL_UNPACK_ROW_LENGTH)==17);
    REQUIRE(get(GL_UNPACK_SKIP_ROWS)==3 && get(GL_UNPACK_SKIP_PIXELS)==2);
    REQUIRE(get(GL_UNPACK_IMAGE_HEIGHT)==31 && get(GL_UNPACK_SKIP_IMAGES)==1);
    REQUIRE(get(GL_ACTIVE_TEXTURE)==GL_TEXTURE3);
    REQUIRE((GLuint)get(GL_TEXTURE_BINDING_2D_ARRAY)==app_textures[1]);
    glActiveTexture(GL_TEXTURE0);
    REQUIRE((GLuint)get(GL_TEXTURE_BINDING_2D_ARRAY)==app_textures[0]);
    REQUIRE((GLuint)get(GL_SAMPLER_BINDING)==app_sampler);
    glActiveTexture(GL_TEXTURE3);
    REQUIRE(glGetError()==GL_NO_ERROR);
}
static uint16_t expected(unsigned index,unsigned pixel) {
    return (uint16_t)(pixel*241u+index*37003u);
}
static GLuint texture(GLenum format,unsigned index) {
    GLuint id;
    glGenTextures(1,&id);
    glBindTexture(GL_TEXTURE_2D_ARRAY,id);
    if (format==GL_DEPTH_COMPONENT16) {
        static uint16_t data[WORDS];
        for (unsigned i=0;i<WORDS;i++) data[i]=expected(index,i);
        glTexStorage3D(GL_TEXTURE_2D_ARRAY,1,format,W,H,2);
        glPixelStorei(GL_UNPACK_ALIGNMENT,2);
        glTexSubImage3D(GL_TEXTURE_2D_ARRAY,0,0,0,0,W,H,2,GL_DEPTH_COMPONENT,GL_UNSIGNED_SHORT,data);
        // The layer must override comparison via a separate sampler.
        glTexParameteri(GL_TEXTURE_2D_ARRAY,GL_TEXTURE_COMPARE_MODE,GL_COMPARE_REF_TO_TEXTURE);
    } else glTexStorage3D(GL_TEXTURE_2D_ARRAY,1,format,OW,OH,2);
    REQUIRE(glGetError()==GL_NO_ERROR);
    return id;
}
static void check_mask(GLuint output,int quad) {
    static uint32_t data[OW*OH];
    GLuint framebuffer;
    glGenFramebuffers(1,&framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER,framebuffer);
    for (int i=0;i<2;i++) {
        glFramebufferTextureLayer(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,output,0,i);
        REQUIRE(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE);
        glReadPixels(0,0,OW,OH,GL_RGBA,GL_UNSIGNED_BYTE,data);
        REQUIRE(glGetError()==GL_NO_ERROR);
        unsigned partial=0;
        for (int y=0;y<OH;y++) for (int x=0;x<OW;x++) {
            uint32_t pixel=data[(OH-1-y)*OW+x];
            // Same two steps as the Vulkan test, read back from GL's lower-left origin.
            float d=i?H/2-(y+.5f)*H/OH:(x+.5f)*W/OW-W/2;
            float alpha=step_visibility(d);
            if (quad) alpha=i?x>=OW/2:x<=OW/2;
            int target=(int)(255*alpha+.5f);
            if (target>0 && target<255) partial++;
            if ((pixel&0xffffff) || abs((int)(pixel>>24)-target)>((target==0 || target==255)?0:1)) {
                fprintf(stderr,"Eye %d at (%d,%d) expected alpha %d got %08x\n",i,x,y,target,pixel);
                exit(1);
            }
        }
        REQUIRE(quad || partial>100);
    }
    glDeleteFramebuffers(1,&framebuffer);
}

int main(void) {
    EGLDisplay display=eglGetDisplay(EGL_DEFAULT_DISPLAY);
    REQUIRE(display!=EGL_NO_DISPLAY && eglInitialize(display,NULL,NULL));
    EGLint n=0;
    EGLConfig config;
    const EGLint attrs[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES3_BIT,EGL_NONE};
    REQUIRE(eglChooseConfig(display,attrs,&config,1,&n) && n==1);
    const EGLint pbuffer[]={EGL_WIDTH,1,EGL_HEIGHT,1,EGL_NONE};
    EGLSurface surface=eglCreatePbufferSurface(display,config,pbuffer);
    REQUIRE(surface!=EGL_NO_SURFACE);
    const EGLint version[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
    EGLContext context=eglCreateContext(display,config,EGL_NO_CONTEXT,version);
    REQUIRE(context!=EGL_NO_CONTEXT && eglMakeCurrent(display,surface,surface,context));
    printf("GLES test renderer: %s %s\n",glGetString(GL_RENDERER),glGetString(GL_VERSION));
    Q3GlBinding binding={XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR,NULL,display,config,context};
    Q3VkImage images[2];
    for (int i=0;i<2;i++)
        images[i]=(Q3VkImage){XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR,NULL,texture(GL_DEPTH_COMPONENT16,i)};
    GLuint outputs[]={texture(GL_RGBA8,0),texture(GL_SRGB8_ALPHA8,1)};
    app_state();
    REQUIRE(!q3_gl_open(&binding,images,17,W,H));
    REQUIRE(!q3_gl_open(&binding,images,2,0,H));
    REQUIRE(!q3_gl_open(&binding,images,2,W+1,H));
    check_state();
    for (int pass=0;pass<2;pass++) {
        REQUIRE(q3_gl_open(&binding,images,2,W,H) && q3_gl_current());
        check_state();
        REQUIRE(!q3_gl_read(2));
        REQUIRE(eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT));
        REQUIRE(!q3_gl_current() && !q3_gl_read(0));
        REQUIRE(!q3_gl_soft_begin(W,H,OW,OH));
        REQUIRE(!q3_gl_failed());
        REQUIRE(eglMakeCurrent(display,surface,surface,context));
        for (unsigned index=0;index<2;index++) {
            const uint32_t *samples=NULL;
            for (int t=0;t<100 && !samples;t++) {
                samples=q3_gl_read(index);
                if (!samples) nanosleep(&(struct timespec){.tv_nsec=5000000},NULL);
            }
            REQUIRE(samples && !q3_gl_failed());
            for (unsigned i=0;i<WORDS;i++) REQUIRE(samples[i]==expected(index,i));
            check_state();
        }
        REQUIRE(!q3_gl_soft_begin(W,H,0,OH));
        for (int quad=0;quad<2;quad++) {
            Q3SoftEye eyes[2];
            uint32_t *input=q3_gl_soft_begin(W,H,OW,OH);
            REQUIRE(input);
            check_state();
            for (int i=0;i<2;i++) {
                eyes[i]=(Q3SoftEye){.push={.width=W,.height=H,.out_width=OW,.out_height=OH,
                    .z_params={-.25f,-1},.background=5,.eye=i,.dx={1,0,0},.dy={0,1,0},.d0={0,0,1}}};
                if (quad) {
                    eyes[i].push.quads=2;
                    eyes[i].planes[0][0][0]=16;
                    eyes[i].planes[0][0][3]=i?-3:-1;
                    eyes[i].planes[0][1][1]=8;
                    eyes[i].planes[0][1][3]=-1;
                    eyes[i].planes[0][2][2]=4;
                    eyes[i].planes[1][2][2]=.5f;
                }
            }
            for (int y=0;y<H;y++) for (int x=0;x<W;x++) {
                input[y*W+x]=quad || x<W/2?SAMPLE:UINT32_MAX;
                input[(H+y)*W+x]=quad || y>=H/2?SAMPLE:UINT32_MAX;
            }
            REQUIRE(!q3_gl_soft_render(eyes,2,outputs[pass]));
            REQUIRE(!q3_gl_soft_render(eyes,0,0));
            REQUIRE(!q3_gl_soft_render(eyes,0,images[0].image));
            eyes[0].scene_view=1;
            REQUIRE(!q3_gl_soft_render(eyes,0,outputs[pass]));
            eyes[0].scene_view=0;
            REQUIRE(q3_gl_soft_render(eyes,pass,outputs[pass]));
            REQUIRE(!q3_gl_soft_render(eyes,pass,outputs[pass]));
            check_state();
            check_mask(outputs[pass],quad);
        }
        // The layer must not clear errors left by the caller.
        glBindBuffer(GL_TEXTURE_2D,0);
        (void)q3_gl_read(1);
        REQUIRE(glGetError()==GL_INVALID_ENUM);
        check_state();
        // A current program pending deletion cannot be rebound.
        if (pass==1) {
            glDeleteProgram(app_program);
            REQUIRE(!q3_gl_read(1));
            check_state();
        }
        q3_gl_soft_close();
        q3_gl_close();
        REQUIRE(!q3_gl_current() && !q3_gl_read(0) && !q3_gl_failed());
        check_state();
    }
    glUseProgram(0);
    glDeleteBuffers(8,app_buffers);
    glDeleteSamplers(1,&app_sampler);
    glDeleteTextures(2,app_textures);
    glDeleteTextures(2,outputs);
    for (int i=0;i<2;i++) {
        GLuint id=(GLuint)images[i].image;
        glBindTexture(GL_TEXTURE_2D_ARRAY,id);
        GLint mode=0;
        glGetTexParameteriv(GL_TEXTURE_2D_ARRAY,GL_TEXTURE_COMPARE_MODE,&mode);
        REQUIRE(mode==GL_COMPARE_REF_TO_TEXTURE);
        glDeleteTextures(1,&id);
    }
    REQUIRE(glGetError()==GL_NO_ERROR);
    REQUIRE(eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT));
    REQUIRE(eglDestroyContext(display,context) && eglDestroySurface(display,surface) && eglTerminate(display));
    puts("GLES stereo D16, Soft alpha, quads, output orientation, state restoration and lifecycle passed");
    return 0;
}
