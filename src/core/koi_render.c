#include "koi_render.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GL_TEXTURE_2D 0x0DE1
#define GL_TEXTURE1 0x84C1
#define GL_TEXTURE2 0x84C2
#define GL_TEXTURE4 0x84C4
#define GL_RGBA 0x1908
#define GL_RGBA8 0x8058
#define GL_R16F 0x822D
#define GL_RED 0x1903
#define GL_FLOAT 0x1406
#define GL_UNSIGNED_BYTE 0x1401
#define GL_LINEAR 0x2601
#define GL_REPEAT 0x2901
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_FRAMEBUFFER 0x8D40
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_COLOR_ATTACHMENT1 0x8CE1
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_COLOR_BUFFER_BIT 0x00004000
#define GL_DEPTH_TEST 0x0B71
#define GL_BLEND 0x0BE2
#define GL_SCISSOR_TEST 0x0C11
#define GL_TRIANGLES 0x0004
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_UNPACK_ROW_LENGTH 0x0CF2

static const char vertex_src[] = "#version 330 core\n"
                                 "void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
                                 "gl_Position=vec4(p*2.-1.,0.,1.);}";
static const char sim_src[] = {
#include "pond.inc"
    0};
static const char draw_src[] = {
#include "dots.inc"
    0};

struct KoiRender {
    KoiGL gl;
    KoiGLuint sim, draw, target, layers[2], noise, water_tex, vao;
    KoiGLint t_loc, lighting_loc, joint_loc, traits_loc, dragon_loc, visitors_loc, aspect_loc;
    KoiGLint square_sim_loc, pads_loc, lotus_loc, canvas_loc, origin_loc, pitch_loc;
    KoiGLint square_draw_loc, pond_rect_loc, background_loc;
    KoiGLint food_count_loc, food_loc;
    int cells_w, cells_h, grid, water_w, last_pond_size, food_count;
    float food_frame[KOI_FOOD * 4];
    float cell_pitch, last_aspect, origin_x, origin_y;
    bool last_square;
    char error[4096];
};

static void set_error(KoiRender *r, const char *fmt, ...) {
    if (r->error[0])
        return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->error, sizeof r->error, fmt, ap);
    va_end(ap);
}
static KoiGLuint compile_shader(KoiRender *r, KoiGLenum type, const char *source) {
    KoiGLuint shader = r->gl.glCreateShader(type);
    const KoiGLchar *ptr = source;
    r->gl.glShaderSource(shader, 1, &ptr, NULL);
    r->gl.glCompileShader(shader);
    KoiGLint ok = 0;
    r->gl.glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096];
        r->gl.glGetShaderInfoLog(shader, sizeof log, NULL, log);
        set_error(r, "shader compile failed: %s", log);
    }
    return shader;
}
static KoiGLuint make_program(KoiRender *r, const char *fragment) {
    KoiGLuint p = r->gl.glCreateProgram();
    KoiGLuint v = compile_shader(r, GL_VERTEX_SHADER, vertex_src);
    KoiGLuint f = compile_shader(r, GL_FRAGMENT_SHADER, fragment);
    r->gl.glAttachShader(p, v);
    r->gl.glAttachShader(p, f);
    r->gl.glLinkProgram(p);
    r->gl.glDeleteShader(v);
    r->gl.glDeleteShader(f);
    KoiGLint ok = 0;
    r->gl.glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096];
        r->gl.glGetProgramInfoLog(p, sizeof log, NULL, log);
        set_error(r, "shader link failed: %s", log);
    }
    return p;
}
static void ensure_water(KoiRender *r, int width) {
    if (r->water_tex && r->water_w == width)
        return;
    if (r->water_tex)
        r->gl.glDeleteTextures(1, &r->water_tex);
    r->gl.glActiveTexture(GL_TEXTURE4);
    r->gl.glGenTextures(1, &r->water_tex);
    r->gl.glBindTexture(GL_TEXTURE_2D, r->water_tex);
    r->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    r->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    r->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    r->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    r->gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, width, KOI_WATER, 0, GL_RED, GL_FLOAT, NULL);
    r->water_w = width;
}

