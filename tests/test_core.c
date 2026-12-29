#include "koi_core.h"
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static void check_frame(const KoiFrame *f) {
    assert(f->water_x >= KOI_WATER && f->water_x <= KOI_WATER_MAX);
    assert(f->water_height == KOI_WATER);
    assert(f->water_stride == KOI_STRIDE);
    assert(f->water_pixels);
    assert(f->joints);
    assert(f->traits);
    assert(f->dragon);
    assert(f->pads);
    assert(f->pad_pose);
    assert(f->lotus);
    for (int i = 0; i < KOI_FISH * (KOI_BONES + 1) * 4; i++)
        assert(isfinite(f->joints[i]));
    for (int i = 0; i < KOI_FISH * 4; i++)
        assert(isfinite(f->traits[i]));
    for (int i = 0; i < 4; i++)
        assert(isfinite(f->dragon[i]));
    for (int i = 0; i < KOI_PADS * 4; i++)
        assert(isfinite(f->pads[i]) && isfinite(f->pad_pose[i]));
    for (int i = 0; i < 3 * 2; i++)
        assert(isfinite(f->lotus[i]));
}

int main(void) {
    koi_core_set_aspect(1.6f);
    koi_core_set_margin(0.f, 0.f);
    koi_core_init(7);
    KoiFrame initial = koi_core_frame();
    check_frame(&initial);
    assert(initial.elapsed == 0.0);
    assert(initial.visitors == 0);

    float before[KOI_FISH * (KOI_BONES + 1) * 4];
    memcpy(before, initial.joints, sizeof before);
    for (int i = 0; i < 300; i++)
        koi_core_advance(1.0 / 60.0);
    KoiFrame later = koi_core_frame();
    check_frame(&later);
    assert(later.elapsed > 4.9 && later.elapsed < 5.1);
    assert(memcmp(before, later.joints, sizeof before) != 0);

    float peak = 0;
    for (int y = 0; y < later.water_height; y++)
        for (int x = 0; x < later.water_x; x++) {
            float v = later.water_pixels[y * later.water_stride + x];
            assert(isfinite(v));
            peak = fmaxf(peak, fabsf(v));
        }
    assert(peak > 0.f);

    // Noise generation must not perturb the simulation PRNG state.
    uint32_t noise[16], noise2[16];
    koi_core_init(7);
    koi_core_fill_noise(noise, 16, 1234);
    for (int i = 0; i < 30; i++)
        koi_core_advance(1.0 / 60.0);
    KoiFrame with_noise = koi_core_frame();
    float joints_with_noise[KOI_FISH * (KOI_BONES + 1) * 4];
    memcpy(joints_with_noise, with_noise.joints, sizeof joints_with_noise);
    koi_core_init(7);
    for (int i = 0; i < 30; i++)
        koi_core_advance(1.0 / 60.0);
    KoiFrame without_noise = koi_core_frame();
    assert(memcmp(joints_with_noise, without_noise.joints, sizeof joints_with_noise) == 0);
    koi_core_fill_noise(noise, 16, 1234);
    koi_core_fill_noise(noise2, 16, 1234);
    assert(memcmp(noise, noise2, sizeof noise) == 0);
    koi_core_fill_noise(noise2, 16, 1235);
    assert(memcmp(noise, noise2, sizeof noise) != 0);

    // Cursor pulses while active, and stops emitting while inactive.
    koi_core_set_aspect(1.f);
    koi_core_set_margin(0.f, 0.f);
    koi_core_init(11);
    koi_core_cursor_set(.5f, .5f, 1);
    for (int i = 0; i < 144; i++)
        koi_core_advance(1.0 / 60.0);
    unsigned resting = koi_core_cursor_ripples();
    assert(resting >= 1);
    koi_core_cursor_set(.5f, .5f, 0);
    for (int i = 0; i < 60; i++)
        koi_core_advance(1.0 / 60.0);
    assert(koi_core_cursor_ripples() == resting);

    koi_core_init(12);
    koi_core_cursor_set(.5f, .5f, 1);
    for (int i = 0; i < 60; i++) {
        koi_core_cursor_set(.5f + .25f * i / 60.f, .5f, 1);
        koi_core_advance(1.0 / 60.0);
    }
    assert(koi_core_cursor_ripples() >= resting + 3);
    koi_core_cursor_set(0.f, 0.f, 0);

    // Aspect changes resize the water lattice.
    KoiFrame narrow = koi_core_frame();
    koi_core_set_aspect(3.0f);
    KoiFrame wide = koi_core_frame();
    assert(wide.water_x > narrow.water_x);
    assert(wide.water_x <= KOI_WATER_MAX);

    // Floating plants drift across the pond, leave, and new pads enter;
    // lotuses remain attached to their pads and ripples perturb the spring.
    koi_core_set_aspect(1.f);
    koi_core_set_margin(0.f, 0.f);
    koi_core_init(21);
    KoiFrame start = koi_core_frame();
    float initial_pos[KOI_PADS][2];
    for (int i = 0; i < KOI_PADS; i++) {
        initial_pos[i][0] = start.pad_pose[i * 4];
        initial_pos[i][1] = start.pad_pose[i * 4 + 1];
    }
    static const int lotus_pad[3] = {0, 2, 3};
    static const float lotus_base[3][2] = {{.861f, .152f}, {.638f, .313f}, {.925f, .408f}};
    float max_move = 0;
    bool saw_entering_or_leaving = false;
    for (int n = 0; n < 180 * 120; n++) {
        koi_core_advance(1.0 / 120.0);
        if (n % 120 != 0)
            continue;
        KoiFrame f = koi_core_frame();
        check_frame(&f);
        for (int i = 0; i < KOI_PADS; i++) {
            float x = f.pad_pose[i * 4], y = f.pad_pose[i * 4 + 1];
            float r = f.pad_pose[i * 4 + 2];
            assert(fabsf(f.pad_pose[i * 4 + 3]) < 100.f);
            if (x < 0.f || x > 1.f || y < 0.f || y > 1.f)
                saw_entering_or_leaving = true;
            assert(x > -r - .11f && x < 1.f + r + .11f);
            assert(y > -r - .11f && y < 1.f + r + .11f);
            float d = hypotf(x - initial_pos[i][0], y - initial_pos[i][1]);
            max_move = fmaxf(max_move, d);
        }
        for (int l = 0; l < 3; l++) {
            int p = lotus_pad[l];
            float scale = f.pad_pose[p * 4 + 2] / f.pads[p * 4 + 2];
            float expected_x = f.pad_pose[p * 4] + (lotus_base[l][0] - f.pads[p * 4]) * scale;
            float expected_y =
                f.pad_pose[p * 4 + 1] + (lotus_base[l][1] - f.pads[p * 4 + 1]) * scale;
            assert(fabsf(f.lotus[l * 2] - expected_x) < 1e-4f);
            assert(fabsf(f.lotus[l * 2 + 1] - expected_y) < 1e-4f);
        }
    }
    assert(max_move > .25f);
    assert(saw_entering_or_leaving);

    koi_core_init(33);
    for (int i = 0; i < 5 * 120; i++)
        koi_core_advance(1.0 / 120.0);
    KoiFrame calm = koi_core_frame();
    float calm_pad[4];
    memcpy(calm_pad, calm.pad_pose, sizeof calm_pad);
    koi_core_init(33);
    koi_core_cursor_set(.89f, .245f, 1);
    for (int i = 0; i < 5 * 120; i++)
        koi_core_advance(1.0 / 120.0);
    KoiFrame stirred = koi_core_frame();
    float ripple_delta = 0;
    for (int i = 0; i < 2; i++)
        ripple_delta = fmaxf(ripple_delta, fabsf(stirred.pad_pose[i] - calm_pad[i]));
    assert(ripple_delta > .003f);
    koi_core_cursor_set(0.f, 0.f, 0);

    float warmth = 99.f, night = 99.f;
    koi_core_palette(12.f, 6.5f, 17.5f, &warmth, &night);
    assert(fabsf(warmth) < .001f && fabsf(night) < .001f);
    koi_core_palette(0.f, 6.5f, 17.5f, &warmth, &night);
    assert(warmth >= 0.f && warmth <= 1.f && night >= 0.f && night <= 1.f);

    puts("Core API, cursor, aspect, plant motion, palette and determinism checks passed.");
    return 0;
}
