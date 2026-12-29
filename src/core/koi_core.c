// Shared simulation core for the Wayland wallpaper and the Plasma plugin.
#include "koi_core.h"
#include "swim.h"
#include <math.h>

_Static_assert(KOI_FOOD == FOOD_MAX, "food capacity must match the public frame");

void koi_core_set_aspect(float a) {
    aspect = a;
    set_aspect(a);
}
void koi_core_set_margin(float x, float y) {
    margin = (Point){x, y};
}
void koi_core_init(uint32_t value) {
    seed = value;
    spawn();
}
void koi_core_advance(double dt) {
    advance(dt);
}
void koi_core_cursor_set(float px, float py, int active) {
    pointer.target = (Point){px, py};
    pointer.active = active ? 1.f : 0.f;
}
int koi_core_feed(float px, float py) {
    return feed((Point){px, py});
}
unsigned koi_core_cursor_ripples(void) {
    return pointer.ripples;
}
void koi_core_fill_noise(uint32_t *out, int count, uint32_t value) {
    uint32_t saved = seed;
    seed = value;
    for (int i = 0; i < count; i++)
        out[i] = random32();
    seed = saved;
}
KoiFrame koi_core_frame(void) {
    int visitors = 0;
    for (int i = 0; i < FISH; i++)
        if (trips[i].active)
            visitors |= 1 << i;
    static float food_pixels[KOI_FOOD * 4];
    for (int i = 0; i < food_count; i++) {
        food_pixels[i * 4] = food[i].pos.x;
        food_pixels[i * 4 + 1] = food[i].pos.y;
        food_pixels[i * 4 + 2] = food[i].radius;
        food_pixels[i * 4 + 3] = fminf(1.f, fmaxf(0.f, food[i].age / FOOD_LIFE));
    }
    return (KoiFrame){
        .aspect = aspect,
        .elapsed = elapsed,
        .water_x = water_x,
        .water_height = WATER,
        .water_stride = STRIDE,
        .water_pixels = &water[current][1][1],
        .joints = &joints[0][0][0],
        .traits = &traits[0][0],
        .dragon = dragon,
        .pads = &pads[0][0],
        .pad_pose = &pad_pose[0][0],
        .lotus = &lotus_pose[0][0],
        .visitors = visitors,
        .food_count = food_count,
        .food = food_pixels,
    };
}

void koi_core_palette(float hour, float rise, float set, float *warmth, float *night) {
    struct Knot {
        float h, warmth, night;
    } k[6] = {
        {rise - 3.f, 0.f, 1.f},   {rise - .5f, .55f, .12f}, {rise + 1.5f, 0.f, 0.f},
        {set - 1.5f, 0.f, 0.f},   {set + .3f, 1.f, 0.f},    {set + 2.f, 0.f, 1.f},
    };
    for (int i = 0; i < 6; i++)
        k[i].h = fmodf(k[i].h + 24.f, 24.f);
    for (int i = 1; i < 6; i++) {
        struct Knot v = k[i];
        int j = i - 1;
        while (j >= 0 && k[j].h > v.h) {
            k[j + 1] = k[j];
            j--;
        }
        k[j + 1] = v;
    }
    for (int i = 0; i < 6; i++) {
        int next = (i + 1) % 6;
        float h0 = k[i].h, h1 = k[next].h + (next == 0 ? 24.f : 0.f);
        float h = hour < h0 ? hour + 24.f : hour;
        if (h >= h0 && h < h1) {
            float u = (h - h0) / (h1 - h0);
            u = u * u * (3 - 2 * u);
            *warmth = (1 - u) * k[i].warmth + u * k[next].warmth;
            *night = (1 - u) * k[i].night + u * k[next].night;
            return;
        }
    }
    *warmth = 0.f;
    *night = 1.f;
}