KoiRender *koi_render_create(const KoiGL *gl, int seed) {
    KoiRender *r = calloc(1, sizeof *r);
    if (!r)
        return NULL;
    r->gl = *gl;
    r->gl.glGenVertexArrays(1, &r->vao);
    r->gl.glBindVertexArray(r->vao);
    r->sim = make_program(r, sim_src);
    r->draw = make_program(r, draw_src);
    if (r->error[0])
        return r;
    r->gl.glUseProgram(r->sim);
    r->gl.glUniform1i(r->gl.glGetUniformLocation(r->sim, "field"), 1);
    r->gl.glUniform1i(r->gl.glGetUniformLocation(r->sim, "heights"), 4);
    r->t_loc = r->gl.glGetUniformLocation(r->sim, "time");
    r->lighting_loc = r->gl.glGetUniformLocation(r->sim, "lighting");
    r->joint_loc = r->gl.glGetUniformLocation(r->sim, "spine[0]");
    r->traits_loc = r->gl.glGetUniformLocation(r->sim, "traits[0]");
    r->dragon_loc = r->gl.glGetUniformLocation(r->sim, "dragon");
    r->visitors_loc = r->gl.glGetUniformLocation(r->sim, "visitors");
    r->aspect_loc = r->gl.glGetUniformLocation(r->sim, "aspect");
    r->square_sim_loc = r->gl.glGetUniformLocation(r->sim, "squareMode");
    r->pads_loc = r->gl.glGetUniformLocation(r->sim, "pads[0]");
    r->lotus_loc = r->gl.glGetUniformLocation(r->sim, "lotusPos[0]");
    r->food_count_loc = r->gl.glGetUniformLocation(r->sim, "foodCount");
    r->food_loc = r->gl.glGetUniformLocation(r->sim, "flakes[0]");
    r->gl.glUseProgram(r->draw);
    r->gl.glUniform1i(r->gl.glGetUniformLocation(r->draw, "colors"), 2);
    r->gl.glUniform1i(r->gl.glGetUniformLocation(r->draw, "marks"), 3);
    r->canvas_loc = r->gl.glGetUniformLocation(r->draw, "canvas");
    r->origin_loc = r->gl.glGetUniformLocation(r->draw, "origin");
    r->pitch_loc = r->gl.glGetUniformLocation(r->draw, "pitch");
    r->square_draw_loc = r->gl.glGetUniformLocation(r->draw, "squareMode");
    r->pond_rect_loc = r->gl.glGetUniformLocation(r->draw, "pondRect");
    r->background_loc = r->gl.glGetUniformLocation(r->draw, "background");
    r->gl.glGenFramebuffers(1, &r->target);
    uint32_t noise_data[256 * 256];
    koi_core_fill_noise(noise_data, 256 * 256, seed ? (uint32_t)seed : 1u);
    r->gl.glActiveTexture(GL_TEXTURE1);
    r->gl.glGenTextures(1, &r->noise);
    r->gl.glBindTexture(GL_TEXTURE_2D, r->noise);
    r->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    r->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    r->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    r->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    r->gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 256, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                       noise_data);
    return r;
}

void koi_render_destroy(KoiRender *r) {
    if (!r)
        return;
    if (r->water_tex)
        r->gl.glDeleteTextures(1, &r->water_tex);
    if (r->noise)
        r->gl.glDeleteTextures(1, &r->noise);
    if (r->layers[0] || r->layers[1])
        r->gl.glDeleteTextures(2, r->layers);
    if (r->target)
        r->gl.glDeleteFramebuffers(1, &r->target);
    if (r->sim)
        r->gl.glDeleteProgram(r->sim);
    if (r->draw)
        r->gl.glDeleteProgram(r->draw);
    if (r->vao)
        r->gl.glDeleteVertexArrays(1, &r->vao);
    free(r);
}

const char *koi_render_error(const KoiRender *r) {
    return r ? r->error : "out of memory";
}

bool koi_render_configure(KoiRender *r, int canvas_w, int canvas_h, int pond_size, int grid_cap,
                          float aspect, bool square_mode) {
    if (!r || r->error[0])
        return false;
    int g = pond_size / 4 < grid_cap ? pond_size / 4 : grid_cap;
    if (g < 1)
        g = 1;
    float cell_pitch = (float)pond_size / g;
    int cw = (int)ceilf((float)canvas_w / cell_pitch);
    int ch = (int)ceilf((float)canvas_h / cell_pitch);
    float ox = (cw - g) * .5f;
    float oy = square_mode ? (ch - g) * .5f : 0.f;
    if (cw == r->cells_w && ch == r->cells_h && aspect == r->last_aspect &&
        square_mode == r->last_square && pond_size == r->last_pond_size)
        return true;
    bool first = r->cells_w == 0;
    r->cells_h = ch;
    r->cells_w = cw;
    r->grid = g;
    r->cell_pitch = cell_pitch;
    r->last_aspect = aspect;
    r->last_square = square_mode;
    r->last_pond_size = pond_size;
    r->origin_x = ox;
    r->origin_y = oy;
    r->gl.glUseProgram(r->sim);
    r->gl.glUniform2f(r->gl.glGetUniformLocation(r->sim, "origin"), ox, oy);
    r->gl.glUniform1f(r->gl.glGetUniformLocation(r->sim, "resolution"), (float)g);
    r->gl.glUniform1f(r->aspect_loc, aspect);
    r->gl.glUniform1f(r->square_sim_loc, square_mode ? 1.f : 0.f);
    r->gl.glUseProgram(r->draw);
    r->gl.glUniform1f(r->square_draw_loc, square_mode ? 1.f : 0.f);
    r->gl.glUniform4f(r->pond_rect_loc, ox, oy, (float)g, (float)g);
    r->gl.glBindFramebuffer(GL_FRAMEBUFFER, r->target);
    if (!first)
        r->gl.glDeleteTextures(2, r->layers);
    const KoiGLenum attachments[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
    for (int i = 0; i < 2; i++) {
        r->gl.glActiveTexture(GL_TEXTURE2 + i);
        r->gl.glGenTextures(1, &r->layers[i]);
        r->gl.glBindTexture(GL_TEXTURE_2D, r->layers[i]);
        r->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        r->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        r->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        r->gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        r->gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, cw, ch, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                           NULL);
        r->gl.glFramebufferTexture2D(GL_FRAMEBUFFER, attachments[i], GL_TEXTURE_2D, r->layers[i],
                                     0);
    }
    r->gl.glDrawBuffers(2, attachments);
    if (r->gl.glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        set_error(r, "invalid simulation framebuffer");
        return false;
    }
    return true;
}

