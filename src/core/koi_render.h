#pragma once
#include "koi_core.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned int KoiGLenum;
typedef unsigned int KoiGLuint;
typedef int KoiGLint;
typedef int KoiGLsizei;
typedef unsigned int KoiGLbitfield;
typedef unsigned char KoiGLubyte;
typedef unsigned char KoiGLboolean;
typedef float KoiGLfloat;
typedef char KoiGLchar;

typedef struct {
    void (*glActiveTexture)(KoiGLenum);
    void (*glAttachShader)(KoiGLuint, KoiGLuint);
    void (*glBindFramebuffer)(KoiGLenum, KoiGLuint);
    void (*glBindTexture)(KoiGLenum, KoiGLuint);
    void (*glBindVertexArray)(KoiGLuint);
    KoiGLenum (*glCheckFramebufferStatus)(KoiGLenum);
    void (*glClear)(KoiGLbitfield);
    void (*glClearColor)(KoiGLfloat, KoiGLfloat, KoiGLfloat, KoiGLfloat);
    void (*glCompileShader)(KoiGLuint);
    KoiGLuint (*glCreateProgram)(void);
    KoiGLuint (*glCreateShader)(KoiGLenum);
    void (*glDeleteProgram)(KoiGLuint);
    void (*glDeleteFramebuffers)(KoiGLsizei, const KoiGLuint *);
    void (*glDeleteShader)(KoiGLuint);
    void (*glDeleteTextures)(KoiGLsizei, const KoiGLuint *);
    void (*glDeleteVertexArrays)(KoiGLsizei, const KoiGLuint *);
    void (*glDisable)(KoiGLenum);
    void (*glDrawArrays)(KoiGLenum, KoiGLint, KoiGLsizei);
    void (*glDrawBuffers)(KoiGLsizei, const KoiGLenum *);
    void (*glFramebufferTexture2D)(KoiGLenum, KoiGLenum, KoiGLenum, KoiGLuint, KoiGLint);
    void (*glGenFramebuffers)(KoiGLsizei, KoiGLuint *);
    void (*glGenTextures)(KoiGLsizei, KoiGLuint *);
    void (*glGenVertexArrays)(KoiGLsizei, KoiGLuint *);
    KoiGLenum (*glGetError)(void);
    void (*glGetProgramInfoLog)(KoiGLuint, KoiGLsizei, KoiGLsizei *, KoiGLchar *);
    void (*glGetProgramiv)(KoiGLuint, KoiGLenum, KoiGLint *);
    void (*glGetShaderInfoLog)(KoiGLuint, KoiGLsizei, KoiGLsizei *, KoiGLchar *);
    void (*glGetShaderiv)(KoiGLuint, KoiGLenum, KoiGLint *);
    const KoiGLubyte *(*glGetString)(KoiGLenum);
    KoiGLint (*glGetUniformLocation)(KoiGLuint, const KoiGLchar *);
    void (*glLinkProgram)(KoiGLuint);
    void (*glPixelStorei)(KoiGLenum, KoiGLint);
    void (*glReadPixels)(KoiGLint, KoiGLint, KoiGLsizei, KoiGLsizei, KoiGLenum, KoiGLenum, void *);
    void (*glShaderSource)(KoiGLuint, KoiGLsizei, const KoiGLchar *const *, const KoiGLint *);
    void (*glTexImage2D)(KoiGLenum, KoiGLint, KoiGLint, KoiGLsizei, KoiGLsizei, KoiGLint,
                         KoiGLenum, KoiGLenum, const void *);
    void (*glTexParameteri)(KoiGLenum, KoiGLenum, KoiGLint);
    void (*glTexSubImage2D)(KoiGLenum, KoiGLint, KoiGLint, KoiGLint, KoiGLsizei, KoiGLsizei,
                            KoiGLenum, KoiGLenum, const void *);
    void (*glUniform1f)(KoiGLint, KoiGLfloat);
    void (*glUniform1i)(KoiGLint, KoiGLint);
    void (*glUniform2f)(KoiGLint, KoiGLfloat, KoiGLfloat);
    void (*glUniform2fv)(KoiGLint, KoiGLsizei, const KoiGLfloat *);
    void (*glUniform3f)(KoiGLint, KoiGLfloat, KoiGLfloat, KoiGLfloat);
    void (*glUniform4f)(KoiGLint, KoiGLfloat, KoiGLfloat, KoiGLfloat, KoiGLfloat);
    void (*glUniform4fv)(KoiGLint, KoiGLsizei, const KoiGLfloat *);
    void (*glUseProgram)(KoiGLuint);
    void (*glViewport)(KoiGLint, KoiGLint, KoiGLsizei, KoiGLsizei);
} KoiGL;

typedef struct {
    KoiGLuint fbo;
    int fw, fh;
    int vx, vy, vw, vh;
    float logical_w, logical_h;
    float offset_x, offset_y;
    bool clear;
    float clear_r, clear_g, clear_b, clear_a;
} KoiPresent;

typedef struct KoiRender KoiRender;

KoiRender *koi_render_create(const KoiGL *gl, int seed);
void koi_render_destroy(KoiRender *r);
const char *koi_render_error(const KoiRender *r);
bool koi_render_configure(KoiRender *r, int canvas_w, int canvas_h, int pond_size, int grid_cap,
                          float aspect, bool square_mode);
void koi_render_grid(const KoiRender *r, int *cells_w, int *cells_h);
void koi_render_simulation(KoiRender *r, const KoiFrame *frame, float warmth, float night);
void koi_render_present(KoiRender *r, const KoiPresent *p);

#ifdef __cplusplus
}
#endif
