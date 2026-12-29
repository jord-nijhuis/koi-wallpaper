#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    KOI_FISH = 5,
    KOI_BONES = 14,
    KOI_PADS = 10,
    KOI_WATER = 80,
    KOI_WATER_MAX = 256,
    KOI_STRIDE = KOI_WATER_MAX + 2
};

typedef struct {
    float aspect;
    double elapsed;
    int water_x, water_height, water_stride;
    const float *water_pixels;
    const float *joints;
    const float *traits;
    const float *dragon;
    const float *pads;
    const float *pad_pose;
    const float *lotus;
    int visitors;
} KoiFrame;

void koi_core_set_aspect(float aspect);
void koi_core_set_margin(float x, float y);
void koi_core_init(uint32_t seed);
void koi_core_advance(double dt);
void koi_core_cursor_set(float px, float py, int active);
unsigned koi_core_cursor_ripples(void);
void koi_core_fill_noise(uint32_t *out, int count, uint32_t seed);
KoiFrame koi_core_frame(void);
void koi_core_palette(float hour, float rise, float set, float *warmth, float *night);

#ifdef __cplusplus
}
#endif