void koi_render_grid(const KoiRender *r, int *cells_w, int *cells_h) {
    if (!r)
        return;
    if (cells_w)
        *cells_w = r->cells_w;
    if (cells_h)
        *cells_h = r->cells_h;
}

void koi_render_simulation(KoiRender *r, const KoiFrame *frame, float warmth, float night) {
    if (!r || r->error[0])
        return;
    r->food_count = frame->food_count;
    if (r->food_count < 0)
        r->food_count = 0;
    if (r->food_count > KOI_FOOD)
        r->food_count = KOI_FOOD;
    if (r->food_count && frame->food)
        memcpy(r->food_frame, frame->food, r->food_count * 4 * sizeof(float));
    ensure_water(r, frame->water_x);
    r->gl.glDisable(GL_DEPTH_TEST);
    r->gl.glDisable(GL_BLEND);
    r->gl.glDisable(GL_SCISSOR_TEST);
    r->gl.glBindVertexArray(r->vao);
    r->gl.glActiveTexture(GL_TEXTURE1);
    r->gl.glBindTexture(GL_TEXTURE_2D, r->noise);
    r->gl.glActiveTexture(GL_TEXTURE2);
    r->gl.glBindTexture(GL_TEXTURE_2D, r->layers[0]);
    r->gl.glActiveTexture(GL_TEXTURE2 + 1);
    r->gl.glBindTexture(GL_TEXTURE_2D, r->layers[1]);
    r->gl.glActiveTexture(GL_TEXTURE4);
    r->gl.glBindTexture(GL_TEXTURE_2D, r->water_tex);
    r->gl.glUseProgram(r->sim);
    r->gl.glUniform2f(r->lighting_loc, warmth, night);
    r->gl.glUniform1f(r->t_loc, (float)frame->elapsed);
    r->gl.glUniform4fv(r->pads_loc, KOI_PADS, frame->pad_pose);
    r->gl.glUniform2fv(r->lotus_loc, 3, frame->lotus);
    r->gl.glUniform4fv(r->joint_loc, KOI_FISH * (KOI_BONES + 1), frame->joints);
    r->gl.glUniform4fv(r->traits_loc, KOI_FISH, frame->traits);
    r->gl.glPixelStorei(GL_UNPACK_ROW_LENGTH, frame->water_stride);
    r->gl.glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, frame->water_x, frame->water_height, GL_RED,
                          GL_FLOAT, frame->water_pixels);
    r->gl.glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    r->gl.glUniform4fv(r->dragon_loc, 1, frame->dragon);
    r->gl.glUniform1i(r->visitors_loc, frame->visitors);
    r->gl.glUniform1i(r->food_count_loc, r->food_count);
    r->gl.glUniform4fv(r->food_loc, KOI_FOOD, r->food_frame);
    r->gl.glBindFramebuffer(GL_FRAMEBUFFER, r->target);
    r->gl.glViewport(0, 0, r->cells_w, r->cells_h);
    r->gl.glDrawArrays(GL_TRIANGLES, 0, 3);
}

void koi_render_present(KoiRender *r, const KoiPresent *p) {
    if (!r || r->error[0])
        return;
    r->gl.glBindFramebuffer(GL_FRAMEBUFFER, p->fbo);
    if (p->clear) {
        r->gl.glViewport(0, 0, p->fw, p->fh);
        r->gl.glClearColor(p->clear_r, p->clear_g, p->clear_b, p->clear_a);
        r->gl.glClear(GL_COLOR_BUFFER_BIT);
    }
    r->gl.glViewport(p->vx, p->vy, p->vw, p->vh);
    r->gl.glUseProgram(r->draw);
    r->gl.glUniform3f(r->background_loc, p->clear_r, p->clear_g, p->clear_b);
    r->gl.glUniform3f(r->canvas_loc, (float)(p->vy + p->vh), (float)p->vx, 0.f);
    r->gl.glUniform2f(r->origin_loc, p->offset_x / r->cell_pitch, p->offset_y / r->cell_pitch);
    r->gl.glUniform2f(r->pitch_loc, (float)p->vw * r->cell_pitch / p->logical_w,
                      (float)p->vh * r->cell_pitch / p->logical_h);
    r->gl.glDrawArrays(GL_TRIANGLES, 0, 3);
}
